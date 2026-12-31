#include "preferences_backup.h"

#if defined(USE_PREFERENCES_BACKUP) && defined(USE_ESP32)

#include <algorithm>
#include <cctype>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>

#include "esphome/components/storage/storage.h"
#include "esphome/components/storage/storage_worker.h"
#include "preferences_store.h"

#include <esp_rom_crc.h>

#include <span>
#include <vector>

#include "esphome/core/string_ref.h"

#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"

// Codecs compile against the REAL component restore structs -- field access by
// name, layouts stay the compiler's problem, sizeof gates every decode.
#ifdef USE_SENSOR
// Only for App.get_sensors() -- nothing is decoded from a sensor, see the sweep.
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_FAN
#include "esphome/components/fan/fan.h"
#endif
#ifdef USE_COVER
#include "esphome/components/cover/cover.h"
#endif
#ifdef USE_VALVE
#include "esphome/components/valve/valve.h"
#endif
#ifdef USE_LIGHT
#include "esphome/components/light/light_state.h"
#endif
#ifdef USE_CLIMATE
#include "esphome/components/climate/climate.h"
#endif
#ifdef USE_DATETIME_DATE
#include "esphome/components/datetime/date_entity.h"
#endif
#ifdef USE_DATETIME_TIME
#include "esphome/components/datetime/time_entity.h"
#endif
#ifdef USE_DATETIME_DATETIME
#include "esphome/components/datetime/datetime_entity.h"
#endif

#ifdef USE_JSON
#include "esphome/components/json/json_util.h"
#endif
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

