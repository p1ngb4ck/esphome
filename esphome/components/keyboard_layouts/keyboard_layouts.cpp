#include "keyboard_layouts.h"

#ifdef USE_KEYBOARD_LAYOUTS

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

#include <esp_heap_caps.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <new>
#include <strings.h>

namespace esphome::keyboard_layouts {

static const char *const TAG = "keyboard_layouts";

static constexpr const char *KBD_SUFFIX = ".kbl";
static constexpr uint32_t KBD_PREF_KEY = 0x427DA509;

static uint8_t *psram_piece(size_t size) {
  return static_cast<uint8_t *>(heap_caps_calloc(1, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

static void copy_field(char *out, size_t size, const std::string &text) {
  std::snprintf(out, size, "%s", text.c_str());
}

void KeyboardLayouts::add_keyboard(hid::HIDInput *input, const std::string &name, const std::string &layout) {
  this->kbd_inputs_.push_back(KbdInput{input, name, layout, nullptr});
  note_registration(
      [](void *target, void *first, void *) {
        auto *self = static_cast<KeyboardLayouts *>(target);
        for (KbdInput &entry : self->kbd_inputs_) {
          if (entry.input == first)
            entry.input = nullptr;
        }
        self->keyboard_resolve_();
      },
      this, input, nullptr);
  if (!App.is_setup_complete())
    return;
  this->attach_input_(this->kbd_inputs_.size() - 1);
  this->keyboard_resolve_();
}

void KeyboardLayouts::attach_input_(size_t position) {
  KbdInput &input = this->kbd_inputs_[position];
  input.own = input.input->get_layout();
  const auto index = static_cast<uint8_t>(position);
  input.input->add_on_devices_callback([this, index]() {
    if (this->kbd_inputs_[index].input == nullptr)
      return;
    std::vector<hid::InputDevice> devices;
    this->kbd_inputs_[index].input->list_devices(devices);
    bool added = false;
    for (const auto &device : devices) {
      if (device.key.rfind("usb:", 0) != 0 || (device.kinds & hid::HID_DEVICE_KEYBOARD) == 0 ||
          this->keyboard_assigned_(device.key) != nullptr)
        continue;
      for (KbdAssign &entry : this->kbd_assign_->entries) {
        if (entry.key[0] == '\0') {
          copy_field(entry.key, sizeof(entry.key), device.key);
          copy_field(entry.name, sizeof(entry.name), device.name);
          entry.layout[0] = '\0';
          entry.input = index;
          added = true;
          break;
        }
      }
    }
    if (added)
      this->keyboard_save_();
    this->keyboard_resolve_();
    this->kbd_callbacks_.call();
  });
}

KeyboardLayouts *KeyboardLayouts::create() {
  void *mem = RAMAllocator<KeyboardLayouts>(RAMAllocator<KeyboardLayouts>::ALLOC_EXTERNAL).allocate(1);
  if (mem != nullptr)
    return new (mem) KeyboardLayouts();
  return new KeyboardLayouts();
}

KeyboardLayouts::~KeyboardLayouts() {
  heap_caps_free(this->kbd_list_);
  heap_caps_free(this->kbd_entries_);
  heap_caps_free(this->kbd_assign_);
  heap_caps_free(this->kbd_assign_copy_);
  for (KbdSlot &slot : this->kbd_slots_)
    heap_caps_free(slot.data);
#ifdef USE_KEYBOARD_LAYOUTS_ENTITIES
  heap_caps_free(this->kbd_entity_labels_);
  heap_caps_free(this->kbd_entity_keys_);
#endif
}

bool KeyboardLayouts::teardown() {
  if (this->rebooting_)
    return true;
  if (this->kbd_ready_) {
    this->kbd_ready_ = false;
    for (KbdInput &input : this->kbd_inputs_) {
      if (input.input == nullptr)
        continue;
      input.input->set_layout(input.own);
      std::vector<hid::InputDevice> devices;
      input.input->list_devices(devices);
      for (const auto &device : devices)
        input.input->set_device_layout(device.key, nullptr);
    }
  }
#ifdef USE_KEYBOARD_LAYOUTS_LINK
  this->http_list_waits_ = false;
  this->http_get_waits_ = false;
  this->http_step_();
  if (this->http_req_ != nullptr)
    return false;
  relay_link::RelayLink *relay = relay_link::global_relay_link;
  if (relay != nullptr && (this->relay_jobs_.load(std::memory_order_acquire) != 0 || relay->runs_job_of(this)))
    return false;
#endif
  return !this->kbd_table_busy_ && this->kbd_names_ == nullptr && this->kbd_step_ != KBD_READING &&
         this->kbd_step_ != KBD_WRITING;
}

void KeyboardLayouts::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Keyboard layouts:\n"
                "  Directory: %s\n"
                "  Keyboards: %u",
                this->kbd_dir_default_.c_str(), static_cast<unsigned>(this->kbd_inputs_.size()));
}

void KeyboardLayouts::setup() {
  this->disable_loop();
  this->kbd_list_ = reinterpret_cast<char *>(psram_piece(KBD_LIST_BYTES));
  this->kbd_entries_ = reinterpret_cast<KbdEntry *>(psram_piece(KBD_MAX * sizeof(KbdEntry)));
  this->kbd_assign_ = reinterpret_cast<KbdAssignTable *>(psram_piece(sizeof(KbdAssignTable)));
  this->kbd_assign_copy_ = reinterpret_cast<KbdAssignTable *>(psram_piece(sizeof(KbdAssignTable)));
  bool ok = this->kbd_list_ != nullptr && this->kbd_entries_ != nullptr && this->kbd_assign_ != nullptr &&
            this->kbd_assign_copy_ != nullptr;
  for (KbdSlot &slot : this->kbd_slots_) {
    slot = KbdSlot{};
    slot.data = psram_piece(KBD_LAYOUT_BYTES);
    ok = ok && slot.data != nullptr;
  }
  ok = ok && this->kbd_downloads_.reserve(KBD_DOWNLOADS_MAX) &&
       this->kbd_devices_.reserve(KBD_DEVICES_MAX);
  if (!ok) {
    ESP_LOGE(TAG, "Keyboard layouts disabled: no PSRAM");
    return;
  }
  std::memset(this->kbd_assign_, 0, sizeof(KbdAssignTable));
  this->kbd_pref_ = global_preferences->make_preference<KbdAssignTable>(KBD_PREF_KEY);
  for (size_t position = 0; position < this->kbd_inputs_.size(); position++)
    this->attach_input_(position);
  if (storage::global_storage_registry != nullptr) {
    storage::global_storage_registry->add_on_registered_callback([this](storage::Storage *) {
      if (!this->kbd_table_loaded_)
        this->keyboard_table_load_();
      for (KbdSlot &slot : this->kbd_slots_) {
        if (slot.state == KBD_FAILED)
          slot.state = KBD_EMPTY;
      }
      this->keyboard_resolve_();
    });
  }
  this->kbd_ready_ = true;
#ifdef USE_TEXT_SENSOR
  if (this->kbd_summary_sensor_ != nullptr) {
    this->kbd_callbacks_.add([this]() {
      const std::string summary = this->keyboard_summary();
      if (this->kbd_summary_sensor_->state != summary)
        this->kbd_summary_sensor_->publish_state(summary);
    });
  }
#endif
  this->keyboard_resolve_();
  this->keyboard_table_load_();
#ifdef USE_KEYBOARD_LAYOUTS_ENTITIES
  this->kbd_entity_labels_ =
      reinterpret_cast<char (*)[KBD_ENTITY_LABEL]>(psram_piece(KBD_ENTITY_MAX * KBD_ENTITY_LABEL));
  this->kbd_entity_keys_ =
      reinterpret_cast<char (*)[sizeof(KbdAssign::key)]>(psram_piece(KBD_ENTITY_MAX * sizeof(KbdAssign::key)));
  if (this->kbd_entity_labels_ == nullptr || this->kbd_entity_keys_ == nullptr) {
    ESP_LOGE(TAG, "Keyboard device select disabled: no PSRAM");
    return;
  }
  this->kbd_callbacks_.add([this]() { this->keyboard_entities_(); });
  this->keyboard_entities_();
#endif
}

#ifdef USE_KEYBOARD_LAYOUTS_ENTITIES
#ifdef USE_SELECT
void KeyboardDeviceSelect::control(size_t index) { this->parent_->keyboard_entity_pick(index); }
#endif

void KeyboardLayouts::keyboard_entity_pick(size_t index) {
  if (index >= this->kbd_entity_count_)
    return;
  std::memcpy(this->kbd_entity_pick_, this->kbd_entity_keys_[index], sizeof(this->kbd_entity_pick_));
  this->keyboard_entities_();
}

void KeyboardLayouts::keyboard_entities_() {
  if (this->kbd_entity_labels_ == nullptr)
    return;
  const auto &devices = this->keyboard_devices();
  size_t count = 0;
  size_t picked = 0;
  bool found = false;
  for (const auto &device : devices) {
    if (count >= KBD_ENTITY_MAX)
      break;
    char *label = this->kbd_entity_labels_[count];
    const bool standard = !device.key.empty() && device.key[0] == '@';
    std::snprintf(label, KBD_ENTITY_LABEL, standard ? "%s (standard)" : "%s", device.name.c_str());
    for (unsigned n = 2;; n++) {
      bool taken = false;
      for (size_t i = 0; i < count && !taken; i++)
        taken = std::strcmp(this->kbd_entity_labels_[i], label) == 0;
      if (!taken)
        break;
      std::snprintf(label, KBD_ENTITY_LABEL, standard ? "%s (standard) %u" : "%s %u", device.name.c_str(), n);
    }
    copy_field(this->kbd_entity_keys_[count], sizeof(KbdAssign::key), device.key);
    if (!found && std::strcmp(this->kbd_entity_keys_[count], this->kbd_entity_pick_) == 0) {
      picked = count;
      found = true;
    }
    count++;
  }
  this->kbd_entity_count_ = count;
  if (count == 0)
    return;
  if (!found)
    std::memcpy(this->kbd_entity_pick_, this->kbd_entity_keys_[0], sizeof(this->kbd_entity_pick_));
#ifdef USE_SELECT
  if (this->kbd_select_ != nullptr) {
    FixedVector<const char *> options;
    options.init(count);
    for (size_t i = 0; i < count; i++)
      options.push_back(this->kbd_entity_labels_[i]);
    this->kbd_select_->traits.set_options(options);
    this->kbd_select_->publish_state(picked);
  }
#endif
#ifdef USE_TEXT_SENSOR
  if (this->kbd_layout_sensor_ != nullptr) {
    const auto &device = devices[picked];
    const bool standard = device.key[0] == '@';
    this->kbd_layout_sensor_->publish_state(!device.layout.empty() ? std::string(device.layout)
                                            : standard            ? std::string("own")
                                                                  : std::string("standard"));
  }
#endif
}
#endif

#ifdef USE_KEYBOARD_LAYOUTS_LINK
uint8_t KeyboardLayouts::next_source_(uint8_t from) const {
  for (uint8_t s = from; s <= this->http_count_; s++) {
    if (s != 0)
      return s;
    const relay_link::RelayLink *relay = relay_link::global_relay_link;
    if (this->relay_source_ && relay != nullptr && relay->has_url())
      return s;
  }
  return NO_SOURCE;
}

bool KeyboardLayouts::source_start_(bool get, uint8_t from) {
  for (uint8_t s = this->next_source_(from); s != NO_SOURCE; s = this->next_source_(s + 1)) {
    (get ? this->get_source_ : this->list_source_) = s;
    if (s != 0) {
      if (this->http_begin_(get))
        return true;
      continue;
    }
    relay_link::RelayLink *relay = relay_link::global_relay_link;
    if (relay == nullptr)
      continue;
    (get ? this->relay_get_ : this->relay_list_) = true;
    this->relay_jobs_.fetch_add(1, std::memory_order_acq_rel);
    if (relay->submit(get ? &KeyboardLayouts::keyboard_get_job_ : &KeyboardLayouts::keyboard_list_job_, this, 0))
      return true;
    this->relay_jobs_.fetch_sub(1, std::memory_order_acq_rel);
    (get ? this->relay_get_ : this->relay_list_) = false;
  }
  return false;
}

void KeyboardLayouts::source_done_(bool get, bool ok, size_t len) {
  if (get) {
    this->kbd_get_len_ = ok ? len : 0;
    this->kbd_get_ok_ = ok;
    this->kbd_get_done_.store(true, std::memory_order_release);
  } else {
    this->kbd_list_got_ = ok ? len : 0;
    this->kbd_list_ok_ = ok;
    this->kbd_list_done_.store(true, std::memory_order_release);
  }
}

bool KeyboardLayouts::http_begin_(bool get) {
  if (this->http_ == nullptr)
    return false;
  if (this->http_req_ != nullptr) {
    (get ? this->http_get_waits_ : this->http_list_waits_) = true;
    return true;
  }
  std::string url = this->http_sources_[(get ? this->get_source_ : this->list_source_) - 1];
  url += "/keyboard";
  if (get)
    url += "?layout=" + relay_link::RelayLink::url_encoded(this->kbd_loading_name_.c_str());
  this->http_req_ = this->http_->begin(url.c_str(), "GET", std::string(), {}, {}, this->http_->get_timeout());
  if (this->http_req_ == nullptr)
    return false;
  this->http_get_ = get;
  this->http_used_ = 0;
  this->http_reading_ = false;
  this->enable_loop();
  return true;
}

void KeyboardLayouts::http_step_() {
  if (this->http_req_ == nullptr)
    return;
  uint8_t *into = this->http_get_ ? this->kbd_slots_[this->kbd_loading_].data
                                  : reinterpret_cast<uint8_t *>(this->kbd_list_ + this->kbd_list_len_);
  const size_t cap = this->http_get_ ? KBD_LAYOUT_BYTES : KBD_LIST_BYTES - 1 - this->kbd_list_len_;
  bool ok = false;
  if (!this->http_reading_) {
    const http_request::HttpRequestProgress progress = this->http_req_->poll();
    if (progress == http_request::HttpRequestProgress::HTTP_REQUEST_PROGRESS_PENDING)
      return;
    this->http_reading_ = progress == http_request::HttpRequestProgress::HTTP_REQUEST_PROGRESS_DONE &&
                          this->http_req_->status_code == http_request::HTTP_STATUS_OK;
    this->http_last_ = millis();
  }
  if (this->http_reading_ && this->http_used_ < cap) {
    const int n = this->http_req_->read_available(into + this->http_used_, cap - this->http_used_);
    if (n > 0) {
      this->http_used_ += static_cast<size_t>(n);
      this->http_last_ = millis();
      return;
    }
    ok = n == 0 && this->http_req_->is_read_complete();
    if (n == 0 && !ok && millis() - this->http_last_ < this->http_->get_timeout())
      return;
  }
  this->http_req_->end();
  this->http_req_.reset();
  this->source_done_(this->http_get_, ok, this->http_used_);
  if (this->http_get_waits_) {
    this->http_get_waits_ = false;
    if (!this->http_begin_(true))
      this->source_done_(true, false, 0);
  }
  if (this->http_list_waits_ && this->http_req_ == nullptr) {
    this->http_list_waits_ = false;
    if (!this->http_begin_(false))
      this->source_done_(false, false, 0);
  }
}

void KeyboardLayouts::relay_gone_() {
  if (relay_link::global_relay_link != nullptr)
    return;
  if (this->relay_list_ && !this->kbd_list_done_.load(std::memory_order_acquire)) {
    this->source_done_(false, false, 0);
    this->enable_loop();
  }
  if (this->relay_get_ && !this->kbd_get_done_.load(std::memory_order_acquire)) {
    this->source_done_(true, false, 0);
    this->enable_loop();
  }
}

void KeyboardLayouts::keyboard_list_add_(size_t start, size_t got) {
  char *text = this->kbd_list_;
  text[start + got] = '\0';
  for (char *line = text + start; *line != '\0' && this->kbd_count_ < KBD_MAX;) {
    char *end = std::strchr(line, '\n');
    if (end != nullptr)
      *end = '\0';
    char *tab = std::strchr(line, '\t');
    if (tab != nullptr)
      *tab = '\0';
    bool known = *line == '\0';
    for (size_t i = 0; !known && i < this->kbd_count_; i++)
      known = std::strcmp(text + this->kbd_entries_[i].name, line) == 0;
    if (!known) {
      KbdEntry &entry = this->kbd_entries_[this->kbd_count_++];
      entry.name = static_cast<uint16_t>(line - text);
      entry.description = static_cast<uint16_t>((tab != nullptr ? tab + 1 : line + std::strlen(line)) - text);
      entry.kept = false;
      entry.marked = false;
    }
    if (end == nullptr)
      break;
    line = end + 1;
  }
}
#endif

void KeyboardLayouts::loop() {
#ifdef USE_KEYBOARD_LAYOUTS_LINK
  this->http_step_();
  if (this->kbd_list_done_.exchange(false, std::memory_order_acquire)) {
    this->relay_list_ = false;
    if (this->kbd_list_ok_) {
      this->keyboard_list_add_(this->kbd_list_len_, this->kbd_list_got_);
      this->kbd_list_len_ += this->kbd_list_got_ + 1;
      this->kbd_list_any_ = true;
    }
    if (this->kbd_list_len_ + 1 >= KBD_LIST_BYTES || !this->source_start_(false, this->list_source_ + 1)) {
      this->kbd_list_remote_ = this->kbd_list_any_;
      this->keyboard_list_local_(!this->kbd_list_any_);
    }
  }
  if (this->kbd_get_done_.exchange(false, std::memory_order_acquire) && this->kbd_step_ == KBD_FETCHING) {
    this->relay_get_ = false;
    if (this->kbd_get_ok_ && this->keyboard_loaded_(this->kbd_get_len_)) {
      this->keyboard_keep_(this->kbd_get_len_);
    } else if (!this->source_start_(true, this->get_source_ + 1)) {
      ESP_LOGW(TAG, "Layout %s not found", this->kbd_loading_name_.c_str());
      this->keyboard_done_(false);
    }
  }
  if (this->http_req_ != nullptr)
    return;
#endif
  if (!this->kbd_list_done_.load(std::memory_order_acquire) && !this->kbd_get_done_.load(std::memory_order_acquire))
    this->disable_loop();
}

void KeyboardLayouts::keyboard_set_directory(const std::string &path) {
  const std::string &dir = path.empty() ? this->kbd_dir_default_ : path;
  this->kbd_dir_own_ = !path.empty();
  if (dir == this->kbd_dir_)
    return;
  this->kbd_dir_ = dir;
  ESP_LOGI(TAG, "Layouts in %s", dir.c_str());
  if (!this->kbd_ready_)
    return;
  for (KbdSlot &slot : this->kbd_slots_) {
    if (slot.state == KBD_FAILED)
      slot.state = KBD_EMPTY;
  }
  if (this->kbd_listed_ || this->kbd_names_ != nullptr) {
    for (size_t i = 0; i < this->kbd_count_; i++)
      this->kbd_entries_[i].kept = false;
    this->keyboard_list_local_(!this->kbd_list_remote_);
  }
  this->keyboard_resolve_();
}

void KeyboardLayouts::keyboard_list_fetch() {
#ifdef USE_KEYBOARD_LAYOUTS_LINK
  this->relay_gone_();
#endif
  if (!this->kbd_ready_ || this->kbd_list_busy_)
    return;
  this->kbd_list_busy_ = true;
  this->kbd_count_ = 0;
  this->kbd_listed_ = false;
  this->kbd_list_remote_ = false;
#ifdef USE_KEYBOARD_LAYOUTS_LINK
  this->kbd_list_len_ = 0;
  this->kbd_list_any_ = false;
  if (this->source_start_(false, 0))
    return;
#endif
  this->keyboard_list_local_(true);
}

void KeyboardLayouts::keyboard_list_local_(bool build) {
  if (this->kbd_names_ != nullptr) {
    this->kbd_list_again_ = true;
    return;
  }
  this->kbd_list_busy_ = true;
  const char *rel = nullptr;
  storage::StorageWorker *worker = storage::global_storage_worker;
  storage::PathStorage *ps = storage::global_storage_registry != nullptr && worker != nullptr && !this->kbd_dir_.empty()
                                 ? storage::global_storage_registry->resolve_path(this->kbd_dir_.c_str(), &rel)
                                 : nullptr;
  if (ps != nullptr)
    this->kbd_names_ = reinterpret_cast<char *>(psram_piece(KBD_LIST_BYTES));
  this->kbd_names_len_ = 0;
  if (this->kbd_names_ != nullptr &&
      worker->async_list_dir(ps, (rel == nullptr || rel[0] == '\0') ? "/" : rel, KeyboardLayouts::keyboard_list_entry_,
                             this, [this, build](storage::StorageError) { this->keyboard_list_merge_(build); }) ==
          storage::StorageError::STORAGE_ERROR_OK)
    return;
  heap_caps_free(this->kbd_names_);
  this->kbd_names_ = nullptr;
  if (build)
    this->kbd_count_ = 0;
  this->keyboard_listed_();
}

bool KeyboardLayouts::keyboard_list_entry_(const storage::FileStat *entry, void *ctx) {
  auto *self = static_cast<KeyboardLayouts *>(ctx);
  const size_t len = std::strlen(entry->name);
  const size_t suffix = std::strlen(KBD_SUFFIX);
  if (entry->is_dir || len <= suffix || strcasecmp(entry->name + len - suffix, KBD_SUFFIX) != 0)
    return true;
  const size_t name_len = len - suffix;
  if (self->kbd_names_len_ + name_len + 1 > KBD_LIST_BYTES)
    return false;
  std::memcpy(self->kbd_names_ + self->kbd_names_len_, entry->name, name_len);
  self->kbd_names_[self->kbd_names_len_ + name_len] = '\0';
  self->kbd_names_len_ += name_len + 1;
  return true;
}

void KeyboardLayouts::keyboard_list_merge_(bool build) {
  char *names = this->kbd_names_;
  this->kbd_names_ = nullptr;
  const bool again = this->kbd_list_again_;
  this->kbd_list_again_ = false;
  if (!this->kbd_ready_ || again) {
    heap_caps_free(names);
    if (this->kbd_ready_)
      this->keyboard_list_local_(build);
    return;
  }
  size_t used = build ? 0 : this->kbd_list_len_;
  if (build)
    this->kbd_count_ = 0;
  for (size_t at = 0; at < this->kbd_names_len_;) {
    const char *name = names + at;
    const size_t name_len = std::strlen(name);
    at += name_len + 1;
    if (!build) {
      bool found = false;
      for (size_t i = 0; i < this->kbd_count_; i++) {
        if (std::strcmp(this->kbd_list_ + this->kbd_entries_[i].name, name) == 0) {
          this->kbd_entries_[i].kept = true;
          found = true;
        }
      }
      if (found)
        continue;
    }
    if (this->kbd_count_ == KBD_MAX || used + name_len + 2 > KBD_LIST_BYTES)
      break;
    std::memcpy(this->kbd_list_ + used, name, name_len);
    this->kbd_list_[used + name_len] = '\0';
    this->kbd_list_[used + name_len + 1] = '\0';
    this->kbd_entries_[this->kbd_count_++] = {static_cast<uint16_t>(used), static_cast<uint16_t>(used + name_len + 1),
                                              true, false};
    used += name_len + 2;
  }
  heap_caps_free(names);
  this->keyboard_listed_();
}

void KeyboardLayouts::keyboard_listed_() {
  this->kbd_listed_ = true;
  this->kbd_list_busy_ = false;
  this->kbd_callbacks_.call();
}

const char *KeyboardLayouts::keyboard_name(size_t index) const {
  return index < this->kbd_count_ ? this->kbd_list_ + this->kbd_entries_[index].name : "";
}

const char *KeyboardLayouts::keyboard_description(size_t index) const {
  return index < this->kbd_count_ ? this->kbd_list_ + this->kbd_entries_[index].description : "";
}

bool KeyboardLayouts::keyboard_kept(size_t index) const {
  return index < this->kbd_count_ && this->kbd_entries_[index].kept;
}

int KeyboardLayouts::keyboard_index(const std::string &name) const {
  for (size_t i = 0; i < this->kbd_count_; i++) {
    if (name == this->kbd_list_ + this->kbd_entries_[i].name)
      return static_cast<int>(i);
  }
  return -1;
}

static bool holds(const char *text, const std::string &query) {
  const size_t n = query.size();
  for (const char *at = text; *at != '\0'; at++) {
    size_t i = 0;
    while (i < n && at[i] != '\0' && std::tolower(static_cast<unsigned char>(at[i])) == query[i])
      i++;
    if (i == n)
      return true;
  }
  return false;
}

size_t KeyboardLayouts::keyboard_find(const std::string &query, int *out, size_t max) const {
  std::string lower = query;
  for (char &c : lower)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  size_t total = 0;
  for (size_t i = 0; i < this->kbd_count_; i++) {
    const KbdEntry &entry = this->kbd_entries_[i];
    const bool match = lower.empty() ? entry.kept
                                     : holds(this->kbd_list_ + entry.name, lower) ||
                                           holds(this->kbd_list_ + entry.description, lower);
    if (!match)
      continue;
    if (total < max)
      out[total] = static_cast<int>(i);
    total++;
  }
  return total;
}

size_t KeyboardLayouts::keyboard_find_keep(const std::string &query) {
  int found[FOUND_MAX];
  this->kbd_found_total_ = this->keyboard_find(query, found, FOUND_MAX);
  this->kbd_found_count_ = std::min(this->kbd_found_total_, FOUND_MAX);
  for (size_t i = 0; i < this->kbd_found_count_; i++)
    this->kbd_found_[i] = static_cast<int16_t>(found[i]);
  return this->kbd_found_total_;
}

int KeyboardLayouts::keyboard_found(size_t position) const {
  if (position >= this->kbd_found_count_)
    return -1;
  const int index = this->kbd_found_[position];
  return static_cast<size_t>(index) < this->kbd_count_ ? index : -1;
}

std::string KeyboardLayouts::keyboard_status_text() const {
  std::string out;
  if (this->kbd_listed_) {
    out = std::to_string(this->keyboard_kept_count()) + " layouts in " + this->kbd_dir_;
    if (this->kbd_list_remote_) {
      out += ", " + std::to_string(this->kbd_count_) + " at the Media Relay";
    } else {
      out += "; no Media Relay";
    }
  }
  if (this->kbd_downloads_.size() != 0)
    out += "; downloading " + std::to_string(this->kbd_downloads_.size()) + "...";
  return out;
}

std::string KeyboardLayouts::keyboard_folder_text() const {
  return this->kbd_dir_own_ ? this->kbd_dir_ : this->kbd_dir_ + "  (configured)";
}

std::string KeyboardLayouts::keyboard_marked_text() const {
  const size_t marked = this->keyboard_marked_count();
  return "Download " + std::to_string(marked) + (marked == 1 ? " layout" : " layouts");
}

std::string KeyboardLayouts::keyboard_label(const std::string &name) const {
  if (name.empty())
    return name;
  const int index = this->keyboard_index(name);
  const char *description = index >= 0 ? this->keyboard_description(index) : "";
  return description[0] != '\0' ? std::string(description) : name;
}

const KeyboardLayouts::KbdAssign *KeyboardLayouts::keyboard_assigned_(const std::string &key) const {
  if (this->kbd_assign_ == nullptr || key.empty())
    return nullptr;
  char cut[sizeof(KbdAssign::key)];
  copy_field(cut, sizeof(cut), key);
  for (const KbdAssign &entry : this->kbd_assign_->entries) {
    if (entry.key[0] != '\0' && std::strcmp(entry.key, cut) == 0)
      return &entry;
  }
  return nullptr;
}

std::string KeyboardLayouts::keyboard_standard_(size_t input) const {
  const KbdAssign *entry = this->keyboard_assigned_("@" + this->kbd_inputs_[input].name);
  return entry != nullptr ? std::string(entry->layout) : this->kbd_inputs_[input].layout;
}

const FixedList<KeyboardLayouts::KeyboardDevice> &KeyboardLayouts::keyboard_devices() const {
  FixedList<KeyboardDevice> &out = this->kbd_devices_;
  out.clear();
  std::vector<std::string> others;
  for (size_t i = 0; i < this->kbd_inputs_.size(); i++) {
    const KbdInput &input = this->kbd_inputs_[i];
    bool named_before = false;
    for (size_t j = 0; j < i; j++)
      named_before = named_before || this->kbd_inputs_[j].name == input.name;
    if (!named_before) {
      const KbdAssign *standard = this->keyboard_assigned_("@" + input.name);
      out.push_back(KeyboardDevice{("@" + input.name).c_str(), input.name.c_str(), static_cast<uint8_t>(i), true,
                                   standard != nullptr ? standard->layout : input.layout.c_str()});
    }
    std::vector<hid::InputDevice> devices;
    if (input.input != nullptr)
      input.input->list_devices(devices);
    for (const auto &device : devices) {
      if ((device.kinds & hid::HID_DEVICE_KEYBOARD) == 0) {
        others.push_back(device.key);
        continue;
      }
      const KbdAssign *entry = this->keyboard_assigned_(device.key);
      out.push_back(KeyboardDevice{device.key.c_str(), device.name.c_str(), static_cast<uint8_t>(i), device.connected,
                                   entry != nullptr ? entry->layout : ""});
    }
  }
  if (this->kbd_assign_ != nullptr) {
    for (const KbdAssign &entry : this->kbd_assign_->entries) {
      if (std::strncmp(entry.key, "usb:", 4) != 0 || entry.input >= this->kbd_inputs_.size())
        continue;
      bool listed = false;
      for (const auto &device : out)
        listed = listed || std::strncmp(device.key.c_str(), entry.key, sizeof(entry.key) - 1) == 0;
      for (const auto &key : others)
        listed = listed || std::strncmp(key.c_str(), entry.key, sizeof(entry.key) - 1) == 0;
      if (!listed)
        out.push_back(KeyboardDevice{entry.key, entry.name, entry.input, false, entry.layout});
    }
  }
  return out;
}

bool KeyboardLayouts::keyboard_assign(const std::string &key, const std::string &layout) {
  if (this->kbd_assign_ == nullptr || key.empty())
    return false;
  KbdAssign *entry = const_cast<KbdAssign *>(this->keyboard_assigned_(key));
  std::string name;
  if (entry == nullptr) {
    if (key[0] == '@') {
      name = key.substr(1);
      bool known = false;
      for (const KbdInput &input : this->kbd_inputs_)
        known = known || input.name == name;
      if (!known)
        return false;
    } else {
      std::vector<hid::InputDevice> devices;
      for (const KbdInput &input : this->kbd_inputs_) {
        if (input.input != nullptr)
          input.input->list_devices(devices);
      }
      bool known = false;
      for (const auto &device : devices) {
        if (device.key == key) {
          known = true;
          name = device.name;
        }
      }
      if (!known)
        return false;
    }
    for (KbdAssign &free : this->kbd_assign_->entries) {
      if (free.key[0] == '\0') {
        entry = &free;
        break;
      }
    }
    if (entry == nullptr) {
      ESP_LOGW(TAG, "No room to keep the layout of %s", key.c_str());
      return false;
    }
    copy_field(entry->key, sizeof(entry->key), key);
    copy_field(entry->name, sizeof(entry->name), name);
  }
  copy_field(entry->layout, sizeof(entry->layout), layout);
  if (layout.empty() && std::strncmp(entry->key, "usb:", 4) != 0)
    std::memset(entry, 0, sizeof(KbdAssign));
  ESP_LOGI(TAG, "%s: layout %s", key.c_str(), layout.empty() ? "(standard)" : layout.c_str());
  for (KbdSlot &slot : this->kbd_slots_) {
    if (slot.state == KBD_FAILED && layout == slot.name)
      slot.state = KBD_EMPTY;
  }
  this->keyboard_save_();
  this->keyboard_resolve_();
  this->kbd_callbacks_.call();
  return true;
}

bool KeyboardLayouts::keyboard_assign_named(const std::string &device, const std::string &given) {
  const std::string layout = given == "standard" || given == "own" ? std::string() : given;
#ifdef USE_KEYBOARD_LAYOUTS_ENTITIES
  for (size_t i = 0; i < this->kbd_entity_count_; i++) {
    if (device == this->kbd_entity_labels_[i])
      return this->keyboard_assign(this->kbd_entity_keys_[i], layout);
  }
#endif
  for (const auto &known : this->keyboard_devices()) {
    if (known.key == device || known.name == device || (known.key[0] == '@' && known.key.substr(1) == device))
      return this->keyboard_assign(known.key, layout);
  }
  ESP_LOGW(TAG, "No keyboard or device %s", device.c_str());
  return false;
}

std::string KeyboardLayouts::keyboard_summary() const {
  std::string out;
  for (const auto &device : this->keyboard_devices()) {
    if (!out.empty())
      out += '\n';
    std::string layout = device.layout;
    if (layout.empty())
      layout = device.key[0] == '@' ? "own" : "standard";
    out += (device.key[0] == '@' ? "Standard " : "") + device.name + ": " + layout;
  }
  return out;
}

void KeyboardLayouts::keyboard_download(const std::vector<std::string> &names) {
  for (const auto &name : names) {
    if (name.empty())
      continue;
    if (!FixedString<32>::fits(name.size()) || this->kbd_downloads_.emplace_back(name.c_str()) == nullptr)
      ESP_LOGW(TAG, "Layout %s not downloaded: %s", name.c_str(), this->kbd_downloads_.full() ? "too many at once" : "name too long");
  }
  this->keyboard_next_();
  this->kbd_callbacks_.call();
}

const KeyboardLayouts::KeyboardDevice *KeyboardLayouts::keyboard_device_shown(size_t position, size_t *count) const {
  const auto &devices = this->keyboard_devices();
  if (count != nullptr)
    *count = devices.size();
  size_t n = 0;
  for (int pass = 0; pass < 2; pass++) {
    for (const auto &device : devices) {
      if ((device.key[0] == '@') != (pass == 1))
        continue;
      if (n++ == position)
        return &device;
    }
  }
  return nullptr;
}

const KeyboardLayouts::KeyboardDevice *KeyboardLayouts::keyboard_device_by_key(const std::string &key,
                                                                               size_t *count) const {
  const auto &devices = this->keyboard_devices();
  if (count != nullptr)
    *count = devices.size();
  if (key.empty())
    return nullptr;
  for (const auto &device : devices) {
    if (device.key == key)
      return &device;
  }
  return nullptr;
}

std::string KeyboardLayouts::keyboard_standard_label(uint8_t input) const {
  if (input >= this->kbd_inputs_.size())
    return std::string();
  return this->keyboard_label(this->keyboard_standard_(input));
}

void KeyboardLayouts::keyboard_device_text(const KeyboardDevice &device, std::string &title, std::string &sub,
                                           bool &own, bool &lit) const {
  const std::string key = device.key;
  const std::string name = device.name;
  const std::string layout = device.layout;
  const bool standard = !key.empty() && key[0] == '@';
  const bool failed = this->keyboard_failed(layout);
  title = standard ? "Standard of " + name : name;
  own = standard && layout.empty() && !failed;
  lit = standard || device.connected;
  if (failed) {
    sub = layout + " could not be had: not in " + this->kbd_dir_ + ", no Media Relay";
    return;
  }
  if (!layout.empty()) {
    sub = this->keyboard_label(layout);
  } else {
    const std::string mine = standard ? std::string() : this->keyboard_standard_label(device.input);
    sub = mine.empty() ? std::string("Standard: built in") : "Standard: " + mine;
  }
  if (standard)
    return;
  const size_t colon = key.find(':');
  const std::string where = colon == std::string::npos ? std::string() : key.substr(0, colon);
  const std::string rest = colon == std::string::npos ? key : key.substr(colon + 1);
  sub += "   " + std::string(where == "bt" ? "BT " : "USB ") + rest +
         (device.connected ? "   connected" : "   not connected");
}

size_t KeyboardLayouts::keyboard_kept_count() const {
  size_t kept = 0;
  for (size_t i = 0; i < this->kbd_count_; i++)
    kept += this->kbd_entries_[i].kept ? 1 : 0;
  return kept;
}

void KeyboardLayouts::keyboard_mark(size_t index) {
  if (this->kbd_entries_ == nullptr || index >= this->kbd_count_)
    return;
  this->kbd_entries_[index].marked = !this->kbd_entries_[index].marked;
}

bool KeyboardLayouts::keyboard_marked(size_t index) const {
  return this->kbd_entries_ != nullptr && index < this->kbd_count_ && this->kbd_entries_[index].marked;
}

size_t KeyboardLayouts::keyboard_marked_count() const {
  size_t marked = 0;
  for (size_t i = 0; i < this->kbd_count_; i++)
    marked += this->kbd_entries_[i].marked ? 1 : 0;
  return marked;
}

void KeyboardLayouts::keyboard_marks_clear() {
  for (size_t i = 0; i < this->kbd_count_; i++)
    this->kbd_entries_[i].marked = false;
}

void KeyboardLayouts::keyboard_download_marked() {
  std::vector<std::string> names;
  for (size_t i = 0; i < this->kbd_count_; i++) {
    if (this->kbd_entries_[i].marked) {
      names.emplace_back(this->kbd_list_ + this->kbd_entries_[i].name);
      this->kbd_entries_[i].marked = false;
    }
  }
  if (!names.empty())
    this->keyboard_download(names);
}

bool KeyboardLayouts::keyboard_failed(const std::string &name) const {
  for (const KbdSlot &slot : this->kbd_slots_) {
    if (slot.state == KBD_FAILED && name == slot.name)
      return true;
  }
  return false;
}

KeyboardLayouts::KbdSlot *KeyboardLayouts::keyboard_slot_(const std::string &name) {
  for (KbdSlot &slot : this->kbd_slots_) {
    if (slot.state != KBD_EMPTY && name == slot.name)
      return &slot;
  }
  return nullptr;
}

void KeyboardLayouts::keyboard_resolve_() {
  if (!this->kbd_ready_)
    return;
#ifdef USE_KEYBOARD_LAYOUTS_LINK
  this->relay_gone_();
#endif
  std::vector<std::string> wanted;
  auto want = [&wanted](const std::string &name) {
    if (!name.empty() && std::find(wanted.begin(), wanted.end(), name) == wanted.end())
      wanted.push_back(name);
  };
  for (size_t i = 0; i < this->kbd_inputs_.size(); i++) {
    const KbdInput &input = this->kbd_inputs_[i];
    if (input.input == nullptr)
      continue;
    const std::string standard = this->keyboard_standard_(i);
    want(standard);
    KbdSlot *slot = standard.empty() ? nullptr : this->keyboard_slot_(standard);
    input.input->set_layout(slot != nullptr && slot->state == KBD_READY ? &slot->layout : input.own);
    std::vector<hid::InputDevice> devices;
    input.input->list_devices(devices);
    for (const auto &device : devices) {
      const KbdAssign *entry = this->keyboard_assigned_(device.key);
      const std::string layout = entry != nullptr ? std::string(entry->layout) : std::string();
      want(layout);
      KbdSlot *own = layout.empty() ? nullptr : this->keyboard_slot_(layout);
      input.input->set_device_layout(device.key, own != nullptr && own->state == KBD_READY ? &own->layout : nullptr);
    }
  }
  for (size_t i = 0; i < KBD_SLOTS; i++) {
    KbdSlot &slot = this->kbd_slots_[i];
    if (static_cast<int8_t>(i) == this->kbd_loading_ && this->kbd_step_ != KBD_IDLE)
      continue;
    if (slot.state == KBD_READY && std::find(wanted.begin(), wanted.end(), std::string(slot.name)) == wanted.end())
      slot.state = KBD_EMPTY;
  }
  if (this->kbd_step_ != KBD_IDLE)
    return;
  for (const auto &name : wanted) {
    if (this->keyboard_slot_(name) != nullptr)
      continue;
    for (size_t i = 0; i < KBD_SLOTS; i++) {
      KbdSlot &slot = this->kbd_slots_[i];
      if (slot.state != KBD_EMPTY)
        continue;
      copy_field(slot.name, sizeof(slot.name), name);
      slot.state = KBD_LOADING;
      this->kbd_loading_ = static_cast<int8_t>(i);
      this->kbd_downloading_ = false;
      this->kbd_loading_name_.assign(name.c_str());
      this->keyboard_next_();
      return;
    }
    ESP_LOGW(TAG, "More than %u layouts in use: %s waits", static_cast<unsigned>(KBD_SLOTS), name.c_str());
    break;
  }
  this->keyboard_next_();
}

void KeyboardLayouts::keyboard_next_() {
#ifdef USE_KEYBOARD_LAYOUTS_LINK
  this->relay_gone_();
#endif
  if (!this->kbd_ready_ || this->kbd_step_ != KBD_IDLE || this->kbd_table_busy_)
    return;
  if (this->kbd_loading_ < 0 || this->kbd_slots_[this->kbd_loading_].state != KBD_LOADING) {
    if (this->kbd_downloads_.empty())
      return;
    int8_t free = -1;
    for (size_t i = 0; i < KBD_SLOTS && free < 0; i++) {
      if (this->kbd_slots_[i].state == KBD_EMPTY)
        free = static_cast<int8_t>(i);
    }
    if (free < 0)
      return;
    this->kbd_loading_ = free;
    this->kbd_downloading_ = true;
    this->kbd_loading_name_ = this->kbd_downloads_.front();
    this->kbd_downloads_.erase(this->kbd_downloads_.begin());
    KbdSlot &slot = this->kbd_slots_[free];
    copy_field(slot.name, sizeof(slot.name), this->kbd_loading_name_.c_str());
    slot.state = KBD_LOADING;
    this->kbd_len_ = 0;
    this->keyboard_fetch_();
    return;
  }
  this->kbd_len_ = 0;
  const std::string path = this->kbd_dir_ + "/" + this->kbd_loading_name_.c_str() + KBD_SUFFIX;
  const char *rel = nullptr;
  storage::StorageWorker *worker = storage::global_storage_worker;
  storage::PathStorage *ps = storage::global_storage_registry != nullptr && worker != nullptr && !this->kbd_dir_.empty()
                                 ? storage::global_storage_registry->resolve_path(path.c_str(), &rel)
                                 : nullptr;
  if (ps != nullptr) {
    this->kbd_step_ = KBD_READING;
    const storage::StorageError err = worker->begin_read(ps, rel, &this->kbd_handle_, [this](storage::StorageError e) {
      if (e == storage::StorageError::STORAGE_ERROR_OK) {
        this->defer([this]() { this->keyboard_read_(); });
      } else {
        this->defer([this]() { this->keyboard_fetch_(); });
      }
    });
    if (err == storage::StorageError::STORAGE_ERROR_OK)
      return;
  }
  this->keyboard_fetch_();
}

void KeyboardLayouts::keyboard_read_() {
  const size_t room = KBD_LAYOUT_BYTES - this->kbd_len_;
  if (room == 0) {
    this->keyboard_read_end_(false);
    return;
  }
  const storage::StorageError err = storage::global_storage_worker->read_chunk(
      this->kbd_handle_, this->kbd_slots_[this->kbd_loading_].data + this->kbd_len_, room, &this->kbd_got_,
      [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK) {
          this->defer([this]() { this->keyboard_read_end_(false); });
        } else if (this->kbd_got_ == 0) {
          this->defer([this]() { this->keyboard_read_end_(true); });
        } else {
          this->kbd_len_ += this->kbd_got_;
          this->defer([this]() { this->keyboard_read_(); });
        }
      });
  if (err == storage::StorageError::STORAGE_ERROR_NOT_READY) {
    this->defer([this]() { this->keyboard_read_(); });
  } else if (err != storage::StorageError::STORAGE_ERROR_OK) {
    this->keyboard_read_end_(false);
  }
}

void KeyboardLayouts::keyboard_read_end_(bool ok) {
  const storage::StorageError closed =
      storage::global_storage_worker->end_read(this->kbd_handle_, [this, ok](storage::StorageError) {
        this->defer([this, ok]() {
          if (ok && this->keyboard_loaded_(this->kbd_len_)) {
            this->keyboard_done_(true);
          } else {
            ESP_LOGW(TAG, "%s/%s%s is not a layout", this->kbd_dir_.c_str(), this->kbd_loading_name_.c_str(),
                     KBD_SUFFIX);
            this->keyboard_fetch_();
          }
        });
      });
  if (closed == storage::StorageError::STORAGE_ERROR_NOT_READY)
    this->defer([this, ok]() { this->keyboard_read_end_(ok); });
}

void KeyboardLayouts::keyboard_fetch_() {
#ifdef USE_KEYBOARD_LAYOUTS_LINK
  this->kbd_step_ = KBD_FETCHING;
  if (this->source_start_(true, 0))
    return;
#endif
  ESP_LOGW(TAG, "Layout %s not in %s", this->kbd_loading_name_.c_str(), this->kbd_dir_.c_str());
  this->keyboard_done_(false);
}

bool KeyboardLayouts::keyboard_loaded_(size_t len) {
  KbdSlot &slot = this->kbd_slots_[this->kbd_loading_];
  if (!hid::parse_layout(slot.data, len, &slot.layout))
    return false;
  slot.len = len;
  return true;
}

void KeyboardLayouts::keyboard_keep_(size_t len) {
  storage::StorageWorker *worker = storage::global_storage_worker;
  const char *dir_rel = nullptr;
  storage::PathStorage *dir = storage::global_storage_registry != nullptr && worker != nullptr
                                  ? storage::global_storage_registry->resolve_path(this->kbd_dir_.c_str(), &dir_rel)
                                  : nullptr;
  if (dir == nullptr) {
    this->keyboard_done_(true);
    return;
  }
  this->kbd_step_ = KBD_WRITING;
  this->kbd_len_ = len;
  this->kbd_kept_ = true;
  if (dir_rel == nullptr || dir_rel[0] == '\0' ||
      worker->async_mkdir(dir, dir_rel, [this](storage::StorageError) { this->keyboard_keep_open_(); }) !=
          storage::StorageError::STORAGE_ERROR_OK)
    this->keyboard_keep_open_();
}

void KeyboardLayouts::keyboard_keep_open_() {
  const std::string path = this->kbd_dir_ + "/" + this->kbd_loading_name_.c_str() + KBD_SUFFIX;
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(path.c_str(), &rel);
  if (ps == nullptr) {
    this->keyboard_done_(true);
    return;
  }
  const storage::StorageError err = storage::global_storage_worker->begin_write(
      ps, rel, &this->kbd_handle_, [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK) {
          ESP_LOGW(TAG, "Layout %s not kept: %s", this->kbd_loading_name_.c_str(), storage::error_to_string(e));
          this->defer([this]() { this->keyboard_done_(true); });
          return;
        }
        this->defer([this]() { this->keyboard_write_(); });
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    this->keyboard_done_(true);
}

void KeyboardLayouts::keyboard_write_() {
  auto close = [this]() {
    const storage::StorageError err =
        storage::global_storage_worker->end_write(this->kbd_handle_, [this](storage::StorageError e) {
          const bool kept = this->kbd_kept_ && e == storage::StorageError::STORAGE_ERROR_OK;
          this->defer([this, kept]() {
            if (kept) {
              const int index = this->keyboard_index(this->kbd_loading_name_.c_str());
              if (index >= 0)
                this->kbd_entries_[index].kept = true;
            } else {
              ESP_LOGW(TAG, "Layout %s not kept", this->kbd_loading_name_.c_str());
            }
            this->keyboard_done_(true);
          });
        });
    if (err == storage::StorageError::STORAGE_ERROR_NOT_READY)
      this->defer([this]() { this->keyboard_write_(); });
  };
  if (this->kbd_len_ == 0) {
    close();
    return;
  }
  const storage::StorageError err = storage::global_storage_worker->write_chunk(
      this->kbd_handle_, this->kbd_slots_[this->kbd_loading_].data, this->kbd_len_, [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK)
          this->kbd_kept_ = false;
        this->kbd_len_ = 0;
        this->defer([this]() { this->keyboard_write_(); });
      });
  if (err == storage::StorageError::STORAGE_ERROR_NOT_READY) {
    this->defer([this]() { this->keyboard_write_(); });
  } else if (err != storage::StorageError::STORAGE_ERROR_OK) {
    this->kbd_kept_ = false;
    close();
  }
}

void KeyboardLayouts::keyboard_done_(bool ok) {
  KbdSlot &slot = this->kbd_slots_[this->kbd_loading_];
  if (this->kbd_downloading_) {
    slot.state = KBD_EMPTY;
    if (!ok)
      ESP_LOGW(TAG, "Layout %s not downloaded", this->kbd_loading_name_.c_str());
  } else {
    slot.state = ok ? KBD_READY : KBD_FAILED;
    if (ok)
      ESP_LOGI(TAG, "Layout %s", slot.name);
  }
  this->kbd_step_ = KBD_IDLE;
  this->kbd_loading_ = -1;
  if (!this->kbd_table_loaded_) {
    this->keyboard_table_load_();
  } else if (this->kbd_table_dirty_ && !this->kbd_table_busy_) {
    this->keyboard_table_write_();
  }
  this->keyboard_resolve_();
  this->kbd_callbacks_.call();
}

void KeyboardLayouts::keyboard_save_() {
  this->kbd_table_dirty_ = true;
  if (this->kbd_table_loaded_ && !this->kbd_table_busy_)
    this->keyboard_table_write_();
}

using storage::StorageError;

void KeyboardLayouts::keyboard_table_failed_(const char *what, StorageError err) {
  ESP_LOGW(TAG, "%s %s%s failed: %s", what, this->kbd_dir_default_.c_str(), KBD_TABLE_FILE,
           storage::error_to_string(err));
  this->kbd_table_busy_ = false;
  this->keyboard_resolve_();
}

void KeyboardLayouts::keyboard_table_load_() {
  if (this->kbd_table_loaded_ || this->kbd_table_busy_ || this->kbd_step_ != KBD_IDLE ||
      storage::global_storage_registry == nullptr || storage::global_storage_worker == nullptr)
    return;
  const std::string path = this->kbd_dir_default_ + KBD_TABLE_FILE;
  const char *rel = nullptr;
  this->kbd_table_storage_ = storage::global_storage_registry->resolve_path(path.c_str(), &rel);
  if (this->kbd_table_storage_ == nullptr)
    return;
  this->kbd_table_rel_ = rel;
  this->kbd_table_len_ = 0;
  this->kbd_table_busy_ = true;
  const StorageError err = storage::global_storage_worker->begin_read(
      this->kbd_table_storage_, this->kbd_table_rel_.c_str(), &this->kbd_table_handle_, [this](StorageError opened) {
        if (opened == StorageError::STORAGE_ERROR_OK) {
          this->keyboard_table_read_();
          return;
        }
        this->kbd_table_busy_ = false;
        if (opened != StorageError::STORAGE_ERROR_NOT_FOUND) {
          this->keyboard_table_failed_("Reading", opened);
          return;
        }
        if (this->kbd_pref_.load(this->kbd_assign_)) {
          ESP_LOGI(TAG, "Keyboard layouts given taken over from preferences");
          this->kbd_table_dirty_ = true;
        } else {
          std::memset(this->kbd_assign_, 0, sizeof(KbdAssignTable));
        }
        this->keyboard_table_loaded_();
      });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->keyboard_table_failed_("Reading", err);
}

void KeyboardLayouts::keyboard_table_read_() {
  auto *buf = reinterpret_cast<uint8_t *>(this->kbd_assign_copy_);
  const StorageError err = storage::global_storage_worker->read_chunk(
      this->kbd_table_handle_, buf + this->kbd_table_len_, sizeof(KbdAssignTable) - this->kbd_table_len_,
      &this->kbd_table_got_, [this](StorageError read) {
        if (read != StorageError::STORAGE_ERROR_OK) {
          storage::global_storage_worker->end_read(this->kbd_table_handle_, [](StorageError) {});
          this->keyboard_table_failed_("Reading", read);
          return;
        }
        this->kbd_table_len_ += this->kbd_table_got_;
        if (this->kbd_table_got_ != 0 && this->kbd_table_len_ < sizeof(KbdAssignTable)) {
          this->keyboard_table_read_();
          return;
        }
        storage::global_storage_worker->end_read(this->kbd_table_handle_, [this](StorageError) {
          this->kbd_table_busy_ = false;
          if (this->kbd_table_len_ == sizeof(KbdAssignTable)) {
            std::memcpy(this->kbd_assign_, this->kbd_assign_copy_, sizeof(KbdAssignTable));
          } else {
            ESP_LOGW(TAG, "%s%s is not a keyboard table, starting empty", this->kbd_dir_default_.c_str(),
                     KBD_TABLE_FILE);
            std::memset(this->kbd_assign_, 0, sizeof(KbdAssignTable));
          }
          this->keyboard_table_loaded_();
        });
      });
  if (err != StorageError::STORAGE_ERROR_OK) {
    storage::global_storage_worker->end_read(this->kbd_table_handle_, [](StorageError) {});
    this->keyboard_table_failed_("Reading", err);
  }
}

void KeyboardLayouts::keyboard_table_loaded_() {
  for (KbdAssign &entry : this->kbd_assign_->entries) {
    entry.key[sizeof(entry.key) - 1] = '\0';
    entry.layout[sizeof(entry.layout) - 1] = '\0';
    entry.name[sizeof(entry.name) - 1] = '\0';
  }
  this->kbd_table_loaded_ = true;
  this->keyboard_resolve_();
  this->kbd_callbacks_.call();
  if (this->kbd_table_dirty_)
    this->keyboard_table_write_();
}

void KeyboardLayouts::keyboard_table_write_() {
  storage::StorageWorker *worker = storage::global_storage_worker;
  if (worker == nullptr || this->kbd_table_storage_ == nullptr || this->kbd_step_ != KBD_IDLE)
    return;
  std::memcpy(this->kbd_assign_copy_, this->kbd_assign_, sizeof(KbdAssignTable));
  this->kbd_table_dirty_ = false;
  this->kbd_table_tmp_ = this->kbd_table_rel_ + ".tmp";
  this->kbd_table_busy_ = true;
  const char *dir_rel = nullptr;
  storage::PathStorage *dir = storage::global_storage_registry->resolve_path(this->kbd_dir_default_.c_str(), &dir_rel);
  if (dir == nullptr || dir_rel == nullptr || dir_rel[0] == '\0' ||
      worker->async_mkdir(dir, dir_rel, [this](StorageError) { this->keyboard_table_open_(); }) !=
          StorageError::STORAGE_ERROR_OK)
    this->keyboard_table_open_();
}

void KeyboardLayouts::keyboard_table_open_() {
  const StorageError err = storage::global_storage_worker->begin_write(
      this->kbd_table_storage_, this->kbd_table_tmp_.c_str(), &this->kbd_table_handle_, [this](StorageError opened) {
        if (opened != StorageError::STORAGE_ERROR_OK) {
          this->kbd_table_dirty_ = true;
          this->keyboard_table_failed_("Writing", opened);
          return;
        }
        const StorageError queued = storage::global_storage_worker->write_chunk(
            this->kbd_table_handle_, reinterpret_cast<const uint8_t *>(this->kbd_assign_copy_),
            sizeof(KbdAssignTable), [this](StorageError written) {
              storage::global_storage_worker->end_write(this->kbd_table_handle_, [this, written](StorageError closed) {
                if (written != StorageError::STORAGE_ERROR_OK || closed != StorageError::STORAGE_ERROR_OK) {
                  this->kbd_table_dirty_ = true;
                  this->keyboard_table_failed_("Writing", written != StorageError::STORAGE_ERROR_OK ? written : closed);
                  return;
                }
                const StorageError moved = storage::global_storage_worker->async_move(
                    this->kbd_table_storage_, this->kbd_table_tmp_.c_str(), this->kbd_table_storage_,
                    this->kbd_table_rel_.c_str(),
                    [this](StorageError result) {
                      if (result != StorageError::STORAGE_ERROR_OK) {
                        this->kbd_table_dirty_ = true;
                        this->keyboard_table_failed_("Replacing", result);
                        return;
                      }
                      this->kbd_table_busy_ = false;
                      if (this->kbd_table_dirty_) {
                        this->keyboard_table_write_();
                      } else {
                        this->keyboard_resolve_();
                      }
                    },
                    nullptr, true);
                if (moved != StorageError::STORAGE_ERROR_OK) {
                  this->kbd_table_dirty_ = true;
                  this->keyboard_table_failed_("Replacing", moved);
                }
              });
            });
        if (queued != StorageError::STORAGE_ERROR_OK) {
          storage::global_storage_worker->end_write(this->kbd_table_handle_, [](StorageError) {});
          this->kbd_table_dirty_ = true;
          this->keyboard_table_failed_("Writing", queued);
        }
      });
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->kbd_table_dirty_ = true;
    this->keyboard_table_failed_("Writing", err);
  }
}


