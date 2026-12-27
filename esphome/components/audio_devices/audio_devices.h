#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "esphome/components/audio/audio_device_users.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

namespace esphome {

namespace speaker {
class Speaker;
}
namespace microphone {
class Microphone;
struct AudioCapture;
}
namespace mixer_speaker {
class MixerSpeaker;
class SourceSpeaker;
}
namespace package_manager {
class PackageManager;
}

namespace audio_devices {

class AudioDevices : public Component {
 public:
  ~AudioDevices();
  void setup() override;
  void loop() override;
  bool teardown() override;
  float get_setup_priority() const override { return setup_priority::BUS; }

  void add_output(OutputDevice *device);
  void remove_output(OutputDevice *device);
  void set_output_available(OutputDevice *device, bool available);
  void add_input(InputDevice *device);
  void remove_input(InputDevice *device);
  void set_input_available(InputDevice *device, bool available);
  void set_input_gain(InputDevice *device, int32_t gain);

  void add_output_user(OutputUser *user);
  void remove_output_user(OutputUser *user);
  void add_input_user(InputUser *user);
  void remove_input_user(InputUser *user);

  size_t output_user_count() const { return this->output_users_.size(); }
  OutputUser *output_user_at(size_t index) const { return this->output_users_[index]; }
  size_t output_count() const { return this->outputs_.size(); }
  OutputDevice *output_at(size_t index) const { return this->outputs_[index].device; }
  OutputDevice *output_by_key(uint32_t key) const;
  size_t input_count() const { return this->inputs_.size(); }
  InputDevice *input_at(size_t index) const { return this->inputs_[index]; }
  OutputUser *titled_user_at(size_t index) const {
    size_t titled = 0;
    for (OutputUser *user : this->output_users_) {
      if (user == nullptr || user->user_title() == nullptr)
        continue;
      if (titled++ == index)
        return user;
    }
    return nullptr;
  }
  bool output_playing(uint32_t key) const {
    for (OutputUser *user : this->output_users_) {
      if (user != nullptr && user->output_running() && user->output_active_key() == key)
        return true;
    }
    return false;
  }
  bool any_output_running() const {
    for (OutputUser *user : this->output_users_) {
      if (user != nullptr && user->output_running())
        return true;
    }
    return false;
  }
  OutputUser *current_user() const {
    for (OutputUser *user : this->output_users_) {
      if (user != nullptr && user->user_title() != nullptr && user->output_running())
        return user;
    }
    for (OutputUser *user : this->output_users_) {
      if (user != nullptr && user->user_title() != nullptr && user->user_output_count() > 0)
        return user;
    }
    return nullptr;
  }
  uint32_t current_key() const {
    OutputUser *const user = this->current_user();
    return user == nullptr ? 0 : user->user_output_key(user->user_active_output());
  }
  bool muted() const { return this->muted_; }
  void mute(uint32_t key) {
    if (key == 0 || this->muted_)
      return;
    this->unmute_volume_ = this->volume(key);
    this->muted_ = true;
    this->set_volume(key, 0.0f);
    this->mute_callbacks_.call(true);
  }
  void unmute(uint32_t key, bool restore) {
    if (!this->muted_)
      return;
    this->muted_ = false;
    this->mute_callbacks_.call(false);
    if (restore && key != 0)
      this->set_volume(key, this->unmute_volume_);
  }
  struct OutputInfo {
    std::string name;
    std::string detail;
    int32_t latency_ms{0};
    bool shown{true};
  };
  const OutputInfo *output_info(const char *name) const {
    if (name == nullptr)
      return nullptr;
    for (const OutputInfo &info : this->output_infos_) {
      if (info.name == name)
        return &info;
    }
    return nullptr;
  }
  bool output_shown(const char *name) const {
    const OutputInfo *const info = this->output_info(name);
    return info == nullptr || info->shown;
  }
  int32_t output_latency(const char *name) const {
    const OutputInfo *const info = this->output_info(name);
    return info == nullptr ? 0 : info->latency_ms;
  }
  void set_output_info(const std::string &name, bool shown, const std::string &detail, int32_t latency_ms) {
    if (name.empty())
      return;
    for (OutputInfo &info : this->output_infos_) {
      if (info.name != name)
        continue;
      if (info.shown == shown && info.detail == detail && info.latency_ms == latency_ms)
        return;
      const bool visible = info.shown != shown || info.detail != detail;
      info.shown = shown;
      info.detail = detail;
      info.latency_ms = latency_ms;
      if (visible)
        this->use_callbacks_.call();
      return;
    }
    this->output_infos_.push_back(OutputInfo{name, detail, latency_ms, shown});
    this->use_callbacks_.call();
  }
  void clear_output_info(const std::string &name) {
    for (auto it = this->output_infos_.begin(); it != this->output_infos_.end(); ++it) {
      if (it->name != name)
        continue;
      const bool visible = !it->shown || !it->detail.empty();
      this->output_infos_.erase(it);
      if (visible)
        this->use_callbacks_.call();
      return;
    }
  }
  size_t shown_output_count(const OutputUser *user) const {
    if (user == nullptr)
      return 0;
    size_t shown = 0;
    for (size_t i = 0; i < user->user_output_count(); i++) {
      if (this->output_shown(user->user_output_name(i)))
        shown++;
    }
    return shown;
  }
  bool has_type(DeviceType type) const;
  void add_type(DeviceType type);
  void remove_type(DeviceType type);
  bool type_installed(DeviceType type) const { return type < DEVICE_TYPES && this->installed_types_[type] != 0; }

