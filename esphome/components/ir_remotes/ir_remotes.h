#pragma once

#include "esphome/core/defines.h"

#ifdef USE_IR_REMOTES

#include "esphome/components/hid/hid_input.h"
#include "esphome/components/remote_base/remote_base.h"
#include "esphome/components/storage/storage.h"
#include "esphome/components/storage/storage_worker.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

#include <algorithm>
#include <string>
#include <vector>

namespace esphome::ir_remotes {

template<class T> class PsramAllocator : public RAMAllocator<T> {
 public:
  using value_type = T;
  template<class U> struct rebind {
    using other = PsramAllocator<U>;
  };
  PsramAllocator() : RAMAllocator<T>(RAMAllocator<T>::ALLOC_EXTERNAL) {}
  template<class U> PsramAllocator(const PsramAllocator<U> &) : RAMAllocator<T>(RAMAllocator<T>::ALLOC_EXTERNAL) {}
  template<class U> bool operator==(const PsramAllocator<U> &) const { return true; }
  template<class U> bool operator!=(const PsramAllocator<U> &) const { return false; }
};
template<class T> using PsramVector = std::vector<T, PsramAllocator<T>>;

static constexpr size_t NAME_SIZE = 33;

enum class Protocol : uint8_t {
  RAW,
  NEC,
  SAMSUNG,
  SAMSUNG36,
  SONY,
  RC5,
  RC6,
  PANASONIC,
  JVC,
  LG,
  DISH,
  COUNT,
};

struct Code {
  Protocol protocol{Protocol::RAW};
  uint8_t bits{0};
  uint16_t address{0};
  uint64_t command{0};
};

struct Button {
  char name[NAME_SIZE];
  uint32_t carrier;
  uint32_t offset;
  uint32_t count;
  Code code;
};

const char *protocol_name(Protocol protocol);

struct Remote {
  char name[NAME_SIZE]{};
  char path[storage::STORAGE_VFS_PATH_MAX]{};
  bool in_use{false};
  bool loaded{false};
  bool load_failed{false};
  bool detected{false};
  Code base{};
  PsramVector<Button> buttons;
  PsramVector<int32_t> timings;
};

struct FileName {
  char name[NAME_SIZE + 3];
};

enum class LearnState : uint8_t { OFF, WAITING, LEARNED, DETECTING };

static constexpr uint8_t DETECT_MAX = 6;
static constexpr uint8_t DETECT_AGREE = 3;
static constexpr uint8_t KEY_COUNT = 30;
static constexpr uint8_t DIGIT_FIRST = 20;

enum class SkipMode : uint8_t { NONE, CURRENT, DIGITS };

class IRRemotes;

class ReceiverTap : public remote_base::RemoteReceiverListener {
 public:
  ReceiverTap(IRRemotes *parent, uint8_t index) : parent_(parent), index_(index) {}
  bool on_receive(remote_base::RemoteReceiveData data) override;

 protected:
  IRRemotes *parent_;
  uint8_t index_;
};

class IRRemotes : public Component, public hid::HIDInput {
 public:
  void setup() override;
  bool teardown() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  uint8_t get_device_kinds() const override;
  void list_devices(std::vector<hid::InputDevice> &out) const override;

  void set_default_folder(const char *folder) { this->default_folder_ = folder; }
  void set_carrier_frequency(uint32_t carrier) { this->carrier_ = carrier; }
  void add_receiver(const char *name) { this->receivers_.push_back(name); }
  void add_transmitter(remote_base::RemoteTransmitterBase *transmitter, const char *name) {
    this->transmitters_.push_back(transmitter);
    this->transmitter_names_.push_back(name);
  }

  size_t receiver_count() const { return this->receivers_.size(); }
  const char *receiver_name(size_t index) const { return this->receivers_[index]; }
  size_t transmitter_count() const { return this->transmitters_.size(); }
  const char *transmitter_name(size_t index) const { return this->transmitter_names_[index]; }
  size_t transmitter_index() const;
  void set_transmitter_index(size_t index);

  const char *folder() const;
  void set_folder(const char *folder);
  void scan();
  bool is_busy() const { return this->busy_; }

  size_t remote_count() const;
  const Remote *remote(size_t index) const;
  void set_in_use(size_t index, bool in_use);
  bool rename_remote(size_t index, const char *name);
  bool delete_remote(size_t index);

