#pragma once

#include "esphome/core/defines.h"
#ifdef USE_KEYBOARD_LAYOUTS

#include "esphome/core/automation.h"
#include "keyboard_layouts.h"

#include <algorithm>
#include <string>

namespace esphome::keyboard_layouts {

template<typename... Ts> class ListFetchAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  void play(const Ts &...x) override { this->parent_->keyboard_list_fetch(); }
};

template<typename... Ts> class SetDirectoryAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  TEMPLATABLE_VALUE(std::string, directory)

  void play(const Ts &...x) override { this->parent_->keyboard_set_directory(this->directory_.value(x...)); }
};

template<typename... Ts> class AddKeyboardAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  void set_input(hid::HIDInput *input) { this->input_ = input; }
  void set_name(const char *name) { this->name_ = name; }
  void set_layout(const char *layout) { this->layout_ = layout; }

  void play(const Ts &...x) override {
    if (this->input_ != nullptr)
      this->parent_->add_keyboard(this->input_, this->name_, this->layout_);
  }

 protected:
  hid::HIDInput *input_{nullptr};
  const char *name_{""};
  const char *layout_{""};
};

template<typename... Ts> class AssignAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  TEMPLATABLE_VALUE(std::string, key)
  TEMPLATABLE_VALUE(std::string, layout)

  void play(const Ts &...x) override {
    const std::string key = this->key_.value(x...);
    if (key.empty())
      return;
    this->parent_->keyboard_assign(key, this->layout_.value(x...));
  }
};

template<typename... Ts> class MarkAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  TEMPLATABLE_VALUE(int, index)

  void play(const Ts &...x) override {
    const int index = this->index_.value(x...);
    if (index < 0)
      return;
    this->parent_->keyboard_mark(static_cast<size_t>(index));
  }
};

template<typename... Ts> class MarksClearAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  void play(const Ts &...x) override { this->parent_->keyboard_marks_clear(); }
};

template<typename... Ts> class DownloadMarkedAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  void play(const Ts &...x) override { this->parent_->keyboard_download_marked(); }
};

using DeviceTrigger = Trigger<std::string, std::string, bool, bool, std::string, std::string, std::string, bool, int,
                              std::string, std::string, bool, bool, std::string, std::string>;

template<typename... Ts> class DeviceReadAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, offset)
  TEMPLATABLE_VALUE(std::string, key)
  void set_by_key(bool by_key) { this->by_key_ = by_key; }

  DeviceTrigger *get_read_trigger() { return &this->read_trigger_; }
  Trigger<int> *get_none_trigger() { return &this->none_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    size_t count = 0;
    const KeyboardLayouts::KeyboardDevice *device = nullptr;
    if (this->by_key_) {
      device = this->parent_->keyboard_device_by_key(this->key_.value(x...), &count);
    } else {
      const int index = this->index_.value(x...) + (this->offset_.has_value() ? this->offset_.value(x...) : 0);
      if (index >= 0)
        device = this->parent_->keyboard_device_shown(static_cast<size_t>(index), &count);
      else
        this->parent_->keyboard_device_shown(0, &count);
    }
    if (device == nullptr) {
      this->none_trigger_.trigger(static_cast<int>(count));
      return;
    }
    const std::string layout = device->layout;
    const bool standard = device->key[0] == '@';
    std::string title, sub;
    bool own = false, lit = false;
    this->parent_->keyboard_device_text(*device, title, sub, own, lit);
    const std::string name = device->name;
    const std::string standard_label = standard ? std::string() : this->parent_->keyboard_standard_label(device->input);
    const std::string pick_title = (standard ? "The standard layout of " : "The layout of ") + name;
    const std::string standard_text =
        "The keyboard's standard (" + (standard_label.empty() ? std::string("built in") : standard_label) + ")";
    this->read_trigger_.trigger(std::string(device->key), name, standard, device->connected, layout,
                                this->parent_->keyboard_label(layout), standard_label,
                                this->parent_->keyboard_failed(layout), static_cast<int>(count), title, sub, own, lit,
                                pick_title, standard_text);
  }

 protected:
  bool by_key_{false};
  DeviceTrigger read_trigger_;
  Trigger<int> none_trigger_;
};

template<typename... Ts> class DevicePageAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  TEMPLATABLE_VALUE(int, offset)
  TEMPLATABLE_VALUE(int, step)
  void set_size(int size) { this->size_ = size; }

  Trigger<int, int, int, int, bool, bool, bool> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const int total = static_cast<int>(this->parent_->keyboard_devices().size());
    int offset = this->offset_.value(x...) + (this->step_.has_value() ? this->step_.value(x...) : 0);
    if (offset < 0 || offset >= total)
      offset = 0;
    const int to = std::min(offset + this->size_, total);
    this->read_trigger_.trigger(offset, total == 0 ? 0 : offset + 1, to, total, total <= this->size_, offset == 0,
                                to >= total);
  }

 protected:
  int size_{8};
  Trigger<int, int, int, int, bool, bool, bool> read_trigger_;
};