  void set_package_manager(package_manager::PackageManager *package_manager) {
    this->package_manager_ = package_manager;
  }
  void boot_wait_begin();
  void boot_wait_end();
  bool boot_phase() const { return this->boot_waits_ != 0; }

  bool autoswitch() const { return this->options_.autoswitch; }
  void set_autoswitch(bool enabled);
  bool bluetooth_autoswitch() const { return this->options_.bluetooth_autoswitch; }
  void set_bluetooth_autoswitch(bool enabled);
  DeviceType priority_at(uint8_t place) const { return static_cast<DeviceType>(this->options_.priority[place]); }
  void set_priority(DeviceType first, DeviceType second, DeviceType third);
  uint8_t rank(DeviceType type) const;
  bool takes_appeared(DeviceType appeared, DeviceType in_use, bool on_stored_choice) const;

  float volume(uint32_t key) const;
  void set_volume(uint32_t key, float volume);
  bool volume_stored(uint32_t key);
  void store_volume(uint32_t key, float volume);
  void set_default_volume(float default_volume) { this->default_volume_ = default_volume; }
  float start_volume(uint32_t key, float device_default = -1.0f);

  bool output_in_use(uint32_t key, const OutputUser *asker) const;
  void use_changed() { this->use_callbacks_.call(); }
  bool output_held(speaker::Speaker *speaker) const;
  bool output_busy(const OutputDevice *device) const;
  void forget_speaker(speaker::Speaker *speaker);
  void forget_microphone(microphone::Microphone *microphone);

  void meter_start(size_t index);
  void meter_stop() { this->meter_source_.store(nullptr, std::memory_order_release); }
  bool meter_running() const { return this->meter_source_.load(std::memory_order_acquire) != nullptr; }
  uint16_t meter_peak() const { return this->meter_peak_.load(std::memory_order_relaxed); }
  uint16_t meter_rms() const { return this->meter_rms_.load(std::memory_order_relaxed); }
  template<typename F> void add_on_mic_level_callback(F &&callback) {
    this->mic_level_callbacks_.add(std::forward<F>(callback));
  }

