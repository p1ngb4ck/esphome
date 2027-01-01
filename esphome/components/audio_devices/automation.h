#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>

#include "audio_devices.h"
#include "esphome/core/automation.h"
#include "esphome/core/defines.h"

#ifdef USE_MICROPHONE
#include "esphome/components/microphone/microphone.h"
#endif

namespace esphome::audio_devices {

using VolumeKeys = std::array<uint32_t, 8>;
using VolumeValues = std::array<float, 8>;

class DevicesTrigger : public Trigger<> {
 public:
  explicit DevicesTrigger(AudioDevices *parent) {
    parent->add_on_devices_callback([this]() { this->trigger(); });
  }
};

class UseTrigger : public Trigger<> {
 public:
  explicit UseTrigger(AudioDevices *parent) {
    parent->add_on_use_callback([this]() { this->trigger(); });
  }
};

class VolumeTrigger : public Trigger<uint32_t> {
 public:
  explicit VolumeTrigger(AudioDevices *parent) {
    parent->add_on_volume_callback([this](uint32_t key) { this->trigger(key); });
  }
};

class MuteTrigger : public Trigger<bool> {
 public:
  explicit MuteTrigger(AudioDevices *parent) {
    parent->add_on_mute_callback([this](bool muted) { this->trigger(muted); });
  }
};

inline float level_dbfs(int value) {
  return value <= 0 ? -120.0f : 20.0f * std::log10(static_cast<float>(value) / 32768.0f);
}

class MicLevelTrigger : public Trigger<float, float, int> {
 public:
  explicit MicLevelTrigger(AudioDevices *parent) {
    parent->add_on_mic_level_callback([this](uint16_t peak, uint16_t rms) {
      const float peak_db = level_dbfs(peak);
      const int level = static_cast<int>(std::max(0.0f, peak_db + static_cast<float>(this->range_)));
      this->trigger(peak_db, level_dbfs(rms), level);
    });
  }
  void set_range(int range) { this->range_ = range; }

 protected:
  int range_{60};
};

template<typename... Ts> class MeterStartAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(int, index)

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const int index = this->index_.value(x...);
    if (index < 0) {
      this->parent_->meter_stop();
      return;
    }
    this->parent_->meter_start(static_cast<size_t>(index));
  }
};

template<typename... Ts> class MeterStopAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  void play(const Ts &...x) override {
    if (this->parent_ != nullptr)
      this->parent_->meter_stop();
  }
};

template<typename... Ts> class MeterRunningCondition : public Condition<Ts...>, public Parented<AudioDevices> {
 public:
  bool check(const Ts &...x) override { return this->parent_ != nullptr && this->parent_->meter_running(); }
};

template<typename... Ts> class IsMutedCondition : public Condition<Ts...>, public Parented<AudioDevices> {
 public:
  bool check(const Ts &...x) override { return this->parent_ != nullptr && this->parent_->muted(); }
};

template<typename... Ts> class IsPlayingCondition : public Condition<Ts...>, public Parented<AudioDevices> {
 public:
  bool check(const Ts &...x) override { return this->parent_ != nullptr && this->parent_->any_output_running(); }
};

class FlagTriggers {
 public:
  Trigger<> *get_yes_trigger() { return &this->yes_; }
  Trigger<> *get_no_trigger() { return &this->no_; }
  void fire(bool flag) {
    if (flag)
      this->yes_.trigger();
    else
      this->no_.trigger();
  }

 protected:
  Trigger<> yes_;
  Trigger<> no_;
};

template<typename... Ts> class OutputInfoAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(std::string, output)
  TEMPLATABLE_VALUE(bool, shown)
  TEMPLATABLE_VALUE(std::string, detail)
  TEMPLATABLE_VALUE(int, latency_ms)

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    this->parent_->set_output_info(this->output_.value(x...), this->shown_.has_value() ? this->shown_.value(x...) : true,
                                   this->detail_.has_value() ? this->detail_.value(x...) : std::string(),
                                   this->latency_ms_.has_value() ? this->latency_ms_.value(x...) : 0);
  }
};

template<typename... Ts> class OutputInfoClearAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(std::string, output)

  void play(const Ts &...x) override {
    if (this->parent_ != nullptr)
      this->parent_->clear_output_info(this->output_.value(x...));
  }
};

class DetailTrigger {
 public:
  Trigger<std::string, std::string> *get_detail_trigger() { return &this->detail_; }
  void fire(const AudioDevices *reg, const char *name) {
    const AudioDevices::OutputInfo *const info = reg == nullptr ? nullptr : reg->output_info(name);
    if (info != nullptr && !info->detail.empty())
      this->detail_.trigger(std::string(name), info->detail);
  }

