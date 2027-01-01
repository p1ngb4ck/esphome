#include "entity_settings.h"

#include <cstring>
#include <new>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome {

static const char *const TAG = "entity_settings";

EntitySettings global_entity_settings;

static const EntityPublishHooks HOOKS = {
    [](EntityBase *entity) { global_entity_settings.apply(entity); },
    []() { return global_entity_settings.entity_count(); },
    [](uint16_t index, const char **kind) { return global_entity_settings.entity_at(index, kind); },
    [](const EntityBase *entity) { return global_entity_settings.off(entity); },
    [](EntityBase *entity, uint8_t off, bool save) { global_entity_settings.set_off(entity, off, save); },
    []() { global_entity_settings.save(); },
};

uint32_t EntitySettings::key_of_(const EntityBase *entity) {
#ifdef USE_DEVICES
  return entity->get_entity_key() ^ entity->get_device_id();
#else
  return entity->get_entity_key();
#endif
}

EntitySettings::Record *EntitySettings::find_(const EntityBase *entity) const {
  const uint32_t key = key_of_(entity);
  for (uint16_t i = 0; i < this->count_; i++) {
    if (this->records_[i].key == key)
      return &this->records_[i];
  }
  return nullptr;
}

EntitySettings::Record *EntitySettings::add_(const EntityBase *entity) {
  if (this->count_ >= this->capacity_) {
    RAMAllocator<Record> allocator(RAMAllocator<Record>::ALLOC_EXTERNAL);
    const uint16_t capacity = this->capacity_ + CHUNK;
    Record *grown = allocator.allocate(capacity);
    if (grown == nullptr) {
      ESP_LOGE(TAG, "No PSRAM for %u entity settings", capacity);
      return nullptr;
    }
    if (this->records_ != nullptr) {
      std::memcpy(grown, this->records_, this->count_ * sizeof(Record));
      allocator.deallocate(this->records_, this->capacity_);
    }
    this->records_ = grown;
    this->capacity_ = capacity;
  }
  Record *record = &this->records_[this->count_++];
  *record = {key_of_(entity), this->base_(entity), this->base_(entity), GROUP_DEFAULT};
  return record;
}

void EntitySettings::drop_(Record *record) {
  *record = this->records_[this->count_ - 1];
  this->count_--;
}

void EntitySettings::sign_on(uint8_t way, bool publish_all) {
  const bool loaded = this->loaded_;
  this->load();
  if (loaded && entity_publish_hooks != &HOOKS)
    this->apply_all_();
  entity_publish_hooks = &HOOKS;
  this->ways_ |= way;
  this->bump_();
  if (!publish_all) {
    this->default_off_ |= way;
    this->default_all_(way, true);
  }
  note_registration(&EntitySettings::sign_off_, this, reinterpret_cast<void *>(static_cast<uintptr_t>(way)),
                    nullptr);
}

void EntitySettings::sign_off_(void *target, void *first, void *) {
  auto *self = static_cast<EntitySettings *>(target);
  const auto way = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(first));
  self->ways_ &= static_cast<uint8_t>(~way);
  self->bump_();
  if ((self->default_off_ & way) != 0) {
    self->default_off_ &= static_cast<uint8_t>(~way);
    self->default_all_(way, false);
  }
  if (self->ways_ == 0 && entity_publish_hooks == &HOOKS)
    entity_publish_hooks = nullptr;
}

void EntitySettings::default_one_(EntityBase *entity, uint8_t way, bool off) {
  Record *record = this->find_(entity);
  if (record != nullptr) {
    record->default_off = off ? (record->default_off | way) : (record->default_off & static_cast<uint8_t>(~way));
    return;
  }
  const uint8_t bits = entity->get_publish_off();
  entity->set_publish_off(off ? (bits | way) : (bits & static_cast<uint8_t>(~way)));
}

