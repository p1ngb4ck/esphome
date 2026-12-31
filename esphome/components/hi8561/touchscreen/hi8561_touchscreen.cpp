#include "hi8561_touchscreen.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::hi8561 {

ESPHOME_LOG_TAG(TAG, "hi8561.touchscreen");

static constexpr uint32_t RESET_STARTUP_MS = 100;
static constexpr uint8_t READ_COMMAND = 0xF3;
static constexpr uint8_t READ_COMMAND_END = 0x03;
static constexpr uint32_t MEMORY_START = 0x20011000;
static constexpr uint32_t MEMORY_SIZE = 4096;
static constexpr uint32_t SECTION_TABLE = 0x200110D0;
static constexpr size_t SECTION_TABLE_SIZE = 48;
static constexpr size_t REPORT_ADDRESS_OFFSET = 8;
static constexpr size_t HEADER_SIZE = 3;
static constexpr size_t CONTACT_SIZE = 5;
static constexpr uint8_t MAX_TOUCHES = 10;

void HI8561Touchscreen::setup() {
  pulse_reset(this->reset_pin_, {.high_before_ms = 1, .low_ms = 10});
  this->reset_at_ = millis();
}

bool HI8561Touchscreen::read_info_() {
  if (millis() - this->reset_at_ < RESET_STARTUP_MS)
    return false;
  uint8_t table[SECTION_TABLE_SIZE];
  if (!this->read_(SECTION_TABLE, table, sizeof(table))) {
    this->mark_failed(LOG_STR("Failed to read the section table"));
    return false;
  }
  const uint8_t *at = table + REPORT_ADDRESS_OFFSET;
  const uint32_t address = encode_uint32(at[3], at[2], at[1], at[0]);
  if (address < MEMORY_START || address >= MEMORY_START + MEMORY_SIZE) {
    this->mark_failed(LOG_STR("Invalid report address"));
    return false;
  }
  this->report_address_ = address;
  return true;
}

void HI8561Touchscreen::update_touches() {
  if (this->report_address_ == 0 && !this->read_info_()) {
    this->skip_update_ = true;
    return;
  }
  uint8_t data[HEADER_SIZE + MAX_TOUCHES * CONTACT_SIZE];
  if (!this->status_comm_result(this->read_(this->report_address_, data, sizeof(data)))) {
    this->skip_update_ = true;
    return;
  }
  const uint8_t count = data[0];
  if (count > MAX_TOUCHES)
    return;
  for (uint8_t i = 0; i != count; i++) {
    const uint8_t *p = data + HEADER_SIZE + i * CONTACT_SIZE;
    const uint16_t x = encode_uint16(p[0], p[1]);
    const uint16_t y = encode_uint16(p[2], p[3]);
    // A contact at the edge of the glass has no position
    if (x == 0xFFFF && y == 0xFFFF)
      continue;
    this->add_raw_touch_position_(i, x, y, p[4]);
  }
}

bool HI8561Touchscreen::read_(uint32_t address, uint8_t *data, size_t len) {
  uint8_t command[6] = {READ_COMMAND, 0, 0, 0, 0, READ_COMMAND_END};
  put_be32(command + 1, address);
  return this->write_read(command, sizeof(command), data, len) == i2c::ERROR_OK;
}

void HI8561Touchscreen::dump_config() {
  ESP_LOGCONFIG(TAG,
                "HI8561 Touchscreen:\n"
                "  X Raw Min: %d, X Raw Max: %d\n"
                "  Y Raw Min: %d, Y Raw Max: %d",
                this->x_raw_min_, this->x_raw_max_, this->y_raw_min_, this->y_raw_max_);
  LOG_I2C_DEVICE(this);
  LOG_PIN("  Reset Pin: ", this->reset_pin_);
}

}