template<typename... Ts> class LayoutFindAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  TEMPLATABLE_VALUE(std::string, query)
  TEMPLATABLE_VALUE(bool, multi)
  void set_shown(int shown) { this->shown_ = shown; }

  Trigger<int, bool, bool, int, bool, bool> *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const std::string query = this->query_.value(x...);
    const bool multi = this->multi_.has_value() && this->multi_.value(x...);
    const int total = static_cast<int>(this->parent_->keyboard_find_keep(query));
    const bool listed = this->parent_->keyboard_listed();
    this->done_trigger_.trigger(total, listed, listed && total > this->shown_, total - this->shown_,
                                listed && total == 0 && !query.empty(), listed && total == 0 && query.empty() && multi);
  }

 protected:
  int shown_{8};
  Trigger<int, bool, bool, int, bool, bool> done_trigger_;
};

template<typename... Ts> class FoundReadAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  TEMPLATABLE_VALUE(int, position)
  TEMPLATABLE_VALUE(std::string, given)
  TEMPLATABLE_VALUE(bool, multi)

  Trigger<int, std::string, std::string, bool, bool, bool, std::string> *get_read_trigger() {
    return &this->read_trigger_;
  }
  Trigger<> *get_none_trigger() { return &this->none_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const int position = this->position_.value(x...);
    const int index = position >= 0 ? this->parent_->keyboard_found(static_cast<size_t>(position)) : -1;
    if (index < 0) {
      this->none_trigger_.trigger();
      return;
    }
    const std::string name = this->parent_->keyboard_name(index);
    const std::string description = this->parent_->keyboard_description(index);
    const bool multi = this->multi_.has_value() && this->multi_.value(x...);
    const bool marked = this->parent_->keyboard_marked(index);
    const bool checked = multi ? marked : (this->given_.has_value() && this->given_.value(x...) == name);
    const bool kept = this->parent_->keyboard_kept(index);
    this->read_trigger_.trigger(index, name, description.empty() ? name : description, kept, checked, multi && marked,
                                kept ? name + "   \xEF\x80\x8C SD" : name);
  }

 protected:
  Trigger<int, std::string, std::string, bool, bool, bool, std::string> read_trigger_;
  Trigger<> none_trigger_;
};

template<typename... Ts> class LayoutReadAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  static constexpr int POSITIONS = 16;
  TEMPLATABLE_VALUE(std::string, query)
  TEMPLATABLE_VALUE(int, position)

  Trigger<int, std::string, std::string, bool, bool, int> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<int, bool> *get_none_trigger() { return &this->none_trigger_; }

  void play(const Ts &...x) override {
    const int position = this->position_.value(x...);
    int found[POSITIONS];
    const size_t want = position >= 0 && position < POSITIONS ? static_cast<size_t>(position) + 1 : 0;
    const size_t total = this->parent_->keyboard_find(this->query_.value(x...), found, want);
    if (want == 0 || total < want) {
      this->none_trigger_.trigger(static_cast<int>(total), this->parent_->keyboard_listed());
      return;
    }
    const int index = found[position];
    this->read_trigger_.trigger(index, std::string(this->parent_->keyboard_name(index)),
                                std::string(this->parent_->keyboard_description(index)),
                                this->parent_->keyboard_kept(index), this->parent_->keyboard_marked(index),
                                static_cast<int>(total));
  }

 protected:
  Trigger<int, std::string, std::string, bool, bool, int> read_trigger_;
  Trigger<int, bool> none_trigger_;
};

using StatusTrigger =
    Trigger<bool, bool, int, int, int, int, std::string, std::string, bool, std::string, std::string>;

template<typename... Ts> class StatusReadAction : public Action<Ts...>, public Parented<KeyboardLayouts> {
 public:
  StatusTrigger *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const bool listed = this->parent_->keyboard_listed();
    const size_t downloads = this->parent_->keyboard_downloads_left();
    this->read_trigger_.trigger(listed, this->parent_->keyboard_list_remote(),
                                static_cast<int>(this->parent_->keyboard_count()),
                                static_cast<int>(this->parent_->keyboard_kept_count()),
                                static_cast<int>(this->parent_->keyboard_marked_count()), static_cast<int>(downloads),
                                this->parent_->keyboard_directory(), this->parent_->keyboard_status_text(),
                                !listed && downloads == 0, this->parent_->keyboard_folder_text(),
                                this->parent_->keyboard_marked_text());
  }

 protected:
  StatusTrigger read_trigger_;
};

template<typename... Ts> class ListedCondition : public Condition<Ts...>, public Parented<KeyboardLayouts> {
 public:
  bool check(const Ts &...x) override { return this->parent_->keyboard_listed(); }
};

template<typename... Ts> class HasMarkedCondition : public Condition<Ts...>, public Parented<KeyboardLayouts> {
 public:
  bool check(const Ts &...x) override { return this->parent_->keyboard_marked_count() != 0; }
};

}

#endif
