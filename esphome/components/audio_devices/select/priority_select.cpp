#include "priority_select.h"

#ifdef USE_ESP32

#include "esphome/core/log.h"

namespace esphome::audio_devices {

static const char *const TAG = "audio_devices.select";

struct Order {
  const char *name;
  uint8_t count;
  uint8_t types[3];
};

static const Order ORDERS[] = {
    {"I2S", 1, {DEVICE_I2S, 0, 0}},
    {"USB", 1, {DEVICE_USB, 0, 0}},
    {"Bluetooth", 1, {DEVICE_BLUETOOTH, 0, 0}},
    {"USB, I2S", 2, {DEVICE_USB, DEVICE_I2S, 0}},
    {"I2S, USB", 2, {DEVICE_I2S, DEVICE_USB, 0}},
    {"USB, Bluetooth", 2, {DEVICE_USB, DEVICE_BLUETOOTH, 0}},
    {"Bluetooth, USB", 2, {DEVICE_BLUETOOTH, DEVICE_USB, 0}},
    {"I2S, Bluetooth", 2, {DEVICE_I2S, DEVICE_BLUETOOTH, 0}},
    {"Bluetooth, I2S", 2, {DEVICE_BLUETOOTH, DEVICE_I2S, 0}},
    {"USB, I2S, Bluetooth", 3, {DEVICE_USB, DEVICE_I2S, DEVICE_BLUETOOTH}},
    {"USB, Bluetooth, I2S", 3, {DEVICE_USB, DEVICE_BLUETOOTH, DEVICE_I2S}},
    {"I2S, USB, Bluetooth", 3, {DEVICE_I2S, DEVICE_USB, DEVICE_BLUETOOTH}},
    {"I2S, Bluetooth, USB", 3, {DEVICE_I2S, DEVICE_BLUETOOTH, DEVICE_USB}},
    {"Bluetooth, USB, I2S", 3, {DEVICE_BLUETOOTH, DEVICE_USB, DEVICE_I2S}},
    {"Bluetooth, I2S, USB", 3, {DEVICE_BLUETOOTH, DEVICE_I2S, DEVICE_USB}},
};

static const uint8_t ORDER_COUNT = sizeof(ORDERS) / sizeof(ORDERS[0]);
static const uint8_t RANKED_TYPES[3] = {DEVICE_I2S, DEVICE_USB, DEVICE_BLUETOOTH};

static uint8_t order_mask(const Order &order) {
  uint8_t mask = 0;
  for (uint8_t i = 0; i < order.count; i++)
    mask |= static_cast<uint8_t>(1u << order.types[i]);
  return mask;
}

void PrioritySelect::setup() {
  if (this->parent_ == nullptr)
    return;
  this->parent_->add_on_devices_callback([this]() { this->devices_changed_(); });
  this->parent_->add_on_options_callback([this]() { this->publish_priority_(); });
  this->publish_options_();
}

uint8_t PrioritySelect::present_() const {
  uint8_t mask = 0;
  for (uint8_t type : RANKED_TYPES) {
    if (this->parent_->type_installed(static_cast<DeviceType>(type)) ||
        this->parent_->has_type(static_cast<DeviceType>(type)))
      mask |= static_cast<uint8_t>(1u << type);
  }
  return mask;
}

void PrioritySelect::devices_changed_() {
  if (this->present_() != this->present_mask_)
    this->publish_options_();
}

void PrioritySelect::publish_options_() {
  this->present_mask_ = this->present_();
  this->shown_count_ = 0;
  for (uint8_t i = 0; i < ORDER_COUNT && this->shown_count_ < sizeof(this->shown_); i++) {
    if (order_mask(ORDERS[i]) == this->present_mask_)
      this->shown_[this->shown_count_++] = i;
  }
  FixedVector<const char *> options;
  options.init(this->shown_count_);
  for (uint8_t i = 0; i < this->shown_count_; i++)
    options.push_back(ORDERS[this->shown_[i]].name);
  this->traits.set_options(options);
  this->publish_priority_();
}

void PrioritySelect::publish_priority_() {
  uint8_t current[3];
  uint8_t count = 0;
  for (uint8_t place = 0; place < 3; place++) {
    const uint8_t type = static_cast<uint8_t>(this->parent_->priority_at(place));
    if (type < DEVICE_OTHER && (this->present_mask_ & (1u << type)) != 0)
      current[count++] = type;
  }
  for (uint8_t i = 0; i < this->shown_count_; i++) {
    const Order &order = ORDERS[this->shown_[i]];
    bool same = order.count == count;
    for (uint8_t place = 0; same && place < count; place++)
      same = order.types[place] == current[place];
    if (same) {
      this->publish_state(static_cast<size_t>(i));
      return;
    }
  }
  this->publish_options();
}

void PrioritySelect::dump_config() { LOG_SELECT("", "Priority", this); }

void PrioritySelect::control(size_t index) {
  if (this->parent_ == nullptr || index >= this->shown_count_)
    return;
  const Order &order = ORDERS[this->shown_[index]];
  uint8_t next[3];
  uint8_t count = 0;
  for (uint8_t i = 0; i < order.count; i++)
    next[count++] = order.types[i];
  for (uint8_t place = 0; place < 3 && count < 3; place++) {
    const uint8_t type = static_cast<uint8_t>(this->parent_->priority_at(place));
    bool listed = false;
    for (uint8_t i = 0; i < count; i++)
      listed = listed || next[i] == type;
    if (!listed)
      next[count++] = type;
  }
  for (uint8_t type : RANKED_TYPES) {
    bool listed = false;
    for (uint8_t i = 0; i < count; i++)
      listed = listed || next[i] == type;
    if (!listed && count < 3)
      next[count++] = type;
  }
  this->parent_->set_priority(static_cast<DeviceType>(next[0]), static_cast<DeviceType>(next[1]),
                              static_cast<DeviceType>(next[2]));
  this->publish_priority_();
}

}

#endif