  bool begin_learn(const char *name, size_t receiver);
  bool begin_detect(const char *name, size_t receiver);
  uint8_t detect_presses() const { return this->detect_count_ + this->detect_raw_; }
  bool begin_learn_more(size_t index, size_t receiver);
  void learn_button(const char *name);
  void finish_learn();
  void cancel_learn();
  LearnState learn_state() const { return this->learn_state_; }
  uint8_t learn_presses() const { return this->presses_; }
  bool learn_mismatch() const { return this->mismatch_; }
  const Remote *draft() const;

  static const char *key_name(size_t index);
  static const char *key_label(size_t index);
  static size_t key_index(const char *name);
  static const char *button_label(const char *name);
  static void protocol_text(const Remote &remote, char *out, size_t len);
  bool draft_has(const char *name) const;
  uint32_t learned_keys() const;
  uint8_t current_key() const { return this->learn_key_; }
  uint32_t skipped_keys() const { return this->skip_; }
  const char *learn_button_name() const { return this->state_ != nullptr ? this->state_->button_name : ""; }
  bool learn_next(SkipMode skip);
  void learn_key(size_t index);
  void learn_own(const char *name);
  void learn_redo();
  bool key_learned() const;
  bool save_learn(bool in_use);

  bool send(size_t remote, size_t button);
  bool send(const std::string &remote, const std::string &button);
  bool send_draft(size_t button);

  template<typename F> void add_on_change_callback(F &&cb) { this->change_cb_.add(std::forward<F>(cb)); }

  void on_press(uint8_t receiver, remote_base::RawTimingsView timings);

 protected:
  struct State {
    char folder[storage::STORAGE_VFS_PATH_MAX]{};
    char tmp_rel[storage::STORAGE_VFS_PATH_MAX]{};
    char final_rel[storage::STORAGE_VFS_PATH_MAX]{};
    char folder_rel[storage::STORAGE_VFS_PATH_MAX]{};
    char button_name[NAME_SIZE]{};
    char held_label[NAME_SIZE]{};
    PsramVector<Remote> remotes;
    PsramVector<FileName> scan_names;
    PsramVector<int32_t> takes[2];
    Code detect[DETECT_MAX];
    Remote draft;
    storage::StreamHandle handle{};
    storage::PathStorage *storage{nullptr};
    uint32_t transmitter{0};
  };
  enum class Field : uint8_t { NAME, CARRIER, TIMINGS };

  const char *device_label_() const override { return this->state_ != nullptr ? this->state_->held_label : ""; }
  void changed_() {
    this->change_cb_.call();
    this->devices_cb_.call();
  }
  void match_press_(remote_base::RawTimingsView timings);
  void hold_key_();
  void release_key_();
  void load_prefs_();
  void save_prefs_();
  void add_path_(const char *path, bool in_use);
  static void name_of_(const char *path, char *out);
  int find_remote_(const char *name) const;

  void load_next_();
  void read_();
  void parse_(const uint8_t *data, size_t len);
  void end_button_();
  void read_done_(storage::StorageError err);
  void load_finished_(bool ok);

  void save_(size_t index);
  void save_open_();
  void save_fill_();
  void save_close_();
  void save_finished_(bool ok);
  void release_buffer_();

  static bool scan_entry_(const storage::FileStat *entry, void *ctx);
  void scan_done_();

  void transmit_(const Button &button, const PsramVector<int32_t> &timings);
  void store_take_(remote_base::RawTimingsView timings);
  void store_code_(const Code &code);
  void detect_press_(remote_base::RawTimingsView timings);
  void detect_settle_();
  void end_number_(Remote &remote);

