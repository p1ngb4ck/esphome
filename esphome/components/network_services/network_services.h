#pragma once

#include "esphome/core/defines.h"
#include "esphome/core/component.h"

namespace esphome::network_services {

class NetworkServices : public Component {
 public:
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }
};

}
