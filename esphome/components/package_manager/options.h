#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace esphome::package_manager {

inline uint32_t option_ms(const char *value) {
  char *unit = nullptr;
  const double number = std::strtod(value, &unit);
  if (unit == nullptr || *unit == '\0' || std::strcmp(unit, "ms") == 0)
    return static_cast<uint32_t>(number);
  if (std::strcmp(unit, "s") == 0)
    return static_cast<uint32_t>(number * 1000.0);
  if (std::strcmp(unit, "min") == 0)
    return static_cast<uint32_t>(number * 60000.0);
  if (std::strcmp(unit, "h") == 0)
    return static_cast<uint32_t>(number * 3600000.0);
  return static_cast<uint32_t>(number);
}

}
