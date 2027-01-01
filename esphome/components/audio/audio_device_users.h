#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome {

namespace speaker {
class Speaker;
}
namespace microphone {
class Microphone;
}

// Here, not in audio_devices: its users also build without the register
namespace audio_devices {

enum DeviceType : uint8_t {
  DEVICE_I2S = 0,
  DEVICE_USB = 1,
  DEVICE_BLUETOOTH = 2,
  DEVICE_OTHER = 3,
  DEVICE_TYPES = 4,
};

struct OutputFormat {
  uint32_t sample_rate;
  uint8_t bits_per_sample;
  uint8_t channels;
};

class AudioDevices;
class OutputUser;
class InputUser;

class OutputDevice {
 public:
  virtual const char *device_name() const = 0;
  virtual uint32_t device_key() const = 0;
  virtual DeviceType device_type() const = 0;
  virtual OutputFormat device_format() const = 0;
  virtual bool device_available() const { return true; }
  virtual speaker::Speaker *device_speaker() { return nullptr; }
  virtual speaker::Speaker *open_output(OutputUser *user) { return nullptr; }
  virtual void close_output(OutputUser *user, speaker::Speaker *speaker) {}
  virtual bool device_task_stack_in_psram() const { return true; }
  virtual float device_default_volume() const { return -1.0f; }
};

class InputDevice {
 public:
  virtual const char *device_name() const = 0;
  virtual uint32_t device_key() const = 0;
  virtual DeviceType device_type() const = 0;
  virtual microphone::Microphone *device_microphone() = 0;
  virtual uint8_t device_bits() const { return 16; }
  virtual int32_t device_gain() const { return 1; }
  virtual uint8_t device_channel_mask() const { return 1; }
  virtual int8_t device_reference_channel() const { return -1; }
  virtual bool device_available() const { return true; }
};

class OutputUser {
 public:
  virtual void output_added(OutputDevice *device, speaker::Speaker *speaker) = 0;
  virtual void output_removed(OutputDevice *device, speaker::Speaker *speaker) = 0;
  virtual void output_available(OutputDevice *device, speaker::Speaker *speaker, bool available) = 0;
  virtual bool output_held(speaker::Speaker *speaker) const = 0;
  virtual uint32_t output_active_key() const = 0;
  virtual bool output_running() const = 0;
  virtual void output_forgotten(speaker::Speaker *speaker) {}
  virtual void devices_settled() {}
  virtual const char *user_title() const { return nullptr; }
  virtual size_t user_output_count() const { return 0; }
  virtual const char *user_output_name(size_t index) const { return ""; }
  virtual uint32_t user_output_key(size_t index) const { return 0; }
  virtual size_t user_active_output() const { return 0; }
  virtual void user_select_output(size_t index) {}
};

class InputUser {
 public:
  virtual void input_added(InputDevice *device) = 0;
  virtual void input_removed(InputDevice *device) = 0;
  virtual void input_available(InputDevice *device, bool available) = 0;
  virtual void input_gain(InputDevice *device, int32_t gain) {}
  virtual void input_forgotten(microphone::Microphone *microphone) {}
  virtual void devices_settled() {}
};

}
}
