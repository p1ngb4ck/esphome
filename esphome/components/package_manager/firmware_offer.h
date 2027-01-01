#pragma once

#include <cstdint>
#include <string>

namespace esphome::package_manager {

enum class UpdateChannel : uint8_t { STABLE, BETA, DEV };

struct FirmwareOffer {
  uint32_t id{0};
  std::string release;
  UpdateChannel channel{UpdateChannel::STABLE};
  uint32_t published{0};
  uint16_t revision_min{0};
  uint16_t revision_max{0};
  std::string url;
  uint32_t size{0};
  uint8_t sha256[32]{};

  bool valid() const { return this->id != 0; }
};

struct FirmwareFile {
  std::string path;
  uint32_t id{0};
  uint16_t revision_min{0};
  uint16_t revision_max{0};
  uint32_t size{0};
  uint16_t packages{0};
  std::string problem;
};

const char *channel_name(UpdateChannel channel);
bool channel_from_name(const char *name, UpdateChannel &channel);

}
