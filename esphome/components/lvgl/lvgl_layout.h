#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome::font {
class Font;
}

namespace esphome::lvgl_layout {

struct Value {
  const char *key;
  int32_t value;
};

struct FontEntry {
  const char *key;
  font::Font *const *font;
};

void set_layout(const char *name, const Value *values, size_t value_count, const FontEntry *fonts,
                size_t font_count);
const char *name();
int32_t value(const char *key);
font::Font *font(const char *key);

}
