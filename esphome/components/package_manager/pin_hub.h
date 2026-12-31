#pragma once

#include "esphome/core/gpio.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace esphome::package_manager {

struct PinHubOps {
  void (*pin_mode)(void *hub, uint8_t pin, gpio::Flags flags);
  bool (*digital_read)(void *hub, uint8_t pin);
  void (*digital_write)(void *hub, uint8_t pin, bool value);
};

template<typename T> inline const PinHubOps PIN_HUB_OPS = {
    [](void *hub, uint8_t pin, gpio::Flags flags) {
      if constexpr (requires(T *chip) { chip->register_input_pin(pin); }) {
        if (flags & gpio::FLAG_INPUT)
          static_cast<T *>(hub)->register_input_pin(pin);
      }
      static_cast<T *>(hub)->pin_mode(pin, flags);
    },
    [](void *hub, uint8_t pin) { return static_cast<T *>(hub)->digital_read(pin); },
    [](void *hub, uint8_t pin, bool value) { static_cast<T *>(hub)->digital_write(pin, value); },
};

static constexpr size_t PIN_HUB_NAME_MAX = 28;
static constexpr int PIN_HUB_PINS_MAX = 64;
// Last entry of an option's allowed list: expander pins fit it too
static constexpr char PIN_HUB_MARK = '*';

class HubPin;
class PinHub;

PinHub *pin_hub_find(const char *name, size_t len);

class PinHub {
 public:
  PinHub(const char *name, void *hub, const PinHubOps *ops, uint64_t pins)
      : name_(name), hub_(hub), ops_(ops), pins_(pins) {}

  const char *name() const { return this->name_; }
  uint64_t pins() const { return this->pins_; }
  bool has(int pin) const { return pin >= 0 && pin < PIN_HUB_PINS_MAX && ((this->pins_ >> pin) & 1) != 0; }
  void pin_mode(uint8_t pin, gpio::Flags flags) { this->ops_->pin_mode(this->hub_, pin, flags); }
  bool digital_read(uint8_t pin) { return this->ops_->digital_read(this->hub_, pin); }
  void digital_write(uint8_t pin, bool value) { this->ops_->digital_write(this->hub_, pin, value); }

  const char *holder(int pin) const;
  bool claimed_by(const char *owner) const;
  void set_failed() { this->failed_ = true; }
  bool failed() const { return this->failed_; }
  // Given back by itself when the claiming package stops
  void claim(int pin, const char *owner);

  PinHub *next{nullptr};
  HubPin *users{nullptr};

 protected:
  struct Claim {
    int pin;
    const char *owner;
  };
  static void release_(void *hub, void *pin, void *owner);

  const char *name_;
  void *hub_;
  const PinHubOps *ops_;
  uint64_t pins_;
  std::vector<Claim> claims_;
  bool failed_{false};
};

class HubPin final : public GPIOPin {
 public:
  void setup() override;
  void pin_mode(gpio::Flags flags) override {
    if (this->hub_ != nullptr)
      this->hub_->pin_mode(this->pin_, flags);
  }
  gpio::Flags get_flags() const override { return this->from_ != nullptr ? this->from_->get_flags() : this->flags_; }
  bool is_inverted() const { return this->from_ != nullptr ? this->from_->is_inverted() : this->inverted_; }
  bool digital_read() override {
    return this->hub_ != nullptr && this->hub_->digital_read(this->pin_) != this->is_inverted();
  }
  void digital_write(bool value) override;
  size_t dump_summary(char *buffer, size_t len) const override;

  // Mode and inversion stay those of the pin it replaces
  bool take(const char *value, const InternalGPIOPin *from);
  void set_hub(const char *name, uint8_t pin) { this->join_(pin_hub_find(name, std::strlen(name)), pin); }
  void set_flags(gpio::Flags flags) { this->flags_ = flags; }
  void set_inverted(bool inverted) { this->inverted_ = inverted; }
  void hub_gone() { this->hub_ = nullptr; }

  HubPin *next{nullptr};

 protected:
  static void leave_(void *self, void *, void *);
  bool join_(PinHub *hub, int pin);

  PinHub *hub_{nullptr};
  const InternalGPIOPin *from_{nullptr};
  gpio::Flags flags_{gpio::FLAG_NONE};
  bool inverted_{false};
  uint8_t pin_{0};
};

void pin_hub_add(PinHub *hub);
PinHub *pin_hub_first();
// True when that user has a pin of that hub
bool pin_hub_used(const char *hub, const char *user);
// True for the form "ioexp_xl9535:2"; hub is null when it does not run
bool pin_hub_parse(const char *value, PinHub **hub, int *pin);

}