namespace esphome::preferences {

// The engine leans on the storage KeyValueStorage/RawStorage/PathStorage interfaces heavily;
// pull the whole storage namespace in here rather than qualifying every reference.
using namespace esphome::storage;  // NOLINT(google-build-using-namespace)

static const char *const TAG = "preferences.backup";

static constexpr size_t MAX_BLOB_LEN = 4096;  // NVS blob hard limit is well below this
static constexpr const char *HEX_PREFIX = "hex:";

// SINGLE coupling point to the core's preference-key recipe.
// get_preference_hash() is deprecated in favor of make_entity_preference<T>()
// because upstream plans a v2 key migration (esphome/backlog#85) and carries a
// known collision problem (different names sanitizing to the same object_id).
// We need the raw key for NVS<->name mapping, so we keep exactly ONE silenced
// call here: when the core migrates, this one function follows the new recipe
// and every codec/sweep path inherits it.
static uint32_t entity_pref_base(esphome::EntityBase *e) {
#ifdef USE_PREFERENCE_KEY_LOOKUP
#ifdef USE_DEVICES
  return e->get_entity_key() ^ e->get_device_id();
#else
  return e->get_entity_key();
#endif
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
  return e->get_preference_hash();
#pragma GCC diagnostic pop
#endif
}

static uint32_t entity_pref_key(esphome::EntityBase *e, uint32_t version) { return entity_pref_base(e) ^ version; }

struct RuntimeEntry {
  uint32_t key;
  std::string name;  // owned: sweep names come from stack buffers
  EntityKind kind;
  uint16_t aux;                          // STRING: SZ incl. length byte
  esphome::EntityBase *entity{nullptr};  // for pointer-based selection
};

static std::vector<RuntimeEntry> &runtime_registry() {
  static std::vector<RuntimeEntry> reg;  // function-local: safe init order
  return reg;
}

#ifdef USE_TEXT
static void register_text_pref_impl(esphome::EntityBase *entity, const char *name, uint32_t min_len, uint32_t max_len,
                                    const char *pattern) {
  // template_text does NOT use make_entity_preference: its key adds trait
  // salts on top of the base hash -- replicated 1:1 from
  // template/text/template_text.cpp (traits come from the live object via
  // codegen, so the salt inputs are always the real ones).
  uint32_t key = entity_pref_base(entity);
  key += min_len << 2;
  key += max_len << 4;
  key += fnv1_hash(pattern) << 6;
  for (const auto &r : runtime_registry()) {
    if (r.key == key) {
      if (r.entity != entity) {
        ESP_LOGW(TAG, "Preference key collision: '%s' and '%s' share key %" PRIu32 " -- only the first is exported",
                 r.name.c_str(), name, key);
      }
      return;
    }
  }
  runtime_registry().push_back({key, name, EntityKind::STRING, static_cast<uint16_t>(max_len + 1), entity});
}
#endif  // USE_TEXT

// Runtime safety net: codegen registration depends on the Python-side
// declaration parents of each entity class, which are not reliable across
// esphome versions (media_player_ns.class_("MediaPlayer") has none at all in
// some trees). This sweep walks the App entity lists ONCE, lazily, and
// registers anything the baked calls missed -- naming then only depends on
// the running firmware itself.
static void register_if_missing(esphome::EntityBase *e, uint32_t version, EntityKind kind, uint16_t aux = 0) {
  const uint32_t key = entity_pref_key(e, version);
  for (const auto &r : runtime_registry()) {
    if (r.key == key) {
      if (r.entity != e) {
        char nbuf[OBJECT_ID_MAX_LEN];
        const StringRef nid = e->get_object_id_to(std::span<char, OBJECT_ID_MAX_LEN>(nbuf));
        ESP_LOGW(TAG, "Preference key collision: '%s' and '%s' share key %" PRIu32 " -- only the first is exported",
                 r.name.c_str(), nid.c_str(), key);
      }
      return;
    }
  }
  char buf[OBJECT_ID_MAX_LEN];
  const StringRef oid = e->get_object_id_to(std::span<char, OBJECT_ID_MAX_LEN>(buf));
  runtime_registry().emplace_back(RuntimeEntry{key, std::string(oid.c_str(), oid.size()), kind, aux, e});
}

void register_entity_pref(esphome::EntityBase *entity, EntityKind kind) {
  if (entity != nullptr)
    register_if_missing(entity, 0, kind);
}

void register_key_pref(uint32_t key, const char *name, EntityKind kind) {
  for (const auto &r : runtime_registry()) {
    if (r.key == key)
      return;  // an entity already claimed it; entities win, they can be selected by id
  }
  // No entity pointer: an action's `preferences:` filter selects by object, so these are only
  // ever part of an unrestricted export -- which is what a component-owned key should be.
  runtime_registry().emplace_back(RuntimeEntry{key, std::string(name), kind, 0, nullptr});
}

static void sweep_app_entities() {
  static bool done = false;
  if (done)
    return;
  done = true;
#ifdef USE_SWITCH
  for (auto *e : App.get_switches())
    register_if_missing(e, 0, EntityKind::BOOL);
#endif
#ifdef USE_NUMBER
  for (auto *e : App.get_numbers())
    register_if_missing(e, 0, EntityKind::FLOAT);
#endif
#ifdef USE_SELECT
  for (auto *e : App.get_selects())
    register_if_missing(e, 0, EntityKind::SELECT_INDEX);
#endif
#ifdef USE_MEDIA_PLAYER
  for (auto *e : App.get_media_players())
    register_if_missing(e, 0, EntityKind::MEDIA_VOLUME);
#endif
#ifdef USE_SENSOR
  // Named, but not rendered: what a restoring sensor stores is its platform's business and the
  // platforms disagree -- integration and total_daily_energy keep a float, duty_time a uint32_t,
  // rotary_encoder an int32_t, all four bytes and indistinguishable at runtime (no RTTI). RAW
  // still turns "2817293318=hex:..." into "<the sensor's id>=hex:...", which is the difference
  // between a line nobody can place and one that names itself.
  for (auto *e : App.get_sensors())
    register_if_missing(e, 0, EntityKind::RAW);
#endif
#ifdef USE_FAN
  for (auto *e : App.get_fans())
    register_if_missing(e, 0x71700ABB, EntityKind::FAN);
#endif
#ifdef USE_CLIMATE
  for (auto *e : App.get_climates())
    register_if_missing(e, 0x848EA6AD, EntityKind::CLIMATE);
#endif
#ifdef USE_LIGHT
  for (auto *e : App.get_lights())
    register_if_missing(e, 0, EntityKind::LIGHT);
#endif
#ifdef USE_COVER
  for (auto *e : App.get_covers())
    register_if_missing(e, 0, EntityKind::COVER);
#endif
#ifdef USE_VALVE
  for (auto *e : App.get_valves())
    register_if_missing(e, 0, EntityKind::VALVE);
#endif
#ifdef USE_LOCK
  for (auto *e : App.get_locks())
    register_if_missing(e, 0, EntityKind::RAW);
#endif
#ifdef USE_DATETIME_DATE
  for (auto *e : App.get_dates())
    register_if_missing(e, 194434030, EntityKind::DATE);
#endif
#ifdef USE_DATETIME_TIME
  for (auto *e : App.get_times())
    register_if_missing(e, 194434060, EntityKind::TIME);
#endif
#ifdef USE_DATETIME_DATETIME
  for (auto *e : App.get_datetimes())
    register_if_missing(e, 194434090, EntityKind::DATETIME);
#endif
#ifdef USE_TEXT
  for (auto *e : App.get_texts()) {
    // trait-salted key -- same recipe as the baked text registration; the
    // impl copies the name into its owned entry
    char buf[OBJECT_ID_MAX_LEN];
    const StringRef oid = e->get_object_id_to(std::span<char, OBJECT_ID_MAX_LEN>(buf));
    register_text_pref_impl(e, oid.c_str(), e->traits.get_min_length(), e->traits.get_max_length(),
                            e->traits.get_pattern_c_str());
  }
#endif
}

static const RuntimeEntry *runtime_by_key(uint32_t key, esphome::EntityBase *const *allowed, size_t allowed_count) {
  for (const auto &e : runtime_registry()) {
    if (e.key != key)
      continue;
    if (allowed == nullptr)
      return &e;
    for (size_t i = 0; i < allowed_count; i++) {
      if (e.entity == allowed[i])
        return &e;
    }
    return nullptr;  // known, but filtered out by the action's selection
  }
  return nullptr;
}

static const RuntimeEntry *runtime_by_name(const char *token, size_t len, esphome::EntityBase *const *allowed,
                                           size_t allowed_count) {
  for (const auto &e : runtime_registry()) {
    if (e.name.size() != len || memcmp(e.name.data(), token, len) != 0)
      continue;
    if (allowed == nullptr)
      return &e;
    for (size_t i = 0; i < allowed_count; i++) {
      if (e.entity == allowed[i])
        return &e;
    }
    return nullptr;
  }
  return nullptr;
}

static const PrefSelection *find_by_key(uint32_t key, const PrefSelection *sel, size_t count) {
  for (size_t i = 0; i < count; i++) {
    if (sel[i].key == key)
      return &sel[i];
  }
  return nullptr;
}

static const PrefSelection *find_by_name(const char *token, size_t len, const PrefSelection *sel, size_t count) {
  for (size_t i = 0; i < count; i++) {
    if (strlen(sel[i].name) == len && memcmp(sel[i].name, token, len) == 0)
      return &sel[i];
  }
  return nullptr;
}

static size_t scalar_size(PrefType t) {
  switch (t) {
    case PrefType::BOOL:
    case PrefType::I8:
    case PrefType::U8:
      return 1;
    case PrefType::I16:
    case PrefType::U16:
      return 2;
    case PrefType::I32:
    case PrefType::U32:
    case PrefType::F32:
      return 4;
    case PrefType::F64:
      return 8;
    default:
      return 0;
  }
}

static void append_hex(std::string &out, const uint8_t *data, size_t len) {
  static const char *const HEX_DIGITS = "0123456789abcdef";
  for (size_t i = 0; i < len; i++) {
    out += HEX_DIGITS[data[i] >> 4];
    out += HEX_DIGITS[data[i] & 0x0F];
  }
}

static bool parse_hex(const char *s, size_t len, uint8_t *out, size_t *out_len) {
  if (len % 2 != 0 || len / 2 > MAX_BLOB_LEN)
    return false;
  auto nib = [](char c) -> int {
    if (c >= '0' && c <= '9')
      return c - '0';
    c |= 0x20;
    if (c >= 'a' && c <= 'f')
      return c - 'a' + 10;
    return -1;
  };
  for (size_t i = 0; i < len; i += 2) {
    int hi = nib(s[i]), lo = nib(s[i + 1]);
    if (hi < 0 || lo < 0)
      return false;
    out[i / 2] = (hi << 4) | lo;
  }
  *out_len = len / 2;
  return true;
}

// ---- scalar element <-> text (little-endian raw bytes, ESP32 native) ----

static void encode_scalar(std::string &out, PrefType t, const uint8_t *p) {
  char buf[32];
  switch (t) {
    case PrefType::BOOL:
      out += (*p != 0) ? "true" : "false";
      return;
    case PrefType::I8: {
      int8_t v;
      memcpy(&v, p, 1);
      snprintf(buf, sizeof(buf), "%d", (int) v);
      break;
    }
    case PrefType::U8:
      snprintf(buf, sizeof(buf), "%u", (unsigned) *p);
      break;
    case PrefType::I16: {
      int16_t v;
      memcpy(&v, p, 2);
      snprintf(buf, sizeof(buf), "%d", (int) v);
      break;
    }
    case PrefType::U16: {
      uint16_t v;
      memcpy(&v, p, 2);
      snprintf(buf, sizeof(buf), "%u", (unsigned) v);
      break;
    }
    case PrefType::I32: {
      int32_t v;
      memcpy(&v, p, 4);
      snprintf(buf, sizeof(buf), "%" PRId32, v);
      break;
    }
    case PrefType::U32: {
      uint32_t v;
      memcpy(&v, p, 4);
      snprintf(buf, sizeof(buf), "%" PRIu32, v);
      break;
    }
    case PrefType::F32: {
      float v;
      memcpy(&v, p, 4);
      snprintf(buf, sizeof(buf), "%.9g", (double) v);
      break;
    }
    case PrefType::F64: {
      double v;
      memcpy(&v, p, 8);
      snprintf(buf, sizeof(buf), "%.17g", v);
      break;
    }
    default:
      return;
  }
  out += buf;
}

static bool decode_scalar(const char *s, size_t len, PrefType t, uint8_t *p) {
  char buf[48];
  if (len == 0 || len >= sizeof(buf))
    return false;
  memcpy(buf, s, len);
  buf[len] = '\0';
  char *end = nullptr;
  switch (t) {
    case PrefType::BOOL: {
      bool v;
      if (strcmp(buf, "true") == 0 || strcmp(buf, "1") == 0) {
        v = true;
      } else if (strcmp(buf, "false") == 0 || strcmp(buf, "0") == 0) {
        v = false;
      } else {
        return false;
      }
      uint8_t b = v ? 1 : 0;
      memcpy(p, &b, 1);
      return true;
    }
    case PrefType::F32: {
      float v = strtof(buf, &end);
      if (end == nullptr || *end != '\0')
        return false;
      memcpy(p, &v, 4);
      return true;
    }
    case PrefType::F64: {
      double v = strtod(buf, &end);
      if (end == nullptr || *end != '\0')
        return false;
      memcpy(p, &v, 8);
      return true;
    }
    default: {
      int64_t v = strtoll(buf, &end, 10);
      if (end == nullptr || *end != '\0')
        return false;
      int64_t iv = v;
      memcpy(p, &iv, scalar_size(t));  // little-endian truncation = native narrowing
      return true;
    }
  }
}

// ---- whole-value <-> text ----

// Renders a typed blob into `out`. Falls back to "hex:<...>" when the blob
// does not match the expected layout (stale entry from an older config).
static void encode_value(std::string &out, const PrefSelection &s, const uint8_t *blob, size_t len) {
  const size_t es = scalar_size(s.type);
  if (s.type == PrefType::STRING) {
    // length-prefixed char[SZ]: blob[0] = size, then the bytes
    if (len >= 1 && len <= MAX_BLOB_LEN && blob[0] < len) {
      const char *str = reinterpret_cast<const char *>(blob + 1);
      const size_t slen = blob[0];
      // newlines would break the line-based kv format -- hex-fall back
      if (memchr(str, '\n', slen) == nullptr && memchr(str, '\r', slen) == nullptr) {
        out.append(str, slen);
        return;
      }
    }
  } else if (es != 0 && len == es * s.count) {
    for (uint16_t i = 0; i < s.count; i++) {
      if (i != 0)
        out += ',';
      encode_scalar(out, s.type, blob + i * es);
    }
    return;
  }
  out += HEX_PREFIX;
  append_hex(out, blob, len);
}

// Parses a typed value text back into a blob. Accepts the "hex:" fallback for
// every type.
static bool decode_value(const char *s, size_t len, const PrefSelection &sel, uint8_t *blob, size_t *blob_len) {
  if (len >= strlen(HEX_PREFIX) && memcmp(s, HEX_PREFIX, strlen(HEX_PREFIX)) == 0) {
    return parse_hex(s + strlen(HEX_PREFIX), len - strlen(HEX_PREFIX), blob, blob_len);
  }
  const size_t es = scalar_size(sel.type);
  if (sel.type == PrefType::STRING) {
    if (sel.count == 0 || len >= sel.count)  // SZ includes the length byte
      return false;
    blob[0] = static_cast<uint8_t>(len);
    memcpy(blob + 1, s, len);
    // globals compare/save the full SZ buffer; zero the tail for determinism
    memset(blob + 1 + len, 0, sel.count - 1 - len);
    *blob_len = sel.count;
    return true;
  }
  if (es == 0)
    return false;
  size_t idx = 0, start = 0;
  for (size_t i = 0; i <= len; i++) {
    if (i == len || s[i] == ',') {
      if (idx >= sel.count)
        return false;
      if (!decode_scalar(s + start, i - start, sel.type, blob + idx * es))
        return false;
      idx++;
      start = i + 1;
    }
  }
  if (idx != sel.count)
    return false;
  *blob_len = es * sel.count;
  return true;
}

// ---- entity value codecs (real component structs) ----

[[maybe_unused]] static void kv_field(std::string &out, const char *k, const char *v, bool &first) {
  if (!first)
    out += ',';
  first = false;
  out += k;
  out += ':';
  out += v;
}
[[maybe_unused]] static void kv_field_f(std::string &out, const char *k, float v, bool &first) {
  char b[24];
  snprintf(b, sizeof(b), "%.9g", (double) v);
  kv_field(out, k, b, first);
}
[[maybe_unused]] static void kv_field_i(std::string &out, const char *k, int32_t v, bool &first) {
  char b[16];
  snprintf(b, sizeof(b), "%" PRId32, v);
  kv_field(out, k, b, first);
}
[[maybe_unused]] static void kv_field_b(std::string &out, const char *k, bool v, bool &first) {
  kv_field(out, k, v ? "true" : "false", first);
}

// Tiny "{k:v,k:v}" reader shared by all struct decoders.
struct FieldReader {
  const char *p;
  const char *end;
  bool ok{true};
  bool get(const char *key, char *val, size_t val_size) {
    // fields may arrive in any order; scan from the start each time
    const char *s = this->p;
    size_t klen = strlen(key);
    while (s < this->end) {
      const char *colon = static_cast<const char *>(memchr(s, ':', this->end - s));
      if (colon == nullptr)
        break;
      const char *comma = static_cast<const char *>(memchr(colon, ',', this->end - colon));
      const char *vend = comma != nullptr ? comma : this->end;
      if (static_cast<size_t>(colon - s) == klen && memcmp(s, key, klen) == 0) {
        size_t vlen = vend - (colon + 1);
        if (vlen >= val_size)
          return false;
        memcpy(val, colon + 1, vlen);
        val[vlen] = '\0';
        return true;
      }
      s = comma != nullptr ? comma + 1 : this->end;
    }
    return false;
  }
  bool f(const char *key, float &out) {
    char b[32];
    if (!this->get(key, b, sizeof(b)))
      return false;
    char *e = nullptr;
    out = strtof(b, &e);
    return e != nullptr && *e == '\0';
  }
  bool i(const char *key, int32_t &out) {
    char b[24];
    if (!this->get(key, b, sizeof(b)))
      return false;
    char *e = nullptr;
    out = strtol(b, &e, 10);
    return e != nullptr && *e == '\0';
  }
  bool b(const char *key, bool &out) {
    char v[8];
    if (!this->get(key, v, sizeof(v)))
      return false;
    if (strcmp(v, "true") == 0 || strcmp(v, "1") == 0) {
      out = true;
      return true;
    }
    if (strcmp(v, "false") == 0 || strcmp(v, "0") == 0) {
      out = false;
      return true;
    }
    return false;
  }
};

// Renders a runtime entry's blob readable; returns false to hex-fall back
// (unknown kind, or blob size does not match the compiled struct -- stale).
static bool encode_entity_value(std::string &out, const RuntimeEntry &re, const uint8_t *blob, size_t len) {
  switch (re.kind) {
    case EntityKind::BOOL:
      if (len != sizeof(bool))
        return false;
      out += (*blob != 0) ? "true" : "false";
      return true;
    case EntityKind::FLOAT: {
      if (len != sizeof(float))
        return false;
      float v;
      memcpy(&v, blob, sizeof(v));
      char b[24];
      snprintf(b, sizeof(b), "%.9g", (double) v);
      out += b;
      return true;
    }
    case EntityKind::U32: {
      if (len != sizeof(uint32_t))
        return false;
      uint32_t v;
      memcpy(&v, blob, sizeof(v));
      char b[16];
      snprintf(b, sizeof(b), "%" PRIu32, v);
      out += b;
      return true;
    }
    case EntityKind::I32: {
      if (len != sizeof(int32_t))
        return false;
      int32_t v;
      memcpy(&v, blob, sizeof(v));
      char b[16];
      snprintf(b, sizeof(b), "%" PRId32, v);
      out += b;
      return true;
    }
    case EntityKind::STRING: {
      // length-prefixed char[SZ]; same layout as string globals
      if (len < 1 || blob[0] >= len)
        return false;
      const char *s = reinterpret_cast<const char *>(blob + 1);
      if (memchr(s, '\n', blob[0]) != nullptr || memchr(s, '\r', blob[0]) != nullptr)
        return false;
      out.append(s, blob[0]);
      return true;
    }
#ifdef USE_FAN
    case EntityKind::FAN: {
      if (len != sizeof(fan::FanRestoreState))
        return false;
      fan::FanRestoreState st;
      memcpy(&st, blob, sizeof(st));
      bool first = true;
      out += '{';
      kv_field_b(out, "state", st.state, first);
      kv_field_i(out, "speed", st.speed, first);
      kv_field_b(out, "oscillating", st.oscillating, first);
      kv_field_i(out, "direction", static_cast<int32_t>(st.direction), first);
      kv_field_i(out, "preset_mode", st.preset_mode, first);
      out += '}';
      return true;
    }
#endif
#ifdef USE_COVER
    case EntityKind::COVER: {
      if (len != sizeof(cover::CoverRestoreState))
        return false;
      cover::CoverRestoreState st;
      memcpy(&st, blob, sizeof(st));
      bool first = true;
      out += '{';
      kv_field_f(out, "position", st.position, first);
      kv_field_f(out, "tilt", st.tilt, first);
      out += '}';
      return true;
    }
#endif
#ifdef USE_VALVE
    case EntityKind::VALVE: {
      if (len != sizeof(valve::ValveRestoreState))
        return false;
      valve::ValveRestoreState st;
      memcpy(&st, blob, sizeof(st));
      bool first = true;
      out += '{';
      kv_field_f(out, "position", st.position, first);
      out += '}';
      return true;
    }
#endif
#ifdef USE_LIGHT
    case EntityKind::LIGHT: {
      if (len != sizeof(light::LightStateRTCState))
        return false;
      light::LightStateRTCState st;
      memcpy(&st, blob, sizeof(st));
      bool first = true;
      out += '{';
      kv_field_b(out, "state", st.state, first);
      kv_field_f(out, "brightness", st.brightness, first);
      kv_field_f(out, "color_brightness", st.color_brightness, first);
      kv_field_f(out, "red", st.red, first);
      kv_field_f(out, "green", st.green, first);
      kv_field_f(out, "blue", st.blue, first);
      kv_field_f(out, "white", st.white, first);
      kv_field_f(out, "color_temp", st.color_temp, first);
      kv_field_f(out, "cold_white", st.cold_white, first);
      kv_field_f(out, "warm_white", st.warm_white, first);
      kv_field_i(out, "effect", st.effect, first);
      kv_field_i(out, "color_mode", static_cast<int32_t>(st.color_mode), first);
      out += '}';
      return true;
    }
#endif
#ifdef USE_CLIMATE
    case EntityKind::CLIMATE: {
      if (len != sizeof(climate::ClimateDeviceRestoreState))
        return false;
      climate::ClimateDeviceRestoreState st;
      memcpy(&st, blob, sizeof(st));
      bool first = true;
      out += '{';
      kv_field_i(out, "mode", static_cast<int32_t>(st.mode), first);
      kv_field_b(out, "uses_custom_fan_mode", st.uses_custom_fan_mode, first);
      kv_field_i(out, "fan_mode", st.uses_custom_fan_mode ? st.custom_fan_mode : static_cast<int32_t>(st.fan_mode),
                 first);
      kv_field_b(out, "uses_custom_preset", st.uses_custom_preset, first);
      kv_field_i(out, "preset", st.uses_custom_preset ? st.custom_preset : static_cast<int32_t>(st.preset), first);
      kv_field_i(out, "swing_mode", static_cast<int32_t>(st.swing_mode), first);
      // two-point control shares the union -- export both words, they alias
      kv_field_f(out, "target_temperature_low", st.target_temperature_low, first);
      kv_field_f(out, "target_temperature_high", st.target_temperature_high, first);
      kv_field_f(out, "target_humidity", st.target_humidity, first);
      out += '}';
      return true;
    }
#endif
    case EntityKind::SELECT_INDEX: {
      // template select restores its option index as size_t
      if (len != sizeof(size_t))
        return false;
      size_t v;
      memcpy(&v, blob, sizeof(v));
      char b[16];
      snprintf(b, sizeof(b), "%zu", v);
      out += b;
      return true;
    }
    case EntityKind::MEDIA_VOLUME: {
      // {float volume; bool is_muted} -- defined identically (and trivially)
      // in speaker/media_player/speaker_media_player.h and
      // speaker_source/speaker_source_media_player.h; both are platform
      // headers we cannot include generically, so this mirrors the layout
      // with the usual sizeof gate (mismatch -> hex fallback).
      struct MediaVolumeState {
        float volume;
        bool is_muted;
      } st;
      if (len != sizeof(st))
        return false;
      memcpy(&st, blob, sizeof(st));
      bool first = true;
      out += '{';
      kv_field_f(out, "volume", st.volume, first);
      kv_field_b(out, "is_muted", st.is_muted, first);
      out += '}';
      return true;
    }
#ifdef USE_DATETIME_DATE
    case EntityKind::DATE: {
      if (len != sizeof(datetime::DateEntityRestoreState))
        return false;
      datetime::DateEntityRestoreState st;
      memcpy(&st, blob, sizeof(st));
      bool first = true;
      out += '{';
      kv_field_i(out, "year", st.year, first);
      kv_field_i(out, "month", st.month, first);
      kv_field_i(out, "day", st.day, first);
      out += '}';
      return true;
    }
#endif
#ifdef USE_DATETIME_TIME
    case EntityKind::TIME: {
      if (len != sizeof(datetime::TimeEntityRestoreState))
        return false;
      datetime::TimeEntityRestoreState st;
      memcpy(&st, blob, sizeof(st));
      bool first = true;
      out += '{';
      kv_field_i(out, "hour", st.hour, first);
      kv_field_i(out, "minute", st.minute, first);
      kv_field_i(out, "second", st.second, first);
      out += '}';
      return true;
    }
#endif
#ifdef USE_DATETIME_DATETIME
    case EntityKind::DATETIME: {
      if (len != sizeof(datetime::DateTimeEntityRestoreState))
        return false;
      datetime::DateTimeEntityRestoreState st;
      memcpy(&st, blob, sizeof(st));
      bool first = true;
      out += '{';
      kv_field_i(out, "year", st.year, first);
      kv_field_i(out, "month", st.month, first);
      kv_field_i(out, "day", st.day, first);
      kv_field_i(out, "hour", st.hour, first);
      kv_field_i(out, "minute", st.minute, first);
      kv_field_i(out, "second", st.second, first);
      out += '}';
      return true;
    }
#endif
    default:
      return false;
  }
}

// Parses a readable entity value back into a blob; false = not parseable.
static bool decode_entity_value(const char *s, size_t len, const RuntimeEntry &re, uint8_t *blob, size_t *blob_len) {
  switch (re.kind) {
    case EntityKind::BOOL: {
      bool v;
      if (len == 4 && memcmp(s, "true", 4) == 0) {
        v = true;
      } else if (len == 5 && memcmp(s, "false", 5) == 0) {
        v = false;
      } else if (len == 1 && (s[0] == '0' || s[0] == '1')) {
        v = s[0] == '1';
      } else {
        return false;
      }
      memcpy(blob, &v, sizeof(v));
      *blob_len = sizeof(bool);
      return true;
    }
    case EntityKind::FLOAT: {
      char b[32];
      if (len == 0 || len >= sizeof(b))
        return false;
      memcpy(b, s, len);
      b[len] = '\0';
      char *e = nullptr;
      float v = strtof(b, &e);
      if (e == nullptr || *e != '\0')
        return false;
      memcpy(blob, &v, sizeof(v));
      *blob_len = sizeof(float);
      return true;
    }
    case EntityKind::SELECT_INDEX: {
      char b[16];
      if (len == 0 || len >= sizeof(b))
        return false;
      memcpy(b, s, len);
      b[len] = '\0';
      char *e = nullptr;
      size_t v = static_cast<size_t>(strtoul(b, &e, 10));
      if (e == nullptr || *e != '\0')
        return false;
      memcpy(blob, &v, sizeof(v));
      *blob_len = sizeof(size_t);
      return true;
    }
    case EntityKind::U32: {
      char b[16];
      if (len == 0 || len >= sizeof(b))
        return false;
      memcpy(b, s, len);
      b[len] = '\0';
      char *e = nullptr;
      uint32_t v = static_cast<uint32_t>(strtoul(b, &e, 10));
      if (e == nullptr || *e != '\0')
        return false;
      memcpy(blob, &v, sizeof(v));
      *blob_len = sizeof(v);
      return true;
    }
    case EntityKind::I32: {
      char b[16];
      if (len == 0 || len >= sizeof(b))
        return false;
      memcpy(b, s, len);
      b[len] = '\0';
      char *e = nullptr;
      int32_t v = static_cast<int32_t>(strtol(b, &e, 10));
      if (e == nullptr || *e != '\0')
        return false;
      memcpy(blob, &v, sizeof(v));
      *blob_len = sizeof(v);
      return true;
    }
    case EntityKind::STRING: {
      if (re.aux == 0 || len >= re.aux)
        return false;
      blob[0] = static_cast<uint8_t>(len);
      memcpy(blob + 1, s, len);
      memset(blob + 1 + len, 0, re.aux - 1 - len);
      *blob_len = re.aux;
      return true;
    }
    default:
      break;
  }
  // struct kinds: expect "{...}"
  if (len < 2 || s[0] != '{' || s[len - 1] != '}')
    return false;
  FieldReader r{s + 1, s + len - 1};
  int32_t li;
  switch (re.kind) {
#ifdef USE_FAN
    case EntityKind::FAN: {
      fan::FanRestoreState st{};
      if (!r.b("state", st.state) || !r.i("speed", li))
        return false;
      st.speed = static_cast<int>(li);
      if (!r.b("oscillating", st.oscillating) || !r.i("direction", li))
        return false;
      st.direction = static_cast<fan::FanDirection>(li);
      if (!r.i("preset_mode", li))
        return false;
      st.preset_mode = static_cast<uint8_t>(li);
      memcpy(blob, &st, sizeof(st));
      *blob_len = sizeof(st);
      return true;
    }
#endif
#ifdef USE_COVER
    case EntityKind::COVER: {
      cover::CoverRestoreState st{};
      // packed struct: fields cannot bind to float& -- go through locals
      float pos, tilt;
      if (!r.f("position", pos) || !r.f("tilt", tilt))
        return false;
      st.position = pos;
      st.tilt = tilt;
      memcpy(blob, &st, sizeof(st));
      *blob_len = sizeof(st);
      return true;
    }
#endif
#ifdef USE_VALVE
    case EntityKind::VALVE: {
      valve::ValveRestoreState st{};
      float pos;  // packed struct -- see cover above
      if (!r.f("position", pos))
        return false;
      st.position = pos;
      memcpy(blob, &st, sizeof(st));
      *blob_len = sizeof(st);
      return true;
    }
#endif
#ifdef USE_LIGHT
    case EntityKind::LIGHT: {
      light::LightStateRTCState st{};
      if (!r.b("state", st.state) || !r.f("brightness", st.brightness) ||
          !r.f("color_brightness", st.color_brightness) || !r.f("red", st.red) || !r.f("green", st.green) ||
          !r.f("blue", st.blue) || !r.f("white", st.white) || !r.f("color_temp", st.color_temp) ||
          !r.f("cold_white", st.cold_white) || !r.f("warm_white", st.warm_white) || !r.i("effect", li))
        return false;
      st.effect = static_cast<uint32_t>(li);
      if (!r.i("color_mode", li))
        return false;
      st.color_mode = static_cast<light::ColorMode>(li);
      memcpy(blob, &st, sizeof(st));
      *blob_len = sizeof(st);
      return true;
    }
#endif
#ifdef USE_CLIMATE
    case EntityKind::CLIMATE: {
      climate::ClimateDeviceRestoreState st{};
      if (!r.i("mode", li))
        return false;
      st.mode = static_cast<climate::ClimateMode>(li);
      if (!r.b("uses_custom_fan_mode", st.uses_custom_fan_mode) || !r.i("fan_mode", li))
        return false;
      if (st.uses_custom_fan_mode) {
        st.custom_fan_mode = static_cast<uint8_t>(li);
      } else {
        st.fan_mode = static_cast<climate::ClimateFanMode>(li);
      }
      if (!r.b("uses_custom_preset", st.uses_custom_preset) || !r.i("preset", li))
        return false;
      if (st.uses_custom_preset) {
        st.custom_preset = static_cast<uint8_t>(li);
      } else {
        st.preset = static_cast<climate::ClimatePreset>(li);
      }
      if (!r.i("swing_mode", li))
        return false;
      st.swing_mode = static_cast<climate::ClimateSwingMode>(li);
      float low, high, humidity;
      if (!r.f("target_temperature_low", low) || !r.f("target_temperature_high", high) ||
          !r.f("target_humidity", humidity))
        return false;
      st.target_temperature_low = low;
      st.target_temperature_high = high;
      st.target_humidity = humidity;
      memcpy(blob, &st, sizeof(st));
      *blob_len = sizeof(st);
      return true;
    }
#endif
    case EntityKind::MEDIA_VOLUME: {
      struct MediaVolumeState {
        float volume;
        bool is_muted;
      } st{};
      if (!r.f("volume", st.volume) || !r.b("is_muted", st.is_muted))
        return false;
      memcpy(blob, &st, sizeof(st));
      *blob_len = sizeof(st);
      return true;
    }
#ifdef USE_DATETIME_DATE
    case EntityKind::DATE: {
      datetime::DateEntityRestoreState st{};
      if (!r.i("year", li))
        return false;
      st.year = static_cast<uint16_t>(li);
      if (!r.i("month", li))
        return false;
      st.month = static_cast<uint8_t>(li);
      if (!r.i("day", li))
        return false;
      st.day = static_cast<uint8_t>(li);
      memcpy(blob, &st, sizeof(st));
      *blob_len = sizeof(st);
      return true;
    }
#endif
#ifdef USE_DATETIME_TIME
    case EntityKind::TIME: {
      datetime::TimeEntityRestoreState st{};
      if (!r.i("hour", li))
        return false;
      st.hour = static_cast<uint8_t>(li);
      if (!r.i("minute", li))
        return false;
      st.minute = static_cast<uint8_t>(li);
      if (!r.i("second", li))
        return false;
      st.second = static_cast<uint8_t>(li);
      memcpy(blob, &st, sizeof(st));
      *blob_len = sizeof(st);
      return true;
    }
#endif
#ifdef USE_DATETIME_DATETIME
    case EntityKind::DATETIME: {
      datetime::DateTimeEntityRestoreState st{};
      if (!r.i("year", li))
        return false;
      st.year = static_cast<uint16_t>(li);
      if (!r.i("month", li))
        return false;
      st.month = static_cast<uint8_t>(li);
      if (!r.i("day", li))
        return false;
      st.day = static_cast<uint8_t>(li);
      if (!r.i("hour", li))
        return false;
      st.hour = static_cast<uint8_t>(li);
      if (!r.i("minute", li))
        return false;
      st.minute = static_cast<uint8_t>(li);
      if (!r.i("second", li))
        return false;
      st.second = static_cast<uint8_t>(li);
      memcpy(blob, &st, sizeof(st));
      *blob_len = sizeof(st);
      return true;
    }
#endif
    default:
      return false;
  }
}

// ---- shared NVS plumbing ----

static constexpr const char *const PREF_TYPE_TAGS[] = {"hex", "bool", "i8",  "u8",  "i16", "u16",
                                                        "i32", "u32",  "f32", "f64", "str"};
static constexpr const char *const ENTITY_KIND_TAGS[] = {"raw",  "bool",   "float", "text",  "fan",  "cover",
                                                         "valve", "light", "climate", "select", "media", "date",
                                                         "time", "datetime", "u32", "i32"};
static constexpr const char *const ENTITY_TAG_PREFIX = "e.";
static constexpr const char *const KEY_TAG_SEPARATOR = " @";

struct KeyTag {
  uint32_t key;
  bool entity;
  uint8_t type;
  uint16_t count;
};

static void append_key_tag(std::string &out, uint32_t key, bool entity, uint8_t type, uint16_t count) {
  char buf[40];
  const char *name = entity ? ENTITY_KIND_TAGS[type] : PREF_TYPE_TAGS[type];
  int n = snprintf(buf, sizeof(buf), "%08" PRIx32 ":%s%s", key, entity ? ENTITY_TAG_PREFIX : "", name);
  if (count > 1 && n > 0 && static_cast<size_t>(n) < sizeof(buf))
    snprintf(buf + n, sizeof(buf) - n, "[%u]", static_cast<unsigned>(count));
  out += buf;
}

static bool parse_key_tag(const char *s, size_t len, KeyTag *tag) {
  char buf[40];
  if (len < 10 || len >= sizeof(buf) || s[8] != ':')
    return false;
  memcpy(buf, s, len);
  buf[len] = '\0';
  buf[8] = '\0';
  char *end = nullptr;
  tag->key = static_cast<uint32_t>(strtoul(buf, &end, 16));
  if (end != buf + 8)
    return false;
  char *type = buf + 9;
  tag->count = 1;
  if (char *open = strchr(type, '['); open != nullptr) {
    const unsigned long count = strtoul(open + 1, &end, 10);
    if (end == nullptr || *end != ']' || end[1] != '\0' || count == 0 || count > MAX_BLOB_LEN)
      return false;
    tag->count = static_cast<uint16_t>(count);
    *open = '\0';
  }
  tag->entity = strncmp(type, ENTITY_TAG_PREFIX, strlen(ENTITY_TAG_PREFIX)) == 0;
  if (tag->entity)
    type += strlen(ENTITY_TAG_PREFIX);
  const char *const *names = tag->entity ? ENTITY_KIND_TAGS : PREF_TYPE_TAGS;
  const size_t names_count = tag->entity ? std::size(ENTITY_KIND_TAGS) : std::size(PREF_TYPE_TAGS);
  for (size_t i = 0; i < names_count; i++) {
    if (strcmp(type, names[i]) == 0) {
      tag->type = static_cast<uint8_t>(i);
      return true;
    }
  }
  return false;
}

static void split_key_tag(const char *value, size_t *value_len, KeyTag *tag, bool *tagged) {
  *tagged = false;
  const size_t sep = strlen(KEY_TAG_SEPARATOR);
  for (size_t i = *value_len; i >= sep + 1; i--) {
    if (memcmp(value + i - sep - 1, KEY_TAG_SEPARATOR, sep) != 0)
      continue;
    if (parse_key_tag(value + i - 1, *value_len - (i - 1), tag)) {
      *tagged = true;
      *value_len = i - sep - 1;
    }
    return;
  }
}

#ifdef USE_PSRAM
static constexpr uint8_t SETTINGS_ALLOC = RAMAllocator<uint8_t>::ALLOC_EXTERNAL;
#else
static constexpr uint8_t SETTINGS_ALLOC = RAMAllocator<uint8_t>::NONE;
#endif

struct NvsEntry {
  uint32_t key;
  const uint8_t *blob;
  size_t len;
};

template<typename T> struct JobList {
  JobList() = default;
  JobList(const JobList &) = delete;
  JobList &operator=(const JobList &) = delete;
  ~JobList() { this->clear(); }

  T *add(size_t n) {
    if (this->count + n > this->cap) {
      const size_t wanted = std::max(this->count + n, this->cap * 2);
      T *grown = RAMAllocator<T>(SETTINGS_ALLOC).reallocate(this->data, wanted);
      if (grown == nullptr) {
        this->failed = true;
        return nullptr;
      }
      this->data = grown;
      this->cap = wanted;
    }
    T *added = this->data + this->count;
    this->count += n;
    return added;
  }
  void clear() {
    if (this->data != nullptr)
      RAMAllocator<T>(SETTINGS_ALLOC).deallocate(this->data, this->cap);
    this->data = nullptr;
    this->count = 0;
    this->cap = 0;
  }

  T *data{nullptr};
  size_t count{0};
  size_t cap{0};
  bool failed{false};
};

static const NvsEntry *stored_entry(const JobList<NvsEntry> &stored, uint32_t key) {
  for (size_t i = 0; i < stored.count; i++) {
    if (stored.data[i].key == key && stored.data[i].len != 0)
      return &stored.data[i];
  }
  return nullptr;
}

template<typename EmitFn>
static size_t collect_entries(const JobList<NvsEntry> &stored, const PrefSelection *sel, size_t count,
                              bool restrict_to_selection, esphome::EntityBase *const *selected_entities,
                              size_t selected_entity_count, EmitFn &&emit) {
  size_t n = 0;
  if (restrict_to_selection) {
    for (size_t i = 0; i < count; i++) {
      if (const NvsEntry *e = stored_entry(stored, sel[i].key); e != nullptr) {
        emit(*e, &sel[i]);
        n++;
      } else {
        ESP_LOGW(TAG, "Preference '%s' has no stored value yet -- skipped", sel[i].name);
      }
    }
    // Selected ENTITY preferences: resolve by object pointer via the sweep.
    for (size_t i = 0; i < selected_entity_count; i++) {
      const RuntimeEntry *re = nullptr;
      for (const auto &entry : runtime_registry()) {
        if (entry.entity == selected_entities[i]) {
          re = &entry;
          break;
        }
      }
      if (re == nullptr) {
        ESP_LOGW(TAG, "Selected entity #%zu stores no known preference -- skipped", i);
        continue;
      }
      if (const NvsEntry *e = stored_entry(stored, re->key); e != nullptr) {
        emit(*e, nullptr);
        n++;
      } else {
        ESP_LOGW(TAG, "Entity preference '%s' has no stored value yet -- skipped", re->name.c_str());
      }
    }
    return n;
  }
  for (size_t i = 0; i < stored.count; i++) {
    const NvsEntry &e = stored.data[i];
    if (e.len == 0)
      continue;
    emit(e, find_by_key(e.key, sel, count));
    n++;
  }
  return n;
}

static PathStorage *resolve_file_target(const char *path, const char **rel) {
  if (global_storage_registry == nullptr) {
    ESP_LOGE(TAG, "Storage registry not available");
    return nullptr;
  }
  PathStorage *ps = global_storage_registry->resolve_path(path, rel);
  if (ps == nullptr || *rel == nullptr || (*rel)[0] == '\0' || strcmp(*rel, "/") == 0) {
    ESP_LOGE(TAG, "'%s' is not a file path on a mounted storage", path);
    return nullptr;
  }
  return ps;
}

static constexpr uint8_t MAX_SECTIONS = 16;
static constexpr size_t SECTION_NAME_MAX = 96;

static const SettingsSection *s_sections[MAX_SECTIONS];
static uint8_t s_section_count = 0;

static void unregister_settings_section(void *, void *section, void *) {
  for (uint8_t i = 0; i < s_section_count; i++) {
    if (s_sections[i] != section)
      continue;
    for (uint8_t j = i + 1; j < s_section_count; j++)
      s_sections[j - 1] = s_sections[j];
    s_sections[--s_section_count] = nullptr;
    return;
  }
}

void register_settings_section(const SettingsSection *section) {
  if (section == nullptr || section->name == nullptr)
    return;
  for (uint8_t i = 0; i < s_section_count; i++) {
    if (s_sections[i] == section)
      return;
  }
  if (s_section_count >= MAX_SECTIONS) {
    ESP_LOGE(TAG, "Settings section '%s' not registered: table full", section->name);
    return;
  }
  s_sections[s_section_count++] = section;
  note_registration(&unregister_settings_section, s_sections, const_cast<SettingsSection *>(section), nullptr);
}

static const SettingsSection *find_section(const char *text, size_t len, char boundary, uint8_t *index) {
  const SettingsSection *best = nullptr;
  size_t best_len = 0;
  for (uint8_t i = 0; i < s_section_count; i++) {
    const size_t name_len = strlen(s_sections[i]->name);
    if (name_len > len || memcmp(text, s_sections[i]->name, name_len) != 0)
      continue;
    if (name_len != len && text[name_len] != boundary)
      continue;
    if (best == nullptr || name_len > best_len) {
      best = s_sections[i];
      best_len = name_len;
      *index = i;
    }
  }
  return best;
}

static bool write_sections(std::string &out, bool as_json, uint64_t budget) {
  if (as_json) {
    if (out.empty() || out.back() != '}')
      return true;
    out.pop_back();
  }
  bool fits = true;
  for (uint8_t i = 0; i < s_section_count && fits; i++) {
    const SettingsSection *section = s_sections[i];
    if (section->write == nullptr)
      continue;
    const size_t mark = out.size();
    if (as_json)
      out += ',';
    const size_t start = out.size();
    section->write(section->ctx, out, as_json);
    if (out.size() == start) {
      out.resize(mark);
      continue;
    }
    if (as_json) {
      if (out[start] == '{') {
        out.insert(start, "\":");
        out.insert(start, section->name);
        out.insert(start, "\"");
      }
    } else {
      if (out[start] != '[') {
        out.insert(start, "]\n");
        out.insert(start, section->name);
        out.insert(start, "[");
      }
      if (out.back() != '\n')
        out += '\n';
    }
    fits = budget == 0 || out.size() <= budget;
  }
  if (as_json)
    out += '}';
  return fits;
}

struct SectionImport {
  const SettingsSection *current{nullptr};
  size_t imported{0};
  size_t skipped{0};
  uint16_t seen{0};
  static_assert(MAX_SECTIONS <= 16, "one bit of seen per section");
  bool inside{false};
  char name[SECTION_NAME_MAX];
};

static void section_open(SectionImport &run, const char *text, size_t len, bool restrict_to_selection) {
  run.inside = true;
  run.current = nullptr;
  if (restrict_to_selection)
    return;
  uint8_t index = 0;
  const SettingsSection *section = len < sizeof(run.name) ? find_section(text, len, ' ', &index) : nullptr;
  if (section == nullptr || section->read == nullptr) {
    ESP_LOGI(TAG, "Section [%.*s] skipped: no provider", (int) len, text);
    return;
  }
  memcpy(run.name, text, len);
  run.name[len] = '\0';
  run.current = section;
  run.seen |= static_cast<uint16_t>(1 << index);
}

static void section_pair(SectionImport &run, const char *key, size_t key_len, const char *value, size_t value_len) {
  if (run.current == nullptr)
    return;
  if (run.current->read(run.current->ctx, run.name, key, key_len, value, value_len)) {
    run.imported++;
  } else {
    run.skipped++;
  }
}

static void sections_end(SectionImport &run) {
  for (uint8_t i = 0; i < s_section_count; i++) {
    if ((run.seen & (1 << i)) != 0 && s_sections[i]->end != nullptr)
      s_sections[i]->end(s_sections[i]->ctx);
  }
  if (run.seen != 0)
    ESP_LOGI(TAG, "Imported %zu section setting(s), skipped %zu", run.imported, run.skipped);
}

#ifdef USE_JSON
static void import_json_sections(JsonObject root, SectionImport &run) {
  for (JsonPair member : root) {
    const char *name = member.key().c_str();
    if (!member.value().is<JsonObject>() || strcmp(name, "preferences") == 0 || strcmp(name, "types") == 0)
      continue;
    uint8_t index = 0;
    const SettingsSection *section = find_section(name, strlen(name), '_', &index);
    if (section == nullptr || section->read == nullptr) {
      ESP_LOGI(TAG, "Section [%s] skipped: no provider", name);
      continue;
    }
    run.current = section;
    run.seen |= static_cast<uint16_t>(1 << index);
    for (JsonPair pair : member.value().as<JsonObject>()) {
      const char *key = pair.key().c_str();
      if (pair.value().is<JsonObject>()) {
        const int written = snprintf(run.name, sizeof(run.name), "%s %s", section->name, key);
        if (written < 0 || static_cast<size_t>(written) >= sizeof(run.name)) {
          run.skipped++;
          continue;
        }
        for (JsonPair inner : pair.value().as<JsonObject>()) {
          const char *value = inner.value().as<const char *>();
          if (value == nullptr) {
            run.skipped++;
            continue;
          }
          section_pair(run, inner.key().c_str(), strlen(inner.key().c_str()), value, strlen(value));
        }
        continue;
      }
      const char *value = pair.value().as<const char *>();
      if (value == nullptr) {
        run.skipped++;
        continue;
      }
      snprintf(run.name, sizeof(run.name), "%s", section->name);
      section_pair(run, key, strlen(key), value, strlen(value));
    }
  }
}
#endif

static bool parse_format(const char *format, bool *as_json) {
#ifdef USE_JSON
  *as_json = strcmp(format, "json") == 0;
#else
  *as_json = false;
#endif
  return *as_json || strcmp(format, "kv") == 0;
}

// ---- export ----

// ---------------------------------------------------------------------------
// Raw-device container
// ---------------------------------------------------------------------------
// Layout: header + entries, each entry {key u32, len u16, blob}. The blobs go in exactly as
// NVS holds them -- component-private structs, no decoding, no rendering. The header is what
// lets import distinguish "an export starts here" from "whatever was here before".

constexpr uint32_t RAW_MAGIC = 0x57525045;  // 'EPRW'
constexpr uint8_t RAW_VERSION = 1;

struct RawHeader {
  uint32_t magic;
  uint8_t version;
  uint8_t reserved;
  uint16_t entries;
  uint32_t payload_len;
  uint32_t crc32;  // over the payload only
} __attribute__((packed));

static_assert(sizeof(RawHeader) == 16, "raw preferences header must stay 16 bytes");

static void append_u16(std::string &out, uint16_t v) {
  out.push_back(static_cast<char>(v & 0xFF));
  out.push_back(static_cast<char>(v >> 8));
}
static void append_u32(std::string &out, uint32_t v) {
  for (int i = 0; i < 4; i++)
    out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

static bool render_raw(const JobList<NvsEntry> &stored, RawStorage *device, uint64_t address, uint64_t window,
                       const PreferencesScope &scope, std::string &out, size_t &exported, bool &erase) {
  RawGeometry geo;
  device->get_raw_geometry(&geo);
  if (address >= geo.capacity) {
    ESP_LOGE(TAG, "Export address 0x%08" PRIX32 " is beyond the device (%" PRIu32 " bytes)", (uint32_t) address,
             (uint32_t) geo.capacity);
    return false;
  }

  // Budget checked while the payload grows, not after: the "nothing written" promise below is
  // about the medium, but the RAM is spent by then -- and std::string has no way to report a
  // failed growth in an exceptions-free build, it aborts. Stop at the first entry that would
  // not fit and report it instead.
  const uint64_t budget = window > sizeof(RawHeader) ? window - sizeof(RawHeader) : 0;
  bool over_budget = false;
  out.assign(sizeof(RawHeader), '\0');
  exported = collect_entries(stored, scope.selection, scope.count, scope.restrict_to_selection, scope.entities,
                             scope.entity_count, [&](const NvsEntry &e, const PrefSelection *s) {
                               if (over_budget)
                                 return;
                               if (out.size() - sizeof(RawHeader) + 6 + e.len > budget) {
                                 over_budget = true;
                                 return;
                               }
                               append_u32(out, e.key);
                               append_u16(out, static_cast<uint16_t>(e.len));
                               out.append(reinterpret_cast<const char *>(e.blob), e.len);
                             });
  if (over_budget) {
    ESP_LOGE(TAG, "Export does not fit the %" PRIu32 " bytes reserved at 0x%08" PRIX32 " -- nothing written",
             (uint32_t) window, (uint32_t) address);
    return false;
  }

  RawHeader hdr{};
  hdr.magic = RAW_MAGIC;
  hdr.version = RAW_VERSION;
  hdr.entries = static_cast<uint16_t>(exported);
  hdr.payload_len = static_cast<uint32_t>(out.size() - sizeof(RawHeader));
  hdr.crc32 = esp_rom_crc32_le(0, reinterpret_cast<const uint8_t *>(out.data()) + sizeof(RawHeader), hdr.payload_len);
  std::memcpy(out.data(), &hdr, sizeof(hdr));

  // Media that only clear bits on write need the covering sectors erased first. Rounding the
  // erase outward would take the region in front of us with it, so demand alignment instead of
  // guessing -- and never erase past the window into the neighbouring region.
  erase = (geo.caps & RAW_WRITE_NEEDS_ERASE) != 0;
  if (erase) {
    if (geo.erase_sector == 0 || (address % geo.erase_sector) != 0) {
      ESP_LOGE(TAG, "Export address 0x%08" PRIX32 " must be aligned to this device's %" PRIu32 " byte sector size",
               (uint32_t) address, (uint32_t) geo.erase_sector);
      return false;
    }
    uint64_t erase_len = out.size();
    if ((erase_len % geo.erase_sector) != 0)
      erase_len += geo.erase_sector - (erase_len % geo.erase_sector);
    if (erase_len > window) {
      ESP_LOGE(TAG, "Erasing %" PRIu32 " bytes would reach past the %" PRIu32 " reserved here -- nothing written",
               (uint32_t) erase_len, (uint32_t) window);
      return false;
    }
  }
  return true;
}

static bool in_scope(uint32_t key, const PreferencesScope &scope) {
  return !scope.restrict_to_selection || find_by_key(key, scope.selection, scope.count) != nullptr ||
         (scope.entity_count != 0 && runtime_by_key(key, scope.entities, scope.entity_count) != nullptr);
}

static bool raw_header_ok(const RawHeader &hdr, uint64_t address, uint64_t window) {
  if (hdr.magic != RAW_MAGIC) {
    ESP_LOGE(TAG, "No preferences export at 0x%08" PRIX32 " (magic 0x%08" PRIX32 ")", (uint32_t) address, hdr.magic);
    return false;
  }
  if (hdr.version != RAW_VERSION) {
    ESP_LOGE(TAG, "Export at 0x%08" PRIX32 " has version %u, this build reads version %u", (uint32_t) address,
             hdr.version, RAW_VERSION);
    return false;
  }
  if (sizeof(RawHeader) + static_cast<uint64_t>(hdr.payload_len) > window) {
    ESP_LOGE(TAG, "Export claims %" PRIu32 " bytes, more than the %" PRIu32 " reserved here -- refusing",
             hdr.payload_len, (uint32_t) window);
    return false;
  }
  return true;
}

static bool import_raw(const RawHeader &hdr, uint8_t *payload, uint64_t address, const PreferencesScope &scope,
                       size_t &kept, size_t &imported, size_t &skipped) {
  uint32_t crc = esp_rom_crc32_le(0, payload, hdr.payload_len);
  if (crc != hdr.crc32) {
    ESP_LOGE(TAG, "Export at 0x%08" PRIX32 " is corrupt (CRC 0x%08" PRIX32 ", expected 0x%08" PRIX32 ")",
             (uint32_t) address, crc, hdr.crc32);
    return false;
  }

  uint32_t pos = 0;
  for (uint16_t i = 0; i < hdr.entries; i++) {
    const uint32_t start = pos;
    if (pos + 6 > hdr.payload_len) {
      ESP_LOGE(TAG, "Export is truncated after %zu entries", imported + skipped);
      return false;
    }
    uint32_t key = payload[pos] | (payload[pos + 1] << 8) | (payload[pos + 2] << 16) | (payload[pos + 3] << 24);
    uint16_t len = payload[pos + 4] | (payload[pos + 5] << 8);
    pos += 6;
    if (pos + len > hdr.payload_len) {
      ESP_LOGE(TAG, "Export entry for key %" PRIu32 " runs past the payload", key);
      return false;
    }
    pos += len;
    if (!in_scope(key, scope)) {
      skipped++;
      continue;
    }
    std::memmove(payload + kept, payload + start, pos - start);
    kept += pos - start;
    imported++;
  }
  return true;
}

static bool render_export(const JobList<NvsEntry> &stored, bool as_json, const PreferencesScope &scope,
                          std::string &out, size_t &exported) {
  const PrefSelection *sel = scope.selection;
  const size_t count = scope.count;
  const bool restrict_to_selection = scope.restrict_to_selection;
  esphome::EntityBase *const *selected_entities = scope.entities;
  const size_t selected_entity_count = scope.entity_count;
  // A std::string that cannot grow aborts: stop at the limit, 0 = none
  const uint64_t budget =
      global_storage_registry != nullptr ? global_storage_registry->get_max_blocking_transfer_size() : 0;
  bool over_budget = false;
  exported = 0;
#ifdef USE_JSON
  size_t json_bytes = 0;  // running estimate for the json branch, which cannot measure itself
  if (as_json) {
    auto buf = json::build_json([&](JsonObject root) {
      root["version"] = restrict_to_selection ? 1 : 2;
      JsonObject prefs = root["preferences"].to<JsonObject>();
      JsonObject types = root["types"].to<JsonObject>();
      exported = collect_entries(
          stored, sel, count, restrict_to_selection, selected_entities, selected_entity_count,
          [&](const NvsEntry &e, const PrefSelection *s) {
            if (over_budget)
              return;
            char key_str[16];
            snprintf(key_str, sizeof(key_str), "%" PRIu32, e.key);
            std::string value;
            const RuntimeEntry *re =
                s == nullptr
                    ? runtime_by_key(e.key, restrict_to_selection ? selected_entities : nullptr, selected_entity_count)
                    : nullptr;
            if (s != nullptr) {
              encode_value(value, *s, e.blob, e.len);
            } else if (re == nullptr || !encode_entity_value(value, *re, e.blob, e.len)) {
              value = HEX_PREFIX;
              append_hex(value, e.blob, e.len);
            }
            const char *name = s != nullptr ? s->name : (re != nullptr ? re->name.c_str() : key_str);
            std::string tag;
            if (s != nullptr)
              append_key_tag(tag, e.key, false, static_cast<uint8_t>(s->type), s->count);
            else if (re != nullptr)
              append_key_tag(tag, e.key, true, static_cast<uint8_t>(re->kind), re->aux);
            // The document is ArduinoJson's, so there is no size to read
            // back mid-build -- track what this entry will render as
            // instead: "name":"value", quotes, colon and separator.
            json_bytes += strlen(name) + value.size() + 6 + (tag.empty() ? 0 : strlen(name) + tag.size() + 6);
            if (budget != 0 && json_bytes > budget) {
              over_budget = true;
              return;
            }
            prefs[name] = value;
            if (!tag.empty())
              types[name] = tag;
          });
    });
    out.assign(buf.data(), buf.size());
  } else
#endif
  {
    out += restrict_to_selection ? "# ESPHome preferences export (kv v1)\n" : "# ESPHome preferences export (kv v2)\n";
    out += "# <global id or numeric NVS key>=<typed value or hex:...> @<NVS key>:<type>\n";
    exported = collect_entries(stored, sel, count, restrict_to_selection, selected_entities, selected_entity_count,
                               [&](const NvsEntry &e, const PrefSelection *s) {
                                 if (over_budget)
                                   return;
                                 if (budget != 0 && out.size() >= budget) {
                                   over_budget = true;
                                   return;
                                 }
                                 if (s != nullptr) {
                                   out += s->name;
                                   out += '=';
                                   encode_value(out, *s, e.blob, e.len);
                                   out += KEY_TAG_SEPARATOR;
                                   append_key_tag(out, e.key, false, static_cast<uint8_t>(s->type), s->count);
                                 } else {
                                   const RuntimeEntry *re =
                                       runtime_by_key(e.key, restrict_to_selection ? selected_entities : nullptr,
                                                      selected_entity_count);
                                   if (re != nullptr) {
                                     out += re->name;
                                   } else {
                                     char key_str[16];
                                     snprintf(key_str, sizeof(key_str), "%" PRIu32, e.key);
                                     out += key_str;
                                   }
                                   out += '=';
                                   if (re == nullptr || !encode_entity_value(out, *re, e.blob, e.len)) {
                                     out += HEX_PREFIX;
                                     append_hex(out, e.blob, e.len);
                                   }
                                   if (re != nullptr) {
                                     out += KEY_TAG_SEPARATOR;
                                     append_key_tag(out, e.key, true, static_cast<uint8_t>(re->kind), re->aux);
                                   }
                                 }
                                 out += '\n';
                               });
  }
  if (!over_budget && !restrict_to_selection)
    over_budget = !write_sections(out, as_json, budget);
  if (over_budget) {
    ESP_LOGE(TAG,
             "Export exceeds max_blocking_transfer_size (%" PRIu32 " bytes) -- nothing written. Narrow it with the "
             "action's 'preferences:' filter, or raise the limit.",
             (uint32_t) budget);
    return false;
  }
  return true;
}

// ---- import ----

// Same layout as an entry of the raw container
static bool note_value(JobList<uint8_t> &values, uint32_t key, const uint8_t *blob, size_t len) {
  const auto size = static_cast<uint16_t>(len);
  uint8_t *at = values.add(sizeof(key) + sizeof(size) + len);
  if (at == nullptr) {
    ESP_LOGE(TAG, "No memory to store key %" PRIu32, key);
    return false;
  }
  std::memcpy(at, &key, sizeof(key));
  std::memcpy(at + sizeof(key), &size, sizeof(size));
  std::memcpy(at + sizeof(key) + sizeof(size), blob, len);
  return true;
}

static bool import_tagged(JobList<uint8_t> &values, const char *name, size_t name_len, const char *value,
                          size_t value_len, const KeyTag &tag, uint8_t *blob, size_t &imported, size_t &skipped) {
  size_t blob_len = 0;
  bool ok;
  if (value_len >= strlen(HEX_PREFIX) && memcmp(value, HEX_PREFIX, strlen(HEX_PREFIX)) == 0) {
    ok = parse_hex(value + strlen(HEX_PREFIX), value_len - strlen(HEX_PREFIX), blob, &blob_len);
  } else if (tag.entity) {
    const RuntimeEntry re{tag.key, std::string(), static_cast<EntityKind>(tag.type),
                          tag.count > 1 ? tag.count : static_cast<uint16_t>(0), nullptr};
    ok = decode_entity_value(value, value_len, re, blob, &blob_len);
  } else {
    const PrefSelection sel{"", tag.key, static_cast<PrefType>(tag.type), tag.count};
    ok = decode_value(value, value_len, sel, blob, &blob_len);
  }
  if (!ok) {
    ESP_LOGW(TAG, "Skipping malformed value for '%.*s'", (int) name_len, name);
    skipped++;
    return true;
  }
  if (!note_value(values, tag.key, blob, blob_len))
    return false;
  imported++;
  return true;
}

enum BarrierArm : uint8_t {
  BARRIER_ARMED,
  BARRIER_NOTHING_QUEUED,
  BARRIER_REFUSED,
};

static void reboot_device() { App.safe_reboot(); }

#ifdef USE_STORAGE_WORKER

struct RestartBarrier {
  KvRead items[2];
  SettingsRestart restart;
  uint8_t flying;
  uint8_t quiet;
  bool last_queued;
  bool cancelled;
};

static RestartBarrier *s_barrier = nullptr;

static void barrier_done();

static void barrier_free() {
  RAMAllocator<RestartBarrier>(SETTINGS_ALLOC).deallocate(s_barrier, 1);
  s_barrier = nullptr;
}

static bool barrier_read(uint8_t index) {
  if (global_storage_worker == nullptr ||
      global_storage_worker->async_kv_read(preferences::get_backup_store(), "esphome", &s_barrier->items[index], 1,
                                           [](StorageError) { barrier_done(); }) != StorageError::STORAGE_ERROR_OK)
    return false;
  s_barrier->flying++;
  return true;
}

static void barrier_fire() {
  if (s_barrier == nullptr || s_barrier->flying != 0)
    return;
  const SettingsRestart restart = s_barrier->restart;
  barrier_free();
  if (restart != nullptr)
    restart();
}

static bool barrier_store_busy() {
#ifdef USE_ESP32_PREFERENCES_STORAGE
  if (global_storage_worker->is_busy_with(preferences::settings_store()))
    return true;
#endif
  return global_storage_worker->is_busy_with(preferences::get_backup_store());
}

static void barrier_done() {
  RestartBarrier *barrier = s_barrier;
  if (barrier == nullptr)
    return;
  barrier->flying--;
  if (!barrier->cancelled && barrier->restart != nullptr && !barrier->last_queued) {
    barrier->last_queued = barrier_read(1);
    if (!barrier->last_queued) {
      ESP_LOGE(TAG, "No restart after the import: the storage worker took no job");
      barrier->cancelled = true;
    }
  }
  if (barrier->flying != 0)
    return;
  if (barrier->cancelled) {
    barrier_free();
    return;
  }
  if (!barrier->last_queued)
    return;
  // Twice idle: a finished job may queue the next one in its completion
  barrier->quiet = barrier_store_busy() ? 0 : barrier->quiet + 1;
  if (barrier->quiet < 2) {
    if (!barrier_read(1)) {
      ESP_LOGE(TAG, "No restart after the import: the storage worker took no job");
      barrier_free();
    }
    return;
  }
  App.scheduler.set_timeout(static_cast<const void *>(&s_barrier), 0, []() { barrier_fire(); });
}

static bool barrier_active() { return s_barrier != nullptr; }

static BarrierArm barrier_arm() {
  if (s_barrier != nullptr || !preferences::backup_store_ready())
    return BARRIER_REFUSED;
  if (global_storage_worker == nullptr)
    return BARRIER_NOTHING_QUEUED;
  void *memory = RAMAllocator<RestartBarrier>(SETTINGS_ALLOC).allocate(1);
  if (memory == nullptr)
    return BARRIER_REFUSED;
  s_barrier = new (memory) RestartBarrier();
  if (barrier_read(0))
    return BARRIER_ARMED;
  barrier_free();
  return BARRIER_NOTHING_QUEUED;
}

void settings_restart(SettingsRestart restart) {
  RestartBarrier *barrier = s_barrier;
  if (barrier == nullptr) {
    restart();
    return;
  }
  if (barrier->restart != nullptr)
    return;
  barrier->restart = restart;
  barrier->last_queued = barrier_read(1);
  if (!barrier->last_queued && barrier->flying == 0) {
    ESP_LOGE(TAG, "No restart after the import: the storage worker took no job");
    barrier_free();
  }
}

void settings_restart_cancel() {
  RestartBarrier *barrier = s_barrier;
  if (barrier == nullptr || barrier->restart != nullptr)
    return;
  if (barrier->flying == 0) {
    barrier_free();
    return;
  }
  barrier->cancelled = true;
}

#else

static bool barrier_active() { return false; }

static BarrierArm barrier_arm() { return BARRIER_NOTHING_QUEUED; }

void settings_restart(SettingsRestart restart) { restart(); }

void settings_restart_cancel() {}

#endif

static bool import_one(JobList<uint8_t> &values, const char *name, size_t name_len, const char *value,
                       size_t value_len, const PrefSelection *sel, size_t count, bool restrict_to_selection,
                       esphome::EntityBase *const *selected_entities, size_t selected_entity_count, size_t &imported,
                       size_t &skipped, const KeyTag *tag = nullptr) {
  // One buffer for both paths below. They never overlap in time, but MAX_BLOB_LEN is 4 kB and
  // whether the compiler folds two of them into one stack slot is not something to rely on --
  // this runs on the main loop, whose stack is 8 kB by default.
  uint8_t blob[MAX_BLOB_LEN];
  size_t blob_len = 0;
  const PrefSelection *s = find_by_name(name, name_len, sel, count);
  uint32_t key;
  if (s != nullptr) {
    key = s->key;
  } else if (const RuntimeEntry *re =
                 restrict_to_selection && selected_entity_count == 0
                     ? nullptr
                     : runtime_by_name(name, name_len, restrict_to_selection ? selected_entities : nullptr,
                                       selected_entity_count)) {
    key = re->key;
    // typed parse first; hex: prefix (and stale-format hex) still accepted below
    if (value_len < strlen(HEX_PREFIX) || memcmp(value, HEX_PREFIX, strlen(HEX_PREFIX)) != 0) {
      if (decode_entity_value(value, value_len, *re, blob, &blob_len)) {
        if (!note_value(values, key, blob, blob_len))
          return false;
        imported++;
        return true;
      }
    }
  } else if (tag != nullptr && !restrict_to_selection) {
    return import_tagged(values, name, name_len, value, value_len, *tag, blob, imported, skipped);
  } else {
    char buf[16];
    if (name_len == 0 || name_len >= sizeof(buf)) {
      skipped++;
      return true;
    }
    memcpy(buf, name, name_len);
    buf[name_len] = '\0';
    char *end = nullptr;
    uint32_t v = static_cast<uint32_t>(strtoul(buf, &end, 10));
    if (end == nullptr || *end != '\0' || (restrict_to_selection && find_by_key(v, sel, count) == nullptr)) {
      skipped++;  // unknown name, or filtered out by the configured selection
      return true;
    }
    key = static_cast<uint32_t>(v);
    s = find_by_key(key, sel, count);
  }

  blob_len = 0;
  bool ok;
  if (s != nullptr) {
    ok = decode_value(value, value_len, *s, blob, &blob_len);
  } else {
    // untyped numeric-key entry: hex only (with or without prefix)
    const char *hex = value;
    size_t hex_len = value_len;
    if (hex_len >= strlen(HEX_PREFIX) && memcmp(hex, HEX_PREFIX, strlen(HEX_PREFIX)) == 0) {
      hex += strlen(HEX_PREFIX);
      hex_len -= strlen(HEX_PREFIX);
    }
    ok = parse_hex(hex, hex_len, blob, &blob_len);
  }
  if (!ok) {
    ESP_LOGW(TAG, "Skipping malformed value for '%.*s'", (int) name_len, name);
    skipped++;
    return true;
  }

  if (!note_value(values, key, blob, blob_len))
    return false;
  imported++;
  return true;
}

static bool import_allowed(bool restart) {
  if ((restart ? barrier_arm() : barrier_active() ? BARRIER_REFUSED : BARRIER_NOTHING_QUEUED) !=
      BARRIER_REFUSED)
    return true;
  ESP_LOGE(TAG, "Import refused: a restart is pending or the preferences store is not ready");
  return false;
}

struct TextLine {
  const char *text;
  size_t start;
  size_t len;
  size_t raw_len;
};

static bool next_line(const char *text, size_t size, size_t &pos, TextLine &line) {
  while (pos < size) {
    size_t eol = pos;
    while (eol < size && text[eol] != '\n')
      eol++;
    line.text = text + pos;
    line.start = pos;
    line.raw_len = eol - pos;
    line.len = line.raw_len;
    pos = eol + 1;
    while (line.len > 0 && (line.text[line.len - 1] == '\r' || line.text[line.len - 1] == ' '))
      line.len--;
    if (line.len != 0 && line.text[0] != '#')
      return true;
  }
  return false;
}

static bool opens_section(const TextLine &line) { return line.text[0] == '[' && line.text[line.len - 1] == ']'; }

// Stops at the first section: *sections_at
static bool import_text_values(const char *text, size_t size, const PreferencesScope &scope, JobList<uint8_t> &values,
                               size_t &sections_at, size_t &imported, size_t &skipped) {
  size_t pos = 0;
  TextLine line{};
  sections_at = size;
  while (next_line(text, size, pos, line)) {
    if (opens_section(line)) {
      sections_at = line.start;
      return true;
    }
    const char *eq = static_cast<const char *>(memchr(line.text, '=', line.len));
    if (eq == nullptr) {
      ESP_LOGW(TAG, "Skipping malformed line (no '=')");
      skipped++;
      continue;
    }
    size_t value_len = line.len - (eq + 1 - line.text);
    KeyTag tag{};
    bool tagged = false;
    split_key_tag(eq + 1, &value_len, &tag, &tagged);
    if (!import_one(values, line.text, eq - line.text, eq + 1, value_len, scope.selection, scope.count,
                    scope.restrict_to_selection, scope.entities, scope.entity_count, imported, skipped,
                    tagged ? &tag : nullptr))
      return false;
  }
  return true;
}

static void import_text_sections(const char *text, size_t size, size_t pos, bool restrict_to_selection,
                                 SectionImport &sections) {
  TextLine line{};
  while (next_line(text, size, pos, line)) {
    if (opens_section(line)) {
      section_open(sections, line.text + 1, line.len - 2, restrict_to_selection);
      continue;
    }
    const size_t raw_len = line.text[line.raw_len - 1] == '\r' ? line.raw_len - 1 : line.raw_len;
    const char *split = static_cast<const char *>(memchr(line.text, '=', raw_len));
    if (split == nullptr) {
      ESP_LOGW(TAG, "Skipping malformed line (no '=')");
      sections.skipped++;
      continue;
    }
    section_pair(sections, line.text, split - line.text, split + 1, raw_len - (split + 1 - line.text));
  }
}

#ifdef USE_JSON
static bool import_json_values(JsonObject root, const PreferencesScope &scope, JobList<uint8_t> &values,
                               size_t &imported, size_t &skipped) {
  JsonObject prefs = root["preferences"];
  if (prefs.isNull()) {
    ESP_LOGE(TAG, "JSON import: missing 'preferences' object");
    return false;
  }
  JsonObject types = root["types"];
  for (JsonPair kv : prefs) {
    const char *value = kv.value().as<const char *>();
    if (value == nullptr) {
      ESP_LOGW(TAG, "Skipping non-string value for '%s'", kv.key().c_str());
      skipped++;
      continue;
    }
    KeyTag tag{};
    const char *tag_text = types.isNull() ? nullptr : types[kv.key()].as<const char *>();
    const bool tagged = tag_text != nullptr && parse_key_tag(tag_text, strlen(tag_text), &tag);
    if (!import_one(values, kv.key().c_str(), strlen(kv.key().c_str()), value, strlen(value), scope.selection,
                    scope.count, scope.restrict_to_selection, scope.entities, scope.entity_count, imported, skipped,
                    tagged ? &tag : nullptr))
      return false;
  }
  return true;
}
#endif

static const PrefSelection *settings_selection(size_t *count) {
#ifdef USE_PREFERENCES_SETTINGS_SELECTION
  size_t found = 0;
  while (SETTINGS_SELECTION[found].name != nullptr)
    found++;
  *count = found;
  return SETTINGS_SELECTION;
#else
  *count = 0;
  return nullptr;
#endif
}

#ifdef USE_STORAGE_WORKER

struct FileJob {
  StreamHandle handle;
  PathStorage *storage;
  SettingsDone done;
  uint32_t token;
  uint8_t *buffer;
  size_t size;
  size_t at;
  size_t step;
  size_t exported;
  StorageError error;
  bool as_json;
  bool exporting;
  bool restart;
  bool reboot;
  bool dropped;
  std::string text;
  FileStat stat;
  char rel[STORAGE_PATH_MAX];
  PreferencesScope scope;
  PreferencesJobDone owner_done;
  void *owner;
  RawStorage *device;
  uint64_t address;
  uint64_t window;
  RawHeader hdr;
  JobList<NvsEntry> stored;
  JobList<uint8_t> values;
  JobList<uint8_t> batch;
  size_t imported;
  size_t skipped;
#ifdef USE_JSON
  JsonDocument document;
#endif
};

static FileJob *s_job = nullptr;

static void job_free(FileJob *job) {
  if (job->buffer != nullptr)
    RAMAllocator<uint8_t>(SETTINGS_ALLOC).deallocate(job->buffer, job->size);
  job->~FileJob();
  RAMAllocator<FileJob>(SETTINGS_ALLOC).deallocate(job, 1);
}

static void job_finish(bool success, const char *error) {
  FileJob *job = s_job;
  if (job == nullptr)
    return;
  const SettingsDone done = job->done;
  const uint32_t token = job->token;
  const PreferencesJobDone owner_done = job->owner_done;
  void *owner = job->owner;
  const bool reboot = success && job->reboot;
  if (!success && owner != nullptr)
    ESP_LOGE(TAG, "%s failed: %s", job->exporting ? "Export" : "Import", error);
  s_job = nullptr;
  job_free(job);
  if (done != nullptr)
    done(token, success, error);
  if (owner_done != nullptr)
    owner_done(owner, success);
  if (reboot) {
    ESP_LOGI(TAG, "Rebooting to apply imported preferences");
    settings_restart(&reboot_device);
  } else {
    settings_restart_cancel();
  }
#ifdef USE_PREFERENCES_INITIAL_SETTINGS
  initial_settings_job_idle();
#endif
}

static bool import_values(FileJob *job, size_t &raw_len) {
  if (job->device != nullptr)
    return import_raw(job->hdr, job->buffer, job->address, job->scope, raw_len, job->imported, job->skipped);
#ifdef USE_JSON
  if (job->as_json) {
    job->document = json::parse_json(job->buffer, job->size);
    return !job->document.overflowed() && !job->document.isNull() &&
           import_json_values(job->document.as<JsonObject>(), job->scope, job->values, job->imported, job->skipped);
  }
#endif
  return import_text_values(reinterpret_cast<const char *>(job->buffer), job->size, job->scope, job->values, job->at,
                            job->imported, job->skipped);
}

static void values_stored(StorageError e) {
  FileJob *job = s_job;
  if (job == nullptr)
    return;
  if (e != StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG, "Storing the preferences failed (%s)", error_to_string(e));
    job_finish(false, "import failed");
    return;
  }
  job->batch.clear();
  job->values.clear();
  // Holds a slot before the sections can fill the pool
  if (s_barrier != nullptr && s_barrier->flying == 0)
    barrier_read(0);
  if (job->device == nullptr) {
    SectionImport sections;
#ifdef USE_JSON
    if (job->as_json) {
      if (!job->scope.restrict_to_selection)
        import_json_sections(job->document.as<JsonObject>(), sections);
    } else
#endif
    {
      import_text_sections(reinterpret_cast<const char *>(job->buffer), job->size, job->at,
                           job->scope.restrict_to_selection, sections);
    }
    sections_end(sections);
  }
  ESP_LOGI(TAG, "Imported %zu preference(s), skipped %zu -- values take effect after reboot", job->imported,
           job->skipped);
  job_finish(true, "");
}

// "4294967295" and its end
static constexpr size_t KEY_TEXT = 11;
static constexpr size_t VALUE_HEAD = sizeof(uint32_t) + sizeof(uint16_t);

static size_t noted_len(const uint8_t *at) {
  uint16_t len;
  std::memcpy(&len, at + sizeof(uint32_t), sizeof(len));
  return len;
}

static void store_values(FileJob *job, const uint8_t *data, size_t size) {
  size_t count = 0;
  for (size_t pos = 0; pos < size; pos += VALUE_HEAD + noted_len(data + pos))
    count++;
  if (count == 0) {
    values_stored(StorageError::STORAGE_ERROR_OK);
    return;
  }
  uint8_t *block = job->batch.add(count * (sizeof(KvItem) + KEY_TEXT));
  if (block == nullptr) {
    job_finish(false, "out of memory");
    return;
  }
  auto *items = reinterpret_cast<KvItem *>(block);
  char *text = reinterpret_cast<char *>(items + count);
  size_t index = 0;
  for (size_t pos = 0; pos < size; index++, text += KEY_TEXT) {
    uint32_t key;
    std::memcpy(&key, data + pos, sizeof(key));
    const size_t len = noted_len(data + pos);
    snprintf(text, KEY_TEXT, "%" PRIu32, key);
    new (&items[index]) KvItem{text, reinterpret_cast<const char *>(data + pos + VALUE_HEAD), KV_BLOB, len};
    pos += VALUE_HEAD + len;
  }
  const StorageError err = global_storage_worker->async_kv_batch(
      preferences::get_backup_store(), preferences::backup_store_namespace(), items, count,
      [](StorageError e) { values_stored(e); });
  if (err != StorageError::STORAGE_ERROR_OK)
    values_stored(err);
}

static void job_import() {
  FileJob *job = s_job;
  if (job == nullptr)
    return;
  if (job->dropped) {
    job_finish(false, "its package was stopped");
    return;
  }
  global_preferences->sync();
  sweep_app_entities();
  if (preferences::get_backup_store() == nullptr) {
    ESP_LOGE(TAG, "preferences store unavailable");
    job_finish(false, "import failed");
    return;
  }
  size_t raw_len = 0;
  if (!import_allowed(job->restart) || !import_values(job, raw_len)) {
    job_finish(false, "import failed");
    return;
  }
  if (job->device != nullptr) {
    store_values(job, job->buffer, raw_len);
  } else {
    store_values(job, job->values.data, job->values.count);
  }
}

static void job_closed(StorageError closed) {
  FileJob *job = s_job;
  if (job == nullptr)
    return;
  if (job->exporting) {
    const StorageError result = job->error != StorageError::STORAGE_ERROR_OK ? job->error : closed;
    if (result != StorageError::STORAGE_ERROR_OK) {
      ESP_LOGE(TAG, "Writing export failed (%s)", error_to_string(result));
      job_finish(false, error_to_string(result));
      return;
    }
    char path[STORAGE_VFS_PATH_MAX];
    if (StorageRegistry::build_path(job->storage, job->rel, path, sizeof(path))) {
      if (global_storage_registry != nullptr)
        global_storage_registry->note_parent_changed(path);
      ESP_LOGI(TAG, "Exported %zu preference(s), %zu bytes to '%s'", job->exported, job->text.size(), path);
    }
    job_finish(true, "");
    return;
  }
  if (job->error != StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG, "Reading the settings file failed (%s)", error_to_string(job->error));
    job_finish(false, error_to_string(job->error));
    return;
  }
  App.scheduler.set_timeout(static_cast<const void *>(&s_job), 0, []() { job_import(); });
}

