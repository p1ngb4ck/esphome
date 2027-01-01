#pragma once

#include "esphome/core/defines.h"

#ifdef USE_MQTT

namespace esphome::mqtt {

class MQTTClientComponent;

void commands_setup(MQTTClientComponent *client);

}

#endif
