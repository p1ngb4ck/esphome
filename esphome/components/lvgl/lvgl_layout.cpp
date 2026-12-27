#include "lvgl_layout.h"

#include <cstring>

namespace esphome::lvgl_layout {

static const char *layout_name = "";
static const Value *layout_values = nullptr;
static size_t layout_value_count = 0;
static const FontEntry *layout_fonts = nullptr;
static size_t layout_font_count = 0;

void set_layout(const char *name, const Value *values, size_t value_count, const FontEntry *fonts,
                size_t font_count) {
  layout_name = name != nullptr ? name : "";
  layout_values = values;
  layout_value_count = values != nullptr ? value_count : 0;
  layout_fonts = fonts;
  layout_font_count = fonts != nullptr ? font_count : 0;
}

const char *name() { return layout_name; }

int32_t value(const char *key) {
  if (key == nullptr)
    return 0;
  for (size_t i = 0; i < layout_value_count; i++) {
    if (strcmp(layout_values[i].key, key) == 0)
      return layout_values[i].value;
  }
  return 0;
}

font::Font *font(const char *key) {
  if (key == nullptr)
    return nullptr;
  for (size_t i = 0; i < layout_font_count; i++) {
    if (strcmp(layout_fonts[i].key, key) == 0)
      return layout_fonts[i].font != nullptr ? *layout_fonts[i].font : nullptr;
  }
  return nullptr;
}

}