static void job_close(StorageError error) {
  FileJob *job = s_job;
  job->error = error;
  const StorageError closed =
      job->exporting ? global_storage_worker->end_write(job->handle, [](StorageError e) { job_closed(e); })
                     : global_storage_worker->end_read(job->handle, [](StorageError e) { job_closed(e); });
  if (closed != StorageError::STORAGE_ERROR_OK)
    job_closed(closed);
}

static void job_read_next() {
  FileJob *job = s_job;
  const size_t room = job->size - job->at;
  if (room == 0) {
    job_close(StorageError::STORAGE_ERROR_OK);
    return;
  }
  const StorageError err = global_storage_worker->read_chunk(
      job->handle, job->buffer + job->at, room, &job->step, [](StorageError e) {
        FileJob *running = s_job;
        if (running == nullptr)
          return;
        if (e != StorageError::STORAGE_ERROR_OK || running->step == 0) {
          job_close(e != StorageError::STORAGE_ERROR_OK ? e : StorageError::STORAGE_ERROR_READ_ERROR);
          return;
        }
        running->at += running->step;
        job_read_next();
      });
  if (err != StorageError::STORAGE_ERROR_OK)
    job_close(err);
}

static void job_write() {
  FileJob *job = s_job;
  const StorageError err = global_storage_worker->write_chunk(
      job->handle, reinterpret_cast<const uint8_t *>(job->text.data()), job->text.size(), [](StorageError e) {
        if (s_job != nullptr)
          job_close(e);
      });
  if (err != StorageError::STORAGE_ERROR_OK)
    job_close(err);
}

