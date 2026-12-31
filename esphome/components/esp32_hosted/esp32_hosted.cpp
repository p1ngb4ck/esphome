#include "esp32_hosted.h"
#ifdef USE_ESP32

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <utility>

#include "esphome/core/log.h"

#include <driver/gpio.h>
#include <esp_rom_crc.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <esp_hosted.h>
extern "C" {
#include <esp_hosted_transport_config.h>
#include <eh_host_mcu_transport_init_event.h>
#include <eh_host_mcu_vserial.h>
}

namespace esphome::esp32_hosted {

ESPHOME_LOG_TAG(TAG, "esp32_hosted");

static constexpr uint32_t CONNECT_TASK_STACK = 4096;
static constexpr UBaseType_t CONNECT_TASK_PRIORITY = 23;
static constexpr uint32_t STOCK_SDIO_FRAME = 1536;
static constexpr uint8_t CONNECT_ATTEMPTS = 2;
// esp_hosted asserts on -1, below it skips the reset
static constexpr int RESET_NOT_WIRED = -2;

Esp32Hosted *global_esp32_hosted = nullptr;

Esp32Hosted::Esp32Hosted() { global_esp32_hosted = this; }

#if CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO
int Esp32Hosted::apply_sdio_() {
  struct eh_host_sdio_config config = eh_host_get_default_sdio_config();
  if (this->frequency_khz_ > 0)
    config.clock_freq_khz = this->frequency_khz_;
  if (this->bus_width_ > 0)
    config.bus_width = static_cast<uint8_t>(this->bus_width_);
  if (this->slot_ >= 0)
    config.slot = static_cast<uint8_t>(this->slot_);
  if (this->clk_pin_ >= 0)
    config.pin_clk.pin = this->clk_pin_;
  if (this->cmd_pin_ >= 0)
    config.pin_cmd.pin = this->cmd_pin_;
  if (this->d0_pin_ >= 0)
    config.pin_d0.pin = this->d0_pin_;
  if (this->d1_pin_ >= 0)
    config.pin_d1.pin = this->d1_pin_;
  if (this->d2_pin_ >= 0)
    config.pin_d2.pin = this->d2_pin_;
  if (this->d3_pin_ >= 0)
    config.pin_d3.pin = this->d3_pin_;
  config.pin_reset.pin = this->reset_pin_ >= 0 ? this->reset_pin_ : RESET_NOT_WIRED;
  return eh_host_sdio_set_config(&config);
}
#endif

#if CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SPI || defined(USE_ESP32_HOSTED_SPI_RUNTIME)
int Esp32Hosted::apply_spi_() {
  struct eh_host_spi_config config = eh_host_get_default_spi_config();
  if (this->frequency_mhz_ > 0)
    config.clk_mhz = this->frequency_mhz_;
  if (this->spi_mode_ >= 0)
    config.mode = static_cast<uint8_t>(this->spi_mode_);
  if (this->mosi_pin_ >= 0)
    config.pin_mosi.pin = this->mosi_pin_;
  if (this->miso_pin_ >= 0)
    config.pin_miso.pin = this->miso_pin_;
  if (this->clk_pin_ >= 0)
    config.pin_sclk.pin = this->clk_pin_;
  if (this->cs_pin_ >= 0)
    config.pin_cs.pin = this->cs_pin_;
  if (this->handshake_pin_ >= 0)
    config.pin_handshake.pin = this->handshake_pin_;
  if (this->data_ready_pin_ >= 0)
    config.pin_data_ready.pin = this->data_ready_pin_;
  config.pin_reset.pin = this->reset_pin_ >= 0 ? this->reset_pin_ : RESET_NOT_WIRED;
  return eh_host_spi_set_config(&config);
}
#endif

#ifdef USE_ESP32_HOSTED_SPI_RUNTIME
int Esp32Hosted::apply_spi_hd_() {
  struct eh_host_spi_hd_config config = eh_host_get_default_spi_hd_config();
  config.num_data_lines = static_cast<uint8_t>(this->spi_hd_lines_);
  if (this->frequency_mhz_ > 0)
    config.clk_mhz = this->frequency_mhz_;
  if (this->spi_mode_ >= 0)
    config.mode = static_cast<uint8_t>(this->spi_mode_);
  config.pin_clk.pin = this->clk_pin_;
  config.pin_cs.pin = this->cs_pin_;
  config.pin_data_ready.pin = this->data_ready_pin_;
  config.pin_d0.pin = this->d0_pin_;
  config.pin_d1.pin = this->spi_hd_lines_ >= 2 ? this->d1_pin_ : -1;
  config.pin_d2.pin = this->spi_hd_lines_ == 4 ? this->d2_pin_ : -1;
  config.pin_d3.pin = this->spi_hd_lines_ == 4 ? this->d3_pin_ : -1;
  config.pin_reset.pin = this->reset_pin_ >= 0 ? this->reset_pin_ : RESET_NOT_WIRED;
  return eh_host_spi_hd_set_config(&config);
}
#endif

const char *Esp32Hosted::get_transport_name() const {
  switch (this->transport_) {
    case Transport::SPI:
      return "SPI";
    case Transport::SPI_HD:
      return "SPI-HD";
    default:
      return "SDIO";
  }
}

bool Esp32Hosted::apply_transport_() {
#if defined(USE_ESP32_HOSTED_SPI_RUNTIME)
  const int err = this->transport_ == Transport::SPI      ? this->apply_spi_()
                  : this->transport_ == Transport::SPI_HD ? this->apply_spi_hd_()
                                                          : this->apply_sdio_();
#elif CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO
  const int err = this->apply_sdio_();
#elif CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SPI
  const int err = this->apply_spi_();
#else
  const int err = EH_HOST_TRANSPORT_RC_OK;
#endif
  if (err != EH_HOST_TRANSPORT_RC_OK) {
    ESP_LOGE(TAG, "Transport settings refused: %d", err);
    return false;
  }
  return true;
}

void Esp32Hosted::setup() {
  note_registration(
      [](void *object, void *, void *) {
        if (global_esp32_hosted == object)
          global_esp32_hosted = nullptr;
      },
      this, nullptr, nullptr);
  if (!this->apply_transport_()) {
    this->state_ = STATE_FAILED;
    this->mark_failed();
    return;
  }
  const int rc = esp_hosted_init();
  if (rc != 0) {
    ESP_LOGE(TAG, "Init failed: %d", rc);
    this->state_ = STATE_FAILED;
    this->mark_failed();
    return;
  }
  this->state_ = STATE_CONNECTING;
  if (xTaskCreate(connect_task_, "eh_init", CONNECT_TASK_STACK, this, CONNECT_TASK_PRIORITY, nullptr) != pdPASS) {
    ESP_LOGE(TAG, "No task for the C6 bring-up");
    this->state_ = STATE_FAILED;
    this->mark_failed();
  }
}

static uint32_t coprocessor_frame_size() {
  const uint32_t announced = eh_host_mcu_transport_get_cp_transfer_size();
  return announced != 0 ? announced : STOCK_SDIO_FRAME;
}

static void fit_rpc_to_coprocessor() {
  const uint32_t frame = coprocessor_frame_size();
  if (frame < STOCK_SDIO_FRAME || frame >= ESP_TRANSPORT_SDIO_MAX_BUF_SIZE)
    return;
  auto *ops = const_cast<eh_host_rpc_io_ops_t *>(eh_host_mcu_vserial_get_ops());
  if (ops != nullptr)
    ops->max_payload_len =
        static_cast<uint16_t>(frame - EH_HOSTED_WIRE_HEADER_MAX_BYTES - EH_VSERIAL_TLV_OVERHEAD_BYTES);
}

int connect_to_coprocessor() {
  const int rc = esp_hosted_connect_to_slave();
  if (rc == 0)
    fit_rpc_to_coprocessor();
  return rc;
}

void Esp32Hosted::read_firmware_() {
  this->version_[0] = '\0';
  this->firmware_ = CoprocessorFirmware::UNKNOWN;
  esp_hosted_coprocessor_fwver_t ver{};
  if (esp_hosted_get_coprocessor_fwversion(&ver) != ESP_OK)
    return;
  if (ver.build > 0) {
    snprintf(this->version_, sizeof(this->version_), "%" PRIu32 ".%" PRIu32 ".%" PRIu32 "+xbt.%" PRId32, ver.major1,
             ver.minor1, ver.patch1, ver.build);
    this->firmware_ = CoprocessorFirmware::OFFLOAD;
  } else {
    snprintf(this->version_, sizeof(this->version_), "%" PRIu32 ".%" PRIu32 ".%" PRIu32, ver.major1, ver.minor1,
             ver.patch1);
    this->firmware_ = CoprocessorFirmware::STOCK;
  }
}

void Esp32Hosted::connect_task_(void *arg) {
  auto *self = static_cast<Esp32Hosted *>(arg);
  const bool ok = connect_to_coprocessor() == 0;
  if (ok)
    self->read_firmware_();
  self->defer([self, ok]() { self->connected_(ok); });
  vTaskDelete(nullptr);
}

void Esp32Hosted::disconnect() {
  this->state_ = STATE_FAILED;
  this->firmware_ = CoprocessorFirmware::UNKNOWN;
  this->version_[0] = '\0';
  esp_hosted_deinit();
}

bool Esp32Hosted::reconnect() {
  for (uint8_t attempt = 0; attempt < CONNECT_ATTEMPTS; attempt++) {
    this->disconnect();
    // Held in reset, so it cannot restart by itself in between
    eh_gpio_pin_t reset = {.port = nullptr, .pin = -1};
    if (eh_host_transport_get_reset_config(&reset) == EH_HOST_TRANSPORT_RC_OK && reset.pin >= 0)
      gpio_set_level(static_cast<gpio_num_t>(reset.pin), 0);
    int rc = esp_hosted_init();
    if (rc == 0)
      rc = connect_to_coprocessor();
    if (rc == 0) {
      this->read_firmware_();
      this->state_ = STATE_READY;
      ESP_LOGI(TAG, "The coprocessor is ready");
      return true;
    }
    ESP_LOGE(TAG, "The coprocessor did not come back: %d", rc);
  }
  return false;
}

void Esp32Hosted::connected_(bool ok) {
  if (!ok) {
    this->state_ = STATE_FAILED;
    ESP_LOGE(TAG, "The coprocessor did not come up");
    this->status_set_error();
    return;
  }
  this->state_ = STATE_READY;
  ESP_LOGI(TAG, "Coprocessor firmware %s: %s, frames up to %" PRIu32 " B",
           this->version_[0] != '\0' ? this->version_ : "unknown",
           this->firmware_ == CoprocessorFirmware::OFFLOAD ? "offload"
           : this->firmware_ == CoprocessorFirmware::STOCK ? "stock"
                                                           : "unknown kind",
           coprocessor_frame_size());
  this->notify_ready();
}

void Esp32Hosted::notify_ready() {
  if (this->state_ != STATE_READY)
    return;
  CallbackManager<void()> waiting(std::move(this->ready_callbacks_));
  waiting.call();
}

bool Esp32Hosted::hd_pins_ok_() const {
  const int lines = this->spi_hd_lines_;
  if (this->spi_mode_ < 0 || this->spi_mode_ > 3 || (lines != 1 && lines != 2 && lines != 4))
    return false;
  if (this->c6_spi_pins_[0] < 0 || this->c6_spi_pins_[3] < 0 || this->c6_spi_pins_[5] < 0 || this->c6_hd_pins_[0] < 0)
    return false;
  if (lines >= 2 && this->c6_hd_pins_[1] < 0)
    return false;
  return lines != 4 || (this->c6_hd_pins_[2] >= 0 && this->c6_hd_pins_[3] >= 0);
}

bool Esp32Hosted::bus_block(uint8_t *out) const {
  static constexpr uint32_t MAGIC = 0x53554258;
  static constexpr uint8_t VERSION = 1;
  static constexpr size_t CRC_LEN = 28;
  const bool spi = this->transport_ == Transport::SPI;
  const bool hd = this->transport_ == Transport::SPI_HD;
  if (spi && (this->spi_mode_ < 1 || this->spi_mode_ > 3 ||
              std::any_of(this->c6_spi_pins_.begin(), this->c6_spi_pins_.end(), [](int8_t pin) { return pin < 0; })))
    return false;
  if (hd && !this->hd_pins_ok_())
    return false;
  std::memset(out, 0, BUS_BLOCK_SIZE);
  std::memcpy(out, &MAGIC, sizeof(MAGIC));
  out[4] = VERSION;
  if (hd) {
    const int lines = this->spi_hd_lines_;
    out[5] = 2;
    out[6] = static_cast<uint8_t>(this->spi_mode_);
    out[7] = static_cast<uint8_t>(this->c6_spi_pins_[0]);
    out[8] = static_cast<uint8_t>(this->c6_hd_pins_[0]);
    out[9] = static_cast<uint8_t>(lines >= 2 ? this->c6_hd_pins_[1] : -1);
    out[10] = static_cast<uint8_t>(this->c6_spi_pins_[3]);
    out[11] = static_cast<uint8_t>(-1);
    out[12] = static_cast<uint8_t>(this->c6_spi_pins_[5]);
    out[13] = static_cast<uint8_t>(lines == 4 ? this->c6_hd_pins_[2] : -1);
    out[14] = static_cast<uint8_t>(lines == 4 ? this->c6_hd_pins_[3] : -1);
    out[15] = static_cast<uint8_t>(lines);
  } else {
    out[5] = spi ? 1 : 0;
    out[6] = spi ? static_cast<uint8_t>(this->spi_mode_) : 3;
    for (size_t i = 0; i < this->c6_spi_pins_.size(); i++)
      out[7 + i] = static_cast<uint8_t>(spi ? this->c6_spi_pins_[i] : -1);
  }
  const uint32_t crc = esp_rom_crc32_le(0, out, CRC_LEN);
  std::memcpy(out + CRC_LEN, &crc, sizeof(crc));
  return true;
}

void Esp32Hosted::when_ready(std::function<void()> &&callback) {
  if (this->state_ == STATE_READY) {
    callback();
    return;
  }
  this->ready_callbacks_.add(std::move(callback));
}

void Esp32Hosted::dump_config() {
#ifdef USE_ESP32_HOSTED_SPI_RUNTIME
  struct eh_host_spi_config *spi = nullptr;
  if (this->transport_ == Transport::SPI) {
    if (eh_host_spi_get_config(&spi) == EH_HOST_TRANSPORT_RC_OK && spi != nullptr) {
      ESP_LOGCONFIG(TAG,
                    "ESP32 Hosted (SPI full duplex):\n"
                    "  Mode: %u, clock: %" PRIu32 " MHz\n"
                    "  CLK: %d, MOSI: %d, MISO: %d, CS: %d, handshake: %d, data ready: %d, reset: %d",
                    spi->mode, spi->clk_mhz, spi->pin_sclk.pin, spi->pin_mosi.pin, spi->pin_miso.pin, spi->pin_cs.pin,
                    spi->pin_handshake.pin, spi->pin_data_ready.pin, spi->pin_reset.pin);
    }
    return;
  }
  struct eh_host_spi_hd_config *spi_hd = nullptr;
  if (this->transport_ == Transport::SPI_HD) {
    if (eh_host_spi_hd_get_config(&spi_hd) == EH_HOST_TRANSPORT_RC_OK && spi_hd != nullptr) {
      ESP_LOGCONFIG(TAG,
                    "ESP32 Hosted (SPI half duplex, %u lines):\n"
                    "  Mode: %u, clock: %" PRIu32 " MHz\n"
                    "  CLK: %d, CS: %d, D0-D3: %d %d %d %d, data ready: %d, reset: %d",
                    spi_hd->num_data_lines, spi_hd->mode, spi_hd->clk_mhz, spi_hd->pin_clk.pin, spi_hd->pin_cs.pin,
                    spi_hd->pin_d0.pin, spi_hd->pin_d1.pin, spi_hd->pin_d2.pin, spi_hd->pin_d3.pin,
                    spi_hd->pin_data_ready.pin, spi_hd->pin_reset.pin);
    }
    return;
  }
#endif
#if CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO
  struct eh_host_sdio_config *config = nullptr;
  if (eh_host_sdio_get_config(&config) == EH_HOST_TRANSPORT_RC_OK && config != nullptr) {
    ESP_LOGCONFIG(TAG,
                  "ESP32 Hosted (SDIO):\n"
                  "  Slot: %u, bus width: %u, clock: %" PRIu32 " kHz\n"
                  "  CLK: %d, CMD: %d, D0-D3: %d %d %d %d, reset: %d",
                  config->slot, config->bus_width, config->clock_freq_khz, config->pin_clk.pin, config->pin_cmd.pin,
                  config->pin_d0.pin, config->pin_d1.pin, config->pin_d2.pin, config->pin_d3.pin,
                  config->pin_reset.pin);
  }
#else
  ESP_LOGCONFIG(TAG, "ESP32 Hosted");
#endif
}

static TunnelPause s_tunnel_pause = nullptr;

static void undo_tunnel_pause(void *, void *pause, void *) {
  if (s_tunnel_pause == reinterpret_cast<TunnelPause>(pause))
    s_tunnel_pause = nullptr;
}

void set_tunnel_pause(TunnelPause pause) {
  s_tunnel_pause = pause;
  if (pause != nullptr)
    note_registration(&undo_tunnel_pause, &s_tunnel_pause, reinterpret_cast<void *>(pause), nullptr);
}

void tunnel_pause(bool paused) {
  const TunnelPause pause = s_tunnel_pause;
  if (pause != nullptr)
    pause(paused);
}

static WifiPause s_wifi_pause = nullptr;

static void undo_wifi_pause(void *, void *pause, void *) {
  if (s_wifi_pause == reinterpret_cast<WifiPause>(pause))
    s_wifi_pause = nullptr;
}

void set_wifi_pause(WifiPause pause) {
  s_wifi_pause = pause;
  if (pause != nullptr)
    note_registration(&undo_wifi_pause, &s_wifi_pause, reinterpret_cast<void *>(pause), nullptr);
}

WifiPause get_wifi_pause() { return s_wifi_pause; }

static C6LogSetter s_c6_log_setter = nullptr;

static void undo_c6_log_setter(void *, void *setter, void *) {
  if (s_c6_log_setter == reinterpret_cast<C6LogSetter>(setter))
    s_c6_log_setter = nullptr;
}

void set_c6_log_setter(C6LogSetter setter) {
  s_c6_log_setter = setter;
  if (setter != nullptr)
    note_registration(&undo_c6_log_setter, &s_c6_log_setter, reinterpret_cast<void *>(setter), nullptr);
}

C6LogSetter get_c6_log_setter() { return s_c6_log_setter; }

}

#endif
