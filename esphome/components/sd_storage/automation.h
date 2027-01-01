#pragma once

#ifdef USE_ESP_IDF

#include "esphome/core/automation.h"
#include "esphome/core/log.h"
#include "esphome/core/defines.h"
#include "sd_storage_base.h"

#if defined(USE_SD_STORAGE_SDMMC)
#include "sd_storage.h"
#endif

#if defined(USE_SD_STORAGE_SPI)
#include "sd_storage_spi.h"
#endif

namespace esphome::sd_storage {

static const char *const TAG = "sd_storage.automation";

// Triggers -- work with both SdMmc and SdSpi via SdStorageBase
class CardMountedTrigger : public Trigger<const char *> {
 public:
  explicit CardMountedTrigger(SdStorageBase *parent) {
    parent->add_on_mounted_callback([this](const char *mount_path) { this->trigger(mount_path); });
  }
};

class CardRemovedTrigger : public Trigger<> {
 public:
  explicit CardRemovedTrigger(SdStorageBase *parent) {
    parent->add_on_removed_callback([this]() { this->trigger(); });
  }
};

class CardInsertedTrigger : public Trigger<> {
 public:
  explicit CardInsertedTrigger(SdStorageBase *parent) {
    parent->add_on_inserted_callback([this]() { this->trigger(); });
  }
};

// Actions
template<typename... Ts> class MountCardAction : public Action<Ts...> {
 public:
  explicit MountCardAction(SdStorageBase *parent) : parent_(parent) {}

  void play(Ts... x) override { this->parent_->start_mount_(); }

 protected:
  SdStorageBase *parent_;
};

template<typename... Ts> class UnmountCardAction : public Action<Ts...> {
 public:
  explicit UnmountCardAction(SdStorageBase *parent) : parent_(parent) {}

  void play(Ts... x) override { this->parent_->log_unmount_(this->parent_->unmount()); }

 protected:
  SdStorageBase *parent_;
};

template<typename... Ts> class ListFilesAction : public Action<Ts...> {
 public:
  explicit ListFilesAction(SdStorageBase *parent) : parent_(parent) {}

  TEMPLATABLE_VALUE(const char *, path)

  void play(Ts... x) override {
    const char *path = this->path_.value(x...);
    if (path == nullptr || path[0] == '\0')
      path = "/";  // FAT root; get_mount_path() is the absolute VFS path, wrong for list_dir()

    this->parent_->log_list_dir_start_(path);
    this->parent_->log_list_dir_result_(this->parent_->list_dir(path, &SdStorageBase::log_list_dir_entry, nullptr));
  }

 protected:
  SdStorageBase *parent_;
};

// Condition
template<typename... Ts> class CardMountedCondition : public Condition<Ts...> {
 public:
  explicit CardMountedCondition(SdStorageBase *parent) : parent_(parent) {}

  bool check(Ts... x) override { return this->parent_->is_mounted(); }

 protected:
  SdStorageBase *parent_;
};

#ifdef USE_SD_STORAGE_SPI_RUNTIME
template<typename... Ts> class SpiReadAction : public Action<Ts...> {
 public:
  explicit SpiReadAction(SdSpi *parent) : parent_(parent) {}

  Trigger<int, int, int, uint32_t, bool, std::string> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    const bool board_slot = this->parent_->onboard_present();
    this->read_trigger_.trigger(this->parent_->spi_active() ? 1 : 0, this->parent_->bus_host(),
                                this->parent_->cs_number(), this->parent_->khz(), board_slot,
                                std::string(this->parent_->spi_state_text()));
  }

 protected:
  SdSpi *parent_;
  Trigger<int, int, int, uint32_t, bool, std::string> read_trigger_;
};

template<typename... Ts> class SpiBusUsableCondition : public Condition<Ts...> {
 public:
  explicit SpiBusUsableCondition(SdSpi *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, bus)

  bool check(const Ts &...x) override {
    return SdSpi::bus_usable_for_card(SdSpi::bus_by_host(this->bus_.value(x...)), this->parent_);
  }

 protected:
  SdSpi *parent_;
};
#endif

}  // namespace esphome::sd_storage

#endif  // USE_ESP_IDF