static void job_stat_done(StorageError e) {
  FileJob *job = s_job;
  if (job == nullptr)
    return;
  if (e != StorageError::STORAGE_ERROR_OK) {
    job_finish(false, error_to_string(e));
    return;
  }
  if (job->stat.is_dir) {
    job_finish(false, "is a directory");
    return;
  }
  const uint64_t limit =
      global_storage_registry != nullptr ? global_storage_registry->get_max_blocking_transfer_size() : 0;
  if (job->stat.size > UINT32_MAX || (limit != 0 && job->stat.size > limit)) {
    job_finish(false, error_to_string(StorageError::STORAGE_ERROR_TRANSFER_TOO_LARGE));
    return;
  }
  const auto size = static_cast<size_t>(job->stat.size);
  if (size == 0) {
    App.scheduler.set_timeout(static_cast<const void *>(&s_job), 0, []() { job_import(); });
    return;
  }
  job->buffer = RAMAllocator<uint8_t>(SETTINGS_ALLOC).allocate(size);
  if (job->buffer == nullptr) {
    ESP_LOGE(TAG, "Cannot allocate %zu bytes for the import", size);
    job_finish(false, "out of memory");
    return;
  }
  job->size = size;
  const StorageError err =
      global_storage_worker->begin_read(job->storage, job->rel, &job->handle, [](StorageError opened) {
        if (s_job == nullptr)
          return;
        if (opened != StorageError::STORAGE_ERROR_OK) {
          job_finish(false, error_to_string(opened));
          return;
        }
        job_read_next();
      });
  if (err != StorageError::STORAGE_ERROR_OK)
    job_finish(false, error_to_string(err));
}