  State *state_{nullptr};
  const char *default_folder_{""};
  std::vector<const char *> receivers_;
  std::vector<remote_base::RemoteTransmitterBase *> transmitters_;
  std::vector<const char *> transmitter_names_;
  CallbackManager<void()> change_cb_;
  ESPPreferenceObject length_pref_;
  uint8_t *buffer_{nullptr};
  size_t got_{0};
  size_t job_index_{0};
  size_t save_button_{0};
  size_t save_timing_{0};
  uint32_t carrier_{38000};
  uint64_t number_{0};
  uint32_t skip_{0};
  uint16_t held_page_{0};
  uint16_t held_usage_{0};
  Button parsing_{};
  uint8_t learn_receiver_{0};
  uint8_t learn_key_{0};
  uint8_t presses_{0};
  uint8_t detect_count_{0};
  uint8_t detect_raw_{0};
  uint8_t next_take_{0};
  uint8_t name_length_{0};
  uint8_t code_field_{0};
  LearnState learn_state_{LearnState::OFF};
  Field field_{Field::NAME};
  bool busy_{false};
  bool stopping_{false};
  bool held_{false};
  bool negative_{false};
  bool has_number_{false};
  bool code_line_{false};
  bool mismatch_{false};
  bool head_written_{false};
  bool base_written_{false};
};

template<typename... Ts> class SendAction : public Action<Ts...> {
 public:
  explicit SendAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(std::string, remote)
  TEMPLATABLE_VALUE(std::string, button)
  void play(const Ts &...x) override { this->parent_->send(this->remote_.value(x...), this->button_.value(x...)); }

 protected:
  IRRemotes *parent_;
};

class ChangeTrigger : public Trigger<> {
 public:
  explicit ChangeTrigger(IRRemotes *parent) {
    parent->add_on_change_callback([this]() { this->trigger(); });
  }
};

template<typename... Ts> class ScanAction : public Action<Ts...> {
 public:
  explicit ScanAction(IRRemotes *parent) : parent_(parent) {}
  void play(const Ts &...x) override {
    if (this->parent_ != nullptr)
      this->parent_->scan();
  }

 protected:
  IRRemotes *parent_;
};

template<typename... Ts> class ReadAction : public Action<Ts...> {
 public:
  explicit ReadAction(IRRemotes *parent) : parent_(parent) {}
  Trigger<int, int, int, int, std::string> *get_read_trigger() { return &this->read_trigger_; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    this->read_trigger_.trigger(static_cast<int>(this->parent_->remote_count()),
                                static_cast<int>(this->parent_->receiver_count()),
                                static_cast<int>(this->parent_->transmitter_count()),
                                static_cast<int>(this->parent_->transmitter_index()),
                                std::string(this->parent_->folder()));
  }

 protected:
  IRRemotes *parent_;
  Trigger<int, int, int, int, std::string> read_trigger_;
};

template<typename... Ts> class ReadRemoteAction : public Action<Ts...> {
 public:
  explicit ReadRemoteAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, offset)
  Trigger<int, std::string, std::string, int, bool, bool> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<> *get_missing_trigger() { return &this->missing_trigger_; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const int index = this->index_.value(x...) + (this->offset_.has_value() ? this->offset_.value(x...) : 0);
    const Remote *remote = index >= 0 ? this->parent_->remote(static_cast<size_t>(index)) : nullptr;
    if (remote == nullptr) {
      this->missing_trigger_.trigger();
      return;
    }
    this->read_trigger_.trigger(index, std::string(remote->name), std::string(remote->path),
                                static_cast<int>(remote->buttons.size()), remote->in_use, remote->loaded);
  }

 protected:
  IRRemotes *parent_;
  Trigger<int, std::string, std::string, int, bool, bool> read_trigger_;
  Trigger<> missing_trigger_;
};

template<typename... Ts> class ReadButtonAction : public Action<Ts...> {
 public:
  explicit ReadButtonAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, remote)
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, offset)
  Trigger<int, std::string, std::string, std::string, int> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<> *get_missing_trigger() { return &this->missing_trigger_; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const int which = this->remote_.value(x...);
    const int index = this->index_.value(x...) + (this->offset_.has_value() ? this->offset_.value(x...) : 0);
    const Remote *remote = which >= 0 ? this->parent_->remote(static_cast<size_t>(which)) : nullptr;
    if (remote == nullptr || index < 0 || static_cast<size_t>(index) >= remote->buttons.size()) {
      this->missing_trigger_.trigger();
      return;
    }
    const Button &button = remote->buttons[static_cast<size_t>(index)];
    this->read_trigger_.trigger(index, std::string(remote->name), std::string(button.name),
                                std::string(IRRemotes::button_label(button.name)),
                                static_cast<int>(button.carrier / 1000));
  }

 protected:
  IRRemotes *parent_;
  Trigger<int, std::string, std::string, std::string, int> read_trigger_;
  Trigger<> missing_trigger_;
};

