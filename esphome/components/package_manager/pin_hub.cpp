#include "pin_hub.h"

#include "esphome/core/helpers.h"

#include <cstdlib>
#include <cstring>

namespace esphome::package_manager {

static PinHub *hubs{nullptr};

static void pin_hub_remove(void *target, void *, void *) {
  auto *hub = static_cast<PinHub *>(target);
  for (PinHub **at = &hubs; *at != nullptr; at = &(*at)->next) {
    if (*at != hub)
      continue;
    *at = hub->next;
    break;
  }
  for (HubPin *pin = hub->users; pin != nullptr; pin = pin->next)
    pin->hub_gone();
  hub->users = nullptr;
}

void pin_hub_add(PinHub *hub) {
  for (PinHub *at = hubs; at != nullptr; at = at->next) {
    if (at == hub)
      return;
  }
  hub->next = hubs;
  hubs = hub;
  note_registration(pin_hub_remove, hub, nullptr, nullptr);
}

PinHub *pin_hub_first() { return hubs; }

PinHub *pin_hub_find(const char *name, size_t len) {
  for (PinHub *at = hubs; at != nullptr; at = at->next) {
    if (std::strlen(at->name()) == len && std::memcmp(at->name(), name, len) == 0)
      return at;
  }
  return nullptr;
}

bool pin_hub_used(const char *hub, const char *user) {
  const PinHub *found = pin_hub_find(hub, std::strlen(hub));
  return found != nullptr && std::strcmp(hub, user) != 0 && found->claimed_by(user);
}

bool pin_hub_parse(const char *value, PinHub **hub, int *pin) {
  *hub = nullptr;
  *pin = -1;
  const char *colon = std::strchr(value, ':');
  if (colon == nullptr || colon == value || static_cast<size_t>(colon - value) > PIN_HUB_NAME_MAX)
    return false;
  char *stop = nullptr;
  const long number = std::strtol(colon + 1, &stop, 10);
  if (stop == colon + 1 || *stop != '\0' || number < 0 || number >= PIN_HUB_PINS_MAX)
    return false;
  *pin = static_cast<int>(number);
  *hub = pin_hub_find(value, colon - value);
  return true;
}

const char *PinHub::holder(int pin) const {
  for (const Claim &claim : this->claims_) {
    if (claim.pin == pin)
      return claim.owner;
  }
  return nullptr;
}

bool PinHub::claimed_by(const char *owner) const {
  for (const Claim &claim : this->claims_) {
    if (std::strcmp(claim.owner, owner) == 0)
      return true;
  }
  return false;
}

void PinHub::claim(int pin, const char *owner) {
  this->claims_.push_back(Claim{pin, owner});
  note_registration(release_, this, reinterpret_cast<void *>(static_cast<intptr_t>(pin)), const_cast<char *>(owner));
}

void PinHub::release_(void *target, void *pin, void *owner) {
  for (PinHub *at = hubs; at != nullptr; at = at->next) {
    if (at != target)
      continue;
    std::erase_if(at->claims_, [pin, owner](const Claim &claim) {
      return claim.pin == static_cast<int>(reinterpret_cast<intptr_t>(pin)) && claim.owner == owner;
    });
  }
}

bool HubPin::take(const char *value, const InternalGPIOPin *from) {
  PinHub *hub = nullptr;
  int pin = -1;
  if (!pin_hub_parse(value, &hub, &pin) || !this->join_(hub, pin))
    return false;
  this->from_ = from;
  return true;
}

bool HubPin::join_(PinHub *hub, int pin) {
  if (hub == nullptr || !hub->has(pin))
    return false;
  this->hub_ = hub;
  this->pin_ = static_cast<uint8_t>(pin);
  this->next = hub->users;
  hub->users = this;
  note_registration(leave_, this, nullptr, nullptr);
  return true;
}

void HubPin::setup() {
  const gpio::Flags flags = this->get_flags();
  if ((flags & gpio::FLAG_OPEN_DRAIN) != 0) {
    this->digital_write(!this->is_inverted());
  } else {
    this->pin_mode(flags);
  }
}

void HubPin::digital_write(bool value) {
  if (this->hub_ == nullptr)
    return;
  const bool level = value != this->is_inverted();
  const gpio::Flags flags = this->get_flags();
  if ((flags & gpio::FLAG_OPEN_DRAIN) == 0) {
    this->hub_->digital_write(this->pin_, level);
    return;
  }
  // Open drain on any chip: high is the pin let go
  if (level) {
    this->hub_->pin_mode(this->pin_, gpio::FLAG_INPUT | (flags & gpio::FLAG_PULLUP));
  } else {
    this->hub_->digital_write(this->pin_, false);
    this->hub_->pin_mode(this->pin_, gpio::FLAG_OUTPUT);
  }
}

void HubPin::leave_(void *target, void *, void *) {
  auto *self = static_cast<HubPin *>(target);
  if (self->hub_ == nullptr)
    return;
  for (HubPin **at = &self->hub_->users; *at != nullptr; at = &(*at)->next) {
    if (*at != self)
      continue;
    *at = self->next;
    break;
  }
  self->hub_ = nullptr;
}

size_t HubPin::dump_summary(char *buffer, size_t len) const {
  return buf_append_printf(buffer, len, 0, "%u via %s", this->pin_, this->hub_ != nullptr ? this->hub_->name() : "-");
}

}