static FileJob *job_new(bool exporting, const PreferencesScope &scope, const char **problem) {
  if (s_job != nullptr) {
    *problem = "busy";
    return nullptr;
  }
  if (global_storage_worker == nullptr) {
    *problem = "no storage worker";
    return nullptr;
  }
  void *memory = RAMAllocator<FileJob>(SETTINGS_ALLOC).allocate(1);
  if (memory == nullptr) {
    ESP_LOGE(TAG, "Cannot allocate %zu bytes for the settings job", sizeof(FileJob));
    *problem = "out of memory";
    return nullptr;
  }
  auto *job = new (memory) FileJob();
  job->exporting = exporting;
  job->scope = scope;
  s_job = job;
  return job;
}

static FileJob *job_begin(const char *path, const char *format, bool exporting, const PreferencesScope &scope,
                          const char **problem) {
  bool as_json = false;
  if (!parse_format(format, &as_json)) {
    *problem = "unsupported format";
    return nullptr;
  }
  const char *rel = nullptr;
  PathStorage *ps = resolve_file_target(path, &rel);
  if (ps == nullptr) {
    *problem = "not a file path on a mounted storage";
    return nullptr;
  }
  if (strlen(rel) >= STORAGE_PATH_MAX) {
    *problem = "path too long";
    return nullptr;
  }
  FileJob *job = job_new(exporting, scope, problem);
  if (job == nullptr)
    return nullptr;
  job->storage = ps;
  job->as_json = as_json;
  strcpy(job->rel, rel);
  return job;
}