 protected:
  Trigger<std::string, std::string> detail_;
};

template<typename... Ts> class OutputReadAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(int, index)
  void set_scale(float scale) { this->scale_ = scale; }
  Trigger<std::string, int> *get_read_trigger() { return &this->read_; }
  Trigger<> *get_none_trigger() { return &this->none_; }
  Trigger<> *get_playing_trigger() { return this->playing_.get_yes_trigger(); }
  Trigger<> *get_idle_trigger() { return this->playing_.get_no_trigger(); }
  Trigger<std::string, std::string> *get_detail_trigger() { return this->detail_.get_detail_trigger(); }

  void play(const Ts &...x) override {
    AudioDevices *const reg = this->parent_;
    const int index = this->index_.value(x...);
    OutputDevice *const device = reg == nullptr || index < 0 || static_cast<size_t>(index) >= reg->output_count()
                                     ? nullptr
                                     : reg->output_at(static_cast<size_t>(index));
    if (device == nullptr || this->scale_ <= 0.0f || !reg->output_shown(device->device_name())) {
      this->none_.trigger();
      return;
    }
    const uint32_t key = device->device_key();
    const float volume = std::min(1.0f, reg->volume(key) / this->scale_);
    this->read_.trigger(std::string(device->device_name()), static_cast<int>(volume * 100.0f + 0.5f));
    this->detail_.fire(reg, device->device_name());
    this->playing_.fire(reg->output_playing(key));
  }

 protected:
  float scale_{1.0f};
  Trigger<std::string, int> read_;
  Trigger<> none_;
  FlagTriggers playing_;
  DetailTrigger detail_;
};

template<typename... Ts> class OutputVolumeSetAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, volume)
  void set_scale(float scale) { this->scale_ = scale; }

  void play(const Ts &...x) override {
    AudioDevices *const reg = this->parent_;
    const int index = this->index_.value(x...);
    if (reg == nullptr || index < 0 || static_cast<size_t>(index) >= reg->output_count() || this->scale_ <= 0.0f)
      return;
    OutputDevice *const device = reg->output_at(static_cast<size_t>(index));
    if (device == nullptr)
      return;
    const int volume = std::max(0, std::min(100, this->volume_.value(x...)));
    reg->set_volume(device->device_key(), volume / 100.0f * this->scale_);
  }

 protected:
  float scale_{1.0f};
};

template<typename... Ts> class UserReadAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(int, user)
  Trigger<std::string, int> *get_read_trigger() { return &this->read_; }
  Trigger<> *get_none_trigger() { return &this->none_; }

  void play(const Ts &...x) override {
    const int index = this->user_.value(x...);
    OutputUser *const user =
        this->parent_ == nullptr || index < 0 ? nullptr : this->parent_->titled_user_at(static_cast<size_t>(index));
    if (user == nullptr) {
      this->none_.trigger();
      return;
    }
    this->read_.trigger(std::string(user->user_title()), static_cast<int>(user->user_output_count()));
  }

 protected:
  Trigger<std::string, int> read_;
  Trigger<> none_;
};

template<typename... Ts> class UserOutputReadAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(int, user)
  TEMPLATABLE_VALUE(int, output)
  Trigger<std::string> *get_read_trigger() { return &this->read_; }
  Trigger<> *get_none_trigger() { return &this->none_; }
  Trigger<> *get_active_trigger() { return this->active_.get_yes_trigger(); }
  Trigger<> *get_inactive_trigger() { return this->active_.get_no_trigger(); }
  Trigger<std::string, std::string> *get_detail_trigger() { return this->detail_.get_detail_trigger(); }

  void play(const Ts &...x) override {
    const int index = this->user_.value(x...);
    const int output = this->output_.value(x...);
    OutputUser *const user =
        this->parent_ == nullptr || index < 0 ? nullptr : this->parent_->titled_user_at(static_cast<size_t>(index));
    const char *const name = user == nullptr || output < 0 || static_cast<size_t>(output) >= user->user_output_count()
                                 ? nullptr
                                 : user->user_output_name(static_cast<size_t>(output));
    if (user == nullptr || output < 0 || static_cast<size_t>(output) >= user->user_output_count() ||
        !this->parent_->output_shown(name)) {
      this->none_.trigger();
      return;
    }
    this->read_.trigger(std::string(name == nullptr ? "" : name));
    this->detail_.fire(this->parent_, name);
    this->active_.fire(user->user_active_output() == static_cast<size_t>(output));
  }

 protected:
  Trigger<std::string> read_;
  Trigger<> none_;
  FlagTriggers active_;
  DetailTrigger detail_;
};