template<typename... Ts> class ReadReceiverAction : public Action<Ts...> {
 public:
  explicit ReadReceiverAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, offset)
  TEMPLATABLE_VALUE(int, selected)
  Trigger<int, std::string, bool> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<> *get_missing_trigger() { return &this->missing_trigger_; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const int index = this->index_.value(x...) + (this->offset_.has_value() ? this->offset_.value(x...) : 0);
    if (index < 0 || static_cast<size_t>(index) >= this->parent_->receiver_count()) {
      this->missing_trigger_.trigger();
      return;
    }
    const bool chosen = this->selected_.has_value() && this->selected_.value(x...) == index;
    this->read_trigger_.trigger(index, std::string(this->parent_->receiver_name(static_cast<size_t>(index))), chosen);
  }

 protected:
  IRRemotes *parent_;
  Trigger<int, std::string, bool> read_trigger_;
  Trigger<> missing_trigger_;
};

template<typename... Ts> class ReadTransmitterAction : public Action<Ts...> {
 public:
  explicit ReadTransmitterAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, offset)
  Trigger<int, std::string, bool> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<> *get_missing_trigger() { return &this->missing_trigger_; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const int index = this->index_.value(x...) + (this->offset_.has_value() ? this->offset_.value(x...) : 0);
    if (index < 0 || static_cast<size_t>(index) >= this->parent_->transmitter_count()) {
      this->missing_trigger_.trigger();
      return;
    }
    this->read_trigger_.trigger(index, std::string(this->parent_->transmitter_name(static_cast<size_t>(index))),
                                static_cast<size_t>(index) == this->parent_->transmitter_index());
  }

 protected:
  IRRemotes *parent_;
  Trigger<int, std::string, bool> read_trigger_;
  Trigger<> missing_trigger_;
};

using DraftTrigger = Trigger<std::string, bool, std::string, int, int, int, std::string, std::string, int, int, bool,
                             int, uint32_t, uint32_t, std::string, std::string, std::string>;

template<typename... Ts> class ReadDraftAction : public Action<Ts...> {
 public:
  explicit ReadDraftAction(IRRemotes *parent) : parent_(parent) {}
  DraftTrigger *get_read_trigger() { return &this->read_trigger_; }
  Trigger<> *get_missing_trigger() { return &this->missing_trigger_; }
  void play(const Ts &...x) override {
    const Remote *draft = this->parent_ != nullptr ? this->parent_->draft() : nullptr;
    if (draft == nullptr) {
      this->missing_trigger_.trigger();
      return;
    }
    const uint32_t learned = this->parent_->learned_keys();
    int standard = 0;
    std::string learned_labels, missing_labels, own;
    for (size_t i = 0; i < KEY_COUNT; i++) {
      if ((learned & (1u << i)) != 0) {
        standard++;
        if (!learned_labels.empty())
          learned_labels += "  ";
        learned_labels += IRRemotes::key_label(i);
      } else {
        if (!missing_labels.empty())
          missing_labels += ", ";
        missing_labels += IRRemotes::key_label(i);
      }
    }
    for (const auto &button : draft->buttons) {
      if (IRRemotes::key_index(button.name) < KEY_COUNT)
        continue;
      if (!own.empty())
        own += ", ";
      own += button.name;
    }
    char protocol[80];
    IRRemotes::protocol_text(*draft, protocol, sizeof(protocol));
    const size_t key = this->parent_->current_key();
    this->read_trigger_.trigger(
        std::string(draft->name), draft->detected, std::string(protocol), static_cast<int>(draft->buttons.size()),
        standard, static_cast<int>(key), std::string(IRRemotes::key_name(key)),
        std::string(key < KEY_COUNT ? IRRemotes::key_label(key) : this->parent_->learn_button_name()),
        static_cast<int>(this->parent_->learn_state()), static_cast<int>(this->parent_->learn_presses()),
        this->parent_->learn_mismatch(), static_cast<int>(this->parent_->detect_presses()), learned,
        this->parent_->skipped_keys(), learned_labels, missing_labels, own);
  }

 protected:
  IRRemotes *parent_;
  DraftTrigger read_trigger_;
  Trigger<> missing_trigger_;
};

template<typename... Ts> class SetFolderAction : public Action<Ts...> {
 public:
  explicit SetFolderAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(std::string, folder)
  void play(const Ts &...x) override {
    if (this->parent_ != nullptr)
      this->parent_->set_folder(this->folder_.value(x...).c_str());
  }

 protected:
  IRRemotes *parent_;
};

template<typename... Ts> class SetTransmitterAction : public Action<Ts...> {
 public:
  explicit SetTransmitterAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, index)
  void play(const Ts &...x) override {
    const int index = this->index_.value(x...);
    if (this->parent_ != nullptr && index >= 0)
      this->parent_->set_transmitter_index(static_cast<size_t>(index));
  }

 protected:
  IRRemotes *parent_;
};