static void job_drop(FileJob *job) {
  s_job = nullptr;
  job_free(job);
}

bool settings_job_running() { return s_job != nullptr; }

static bool job_queued(StorageError err, const char **problem) {
  if (err == StorageError::STORAGE_ERROR_OK)
    return true;
  *problem = error_to_string(err);
  job_drop(s_job);
  return false;
}

static PreferencesScope settings_scope() {
  PreferencesScope scope{};
  scope.selection = settings_selection(&scope.count);
  return scope;
}

static bool import_begin(FileJob *job, const char **problem) {
  return job_queued(global_storage_worker->async_stat(job->storage, job->rel, &job->stat,
                                                      [](StorageError e) { job_stat_done(e); }),
                    problem);
}

bool settings_import_start(const char *path, const char *format, SettingsDone done, uint32_t token,
                           const char **problem, bool restart) {
  const char *ignored = nullptr;
  if (problem == nullptr)
    problem = &ignored;
  FileJob *job = job_begin(path, format, false, settings_scope(), problem);
  if (job == nullptr)
    return false;
  job->done = done;
  job->token = token;
  job->restart = restart;
  return import_begin(job, problem);
}

bool settings_import_text(const char *text, size_t length, const char *format, SettingsDone done, uint32_t token,
                          const char **problem, bool restart) {
  const char *ignored = nullptr;
  if (problem == nullptr)
    problem = &ignored;
  bool as_json = false;
  if (!parse_format(format, &as_json)) {
    *problem = "unsupported format";
    return false;
  }
  FileJob *job = job_new(false, settings_scope(), problem);
  if (job == nullptr)
    return false;
  job->buffer = RAMAllocator<uint8_t>(SETTINGS_ALLOC).allocate(length);
  if (job->buffer == nullptr) {
    *problem = "out of memory";
    job_drop(job);
    return false;
  }
  std::memcpy(job->buffer, text, length);
  job->size = length;
  job->as_json = as_json;
  job->done = done;
  job->token = token;
  job->restart = restart;
  job_closed(StorageError::STORAGE_ERROR_OK);
  return true;
}

