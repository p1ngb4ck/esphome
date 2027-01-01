#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32_VARIANT_ESP32P4

#include "esphome/core/automation.h"
#include "mipi_csi.h"

namespace esphome::mipi_csi {

template<typename... Ts> class SizeReadAction : public Action<Ts...>, public Parented<MipiCsiCamera> {
 public:
  Trigger<bool, int, int> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr) {
      this->read_trigger_.trigger(false, 0, 0);
      return;
    }
    this->read_trigger_.trigger(true, this->parent_->get_width(), this->parent_->get_height());
  }

 protected:
  Trigger<bool, int, int> read_trigger_;
};

}  // namespace esphome::mipi_csi

#endif
