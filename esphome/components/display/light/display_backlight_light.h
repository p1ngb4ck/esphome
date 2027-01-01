#pragma once

#include "esphome/components/display/display.h"
#include "esphome/components/light/light_output.h"
#include "esphome/components/light/light_state.h"

namespace esphome::display {

class DisplayBacklightLight final : public light::LightOutput {
 public:
  void set_display(Display *display) { this->display_ = display; }
  light::LightTraits get_traits() override {
    auto traits = light::LightTraits();
    traits.set_supported_color_modes({light::ColorMode::BRIGHTNESS});
    return traits;
  }
  void setup_state(light::LightState *state) override {
    this->client_ = this->display_ != nullptr ? this->display_->get_display_client() : nullptr;
    if (this->client_ != nullptr)
      this->client_->set_backlight_control(&DisplayBacklightLight::set_level_, &DisplayBacklightLight::get_level_, state);
  }
  void write_state(light::LightState *state) override {
    if (this->client_ == nullptr)
      return;
    float bright;
    state->current_values_as_brightness(&bright);
    this->client_->write_backlight(bright);
  }

 protected:
  static void set_level_(void *context, float level) {
    auto call = static_cast<light::LightState *>(context)->turn_on();
    call.set_brightness(level);
    call.perform();
  }
  static float get_level_(void *context) {
    return static_cast<light::LightState *>(context)->remote_values.get_brightness();
  }

  Display *display_{nullptr};
  DisplayClient *client_{nullptr};
};

}