template<typename... Ts> class SetInUseAction : public Action<Ts...> {
 public:
  explicit SetInUseAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(bool, in_use)
  void play(const Ts &...x) override {
    const int index = this->index_.value(x...);
    if (this->parent_ != nullptr && index >= 0)
      this->parent_->set_in_use(static_cast<size_t>(index), this->in_use_.value(x...));
  }

 protected:
  IRRemotes *parent_;
};

template<typename... Ts> class RenameAction : public Action<Ts...> {
 public:
  explicit RenameAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(std::string, name)
  void play(const Ts &...x) override {
    const int index = this->index_.value(x...);
    if (this->parent_ != nullptr && index >= 0)
      this->parent_->rename_remote(static_cast<size_t>(index), this->name_.value(x...).c_str());
  }

 protected:
  IRRemotes *parent_;
};

template<typename... Ts> class DeleteAction : public Action<Ts...> {
 public:
  explicit DeleteAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, index)
  Trigger<> *get_started_trigger() { return &this->started_trigger_; }
  void play(const Ts &...x) override {
    const int index = this->index_.value(x...);
    if (this->parent_ != nullptr && index >= 0 && this->parent_->delete_remote(static_cast<size_t>(index)))
      this->started_trigger_.trigger();
  }

 protected:
  IRRemotes *parent_;
  Trigger<> started_trigger_;
};

template<typename... Ts> class LearnDetectAction : public Action<Ts...> {
 public:
  explicit LearnDetectAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(int, receiver)
  Trigger<> *get_started_trigger() { return &this->started_trigger_; }
  void play(const Ts &...x) override {
    const int receiver = this->receiver_.value(x...);
    if (this->parent_ != nullptr && receiver >= 0 &&
        this->parent_->begin_detect(this->name_.value(x...).c_str(), static_cast<size_t>(receiver)))
      this->started_trigger_.trigger();
  }

 protected:
  IRRemotes *parent_;
  Trigger<> started_trigger_;
};

template<typename... Ts> class LearnMoreAction : public Action<Ts...> {
 public:
  explicit LearnMoreAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, receiver)
  Trigger<bool> *get_started_trigger() { return &this->started_trigger_; }
  void play(const Ts &...x) override {
    const int index = this->index_.value(x...);
    const int receiver = this->receiver_.value(x...);
    if (this->parent_ == nullptr || index < 0 || receiver < 0)
      return;
    const Remote *remote = this->parent_->remote(static_cast<size_t>(index));
    if (remote == nullptr)
      return;
    const bool in_use = remote->in_use;
    if (this->parent_->begin_learn_more(static_cast<size_t>(index), static_cast<size_t>(receiver)))
      this->started_trigger_.trigger(in_use);
  }

 protected:
  IRRemotes *parent_;
  Trigger<bool> started_trigger_;
};

template<typename... Ts> class LearnNextAction : public Action<Ts...> {
 public:
  LearnNextAction(IRRemotes *parent, SkipMode skip) : parent_(parent), skip_(skip) {}
  Trigger<> *get_complete_trigger() { return &this->complete_trigger_; }
  void play(const Ts &...x) override {
    if (this->parent_ != nullptr && !this->parent_->learn_next(this->skip_))
      this->complete_trigger_.trigger();
  }

 protected:
  IRRemotes *parent_;
  SkipMode skip_;
  Trigger<> complete_trigger_;
};

template<typename... Ts> class LearnKeyAction : public Action<Ts...> {
 public:
  explicit LearnKeyAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, index)
  void play(const Ts &...x) override {
    const int index = this->index_.value(x...);
    if (this->parent_ != nullptr && index >= 0)
      this->parent_->learn_key(static_cast<size_t>(index));
  }

 protected:
  IRRemotes *parent_;
};

template<typename... Ts> class LearnButtonAction : public Action<Ts...> {
 public:
  explicit LearnButtonAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(std::string, name)
  void play(const Ts &...x) override {
    if (this->parent_ != nullptr)
      this->parent_->learn_own(this->name_.value(x...).c_str());
  }

 protected:
  IRRemotes *parent_;
};

template<typename... Ts> class LearnRedoAction : public Action<Ts...> {
 public:
  explicit LearnRedoAction(IRRemotes *parent) : parent_(parent) {}
  void play(const Ts &...x) override {
    if (this->parent_ != nullptr)
      this->parent_->learn_redo();
  }

 protected:
  IRRemotes *parent_;
};