template<typename... Ts> class UserOutputSelectAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(int, user)
  TEMPLATABLE_VALUE(int, output)

  void play(const Ts &...x) override {
    const int index = this->user_.value(x...);
    const int output = this->output_.value(x...);
    OutputUser *const user =
        this->parent_ == nullptr || index < 0 ? nullptr : this->parent_->titled_user_at(static_cast<size_t>(index));
    if (user == nullptr || output < 0 || static_cast<size_t>(output) >= user->user_output_count())
      return;
    user->user_select_output(static_cast<size_t>(output));
  }
};

template<typename... Ts> class VolumeReadAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  void set_scale(float scale) { this->scale_ = scale; }
  Trigger<int> *get_read_trigger() { return &this->read_; }
  Trigger<> *get_none_trigger() { return &this->none_; }

  void play(const Ts &...x) override {
    AudioDevices *const reg = this->parent_;
    if (reg == nullptr || this->scale_ <= 0.0f) {
      this->none_.trigger();
      return;
    }
    const float volume = std::min(1.0f, reg->volume(reg->current_key()) / this->scale_);
    this->read_.trigger(static_cast<int>(volume * 100.0f + 0.5f));
  }

 protected:
  float scale_{1.0f};
  Trigger<int> read_;
  Trigger<> none_;
};

enum VolumeChange : uint8_t {
  VOLUME_STEP = 0,
  VOLUME_SET = 1,
  VOLUME_MUTE_TOGGLE = 2,
};

template<typename... Ts> class VolumeChangeAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(int, amount)
  void set_mode(VolumeChange mode) { this->mode_ = mode; }
  void set_scale(float scale) { this->scale_ = scale; }

  void play(const Ts &...x) override {
    AudioDevices *const reg = this->parent_;
    if (reg == nullptr || this->scale_ <= 0.0f)
      return;
    const uint32_t key = reg->current_key();
    if (key == 0)
      return;
    if (this->mode_ == VOLUME_MUTE_TOGGLE) {
      if (reg->muted())
        reg->unmute(key, true);
      else
        reg->mute(key);
      return;
    }
    const float now = std::min(1.0f, reg->volume(key) / this->scale_);
    const int amount = this->amount_.has_value() ? this->amount_.value(x...) : 0;
    float target = this->mode_ == VOLUME_SET ? amount / 100.0f : now + amount / 100.0f;
    target = std::max(0.0f, std::min(1.0f, target));
    reg->unmute(key, false);
    reg->set_volume(key, target * this->scale_);
  }

 protected:
  VolumeChange mode_{VOLUME_STEP};
  float scale_{1.0f};
};

template<typename... Ts> class CurrentUserReadAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  Trigger<std::string, int> *get_read_trigger() { return &this->read_; }
  Trigger<> *get_none_trigger() { return &this->none_; }
  Trigger<> *get_several_trigger() { return this->several_.get_yes_trigger(); }
  Trigger<> *get_single_trigger() { return this->several_.get_no_trigger(); }

  void play(const Ts &...x) override {
    OutputUser *const user = this->parent_ == nullptr ? nullptr : this->parent_->current_user();
    if (user == nullptr) {
      this->none_.trigger();
      return;
    }
    const size_t outputs = this->parent_->shown_output_count(user);
    this->read_.trigger(std::string(user->user_title()), static_cast<int>(outputs));
    this->several_.fire(outputs > 1);
  }

 protected:
  Trigger<std::string, int> read_;
  Trigger<> none_;
  FlagTriggers several_;
};

template<typename... Ts> class CurrentOutputReadAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(int, index)
  Trigger<std::string> *get_read_trigger() { return &this->read_; }
  Trigger<> *get_none_trigger() { return &this->none_; }
  Trigger<> *get_bluetooth_trigger() { return &this->bluetooth_; }
  Trigger<> *get_usb_trigger() { return &this->usb_; }
  Trigger<> *get_other_trigger() { return &this->other_; }
  Trigger<> *get_active_trigger() { return this->active_.get_yes_trigger(); }
  Trigger<> *get_inactive_trigger() { return this->active_.get_no_trigger(); }
  Trigger<std::string, std::string> *get_detail_trigger() { return this->detail_.get_detail_trigger(); }

  void play(const Ts &...x) override {
    OutputUser *const user = this->parent_ == nullptr ? nullptr : this->parent_->current_user();
    if (user == nullptr) {
      this->none_.trigger();
      return;
    }
    const size_t active = user->user_active_output();
    const int index = this->index_.has_value() ? this->index_.value(x...) : static_cast<int>(active);
    if (index < 0 || static_cast<size_t>(index) >= user->user_output_count()) {
      this->none_.trigger();
      return;
    }
    const char *name = user->user_output_name(static_cast<size_t>(index));
    if (name == nullptr)
      name = "";
    if (!this->parent_->output_shown(name)) {
      this->none_.trigger();
      return;
    }
    this->read_.trigger(std::string(name));
    if (strcmp(name, "Bluetooth") == 0)
      this->bluetooth_.trigger();
    else if (strncmp(name, "USB", 3) == 0)
      this->usb_.trigger();
    else
      this->other_.trigger();
    this->detail_.fire(this->parent_, name);
    this->active_.fire(active == static_cast<size_t>(index));
  }

 protected:
  Trigger<std::string> read_;
  Trigger<> none_;
  Trigger<> bluetooth_;
  Trigger<> usb_;
  Trigger<> other_;
  FlagTriggers active_;
  DetailTrigger detail_;
};

