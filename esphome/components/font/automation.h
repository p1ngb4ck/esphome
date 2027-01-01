#pragma once

#include "esphome/core/automation.h"
#include "font.h"

#ifdef USE_LVGL_FONT
namespace esphome::font {

template<size_t N, typename... Ts> class FallbackAddAction final : public Action<Ts...> {
 public:
  explicit FallbackAddAction(const Font *fallback) : fallback_(fallback) {}
  void set_behind(size_t index, Font *font) { this->behind_[index] = font; }

  void play(const Ts &...x) override {
    for (size_t i = 0; i < N; i++) {
      if (this->behind_[i] != nullptr)
        this->behind_[i]->add_fallback(this->fallback_, &this->links_[i]);
    }
  }

 protected:
  const Font *fallback_;
  Font *behind_[N]{};
  lv_font_t links_[N]{};
};

}  // namespace esphome::font
#endif
