#include "network_services.h"
#include "esphome/core/log.h"

namespace esphome::network_services {

static const char *const TAG = "network_services";

void NetworkServices::dump_config() { ESP_LOGCONFIG(TAG, "Network services"); }

}