#ifdef USE_KEYBOARD_LAYOUTS_LINK
void KeyboardLayouts::keyboard_list_job_(void *ctx, uint16_t index) {
  static_cast<KeyboardLayouts *>(ctx)->keyboard_list_task_();
}

void KeyboardLayouts::keyboard_get_job_(void *ctx, uint16_t index) {
  static_cast<KeyboardLayouts *>(ctx)->keyboard_get_task_();
}

void KeyboardLayouts::keyboard_list_task_() {
  relay_link::RelayLink *relay = relay_link::global_relay_link;
  size_t len = 0;
  const size_t start = this->kbd_list_len_;
  const bool ok = relay != nullptr && start + 1 < KBD_LIST_BYTES &&
                  relay->http("/keyboard", nullptr, nullptr, &len, reinterpret_cast<uint8_t *>(this->kbd_list_ + start),
                              KBD_LIST_BYTES - 1 - start);
  this->kbd_list_got_ = ok ? len : 0;
  this->kbd_list_ok_ = ok;
  this->kbd_list_done_.store(true, std::memory_order_release);
  this->enable_loop_soon_any_context();
  this->relay_jobs_.fetch_sub(1, std::memory_order_acq_rel);
}

void KeyboardLayouts::keyboard_get_task_() {
  relay_link::RelayLink *relay = relay_link::global_relay_link;
  const std::string path = "/keyboard?layout=" + relay_link::RelayLink::url_encoded(this->kbd_loading_name_.c_str());
  size_t len = 0;
  const bool ok = relay != nullptr && relay->http(path.c_str(), nullptr, nullptr, &len,
                                                  this->kbd_slots_[this->kbd_loading_].data, KBD_LAYOUT_BYTES);
  this->kbd_get_len_ = ok ? len : 0;
  this->kbd_get_ok_ = ok;
  this->kbd_get_done_.store(true, std::memory_order_release);
  this->enable_loop_soon_any_context();
  this->relay_jobs_.fetch_sub(1, std::memory_order_acq_rel);
}
#endif

}

#endif
