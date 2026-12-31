#pragma once

#include "esphome/core/defines.h"
#ifdef USE_ESP32

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome::esp32_hosted {

enum class CoprocessorFirmware : uint8_t { UNKNOWN = 0, STOCK = 1, OFFLOAD = 2, MINIMAL = 3 };

enum class Transport : uint8_t { SDIO = 0, SPI = 1, SPI_HD = 2 };

/// The offload firmware's partition table needs this much flash
static constexpr uint8_t OFFLOAD_FLASH_MB = 4;

class Esp32Hosted final : public Component {
 public:
  Esp32Hosted();
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::BUS; }
  bool can_proceed() override { return this->state_ != STATE_CONNECTING; }

  void set_transport(Transport transport) { this->transport_ = transport; }
  void set_reset_pin(int pin) { this->reset_pin_ = pin; }
  void set_clk_pin(int pin) { this->clk_pin_ = pin; }
  void set_cmd_pin(int pin) { this->cmd_pin_ = pin; }
  void set_d0_pin(int pin) { this->d0_pin_ = pin; }
  void set_d1_pin(int pin) { this->d1_pin_ = pin; }
  void set_d2_pin(int pin) { this->d2_pin_ = pin; }
  void set_d3_pin(int pin) { this->d3_pin_ = pin; }
  void set_bus_width(int width) { this->bus_width_ = width; }
  void set_slot(int slot) { this->slot_ = slot; }
  void set_sdio_frequency(float frequency) { this->frequency_khz_ = static_cast<uint32_t>(frequency / 1000.0f); }
  void set_mosi_pin(int pin) { this->mosi_pin_ = pin; }
  void set_miso_pin(int pin) { this->miso_pin_ = pin; }
  void set_cs_pin(int pin) { this->cs_pin_ = pin; }
  void set_handshake_pin(int pin) { this->handshake_pin_ = pin; }
  void set_data_ready_pin(int pin) { this->data_ready_pin_ = pin; }
  void set_spi_mode(int mode) { this->spi_mode_ = mode; }
  void set_frequency(float frequency) { this->frequency_mhz_ = static_cast<uint32_t>(frequency / 1000000.0f); }
  void set_c6_clk_pin(int pin) { this->c6_spi_pins_[0] = static_cast<int8_t>(pin); }
  void set_c6_mosi_pin(int pin) { this->c6_spi_pins_[1] = static_cast<int8_t>(pin); }
  void set_c6_miso_pin(int pin) { this->c6_spi_pins_[2] = static_cast<int8_t>(pin); }
  void set_c6_cs_pin(int pin) { this->c6_spi_pins_[3] = static_cast<int8_t>(pin); }
  void set_c6_handshake_pin(int pin) { this->c6_spi_pins_[4] = static_cast<int8_t>(pin); }
  void set_c6_data_ready_pin(int pin) { this->c6_spi_pins_[5] = static_cast<int8_t>(pin); }
  void set_c6_d0_pin(int pin) { this->c6_hd_pins_[0] = static_cast<int8_t>(pin); }
  void set_c6_d1_pin(int pin) { this->c6_hd_pins_[1] = static_cast<int8_t>(pin); }
  void set_c6_d2_pin(int pin) { this->c6_hd_pins_[2] = static_cast<int8_t>(pin); }
  void set_c6_d3_pin(int pin) { this->c6_hd_pins_[3] = static_cast<int8_t>(pin); }
  void set_spi_hd_lines(int lines) { this->spi_hd_lines_ = lines; }
  void set_coprocessor_flash(int megabytes) { this->flash_mb_ = static_cast<uint8_t>(megabytes); }
  bool takes_offload() const { return this->flash_mb_ >= OFFLOAD_FLASH_MB; }

  Transport get_transport() const { return this->transport_; }
  const char *get_transport_name() const;
  bool bus_block(uint8_t *out) const;

  bool is_ready() const { return this->state_ == STATE_READY; }
  bool is_starting() const { return this->state_ == STATE_STARTING || this->state_ == STATE_CONNECTING; }
  CoprocessorFirmware get_firmware() const { return this->firmware_; }
  const char *get_firmware_version() const { return this->version_; }
  void set_minimal_firmware() { this->firmware_ = CoprocessorFirmware::MINIMAL; }
  bool runs_bluetooth_stack() const {
    return this->firmware_ == CoprocessorFirmware::OFFLOAD || this->firmware_ == CoprocessorFirmware::MINIMAL;
  }
  void when_ready(std::function<void()> &&callback);
  void notify_ready();

  /// Both block and run in an own task
  void disconnect();
  bool reconnect();

 protected:
  enum : uint8_t { STATE_STARTING = 0, STATE_CONNECTING = 1, STATE_READY = 2, STATE_FAILED = 3 };
  bool apply_transport_();
  int apply_sdio_();
  int apply_spi_();
  int apply_spi_hd_();
  bool hd_pins_ok_() const;
  void connected_(bool ok);
  void read_firmware_();
  static void connect_task_(void *arg);

  CallbackManager<void()> ready_callbacks_;
  std::atomic<uint8_t> state_{STATE_STARTING};
  std::atomic<CoprocessorFirmware> firmware_{CoprocessorFirmware::UNKNOWN};
  Transport transport_{Transport::SDIO};
  char version_[52]{};
  int reset_pin_{-1};
  int clk_pin_{-1};
  int cmd_pin_{-1};
  int d0_pin_{-1};
  int d1_pin_{-1};
  int d2_pin_{-1};
  int d3_pin_{-1};
  int bus_width_{0};
  int slot_{-1};
  uint32_t frequency_khz_{0};
  int mosi_pin_{-1};
  int miso_pin_{-1};
  int cs_pin_{-1};
  int handshake_pin_{-1};
  int data_ready_pin_{-1};
  int spi_mode_{-1};
  uint32_t frequency_mhz_{0};
  std::array<int8_t, 6> c6_spi_pins_{-1, -1, -1, -1, -1, -1};
  std::array<int8_t, 4> c6_hd_pins_{-1, -1, -1, -1};
  int spi_hd_lines_{4};
  std::atomic<uint8_t> flash_mb_{OFFLOAD_FLASH_MB};
};

static constexpr size_t BUS_BLOCK_SIZE = 32;
static constexpr size_t BUS_BLOCK_ALIGN = 16;

extern Esp32Hosted *global_esp32_hosted;

int connect_to_coprocessor();

using TunnelPause = void (*)(bool paused);
void set_tunnel_pause(TunnelPause pause);
void tunnel_pause(bool paused);

using WifiPause = void (*)(bool paused);
void set_wifi_pause(WifiPause pause);
WifiPause get_wifi_pause();

using C6LogSetter = bool (*)(uint8_t level);
void set_c6_log_setter(C6LogSetter setter);
C6LogSetter get_c6_log_setter();
void register_log_command();

}

#endif