  template<typename F> void add_on_devices_callback(F &&callback) {
    this->devices_callbacks_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_options_callback(F &&callback) {
    this->options_callbacks_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_volume_callback(F &&callback) {
    this->volume_callbacks_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_use_callback(F &&callback) { this->use_callbacks_.add(std::forward<F>(callback)); }
  template<typename F> void add_on_settled_callback(F &&callback) {
    this->settled_callbacks_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_mute_callback(F &&callback) { this->mute_callbacks_.add(std::forward<F>(callback)); }

 protected:
  struct Input {
    OutputUser *user;
    speaker::Speaker *speaker;
    bool pending{false};
  };
  struct Output {
    OutputDevice *device;
    mixer_speaker::MixerSpeaker *mixer;
    std::vector<Input> inputs;
    float volume;
    bool available;
    bool volume_set{false};
  };
  struct Retired {
    const OutputDevice *device;
    mixer_speaker::MixerSpeaker *mixer;
    mixer_speaker::SourceSpeaker *input;
    OutputUser *user;
  };
  struct VolumePref {
    uint32_t key;
    ESPPreferenceObject pref;
  };
  struct Options {
    uint8_t autoswitch : 1;
    uint8_t bluetooth_autoswitch : 1;
    uint8_t priority[3];
  };
  struct MeterSource {
    std::atomic<microphone::Microphone *> microphone{nullptr};
    std::atomic<bool> restart{false};
    uint32_t frames{0};
    uint32_t peak{0};
    uint64_t squares{0};
  };

  void meter_take_(MeterSource *source, microphone::Microphone *microphone, const microphone::AudioCapture &capture);
  void meter_publish_();

  static void undo_output_(void *self, void *device, void *unused);
  static void undo_input_(void *self, void *device, void *unused);
  static void undo_output_user_(void *self, void *user, void *unused);
  static void undo_input_user_(void *self, void *user, void *unused);
  static void undo_type_(void *self, void *type, void *unused);
  Output *find_output_(const OutputDevice *device);
  void join_(Output &output, OutputUser *user);
  void part_(Output &output, OutputUser *user);
  void load_options_();
  void save_options_();
  void load_volume_(Output &output);
  static void volume_hook_(void *self, mixer_speaker::MixerSpeaker *mixer, float volume);
  void store_volume_(Output &output, float volume);
  ESPPreferenceObject *volume_pref_(uint32_t key);
  mixer_speaker::MixerSpeaker *make_mixer_(OutputDevice *device, speaker::Speaker *speaker);
  mixer_speaker::SourceSpeaker *make_input_(Output &output);
  void retire_input_(const OutputDevice *device, mixer_speaker::MixerSpeaker *mixer, speaker::Speaker *speaker,
                     OutputUser *user);
  void leave_(Output &output, const Input &input, bool user_stays);
  void settle_pending_(Output &output);
  bool boot_load_done_() const;
  bool drive_();
  void reap_();

  std::vector<Retired> retired_;
  std::vector<VolumePref> volume_prefs_;
  bool own_boot_wait_{false};
  bool tearing_down_{false};

  std::vector<Output> outputs_;
  std::vector<InputDevice *> inputs_;
  std::vector<OutputUser *> output_users_;
  std::vector<InputUser *> input_users_;
  std::vector<OutputInfo> output_infos_;
  CallbackManager<void()> devices_callbacks_;
  CallbackManager<void()> options_callbacks_;
  CallbackManager<void(uint32_t)> volume_callbacks_;
  CallbackManager<void()> use_callbacks_;
  CallbackManager<void()> settled_callbacks_;
  CallbackManager<void(bool)> mute_callbacks_;
  CallbackManager<void(uint16_t, uint16_t)> mic_level_callbacks_;
  std::vector<MeterSource *, RAMAllocator<MeterSource *>> meter_sources_{
      RAMAllocator<MeterSource *>(RAMAllocator<MeterSource *>::ALLOC_EXTERNAL)};
  std::atomic<MeterSource *> meter_source_{nullptr};
  std::atomic<uint16_t> meter_peak_{0};
  std::atomic<uint16_t> meter_rms_{0};
  std::atomic<bool> meter_fresh_{false};
  bool muted_{false};
  float unmute_volume_{0.0f};
  ESPPreferenceObject options_pref_;
  Options options_{1, 1, {DEVICE_USB, DEVICE_I2S, DEVICE_BLUETOOTH}};
  uint8_t boot_waits_{0};
  package_manager::PackageManager *package_manager_{nullptr};
  float default_volume_{-1.0f};
  uint8_t installed_types_[DEVICE_TYPES]{};
};

extern AudioDevices *global_audio_devices;

}
}