static StorageError export_begin_write() {
  return global_storage_worker->begin_write(s_job->storage, s_job->rel, &s_job->handle, [](StorageError opened) {
    if (s_job == nullptr)
      return;
    if (opened != StorageError::STORAGE_ERROR_OK) {
      ESP_LOGE(TAG, "Writing export failed (%s)", error_to_string(opened));
      job_finish(false, error_to_string(opened));
      return;
    }
    job_write();
  });
}

static StorageError export_file(FileJob *job) {
  const char *slash = std::strrchr(job->rel, '/');
  if (slash == nullptr || slash == job->rel)
    return export_begin_write();
  char parent[STORAGE_PATH_MAX];
  const size_t length = static_cast<size_t>(slash - job->rel);
  std::memcpy(parent, job->rel, length);
  parent[length] = '\0';
  return global_storage_worker->async_mkdir(job->storage, parent, [](StorageError) {
    if (s_job == nullptr)
      return;
    const StorageError opened = export_begin_write();
    if (opened != StorageError::STORAGE_ERROR_OK)
      job_finish(false, error_to_string(opened));
  });
}

static void raw_written(StorageError e) {
  FileJob *job = s_job;
  if (job == nullptr)
    return;
  if (e != StorageError::STORAGE_ERROR_OK) {
    job_finish(false, error_to_string(e));
    return;
  }
  ESP_LOGI(TAG, "Exported %zu preference(s), %zu bytes to 0x%08" PRIX32, job->exported, job->text.size(),
           (uint32_t) job->address);
  job_finish(true, "");
}

