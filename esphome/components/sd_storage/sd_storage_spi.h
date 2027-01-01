#pragma once

#include "esphome/core/defines.h"

#ifdef USE_SD_STORAGE_SPI

#include "sd_storage_base.h"
#include "esphome/core/gpio.h"
#include "esphome/components/spi/spi.h"

#ifdef USE_ESP_IDF
#include "sdmmc_cmd.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#endif

namespace esphome::sd_storage {

class SdSpi : public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW, spi::CLOCK_PHASE_LEADING,
                                    spi::DATA_RATE_10MHZ>,
              public SdStorageBase {
 public:
  enum class ErrorCode : uint8_t {
    ERROR_CODE_MOUNT,
    ERROR_CODE_NO_CARD,
  };

  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  bool teardown() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  void set_mode_1bit(bool mode_1bit) { this->mode_1bit_ = mode_1bit; }
  void set_spi_interface(SPIInterface interface) { this->spi_interface_ = interface; }
  void set_data1_pin(GPIOPin *pin) { this->data1_pin_ = pin; }
  void set_data2_pin(GPIOPin *pin) { this->data2_pin_ = pin; }

  uint8_t get_capabilities() const override {
#if defined(USE_ESP32) && defined(USE_STORAGE_WORKER_TASK)
    return storage::StorageCaps::STORAGE_CAP_IO_TASK_SAFE | storage::StorageCaps::STORAGE_CAP_RENAME;
#else
    return storage::StorageCaps::STORAGE_CAP_RENAME;
#endif
  }

  storage::StorageError mount() override;
  storage::StorageError unmount() override;

#ifdef USE_SD_STORAGE_SPI_RUNTIME
  enum class SpiState : uint8_t {
    NOT_CONFIGURED,
    ONBOARD,
    PIN_IN_USE,
    DEFERRED,
    MOUNTING,
    MOUNTED,
    NOT_MOUNTED,
    NO_CARD,
    FAILED,
    BUS_GONE,
    BUS_IN_USE,
  };
  static constexpr uint32_t KHZ_MIN = 400;
  static constexpr uint32_t KHZ_MAX = 40000;
  static constexpr uint32_t KHZ_DEFAULT = 10000;

  void set_runtime(bool runtime) { this->runtime_ = runtime; }
  void set_spi_parent(spi::SPIComponent *parent);
  void set_cs_pin_number(int number);
  void set_mhz(float mhz);
  bool claims_path() override;
  bool spi_active() const { return !this->onboard_present_(); }
  bool onboard_present() const { return this->onboard_present_(); }
  int bus_host() const;
  int8_t cs_number() const { return this->cs_number_; }
  uint32_t khz() const { return this->khz_; }
  uint32_t real_khz() const;
  SpiState spi_state();
  const char *spi_state_text();
  void set_reserved_pins(uint64_t mask) { this->reserved_pins_ = mask; }
  bool cs_allowed(int gpio, spi::SPIComponent *bus);
  static spi::SPIComponent *bus_by_host(int host);
  static bool bus_usable_for_card(spi::SPIComponent *bus, const void *card);
  template<typename F> void add_on_state_callback(F &&cb) { this->on_state_.add(std::forward<F>(cb)); }
#endif

 protected:
#ifdef USE_SD_STORAGE_SPI_RUNTIME
  void settings_changed_();
  void apply_settings_();
  bool onboard_present_() const;
  bool cards_busy_() const;
  void mount_result_(storage::StorageError result) override;
  void notify_state_() { this->on_state_.call(); }
  void release_bus_();
  uint64_t reserved_pins_{0};
  spi::SPIComponent *claimed_bus_{nullptr};
  esp_err_t last_err_{ESP_OK};
  uint32_t khz_{KHZ_DEFAULT};
  int8_t cs_number_{-1};
  int8_t cs_active_{-1};
  bool applied_{false};
  bool deferred_{false};
  bool pin_in_use_{false};
  bool bus_gone_{false};
  bool bus_in_use_{false};
  bool tried_{false};
  bool apply_pending_{false};
  LazyCallbackManager<void()> on_state_;
#endif
  bool runtime_{false};

  SdFileHandle *get_handle_pool() override { return this->handle_pool_; }
  storage::StorageError get_free_bytes_impl(uint64_t &free_out) const override;
  uint32_t get_block_size_impl() const override;

  bool update_card_info();

  static const char *error_code_to_str(ErrorCode code);

  bool mode_1bit_{true};
  SPIInterface spi_interface_{};
  GPIOPin *data1_pin_{nullptr};
  GPIOPin *data2_pin_{nullptr};
  ErrorCode init_error_{ErrorCode::ERROR_CODE_MOUNT};

#ifdef USE_ESP_IDF
  sdmmc_card_t *card_{nullptr};
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
  sdspi_dev_handle_t sdspi_handle_{-1};
  // Manual mirror of esp_vfs_fat_sdspi_mount -- same public-API steps, with the probe
  // window between diskio registration and f_mount (see SdMmc::mount_manual_).
  esp_err_t mount_manual_(sdmmc_host_t &host, sdspi_device_config_t &slot_config, uint32_t max_freq_khz);
  storage::StorageError unmount_manual_();
#endif
#endif

  SdFileHandle handle_pool_[MAX_OPEN_FILES]{};
};

}  // namespace esphome::sd_storage

#endif  // USE_SD_STORAGE_SPI
