#pragma once

#include <cstdint>

#include "esphome/components/audio_devices/audio_devices.h"
#include "esphome/core/component.h"

namespace esphome::audio_port {

class AudioPort : public Component {
 public:
  void setup() override;
  void loop() override;
  bool teardown() override;
  float get_setup_priority() const override { return setup_priority::PROCESSOR - 1.0f; }
  void set_hardware(Component *const *hardware, size_t count) {
    this->hardware_ = hardware;
    this->hardware_count_ = count;
  }

  void set_audio_devices(audio_devices::AudioDevices *audio_devices) { this->audio_devices_ = audio_devices; }
  void set_name(const char *name, uint32_t key) {
    this->name_ = name;
    this->key_ = key;
  }
  void set_type(audio_devices::DeviceType type) { this->type_ = type; }
  void set_listed(bool listed);
  void set_available(bool available);

 protected:
  virtual void enter_() = 0;
  virtual void leave_() = 0;
  virtual void report_available_() = 0;
  virtual bool busy_() const { return false; }
  virtual bool present_() const = 0;
  virtual void forget_() {}
  void update_();
  bool hardware_waited_() const;

  audio_devices::AudioDevices *audio_devices_{nullptr};
  Component *const *hardware_{nullptr};
  size_t hardware_count_{0};
  const char *name_{""};
  uint32_t key_{0};
  audio_devices::DeviceType type_{audio_devices::DEVICE_OTHER};
  bool listed_{true};
  bool available_{true};
  bool ready_{false};
  bool entered_{false};
};

class AudioOutputPort : public AudioPort, public audio_devices::OutputDevice {
 public:
  void setup() override;
  void set_speaker(speaker::Speaker *speaker) { this->speaker_ = speaker; }
  void set_format(uint32_t sample_rate, uint8_t bits_per_sample, uint8_t channels) {
    this->format_ = {sample_rate, bits_per_sample, channels};
  }

  const char *device_name() const override { return this->name_; }
  uint32_t device_key() const override { return this->key_; }
  audio_devices::DeviceType device_type() const override { return this->type_; }
  audio_devices::OutputFormat device_format() const override { return this->format_; }
  bool device_available() const override { return this->available_; }
  speaker::Speaker *device_speaker() override { return this->speaker_; }
  void set_task_stack_in_psram(bool task_stack_in_psram) { this->task_stack_in_psram_ = task_stack_in_psram; }
  bool device_task_stack_in_psram() const override { return this->task_stack_in_psram_; }
  void set_default_volume(float default_volume) { this->default_volume_ = default_volume; }
  float device_default_volume() const override { return this->default_volume_; }

 protected:
  void enter_() override { this->audio_devices_->add_output(this); }
  void leave_() override { this->audio_devices_->remove_output(this); }
  void report_available_() override { this->audio_devices_->set_output_available(this, this->available_); }
  bool busy_() const override { return this->audio_devices_ != nullptr && this->audio_devices_->output_busy(this); }
  bool present_() const override { return this->speaker_ != nullptr; }

  speaker::Speaker *speaker_{nullptr};
  audio_devices::OutputFormat format_{};
  float default_volume_{-1.0f};
  bool task_stack_in_psram_{true};
};

class AudioInputPort : public AudioPort, public audio_devices::InputDevice {
 public:
  void set_microphone(microphone::Microphone *microphone) { this->microphone_ = microphone; }
  void set_source(uint8_t bits, int32_t gain, uint8_t channel_mask) {
    this->bits_ = bits;
    this->gain_ = gain;
    this->channel_mask_ = channel_mask;
  }
  void set_reference_channel(int8_t reference_channel) { this->reference_channel_ = reference_channel; }
  void set_gain(int32_t gain);

  const char *device_name() const override { return this->name_; }
  uint32_t device_key() const override { return this->key_; }
  audio_devices::DeviceType device_type() const override { return this->type_; }
  microphone::Microphone *device_microphone() override { return this->microphone_; }
  uint8_t device_bits() const override { return this->bits_; }
  int32_t device_gain() const override { return this->gain_; }
  uint8_t device_channel_mask() const override { return this->channel_mask_; }
  int8_t device_reference_channel() const override { return this->reference_channel_; }
  bool device_available() const override { return this->available_; }

 protected:
  void enter_() override { this->audio_devices_->add_input(this); }
  void leave_() override { this->audio_devices_->remove_input(this); }
  void report_available_() override { this->audio_devices_->set_input_available(this, this->available_); }
  bool present_() const override { return this->microphone_ != nullptr; }
  void forget_() override {
    if (this->audio_devices_ != nullptr && this->microphone_ != nullptr)
      this->audio_devices_->forget_microphone(this->microphone_);
  }

  microphone::Microphone *microphone_{nullptr};
  int32_t gain_{1};
  uint8_t bits_{16};
  uint8_t channel_mask_{1};
  int8_t reference_channel_{-1};
};

}
