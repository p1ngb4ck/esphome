#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TIME_TIMEZONE

namespace esphome::time {

void nvs_timezone_apply();

}

#endif
