#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome::mdns {

struct RuntimeTxt {
  const char *key;
  const char *value;
};

bool add_runtime_service(const char *service_type, const char *proto, uint16_t port, const RuntimeTxt *txt,
                         size_t count);
void remove_runtime_service(const char *service_type, const char *proto);

}