template<typename... Ts> class LearnCancelAction : public Action<Ts...> {
 public:
  explicit LearnCancelAction(IRRemotes *parent) : parent_(parent) {}
  void play(const Ts &...x) override {
    if (this->parent_ != nullptr)
      this->parent_->cancel_learn();
  }

 protected:
  IRRemotes *parent_;
};

template<typename... Ts> class LearnSaveAction : public Action<Ts...> {
 public:
  explicit LearnSaveAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(bool, in_use)
  void play(const Ts &...x) override {
    if (this->parent_ != nullptr)
      this->parent_->save_learn(this->in_use_.value(x...));
  }

 protected:
  IRRemotes *parent_;
};

template<typename... Ts> class KeyLearnedCondition : public Condition<Ts...> {
 public:
  explicit KeyLearnedCondition(IRRemotes *parent) : parent_(parent) {}
  bool check(const Ts &...x) override { return this->parent_ != nullptr && this->parent_->key_learned(); }

 protected:
  IRRemotes *parent_;
};

template<typename... Ts> class DetectingCondition : public Condition<Ts...> {
 public:
  explicit DetectingCondition(IRRemotes *parent) : parent_(parent) {}
  bool check(const Ts &...x) override {
    return this->parent_ != nullptr && this->parent_->learn_state() == LearnState::DETECTING;
  }

 protected:
  IRRemotes *parent_;
};

enum class PageList : uint8_t { REMOTES, BUTTONS, RECEIVERS, TRANSMITTERS };

template<typename... Ts> class PageAction : public Action<Ts...> {
 public:
  PageAction(IRRemotes *parent, PageList list, int size) : parent_(parent), list_(list), size_(size) {}
  TEMPLATABLE_VALUE(int, remote)
  TEMPLATABLE_VALUE(int, offset)
  TEMPLATABLE_VALUE(int, step)
  Trigger<int, int, int, int, bool, bool, bool, bool> *get_read_trigger() { return &this->read_trigger_; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    int total = 0;
    switch (this->list_) {
      case PageList::REMOTES:
        total = static_cast<int>(this->parent_->remote_count());
        break;
      case PageList::BUTTONS: {
        const int which = this->remote_.has_value() ? this->remote_.value(x...) : -1;
        const Remote *remote = which >= 0 ? this->parent_->remote(static_cast<size_t>(which)) : nullptr;
        total = remote != nullptr ? static_cast<int>(remote->buttons.size()) : 0;
        break;
      }
      case PageList::RECEIVERS:
        total = static_cast<int>(this->parent_->receiver_count());
        break;
      case PageList::TRANSMITTERS:
        total = static_cast<int>(this->parent_->transmitter_count());
        break;
    }
    int offset = this->offset_.value(x...) + (this->step_.has_value() ? this->step_.value(x...) : 0);
    if (offset < 0 || offset >= total)
      offset = 0;
    const int last = std::min(offset + this->size_, total);
    this->read_trigger_.trigger(offset, total == 0 ? 0 : offset + 1, last, total, total != 0, total <= this->size_,
                                offset == 0, last >= total);
  }

 protected:
  IRRemotes *parent_;
  PageList list_;
  int size_;
  Trigger<int, int, int, int, bool, bool, bool, bool> read_trigger_;
};

template<typename... Ts> class ReadKeyAction : public Action<Ts...> {
 public:
  explicit ReadKeyAction(IRRemotes *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, index)
  Trigger<> *get_current_trigger() { return &this->current_trigger_; }
  Trigger<> *get_learned_trigger() { return &this->learned_trigger_; }
  Trigger<> *get_skipped_trigger() { return &this->skipped_trigger_; }
  Trigger<> *get_open_trigger() { return &this->open_trigger_; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const int index = this->index_.value(x...);
    if (index < 0 || index >= KEY_COUNT)
      return;
    const uint32_t bit = 1u << index;
    if (this->parent_->current_key() == index) {
      this->current_trigger_.trigger();
    } else if ((this->parent_->learned_keys() & bit) != 0) {
      this->learned_trigger_.trigger();
    } else if ((this->parent_->skipped_keys() & bit) != 0) {
      this->skipped_trigger_.trigger();
    } else {
      this->open_trigger_.trigger();
    }
  }

 protected:
  IRRemotes *parent_;
  Trigger<> current_trigger_;
  Trigger<> learned_trigger_;
  Trigger<> skipped_trigger_;
  Trigger<> open_trigger_;
};

}

#endif
