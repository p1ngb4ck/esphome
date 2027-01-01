#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32_HOSTED_RELEASES

#include "esphome/components/esp32_hosted/update/esp32_hosted_update.h"
#include "esphome/components/select/select.h"
#include "esphome/core/component.h"

namespace esphome::esp32_hosted {

class FirmwareSelect final : public select::Select, public Component, public Parented<Esp32HostedUpdate> {
 public:
  void setup() override {
    this->parent_->add_on_state_callback([this]() { this->show_(); });
    this->show_();
  }
  float get_setup_priority() const override { return setup_priority::LATE; }

 protected:
  static constexpr const char *STOCK = "Official (stock)";
  static constexpr const char *OFFLOAD = "Bluetooth offload";

  void control(size_t index) override {
    this->parent_->set_settings(static_cast<CoprocessorFirmware>(index + 1), this->parent_->get_check(),
                                this->parent_->get_channel(), this->parent_->is_automatic());
    this->show_();
  }
  void show_() {
    const bool offload = global_esp32_hosted != nullptr && global_esp32_hosted->takes_offload();
    if (offload != this->offload_) {
      this->offload_ = offload;
      if (offload) {
        this->traits.set_options({STOCK, OFFLOAD});
      } else {
        this->traits.set_options({STOCK});
      }
      this->publish_options();
    }
    const auto kind = static_cast<uint8_t>(this->parent_->get_kind());
    if (kind != 0)
      this->publish_state(static_cast<size_t>(kind - 1));
  }
  bool offload_{true};
};

}

#endif
