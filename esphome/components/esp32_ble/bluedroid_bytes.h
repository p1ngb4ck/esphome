#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome::esp32_ble {

static constexpr uint8_t BT_HEX_INVALID = 255;

constexpr uint8_t bt_hex_value(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return BT_HEX_INVALID;
}

constexpr uint16_t bt_get_le16(const uint8_t *src) {
  return static_cast<uint16_t>(src[0]) | (static_cast<uint16_t>(src[1]) << 8);
}

constexpr void bt_put_le16(uint8_t *dst, uint16_t value) {
  dst[0] = static_cast<uint8_t>(value);
  dst[1] = static_cast<uint8_t>(value >> 8);
}

}  // namespace esphome::esp32_ble
