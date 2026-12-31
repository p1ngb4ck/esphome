#pragma once

#include "package_store.h"

#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)

#include <cstddef>
#include <cstdint>

namespace esphome::package_manager {

// [image][UpdateFileHead][names][setup][table][tail][UpdateFileFooter]
static constexpr uint32_t UPDATE_FILE_MAGIC = 0x46555345;
static constexpr uint32_t UPDATE_FILE_END_MAGIC = 0x45555345;
static constexpr uint32_t UPDATE_FILE_VERSION = 1;
static constexpr uint32_t UPDATE_FILE_TABLE = 0xC00;
static constexpr uint32_t UPDATE_FILE_SETUP_MAX = 128 * 1024;

struct __attribute__((packed)) UpdateFileHead {
  uint32_t magic;
  uint32_t version;
  uint32_t firmware_id;
  uint32_t image_size;
  uint32_t tree_size;
  uint32_t bundle_size;
  uint32_t disk_size;
  uint32_t names_size;
  uint32_t setup_size;
  uint16_t revision_min;
  uint16_t revision_max;
  uint8_t image_sha256[32];
  uint8_t tail_sha256[32];
  uint8_t table_sha256[32];
  uint8_t setup_sha256[32];
};
static_assert(sizeof(UpdateFileHead) == 168);

struct __attribute__((packed)) UpdateFileFooter {
  uint32_t magic;
  uint32_t head;
};
static_assert(sizeof(UpdateFileFooter) == 8);

constexpr uint64_t update_file_sectors(uint32_t size) {
  return (static_cast<uint64_t>(size) + STORE_SECTOR - 1) / STORE_SECTOR * STORE_SECTOR;
}

constexpr uint64_t update_file_tail(const UpdateFileHead &head) {
  return update_file_sectors(head.tree_size) + update_file_sectors(head.bundle_size);
}

/// From the head to the tail
constexpr uint64_t update_file_front(const UpdateFileHead &head) {
  return static_cast<uint64_t>(sizeof(UpdateFileHead)) + head.names_size + head.setup_size + UPDATE_FILE_TABLE;
}

/// Everything that follows the image
constexpr uint64_t update_file_block(const UpdateFileHead &head) {
  return update_file_front(head) + update_file_tail(head) + sizeof(UpdateFileFooter);
}

/// The sizes of the head fill exactly what follows the image
constexpr bool update_file_fits(const UpdateFileHead &head, uint64_t block_size) {
  const bool packages = head.names_size != 0;
  return head.magic == UPDATE_FILE_MAGIC && head.image_size != 0 && packages == (head.tree_size != 0) &&
         packages == (head.bundle_size != 0) && head.setup_size <= UPDATE_FILE_SETUP_MAX &&
         update_file_block(head) == block_size;
}

}

#endif