void EntitySettings::default_all_(uint8_t way, bool off) {
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  for (auto *obj : App.get_##plural()) \
    this->default_one_(obj, way, off);
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
}

void EntitySettings::apply_all_() {
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  for (auto *obj : App.get_##plural()) \
    this->apply(obj);
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
}

ESPPreferenceObject *EntitySettings::chunk_(Store &store, uint16_t chunk, size_t size, const char *name) {
  while (store.count <= chunk) {
    RAMAllocator<ESPPreferenceObject> allocator(RAMAllocator<ESPPreferenceObject>::ALLOC_EXTERNAL);
    ESPPreferenceObject *grown = allocator.allocate(store.count + 1);
    if (grown == nullptr) {
      ESP_LOGE(TAG, "No PSRAM for the %s store", name);
      return nullptr;
    }
    if (store.prefs != nullptr) {
      std::memcpy(static_cast<void *>(grown), store.prefs, store.count * sizeof(ESPPreferenceObject));
      allocator.deallocate(store.prefs, store.count);
    }
    new (&grown[store.count])
        ESPPreferenceObject(global_preferences->make_preference(size, fnv1_hash(name) + store.count));
    store.prefs = grown;
    store.count++;
  }
  return &store.prefs[chunk];
}

void EntitySettings::load() {
  if (this->loaded_)
    return;
  this->loaded_ = true;
  Record chunk[CHUNK];
  uint16_t chunks = 0;
  for (ESPPreferenceObject *pref = this->chunk_(this->record_store_, 0, sizeof(chunk), "entity_settings");
       pref != nullptr && pref->load(reinterpret_cast<uint8_t *>(chunk), sizeof(chunk));
       pref = this->chunk_(this->record_store_, chunks, sizeof(chunk), "entity_settings")) {
    chunks++;
    if (chunk[CHUNK - 1].key == 0)
      break;
  }
  this->had_saved_ = chunks != 0;
  if (chunks != 0) {
    RAMAllocator<Record> allocator(RAMAllocator<Record>::ALLOC_EXTERNAL);
    this->records_ = allocator.allocate(chunks * CHUNK);
    if (this->records_ == nullptr) {
      ESP_LOGE(TAG, "No PSRAM for %u entity settings", chunks * CHUNK);
      return;
    }
    this->capacity_ = chunks * CHUNK;
    for (uint16_t c = 0; c < chunks; c++) {
      if (!this->record_store_.prefs[c].load(reinterpret_cast<uint8_t *>(chunk), sizeof(chunk)))
        break;
      for (uint16_t i = 0; i < CHUNK && chunk[i].key != 0; i++)
        this->records_[this->count_++] = chunk[i];
    }
  }
  this->load_groups_();
  this->apply_all_();
}

void EntitySettings::apply(EntityBase *entity) {
  Record *record = this->find_(entity);
  if (record == nullptr) {
    if (this->default_off_ != 0)
      entity->set_publish_off(entity->get_publish_off() | this->default_off_);
    return;
  }
  if (entity->get_publish_off() == (record->off & (ENTITY_API_OFF | ENTITY_MQTT_OFF)))
    return;
  record->default_off = entity->get_publish_off() | this->default_off_;
  entity->set_publish_off(record->off);
}

uint8_t EntitySettings::off(const EntityBase *entity) const {
  const Record *record = this->find_(entity);
  return record != nullptr ? record->off : this->base_(entity);
}

uint8_t EntitySettings::default_off(const EntityBase *entity) const {
  const Record *record = this->find_(entity);
  return record != nullptr ? record->default_off : this->base_(entity);
}

uint8_t EntitySettings::web_group(const EntityBase *entity) const {
  const Record *record = this->find_(entity);
  return record != nullptr ? record->group : GROUP_DEFAULT;
}

static const char GROUP_DEVICE[] = "Device";
static const char GROUP_DIAGNOSTICS[] = "Diagnostics";

void EntitySettings::set_config_group(ConfigGroup lookup, void *context) {
  this->config_group_ = lookup;
  this->config_group_context_ = context;
  this->bump_();
  note_registration(&EntitySettings::clear_config_group_, this, context, nullptr);
}

void EntitySettings::clear_config_group_(void *target, void *first, void *) {
  auto *self = static_cast<EntitySettings *>(target);
  if (self->config_group_context_ != first)
    return;
  self->config_group_ = nullptr;
  self->config_group_context_ = nullptr;
  self->bump_();
}

const char *EntitySettings::default_group(const EntityBase *entity) const {
  if (this->config_group_ != nullptr) {
    const char *name = this->config_group_(this->config_group_context_, entity);
    if (name != nullptr && name[0] != '\0')
      return name;
  }
  for (uint16_t i = 0; i < entity_group_count; i++) {
    if (entity_group_table[i].entity == entity)
      return entity_group_table[i].group;
  }
  for (const EntityGroupList *list = entity_group_lists; list != nullptr; list = list->next) {
    for (uint16_t i = 0; i < list->count; i++) {
      if (list->table[i].entity == entity)
        return list->table[i].group;
    }
  }
  if (entity->get_entity_category() == ENTITY_CATEGORY_DIAGNOSTIC)
    return GROUP_DIAGNOSTICS;
  if (entity_owner_title != nullptr) {
    const char *title = entity_owner_title(entity);
    if (title != nullptr && title[0] != '\0')
      return title;
  }
  return GROUP_DEVICE;
}

const char *EntitySettings::group_of(const EntityBase *entity) const {
  const Record *record = this->find_(entity);
  if (record != nullptr && record->group != GROUP_DEFAULT) {
    const int index = this->group_index(record->group);
    if (index >= 0)
      return this->groups_[index].name;
  }
  return this->default_group(entity);
}

uint8_t EntitySettings::default_groups(const char **names, uint8_t size, uint8_t off_mask) const {
  uint8_t used = 0;
  const auto collect = [&](const EntityBase *entity) {
    if (entity->is_internal())
      return;
    const Record *record = this->find_(entity);
    if (off_mask != 0 && ((record != nullptr ? record->off : this->base_(entity)) & off_mask) != 0)
      return;
    if (record != nullptr && record->group != GROUP_DEFAULT && this->group_index(record->group) >= 0)
      return;
    const char *name = this->default_group(entity);
    for (uint8_t i = 0; i < this->group_count_; i++) {
      if (strcmp(this->groups_[i].name, name) == 0)
        return;
    }
    for (uint8_t i = 0; i < used; i++) {
      if (names[i] == name || strcmp(names[i], name) == 0)
        return;
    }
    if (used < size)
      names[used++] = name;
  };
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  for (auto *obj : App.get_##plural()) \
    collect(obj);
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
  return used;
}

EntityBase *EntitySettings::entity_by_key(const char *kind, uint32_t key) const {
  int wanted = -1;
  if (kind != nullptr && kind[0] != '\0') {
    for (uint8_t i = 0; wanted < 0 && kind_at(i) != nullptr; i++) {
      if (strcmp(kind_at(i), kind) == 0)
        wanted = i;
    }
    if (wanted < 0)
      return nullptr;
  }
  int at = 0;
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  if (wanted < 0 || wanted == at) { \
    for (auto *obj : App.get_##plural()) { \
      if (!obj->is_internal() && key_of_(obj) == key) \
        return obj; \
    } \
  } \
  at++;
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
  return nullptr;
}

void EntitySettings::set_off(EntityBase *entity, uint8_t off, bool save) {
  off &= ENTITY_API_OFF | ENTITY_MQTT_OFF | ENTITY_WEB_OFF;
  const uint8_t before = this->off(entity);
  if (before == off)
    return;
  Record *record = this->find_(entity);
  if (record == nullptr)
    record = this->add_(entity);
  if (record == nullptr)
    return;
  record->off = off;
  entity->set_publish_off(off);
  if (record->off == record->default_off && record->group == GROUP_DEFAULT)
    this->drop_(record);
  this->changed_(entity, before, save);
}

void EntitySettings::set_web_group(EntityBase *entity, uint8_t group, bool save) {
  Record *record = this->find_(entity);
  if ((record != nullptr ? record->group : GROUP_DEFAULT) == group)
    return;
  if (record == nullptr)
    record = this->add_(entity);
  if (record == nullptr)
    return;
  record->group = group;
  const uint8_t off = record->off;
  if (record->off == record->default_off && record->group == GROUP_DEFAULT)
    this->drop_(record);
  this->changed_(entity, off, save);
}

void EntitySettings::reset(EntityBase *entity, bool save) {
  Record *record = this->find_(entity);
  if (record == nullptr)
    return;
  const uint8_t before = record->off;
  entity->set_publish_off(record->default_off);
  this->drop_(record);
  this->changed_(entity, before, save);
}

void EntitySettings::changed_(EntityBase *entity, uint8_t before, bool save) {
  if (save)
    this->save();
  this->callbacks_.call(entity);
  if (((before ^ this->off(entity)) & ENTITY_API_OFF) != 0)
    App.notify_entities_changed();
  this->bump_();
}

void EntitySettings::bump_() {
  this->revision_++;
  this->revision_callbacks_.call();
}

void EntitySettings::save() {
  Record chunk[CHUNK];
  const uint16_t chunks = this->count_ / CHUNK + 1;
  for (uint16_t c = 0; c < chunks; c++) {
    for (uint16_t i = 0; i < CHUNK; i++) {
      const uint16_t at = c * CHUNK + i;
      chunk[i] = at < this->count_ ? this->records_[at] : Record{0, 0, 0, GROUP_DEFAULT};
    }
    ESPPreferenceObject *pref = this->chunk_(this->record_store_, c, sizeof(chunk), "entity_settings");
    if (pref == nullptr)
      return;
    pref->save(reinterpret_cast<const uint8_t *>(chunk), sizeof(chunk));
  }
  this->had_saved_ = true;
}

uint16_t EntitySettings::entity_count(const char *kind, int group) const {
  uint16_t total = 0;
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  if (kind == nullptr || strcmp(kind, #singular) == 0) { \
    for (auto *obj : App.get_##plural()) { \
      if (!obj->is_internal() && (group < 0 || this->web_group(obj) == group)) \
        total++; \
    } \
  }
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
  return total;
}

EntityBase *EntitySettings::entity_at(uint16_t index, const char **kind_out, const char *kind, int group) const {
  uint16_t at = 0;
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  if (kind == nullptr || strcmp(kind, #singular) == 0) { \
    for (auto *obj : App.get_##plural()) { \
      if (obj->is_internal() || (group >= 0 && this->web_group(obj) != group)) \
        continue; \
      if (at++ == index) { \
        if (kind_out != nullptr) \
          *kind_out = #singular; \
        return obj; \
      } \
    } \
  }
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
  return nullptr;
}

const char *EntitySettings::kind_at(uint8_t index) {
  uint8_t at = 0;
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  if (at++ == index) \
    return #singular;
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
  return nullptr;
}

const char *EntitySettings::kind_title(const char *kind) {
  static const char *const TITLES[][2] = {
      {"alarm_control_panel", "Alarm panels"}, {"binary_sensor", "Binary sensors"},
      {"button", "Buttons"},                   {"climate", "Climate"},
      {"cover", "Covers"},                     {"date", "Dates"},
      {"datetime", "Dates and times"},         {"event", "Events"},
      {"fan", "Fans"},                         {"light", "Lights"},
      {"lock", "Locks"},                       {"media_player", "Media players"},
      {"number", "Numbers"},                   {"select", "Selects"},
      {"sensor", "Sensors"},                   {"switch", "Switches"},
      {"text", "Texts"},                       {"text_sensor", "Text sensors"},
      {"time", "Times"},                       {"update", "Updates"},
      {"valve", "Valves"},
  };
  if (kind == nullptr)
    return "";
  for (const auto &entry : TITLES) {
    if (std::strcmp(entry[0], kind) == 0)
      return entry[1];
  }
  return kind;
}

int EntitySettings::group_id_at(int index) const {
  if (index < 0 || index >= this->group_count_)
    return -1;
  return this->groups_[index].id;
}

void EntitySettings::load_groups_() {
  Group chunk[GROUP_CHUNK];
  uint8_t chunks = 0;
  for (ESPPreferenceObject *pref = this->chunk_(this->group_store_, 0, sizeof(chunk), "entity_groups");
       pref != nullptr && pref->load(reinterpret_cast<uint8_t *>(chunk), sizeof(chunk));
       pref = this->chunk_(this->group_store_, chunks, sizeof(chunk), "entity_groups")) {
    chunks++;
    if (chunk[GROUP_CHUNK - 1].id == GROUP_DEFAULT)
      break;
  }
  if (chunks == 0)
    return;
  RAMAllocator<Group> allocator(RAMAllocator<Group>::ALLOC_EXTERNAL);
  this->groups_ = allocator.allocate(chunks * GROUP_CHUNK);
  if (this->groups_ == nullptr) {
    ESP_LOGE(TAG, "No PSRAM for %u entity groups", chunks * GROUP_CHUNK);
    return;
  }
  this->group_capacity_ = chunks * GROUP_CHUNK;
  for (uint8_t c = 0; c < chunks; c++) {
    if (!this->group_store_.prefs[c].load(reinterpret_cast<uint8_t *>(chunk), sizeof(chunk)))
      break;
    for (uint8_t i = 0; i < GROUP_CHUNK && chunk[i].id != GROUP_DEFAULT; i++) {
      chunk[i].name[GROUP_NAME_SIZE - 1] = '\0';
      this->groups_[this->group_count_++] = chunk[i];
    }
  }
}

void EntitySettings::save_groups_() {
  this->bump_();
  Group chunk[GROUP_CHUNK];
  const uint8_t chunks = this->group_count_ / GROUP_CHUNK + 1;
  for (uint8_t c = 0; c < chunks; c++) {
    for (uint8_t i = 0; i < GROUP_CHUNK; i++) {
      const uint8_t at = c * GROUP_CHUNK + i;
      if (at < this->group_count_) {
        chunk[i] = this->groups_[at];
      } else {
        chunk[i] = Group{};
        chunk[i].id = GROUP_DEFAULT;
      }
    }
    ESPPreferenceObject *pref = this->chunk_(this->group_store_, c, sizeof(chunk), "entity_groups");
    if (pref == nullptr)
      return;
    pref->save(reinterpret_cast<const uint8_t *>(chunk), sizeof(chunk));
  }
}

int EntitySettings::group_index(uint8_t id) const {
  for (uint8_t i = 0; i < this->group_count_; i++) {
    if (this->groups_[i].id == id)
      return i;
  }
  return -1;
}

bool EntitySettings::add_group(const char *name) {
  if (name == nullptr || name[0] == '\0' || this->group_count_ >= GROUP_DEFAULT)
    return false;
  for (uint8_t i = 0; i < this->group_count_; i++) {
    if (std::strcmp(this->groups_[i].name, name) == 0)
      return false;
  }
  if (this->group_count_ >= this->group_capacity_) {
    RAMAllocator<Group> allocator(RAMAllocator<Group>::ALLOC_EXTERNAL);
    const uint8_t capacity = this->group_capacity_ + GROUP_CHUNK;
    Group *grown = allocator.allocate(capacity);
    if (grown == nullptr) {
      ESP_LOGE(TAG, "No PSRAM for %u entity groups", capacity);
      return false;
    }
    if (this->groups_ != nullptr) {
      std::memcpy(grown, this->groups_, this->group_count_ * sizeof(Group));
      allocator.deallocate(this->groups_, this->group_capacity_);
    }
    this->groups_ = grown;
    this->group_capacity_ = capacity;
  }
  uint8_t id = 0;
  while (this->group_index(id) >= 0)
    id++;
  Group &group = this->groups_[this->group_count_++];
  group.id = id;
  std::strncpy(group.name, name, GROUP_NAME_SIZE - 1);
  group.name[GROUP_NAME_SIZE - 1] = '\0';
  this->save_groups_();
  return true;
}

bool EntitySettings::rename_group(uint8_t index, const char *name) {
  if (index >= this->group_count_ || name == nullptr || name[0] == '\0')
    return false;
  for (uint8_t i = 0; i < this->group_count_; i++) {
    if (i != index && std::strcmp(this->groups_[i].name, name) == 0)
      return false;
  }
  std::strncpy(this->groups_[index].name, name, GROUP_NAME_SIZE - 1);
  this->groups_[index].name[GROUP_NAME_SIZE - 1] = '\0';
  this->save_groups_();
  return true;
}

void EntitySettings::remove_group(uint8_t index) {
  if (index >= this->group_count_)
    return;
  const uint8_t id = this->groups_[index].id;
  std::memmove(&this->groups_[index], &this->groups_[index + 1], (this->group_count_ - index - 1) * sizeof(Group));
  this->group_count_--;
  bool records_changed = false;
  for (uint16_t i = 0; i < this->count_;) {
    Record &record = this->records_[i];
    if (record.group != id) {
      i++;
      continue;
    }
    record.group = GROUP_DEFAULT;
    records_changed = true;
    if (record.off == record.default_off) {
      this->drop_(&record);
    } else {
      i++;
    }
  }
  this->save_groups_();
  if (records_changed)
    this->save();
}

void EntitySettings::move_group(uint8_t index, int8_t by) {
  const int target = index + by;
  if (index >= this->group_count_ || target < 0 || target >= this->group_count_ || by == 0)
    return;
  const Group moved = this->groups_[index];
  this->groups_[index] = this->groups_[target];
  this->groups_[target] = moved;
  this->save_groups_();
}

}
