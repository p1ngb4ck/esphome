#include "audio_devices.h"

#ifdef USE_ESP32

#include "esphome/components/mixer/speaker/mixer_speaker.h"
#include "esphome/components/speaker/speaker.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)
#include "esphome/components/package_manager/package_manager.h"
#endif
#ifdef USE_MICROPHONE
#include "esphome/components/microphone/microphone.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace esphome {
namespace audio_devices {

static const char *const TAG = "audio_devices";

static const uint32_t INPUT_BUFFER_DURATION_MS = 100;
static const uint8_t PRIORITY_PLACES = 3;

AudioDevices *global_audio_devices = nullptr;

static bool drive_component(Component *component) {
  component->enable_pending_loop();
  component->call();
  return !component->is_idle() && !component->is_failed();
}

static void destroy_input(mixer_speaker::SourceSpeaker *input) {
  input->status_clear_error();
  input->status_clear_warning();
  App.scheduler.cancel_component(input);
  input->~SourceSpeaker();
  RAMAllocator<mixer_speaker::SourceSpeaker>(RAMAllocator<mixer_speaker::SourceSpeaker>::ALLOC_EXTERNAL)
      .deallocate(input, 1);
}

static void destroy_mixer(mixer_speaker::MixerSpeaker *mixer) {
  mixer->status_clear_error();
  mixer->status_clear_warning();
  App.scheduler.cancel_component(mixer);
  mixer->~MixerSpeaker();
  RAMAllocator<mixer_speaker::MixerSpeaker>(RAMAllocator<mixer_speaker::MixerSpeaker>::ALLOC_EXTERNAL)
      .deallocate(mixer, 1);
}

AudioDevices::~AudioDevices() {
  note_registration_target_gone(this);
  this->meter_stop();
  RAMAllocator<MeterSource> allocator(RAMAllocator<MeterSource>::ALLOC_EXTERNAL);
  for (MeterSource *source : this->meter_sources_) {
    source->~MeterSource();
    allocator.deallocate(source, 1);
  }
  this->meter_sources_.clear();
  this->reap_();
  if (global_audio_devices == this)
    global_audio_devices = nullptr;
}

void AudioDevices::setup() {
  global_audio_devices = this;
  this->load_options_();
  this->own_boot_wait_ = true;
  this->boot_wait_begin();
#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)
  if (this->package_manager_ != nullptr && !this->package_manager_->boot_settled()) {
    this->package_manager_->add_on_change_callback([this]() {
      if (this->own_boot_wait_)
        this->enable_loop();
    });
  }
#endif
}

bool AudioDevices::boot_load_done_() const {
#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)
  if (this->package_manager_ != nullptr)
    return this->package_manager_->boot_settled();
#endif
  return true;
}

void AudioDevices::loop() {
  this->meter_publish_();
  const bool setup_complete = App.is_setup_complete();
  if (this->own_boot_wait_ && setup_complete && this->boot_load_done_()) {
    this->own_boot_wait_ = false;
    this->boot_wait_end();
  }
  const bool busy = this->drive_();
  if (!busy && (!this->own_boot_wait_ || setup_complete))
    this->disable_loop();
}

bool AudioDevices::teardown() {
  if (!this->tearing_down_) {
    this->tearing_down_ = true;
    this->meter_stop();
    for (size_t i = 0; i < this->outputs_.size(); i++) {
      std::vector<Input> inputs;
      inputs.swap(this->outputs_[i].inputs);
      OutputDevice *device = this->outputs_[i].device;
      mixer_speaker::MixerSpeaker *mixer = this->outputs_[i].mixer;
      this->outputs_[i].mixer = nullptr;
      for (const Input &input : inputs) {
        if (!input.pending)
          input.user->output_removed(device, input.speaker);
        if (mixer != nullptr) {
          this->retire_input_(device, mixer, input.speaker, input.pending ? nullptr : input.user);
        } else {
          device->close_output(input.user, input.speaker);
        }
      }
      if (mixer != nullptr)
        this->retired_.push_back({device, mixer, nullptr, nullptr});
    }
  }
  this->drive_();
  return this->retired_.empty();
}

AudioDevices::Output *AudioDevices::find_output_(const OutputDevice *device) {
  for (Output &output : this->outputs_) {
    if (output.device == device)
      return &output;
  }
  return nullptr;
}

OutputDevice *AudioDevices::output_by_key(uint32_t key) const {
  for (const Output &output : this->outputs_) {
    if (output.device->device_key() == key)
      return output.device;
  }
  return nullptr;
}

bool AudioDevices::has_type(DeviceType type) const {
  for (const Output &output : this->outputs_) {
    if (output.device->device_type() == type)
      return true;
  }
  for (InputDevice *input : this->inputs_) {
    if (input->device_type() == type)
      return true;
  }
  return false;
}

mixer_speaker::MixerSpeaker *AudioDevices::make_mixer_(OutputDevice *device, speaker::Speaker *speaker) {
  RAMAllocator<mixer_speaker::MixerSpeaker> allocator(RAMAllocator<mixer_speaker::MixerSpeaker>::ALLOC_EXTERNAL);
  mixer_speaker::MixerSpeaker *memory = allocator.allocate(1);
  if (memory == nullptr) {
    ESP_LOGE(TAG, "No PSRAM for the mixer of %s", device->device_name());
    return nullptr;
  }
  mixer_speaker::MixerSpeaker *mixer = ::new (memory) mixer_speaker::MixerSpeaker();
  const OutputFormat format = device->device_format();
  mixer->set_output_speaker(speaker);
  mixer->set_output_bits_per_sample(format.bits_per_sample);
  mixer->set_output_channels(format.channels);
  mixer->set_queue_mode(false);
  mixer->set_task_stack_in_psram(device->device_task_stack_in_psram());
  mixer->set_runtime(this);
  mixer->set_volume_hook(&AudioDevices::volume_hook_, this);
  mixer->call();
  if (mixer->is_failed()) {
    destroy_mixer(mixer);
    return nullptr;
  }
  return mixer;
}

mixer_speaker::SourceSpeaker *AudioDevices::make_input_(Output &output) {
  RAMAllocator<mixer_speaker::SourceSpeaker> allocator(RAMAllocator<mixer_speaker::SourceSpeaker>::ALLOC_EXTERNAL);
  mixer_speaker::SourceSpeaker *memory = allocator.allocate(1);
  if (memory == nullptr) {
    ESP_LOGE(TAG, "No PSRAM for a mixer input of %s", output.device->device_name());
    return nullptr;
  }
  mixer_speaker::SourceSpeaker *input = ::new (memory) mixer_speaker::SourceSpeaker();
  input->set_parent(output.mixer);
  input->set_buffer_duration(INPUT_BUFFER_DURATION_MS);
  input->call();
  if (input->is_failed()) {
    destroy_input(input);
    return nullptr;
  }
  return input;
}

void AudioDevices::join_(Output &output, OutputUser *user) {
  if (this->tearing_down_)
    return;
  for (const Input &input : output.inputs) {
    if (input.user == user)
      return;
  }
  OutputDevice *device = output.device;
  speaker::Speaker *speaker = nullptr;
  bool pending = false;
  if (output.mixer != nullptr) {
    mixer_speaker::SourceSpeaker *input = this->make_input_(output);
    if (input == nullptr)
      return;
    if (!output.mixer->sources_changeable()) {
      pending = true;
    } else if (!output.mixer->add_runtime_source_speaker(input)) {
      destroy_input(input);
      return;
    }
    speaker = input;
  } else {
    speaker = device->open_output(user);
    if (speaker == nullptr)
      return;
    if (output.volume_set) {
      speaker->set_volume(output.volume);
    } else {
      output.volume = speaker->get_volume();
      output.volume_set = true;
    }
  }
  output.inputs.push_back({user, speaker, pending});
  if (pending) {
    this->enable_loop();
    return;
  }
  user->output_added(device, speaker);
}

void AudioDevices::settle_pending_(Output &output) {
  if (output.mixer == nullptr || !output.mixer->sources_changeable())
    return;
  OutputDevice *device = output.device;
  for (size_t i = 0; i < output.inputs.size(); i++) {
    if (!output.inputs[i].pending)
      continue;
    const Input input = output.inputs[i];
    if (!output.mixer->add_runtime_source_speaker(static_cast<mixer_speaker::SourceSpeaker *>(input.speaker))) {
      output.inputs.erase(output.inputs.begin() + i);
      destroy_input(static_cast<mixer_speaker::SourceSpeaker *>(input.speaker));
      i--;
      continue;
    }
    output.inputs[i].pending = false;
    input.user->output_added(device, input.speaker);
  }
}

void AudioDevices::retire_input_(const OutputDevice *device, mixer_speaker::MixerSpeaker *mixer,
                                 speaker::Speaker *speaker, OutputUser *user) {
  auto *input = static_cast<mixer_speaker::SourceSpeaker *>(speaker);
  input->stop();
  this->retired_.push_back({device, mixer, input, user});
  this->enable_loop();
}

void AudioDevices::leave_(Output &output, const Input &input, bool user_stays) {
  OutputDevice *device = output.device;
  if (!input.pending)
    input.user->output_removed(device, input.speaker);
  if (output.mixer != nullptr) {
    this->retire_input_(nullptr, output.mixer, input.speaker, user_stays && !input.pending ? input.user : nullptr);
  } else {
    device->close_output(input.user, input.speaker);
  }
}

void AudioDevices::part_(Output &output, OutputUser *user) {
  for (size_t i = 0; i < output.inputs.size(); i++) {
    if (output.inputs[i].user != user)
      continue;
    const Input input = output.inputs[i];
    output.inputs.erase(output.inputs.begin() + i);
    this->leave_(output, input, false);
    return;
  }
}

void AudioDevices::reap_() {
  for (size_t i = this->retired_.size(); i-- > 0;) {
    const Retired entry = this->retired_[i];
    if (entry.input == nullptr)
      continue;
    drive_component(entry.input);
    if (!entry.input->is_stopped() || !entry.mixer->sources_changeable())
      continue;
    if (entry.user != nullptr && entry.user->output_held(entry.input))
      continue;
    if (!entry.mixer->remove_runtime_source_speaker(entry.input))
      continue;
    this->retired_.erase(this->retired_.begin() + i);
    this->forget_speaker(entry.input);
    destroy_input(entry.input);
  }
  for (size_t i = this->retired_.size(); i-- > 0;) {
    const Retired entry = this->retired_[i];
    if (entry.input != nullptr)
      continue;
    drive_component(entry.mixer);
    if (!entry.mixer->sources_changeable())
      continue;
    bool referenced = false;
    for (const Retired &other : this->retired_)
      referenced = referenced || (other.input != nullptr && other.mixer == entry.mixer);
    if (referenced)
      continue;
    this->retired_.erase(this->retired_.begin() + i);
    destroy_mixer(entry.mixer);
  }
}

bool AudioDevices::drive_() {
  bool busy = false;
  for (size_t i = 0; i < this->outputs_.size(); i++) {
    if (this->outputs_[i].mixer == nullptr)
      continue;
    for (size_t j = 0; j < this->outputs_[i].inputs.size(); j++) {
      busy = drive_component(static_cast<mixer_speaker::SourceSpeaker *>(this->outputs_[i].inputs[j].speaker)) || busy;
    }
    busy = drive_component(this->outputs_[i].mixer) || busy;
    this->settle_pending_(this->outputs_[i]);
  }
  this->reap_();
  return busy || !this->retired_.empty();
}

void AudioDevices::add_output(OutputDevice *device) {
  if (device == nullptr || this->tearing_down_ || this->find_output_(device) != nullptr)
    return;
  Output output{device, nullptr, {}, 1.0f, device->device_available()};
  speaker::Speaker *speaker = device->device_speaker();
  if (speaker != nullptr) {
    output.mixer = this->make_mixer_(device, speaker);
    if (output.mixer == nullptr)
      return;
  }
  this->load_volume_(output);
  this->outputs_.push_back(std::move(output));
  note_registration(&AudioDevices::undo_output_, this, device, nullptr);
  for (size_t i = 0; i < this->output_users_.size(); i++) {
    Output *listed = this->find_output_(device);
    if (listed == nullptr)
      break;
    this->join_(*listed, this->output_users_[i]);
  }
  this->devices_callbacks_.call();
}

void AudioDevices::remove_output(OutputDevice *device) {
  Output *found = this->find_output_(device);
  if (found == nullptr)
    return;
  Output output = std::move(*found);
  this->outputs_.erase(this->outputs_.begin() + (found - this->outputs_.data()));
  for (const Input &input : output.inputs) {
    if (!input.pending)
      input.user->output_removed(device, input.speaker);
    if (output.mixer != nullptr) {
      this->retire_input_(device, output.mixer, input.speaker, input.pending ? nullptr : input.user);
    } else {
      device->close_output(input.user, input.speaker);
    }
  }
  if (output.mixer != nullptr) {
    this->retired_.push_back({device, output.mixer, nullptr, nullptr});
    this->enable_loop();
  }
  this->reap_();
  this->devices_callbacks_.call();
}

void AudioDevices::set_output_available(OutputDevice *device, bool available) {
  Output *output = this->find_output_(device);
  if (output == nullptr || output->available == available)
    return;
  output->available = available;
  for (size_t i = 0; i < this->output_users_.size(); i++) {
    output = this->find_output_(device);
    if (output == nullptr)
      return;
    for (const Input &input : output->inputs) {
      if (input.user == this->output_users_[i] && !input.pending) {
        input.user->output_available(device, input.speaker, available);
        break;
      }
    }
  }
  this->devices_callbacks_.call();
}

void AudioDevices::add_input(InputDevice *device) {
  if (device == nullptr || std::find(this->inputs_.begin(), this->inputs_.end(), device) != this->inputs_.end())
    return;
  this->inputs_.push_back(device);
  note_registration(&AudioDevices::undo_input_, this, device, nullptr);
  for (size_t i = 0; i < this->input_users_.size(); i++)
    this->input_users_[i]->input_added(device);
  this->devices_callbacks_.call();
}

void AudioDevices::remove_input(InputDevice *device) {
  auto found = std::find(this->inputs_.begin(), this->inputs_.end(), device);
  if (found == this->inputs_.end())
    return;
  this->inputs_.erase(found);
  for (size_t i = 0; i < this->input_users_.size(); i++)
    this->input_users_[i]->input_removed(device);
  this->devices_callbacks_.call();
}

void AudioDevices::set_input_available(InputDevice *device, bool available) {
  if (std::find(this->inputs_.begin(), this->inputs_.end(), device) == this->inputs_.end())
    return;
  for (size_t i = 0; i < this->input_users_.size(); i++)
    this->input_users_[i]->input_available(device, available);
  this->devices_callbacks_.call();
}

void AudioDevices::set_input_gain(InputDevice *device, int32_t gain) {
  if (std::find(this->inputs_.begin(), this->inputs_.end(), device) == this->inputs_.end())
    return;
  for (size_t i = 0; i < this->input_users_.size(); i++)
    this->input_users_[i]->input_gain(device, gain);
}

void AudioDevices::add_output_user(OutputUser *user) {
  if (user == nullptr ||
      std::find(this->output_users_.begin(), this->output_users_.end(), user) != this->output_users_.end())
    return;
  this->output_users_.push_back(user);
  note_registration(&AudioDevices::undo_output_user_, this, user, nullptr);
  for (size_t i = 0; i < this->outputs_.size(); i++)
    this->join_(this->outputs_[i], user);
}

void AudioDevices::remove_output_user(OutputUser *user) {
  auto found = std::find(this->output_users_.begin(), this->output_users_.end(), user);
  if (found == this->output_users_.end())
    return;
  this->output_users_.erase(found);
  for (size_t i = 0; i < this->outputs_.size(); i++)
    this->part_(this->outputs_[i], user);
  for (Retired &entry : this->retired_) {
    if (entry.user == user)
      entry.user = nullptr;
  }
  this->reap_();
}

void AudioDevices::add_input_user(InputUser *user) {
  if (user == nullptr ||
      std::find(this->input_users_.begin(), this->input_users_.end(), user) != this->input_users_.end())
    return;
  this->input_users_.push_back(user);
  note_registration(&AudioDevices::undo_input_user_, this, user, nullptr);
  for (size_t i = 0; i < this->inputs_.size(); i++)
    user->input_added(this->inputs_[i]);
}

void AudioDevices::remove_input_user(InputUser *user) {
  auto found = std::find(this->input_users_.begin(), this->input_users_.end(), user);
  if (found != this->input_users_.end())
    this->input_users_.erase(found);
}

void AudioDevices::undo_output_(void *self, void *device, void *unused) {
  static_cast<AudioDevices *>(self)->remove_output(static_cast<OutputDevice *>(device));
}

void AudioDevices::undo_input_(void *self, void *device, void *unused) {
  auto *const reg = static_cast<AudioDevices *>(self);
  auto *const input = static_cast<InputDevice *>(device);
  microphone::Microphone *const microphone = input == nullptr ? nullptr : input->device_microphone();
  reg->remove_input(input);
  if (microphone != nullptr)
    reg->forget_microphone(microphone);
}

void AudioDevices::undo_output_user_(void *self, void *user, void *unused) {
  static_cast<AudioDevices *>(self)->remove_output_user(static_cast<OutputUser *>(user));
}

void AudioDevices::undo_input_user_(void *self, void *user, void *unused) {
  static_cast<AudioDevices *>(self)->remove_input_user(static_cast<InputUser *>(user));
}

void AudioDevices::undo_type_(void *self, void *type, void *unused) {
  static_cast<AudioDevices *>(self)->remove_type(static_cast<DeviceType>(reinterpret_cast<uintptr_t>(type)));
}

void AudioDevices::add_type(DeviceType type) {
  if (type >= DEVICE_TYPES || this->installed_types_[type] == UINT8_MAX)
    return;
  this->installed_types_[type]++;
  note_registration(&AudioDevices::undo_type_, this, reinterpret_cast<void *>(static_cast<uintptr_t>(type)), nullptr);
  if (this->installed_types_[type] == 1)
    this->devices_callbacks_.call();
}

void AudioDevices::remove_type(DeviceType type) {
  if (type >= DEVICE_TYPES || this->installed_types_[type] == 0)
    return;
  if (--this->installed_types_[type] == 0)
    this->devices_callbacks_.call();
}

void AudioDevices::boot_wait_begin() {
  if (this->boot_waits_ != UINT8_MAX)
    this->boot_waits_++;
}

void AudioDevices::boot_wait_end() {
  if (this->boot_waits_ == 0)
    return;
  if (--this->boot_waits_ != 0)
    return;
  for (size_t i = 0; i < this->output_users_.size(); i++)
    this->output_users_[i]->devices_settled();
  for (size_t i = 0; i < this->input_users_.size(); i++)
    this->input_users_[i]->devices_settled();
  this->settled_callbacks_.call();
}

void AudioDevices::load_options_() {
  this->options_pref_ = global_preferences->make_preference<Options>(fnv1_hash("audio_devices.options"));
  Options stored;
  if (this->options_pref_.load(&stored))
    this->options_ = stored;
}

void AudioDevices::save_options_() {
  this->options_pref_.save(&this->options_);
  this->options_callbacks_.call();
}

void AudioDevices::set_autoswitch(bool enabled) {
  if (this->autoswitch() == enabled)
    return;
  this->options_.autoswitch = enabled;
  this->save_options_();
}

void AudioDevices::set_bluetooth_autoswitch(bool enabled) {
  if (this->bluetooth_autoswitch() == enabled)
    return;
  this->options_.bluetooth_autoswitch = enabled;
  this->save_options_();
}

void AudioDevices::set_priority(DeviceType first, DeviceType second, DeviceType third) {
  if (this->options_.priority[0] == first && this->options_.priority[1] == second &&
      this->options_.priority[2] == third)
    return;
  this->options_.priority[0] = first;
  this->options_.priority[1] = second;
  this->options_.priority[2] = third;
  this->save_options_();
}

uint8_t AudioDevices::rank(DeviceType type) const {
  for (uint8_t place = 0; place < PRIORITY_PLACES; place++) {
    if (this->options_.priority[place] == type)
      return place;
  }
  return PRIORITY_PLACES;
}

bool AudioDevices::takes_appeared(DeviceType appeared, DeviceType in_use, bool on_stored_choice) const {
  if (this->boot_phase())
    return false;
  if (appeared == DEVICE_BLUETOOTH)
    return this->options_.bluetooth_autoswitch;
  return this->options_.autoswitch;
}

ESPPreferenceObject *AudioDevices::volume_pref_(uint32_t key) {
  for (VolumePref &slot : this->volume_prefs_) {
    if (slot.key == key)
      return &slot.pref;
  }
  this->volume_prefs_.push_back(
      {key, global_preferences->make_preference<float>(fnv1_hash_extend(fnv1_hash("audio_devices.volume"), key))});
  return &this->volume_prefs_.back().pref;
}

float AudioDevices::start_volume(uint32_t key, float device_default) {
  float stored = 0.0f;
  if (this->volume_pref_(key)->load(&stored))
    return std::clamp(stored, 0.0f, 1.0f);
  const float start = device_default >= 0.0f ? device_default : this->default_volume_;
  return start >= 0.0f ? std::min(start, 1.0f) : -1.0f;
}

void AudioDevices::load_volume_(Output &output) {
  const float start = this->start_volume(output.device->device_key(), output.device->device_default_volume());
  speaker::Speaker *speaker = output.mixer != nullptr ? output.device->device_speaker() : nullptr;
  if (start >= 0.0f) {
    output.volume = start;
    output.volume_set = true;
    if (speaker != nullptr)
      speaker->set_volume(output.volume);
  } else if (speaker != nullptr) {
    output.volume = speaker->get_volume();
    output.volume_set = true;
  }
}

void AudioDevices::store_volume_(Output &output, float volume) {
  if (output.volume_set && output.volume == volume)
    return;
  output.volume = volume;
  output.volume_set = true;
  const uint32_t key = output.device->device_key();
  this->volume_pref_(key)->save(&output.volume);
  this->volume_callbacks_.call(key);
}

void AudioDevices::volume_hook_(void *self, mixer_speaker::MixerSpeaker *mixer, float volume) {
  auto *devices = static_cast<AudioDevices *>(self);
  for (Output &output : devices->outputs_) {
    if (output.mixer == mixer) {
      devices->store_volume_(output, std::clamp(volume, 0.0f, 1.0f));
      return;
    }
  }
}

float AudioDevices::volume(uint32_t key) const {
  for (const Output &output : this->outputs_) {
    if (output.device->device_key() == key)
      return output.volume;
  }
  return 0.0f;
}

void AudioDevices::set_volume(uint32_t key, float volume) {
  volume = std::clamp(volume, 0.0f, 1.0f);
  for (size_t i = 0; i < this->outputs_.size(); i++) {
    if (this->outputs_[i].device->device_key() != key)
      continue;
    if (this->outputs_[i].volume_set && this->outputs_[i].volume == volume)
      return;
    this->store_volume_(this->outputs_[i], volume);
    if (this->outputs_[i].mixer != nullptr) {
      speaker::Speaker *speaker = this->outputs_[i].device->device_speaker();
      if (speaker != nullptr)
        speaker->set_volume(volume);
    } else {
      for (size_t j = 0; j < this->outputs_[i].inputs.size(); j++)
        this->outputs_[i].inputs[j].speaker->set_volume(volume);
    }
    return;
  }
}

bool AudioDevices::volume_stored(uint32_t key) {
  float stored = 0.0f;
  return this->volume_pref_(key)->load(&stored);
}

void AudioDevices::store_volume(uint32_t key, float volume) {
  volume = std::clamp(volume, 0.0f, 1.0f);
  this->set_volume(key, volume);
  this->volume_pref_(key)->save(&volume);
}

bool AudioDevices::output_in_use(uint32_t key, const OutputUser *asker) const {
  for (const OutputUser *user : this->output_users_) {
    if (user != asker && user->output_running() && user->output_active_key() == key)
      return true;
  }
  return false;
}

bool AudioDevices::output_held(speaker::Speaker *speaker) const {
  for (const OutputUser *user : this->output_users_) {
    if (user->output_held(speaker))
      return true;
  }
  return false;
}

bool AudioDevices::output_busy(const OutputDevice *device) const {
  for (const Output &output : this->outputs_) {
    if (output.device == device)
      return output.mixer != nullptr;
  }
  const_cast<AudioDevices *>(this)->reap_();
  for (const Retired &entry : this->retired_) {
    if (entry.device == device)
      return true;
  }
  return false;
}

void AudioDevices::forget_speaker(speaker::Speaker *speaker) {
  for (size_t i = 0; i < this->output_users_.size(); i++)
    this->output_users_[i]->output_forgotten(speaker);
}

void AudioDevices::forget_microphone(microphone::Microphone *microphone) {
  for (MeterSource *source : this->meter_sources_) {
    if (microphone == nullptr || source->microphone.load(std::memory_order_relaxed) != microphone)
      continue;
    if (this->meter_source_.load(std::memory_order_acquire) == source)
      this->meter_stop();
    source->microphone.store(nullptr, std::memory_order_release);
  }
  for (size_t i = 0; i < this->input_users_.size(); i++)
    this->input_users_[i]->input_forgotten(microphone);
}

void AudioDevices::meter_start(size_t index) {
  this->meter_stop();
#ifdef USE_MICROPHONE
  InputDevice *const device = index < this->inputs_.size() ? this->inputs_[index] : nullptr;
  microphone::Microphone *const microphone = device == nullptr ? nullptr : device->device_microphone();
  if (microphone == nullptr)
    return;
  MeterSource *source = nullptr;
  MeterSource *spare = nullptr;
  for (MeterSource *known : this->meter_sources_) {
    microphone::Microphone *const owner = known->microphone.load(std::memory_order_relaxed);
    if (owner == microphone) {
      source = known;
      break;
    }
    if (owner == nullptr && spare == nullptr)
      spare = known;
  }
  if (source == nullptr) {
    if (spare == nullptr) {
      RAMAllocator<MeterSource> allocator(RAMAllocator<MeterSource>::ALLOC_EXTERNAL);
      MeterSource *const made = allocator.allocate(1);
      if (made == nullptr) {
        ESP_LOGW(TAG, "No PSRAM for the microphone meter");
        return;
      }
      new (made) MeterSource();
      this->meter_sources_.push_back(made);
      spare = made;
    }
    source = spare;
    source->microphone.store(microphone, std::memory_order_release);
    microphone->add_data_callback([this, source, microphone](const microphone::AudioCapture &capture) {
      this->meter_take_(source, microphone, capture);
    });
  }
  source->restart.store(true, std::memory_order_relaxed);
  this->meter_source_.store(source, std::memory_order_release);
#endif
}

void AudioDevices::meter_take_(MeterSource *source, microphone::Microphone *microphone,
                               const microphone::AudioCapture &capture) {
#ifdef USE_MICROPHONE
  if (this->meter_source_.load(std::memory_order_acquire) != source ||
      source->microphone.load(std::memory_order_acquire) != microphone)
    return;
  if (source->restart.load(std::memory_order_relaxed)) {
    source->restart.store(false, std::memory_order_relaxed);
    source->frames = 0;
    source->peak = 0;
    source->squares = 0;
  }
  const size_t bytes = capture.stream_info.get_bits_per_sample() / 8;
  const size_t frame = bytes * capture.stream_info.get_channels();
  const uint32_t rate = capture.stream_info.get_sample_rate();
  if (bytes < 2 || frame == 0 || rate == 0)
    return;
  const uint8_t *const data = capture.data.data();
  const size_t count = capture.data.size() / frame;
  for (size_t i = 0; i < count; i++) {
    int16_t sample;
    std::memcpy(&sample, data + i * frame + bytes - 2, sizeof(sample));
    const uint32_t value =
        sample < 0 ? static_cast<uint32_t>(-static_cast<int32_t>(sample)) : static_cast<uint32_t>(sample);
    source->squares += static_cast<uint64_t>(value) * value;
    if (value > source->peak)
      source->peak = value;
  }
  source->frames += count;
  if (source->frames < rate / 4)
    return;
  const double rms = std::sqrt(static_cast<double>(source->squares) / source->frames);
  this->meter_rms_.store(static_cast<uint16_t>(std::min(rms, 32767.0)), std::memory_order_relaxed);
  this->meter_peak_.store(static_cast<uint16_t>(std::min<uint32_t>(source->peak, 32767)), std::memory_order_relaxed);
  source->frames = 0;
  source->peak = 0;
  source->squares = 0;
  this->meter_fresh_.store(true, std::memory_order_release);
  this->enable_loop_soon_any_context();
#endif
}

void AudioDevices::meter_publish_() {
  if (!this->meter_fresh_.load(std::memory_order_acquire))
    return;
  this->meter_fresh_.store(false, std::memory_order_relaxed);
  if (this->meter_running())
    this->mic_level_callbacks_.call(this->meter_peak(), this->meter_rms());
}

}
}

#endif