static FileJob *export_running(StorageError e) {
  FileJob *job = s_job;
  if (job == nullptr)
    return nullptr;
  if (job->dropped) {
    job_finish(false, "its package was stopped");
    return nullptr;
  }
  if (e != StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG, "Reading the preferences failed (%s)", error_to_string(e));
    job_finish(false, error_to_string(e));
    return nullptr;
  }
  return job;
}

static void values_read(StorageError e) {
  FileJob *job = export_running(e);
  if (job == nullptr)
    return;
  const auto *reads = reinterpret_cast<const KvRead *>(job->batch.data);
  for (size_t i = 0; i < job->stored.count; i++) {
    if (reads[i].err != StorageError::STORAGE_ERROR_OK || reads[i].len != job->stored.data[i].len)
      job->stored.data[i].len = 0;
  }
  bool erase = false;
  const bool rendered = job->device != nullptr
                            ? render_raw(job->stored, job->device, job->address, job->window, job->scope, job->text,
                                         job->exported, erase)
                            : render_export(job->stored, job->as_json, job->scope, job->text, job->exported);
  job->batch.clear();
  job->stored.clear();
  if (!rendered) {
    job_finish(false, "export failed");
    return;
  }
  const StorageError err =
      job->device != nullptr
          ? global_storage_worker->async_raw_write_buffer(
                job->device, job->address, reinterpret_cast<const uint8_t *>(job->text.data()), job->text.size(),
                erase, [](StorageError written) { raw_written(written); })
          : export_file(job);
  if (err != StorageError::STORAGE_ERROR_OK)
    job_finish(false, error_to_string(err));
}

static void values_listed(StorageError e) {
  FileJob *job = export_running(e);
  if (job == nullptr)
    return;
  if (job->stored.failed) {
    job_finish(false, "out of memory");
    return;
  }
  size_t count = 0;
  size_t bytes = 0;
  for (size_t i = 0; i < job->stored.count; i++) {
    const NvsEntry entry = job->stored.data[i];
    if (entry.len == 0 || entry.len > MAX_BLOB_LEN || !in_scope(entry.key, job->scope))
      continue;
    job->stored.data[count++] = entry;
    bytes += entry.len;
  }
  job->stored.count = count;
  if (count == 0) {
    values_read(StorageError::STORAGE_ERROR_OK);
    return;
  }
  uint8_t *block = job->batch.add(count * (sizeof(KvRead) + KEY_TEXT) + bytes);
  if (block == nullptr) {
    job_finish(false, "out of memory");
    return;
  }
  auto *reads = reinterpret_cast<KvRead *>(block);
  char *text = reinterpret_cast<char *>(reads + count);
  char *value = text + count * KEY_TEXT;
  for (size_t i = 0; i < count; i++) {
    NvsEntry &entry = job->stored.data[i];
    snprintf(text, KEY_TEXT, "%" PRIu32, entry.key);
    new (&reads[i]) KvRead{text, value, entry.len, 0, KV_BLOB};
    entry.blob = reinterpret_cast<const uint8_t *>(value);
    text += KEY_TEXT;
    value += entry.len;
  }
  const StorageError err = global_storage_worker->async_kv_read(
      preferences::get_backup_store(), preferences::backup_store_namespace(), reads, count,
      [](StorageError read) { values_read(read); });
  if (err != StorageError::STORAGE_ERROR_OK)
    job_finish(false, error_to_string(err));
}

static bool note_stored(uint32_t key, size_t size, void *ctx) {
  NvsEntry *entry = static_cast<JobList<NvsEntry> *>(ctx)->add(1);
  if (entry == nullptr)
    return false;
  *entry = NvsEntry{key, nullptr, size};
  return true;
}

static bool export_begin(FileJob *job, const char **problem) {
  sweep_app_entities();
  global_preferences->sync();
  return job_queued(global_storage_worker->async_kv_list(preferences::get_backup_store(), &note_stored, &job->stored,
                                                         [](StorageError e) { values_listed(e); }),
                    problem);
}

bool settings_export_start(const char *path, const char *format, SettingsDone done, uint32_t token,
                           const char **problem) {
  const char *ignored = nullptr;
  if (problem == nullptr)
    problem = &ignored;
  FileJob *job = job_begin(path, format, true, settings_scope(), problem);
  if (job == nullptr)
    return false;
  job->done = done;
  job->token = token;
  return export_begin(job, problem);
}

static void job_owner_gone(void *, void *owner, void *) {
  if (s_job == nullptr || s_job->owner != owner)
    return;
  s_job->owner = nullptr;
  s_job->owner_done = nullptr;
  s_job->dropped = true;
}

void preferences_job_owner(void *owner) { note_registration(&job_owner_gone, nullptr, owner, nullptr); }

static void job_own(FileJob *job, bool reboot, PreferencesJobDone done, void *owner) {
  job->restart = reboot;
  job->reboot = reboot;
  job->owner_done = done;
  job->owner = owner;
}

bool preferences_export_start(const char *path, const char *format, const PreferencesScope &scope,
                              PreferencesJobDone done, void *owner) {
  const char *problem = "";
  FileJob *job = job_begin(path, format, true, scope, &problem);
  if (job != nullptr) {
    job_own(job, false, done, owner);
    if (export_begin(job, &problem))
      return true;
  }
  ESP_LOGE(TAG, "Export to '%s' not started: %s", path, problem);
  return false;
}

bool preferences_import_start(const char *path, const char *format, bool reboot, const PreferencesScope &scope,
                              PreferencesJobDone done, void *owner) {
  const char *problem = "";
  FileJob *job = job_begin(path, format, false, scope, &problem);
  if (job != nullptr) {
    job_own(job, reboot, done, owner);
    if (import_begin(job, &problem))
      return true;
  }
  ESP_LOGE(TAG, "Import from '%s' not started: %s", path, problem);
  return false;
}

bool preferences_export_raw_start(RawStorage *device, uint64_t address, uint64_t window, const PreferencesScope &scope,
                                  PreferencesJobDone done, void *owner) {
  const char *problem = "";
  FileJob *job = job_new(true, scope, &problem);
  if (job != nullptr) {
    job_own(job, false, done, owner);
    job->device = device;
    job->address = address;
    job->window = window;
    if (export_begin(job, &problem))
      return true;
  }
  ESP_LOGE(TAG, "Export to 0x%08" PRIX32 " not started: %s", (uint32_t) address, problem);
  return false;
}

static void raw_payload_read(StorageError e) {
  if (s_job == nullptr)
    return;
  s_job->error = e;
  job_closed(StorageError::STORAGE_ERROR_OK);
}

static void raw_header_read(StorageError e) {
  FileJob *job = s_job;
  if (job == nullptr)
    return;
  if (e != StorageError::STORAGE_ERROR_OK) {
    job_finish(false, error_to_string(e));
    return;
  }
  if (!raw_header_ok(job->hdr, job->address, job->window)) {
    job_finish(false, "no usable export");
    return;
  }
  const size_t size = job->hdr.payload_len;
  if (size == 0) {
    raw_payload_read(StorageError::STORAGE_ERROR_OK);
    return;
  }
  job->buffer = RAMAllocator<uint8_t>(SETTINGS_ALLOC).allocate(size);
  if (job->buffer == nullptr) {
    ESP_LOGE(TAG, "Cannot allocate %zu bytes for the import", size);
    job_finish(false, "out of memory");
    return;
  }
  job->size = size;
  const StorageError err = global_storage_worker->async_raw_read_buffer(
      job->device, job->address + sizeof(RawHeader), job->buffer, size, [](StorageError read) { raw_payload_read(read); });
  if (err != StorageError::STORAGE_ERROR_OK)
    job_finish(false, error_to_string(err));
}

bool preferences_import_raw_start(RawStorage *device, uint64_t address, uint64_t window, bool reboot,
                                  const PreferencesScope &scope, PreferencesJobDone done, void *owner) {
  const char *problem = "";
  FileJob *job = job_new(false, scope, &problem);
  if (job != nullptr) {
    job_own(job, reboot, done, owner);
    job->device = device;
    job->address = address;
    job->window = window;
    if (job_queued(global_storage_worker->async_raw_read_buffer(device, address, reinterpret_cast<uint8_t *>(&job->hdr),
                                                                sizeof(RawHeader),
                                                                [](StorageError e) { raw_header_read(e); }),
                   &problem))
      return true;
  }
  ESP_LOGE(TAG, "Import from 0x%08" PRIX32 " not started: %s", (uint32_t) address, problem);
  return false;
}

#else

void preferences_job_owner(void *) {}

bool preferences_export_start(const char *, const char *, const PreferencesScope &, PreferencesJobDone, void *) {
  return false;
}

bool preferences_import_start(const char *, const char *, bool, const PreferencesScope &, PreferencesJobDone, void *) {
  return false;
}

bool preferences_export_raw_start(RawStorage *, uint64_t, uint64_t, const PreferencesScope &, PreferencesJobDone,
                                  void *) {
  return false;
}

bool preferences_import_raw_start(RawStorage *, uint64_t, uint64_t, bool, const PreferencesScope &, PreferencesJobDone,
                                  void *) {
  return false;
}

bool settings_job_running() { return false; }

bool settings_import_start(const char *, const char *, SettingsDone, uint32_t, const char **problem, bool) {
  if (problem != nullptr)
    *problem = "no storage worker";
  return false;
}

bool settings_import_text(const char *, size_t, const char *, SettingsDone, uint32_t, const char **problem, bool) {
  if (problem != nullptr)
    *problem = "no storage worker";
  return false;
}

bool settings_export_start(const char *, const char *, SettingsDone, uint32_t, const char **problem) {
  if (problem != nullptr)
    *problem = "no storage worker";
  return false;
}

#endif

}  // namespace esphome::preferences

#endif  // USE_PREFERENCES_BACKUP && USE_ESP32