template<typename... Ts> class CurrentOutputSelectAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(int, index)

  void play(const Ts &...x) override {
    OutputUser *const user = this->parent_ == nullptr ? nullptr : this->parent_->current_user();
    const int index = this->index_.value(x...);
    if (user == nullptr || index < 0 || static_cast<size_t>(index) >= user->user_output_count())
      return;
    user->user_select_output(static_cast<size_t>(index));
  }
};

template<typename... Ts> class VolumeRestoreAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(VolumeKeys, keys)
  TEMPLATABLE_VALUE(VolumeValues, volumes)
  void set_scale(float scale) { this->scale_ = scale; }

  void play(const Ts &...x) override {
    AudioDevices *const reg = this->parent_;
    if (reg == nullptr || this->scale_ <= 0.0f)
      return;
    const VolumeKeys keys = this->keys_.value(x...);
    const VolumeValues volumes = this->volumes_.value(x...);
    for (size_t i = 0; i < keys.size() && i < volumes.size(); i++) {
      if (keys[i] != 0 && volumes[i] >= 0.0f && !reg->volume_stored(keys[i]))
        reg->store_volume(keys[i], volumes[i] * this->scale_);
    }
  }

 protected:
  float scale_{1.0f};
};

template<typename... Ts> class LevelReadAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(int, peak)
  TEMPLATABLE_VALUE(int, rms)
  void set_range(int range) { this->range_ = range; }
  Trigger<float, float, int> *get_read_trigger() { return &this->read_; }

  void play(const Ts &...x) override {
    const float peak = level_dbfs(this->peak_.value(x...));
    const float rms = level_dbfs(this->rms_.value(x...));
    this->read_.trigger(peak, rms, static_cast<int>(std::max(0.0f, peak + static_cast<float>(this->range_))));
  }

 protected:
  int range_{60};
  Trigger<float, float, int> read_;
};

template<typename... Ts> class InputReadAction : public Action<Ts...>, public Parented<AudioDevices> {
 public:
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, selected)
  Trigger<std::string, int, microphone::Microphone *> *get_read_trigger() { return &this->read_; }
  Trigger<> *get_none_trigger() { return &this->none_; }
  Trigger<> *get_i2s_trigger() { return &this->i2s_; }
  Trigger<> *get_usb_trigger() { return &this->usb_; }
  Trigger<> *get_other_trigger() { return &this->other_; }
  Trigger<> *get_selected_trigger() { return this->selected_flag_.get_yes_trigger(); }
  Trigger<> *get_unselected_trigger() { return this->selected_flag_.get_no_trigger(); }

  void play(const Ts &...x) override {
    AudioDevices *const reg = this->parent_;
    const int index = this->index_.value(x...);
    InputDevice *const device = reg == nullptr || index < 0 || static_cast<size_t>(index) >= reg->input_count()
                                    ? nullptr
                                    : reg->input_at(static_cast<size_t>(index));
    if (device == nullptr) {
      this->none_.trigger();
      return;
    }
    microphone::Microphone *const source = device->device_microphone();
    int khz = 0;
#ifdef USE_MICROPHONE
    if (source != nullptr)
      khz = static_cast<int>(source->get_audio_stream_info().get_sample_rate() / 1000);
#endif
    this->read_.trigger(std::string(device->device_name()), khz, source);
    const DeviceType type = device->device_type();
    if (type == DEVICE_I2S)
      this->i2s_.trigger();
    else if (type == DEVICE_USB)
      this->usb_.trigger();
    else
      this->other_.trigger();
    if (this->selected_.has_value())
      this->selected_flag_.fire(this->selected_.value(x...) == index);
  }

 protected:
  Trigger<std::string, int, microphone::Microphone *> read_;
  Trigger<> none_;
  Trigger<> i2s_;
  Trigger<> usb_;
  Trigger<> other_;
  FlagTriggers selected_flag_;
};

}
