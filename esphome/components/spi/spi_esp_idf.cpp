#include "spi.h"

#include <cstring>

#ifdef USE_ESP32
#include <esp_err.h>
#include <esp_private/spi_common_internal.h>  // spi_bus_get_attr()
#include <soc/soc_caps.h>
#endif
#ifdef USE_SPI_PSRAM_DMA
#include <esp_memory_utils.h>
#endif
#ifdef USE_SPI_NVS_PINS
#include <nvs.h>
#include <driver/gpio.h>
#include <cstdio>
#include <cstring>
#include "esphome/components/esp32/gpio.h"
#include "esphome/core/gpio.h"
#ifdef USE_PREFERENCES_BACKUP
#include "esphome/components/preferences/nvs_slots.h"
#endif
#endif

namespace esphome::spi {

#ifdef USE_ESP32
ESPHOME_LOG_TAG(TAG, "spi");
static const size_t MAX_TRANSFER_SIZE = 4092;  // dictated by ESP-IDF API.
static constexpr size_t SHORT_TRANSFER_SIZE = sizeof(spi_transaction_t::tx_data);

#ifdef USE_SPI_NVS_PINS
int nvs_pin(const char *ns, const char *key) {
  if (ns == nullptr || key == nullptr)
    return -1;
  nvs_handle_t handle;
  if (nvs_open(ns, NVS_READONLY, &handle) != ESP_OK)
    return -1;
  int8_t value = -1;
  if (nvs_get_i8(handle, key, &value) != ESP_OK)
    value = -1;
  nvs_close(handle);
  return value;
}

void override_pin(GPIOPin *pin, int number) {
  if (number < 0 || pin == nullptr || !pin->is_internal() || number >= GPIO_NUM_MAX)
    return;
  static_cast<esp32::ESP32InternalGPIOPin *>(pin)->set_pin(static_cast<gpio_num_t>(number));
}

uint8_t nvs_data_lines(const char *ns, const char *lines_key, const char *data2_key, const char *data3_key) {
  const int lines = nvs_pin(ns, lines_key);
  if (lines == 4 && nvs_pin(ns, data2_key) >= 0 && nvs_pin(ns, data3_key) >= 0)
    return 4;
  if (lines == 2)
    return 2;
  return lines == 1 ? 1 : 0;
}

#ifdef USE_PREFERENCES_BACKUP
static constexpr const char *const NVS_SPI_KEYS[] = {"clk",  "mosi", "miso", "lines", "d2", "d3",   "cs",
                                                     "mhz",  "excl", "fmt",  "pkg",   "fs", "board"};
static uint8_t nvs_spi_pins(const void *slot, int8_t *out, uint8_t max) {
  return static_cast<const SPIComponent *>(slot)->used_pins(out, max);
}

static bool nvs_spi_accept(const void *slot, const char *field, long value) {
  return static_cast<const SPIComponent *>(slot)->slot_value_allowed(field, value);
}

static preferences::NvsSlots nvs_spi_buses{.name = "spi_buses",
                                           .keys = NVS_SPI_KEYS,
                                           .key_count = 13,
                                           .u32_key = "pkg fs",
                                           .written = nullptr,
                                           .pins = nvs_spi_pins,
                                           .accept = nvs_spi_accept};

const char *SPIComponent::bus_save(int clk, int mosi, int miso, preferences::NvsSlotsDone &&done, const void *owner) {
  if (this->nvs_namespace_ == nullptr)
    return "not a bus slot";
  if (!this->slot_ready())
    return "bus not started";
  if (this->nvs_board_)
    return "board bus";
  if (clk < 0 || mosi < 0 || clk >= GPIO_NUM_MAX || mosi >= GPIO_NUM_MAX || miso >= GPIO_NUM_MAX ||
      !GPIO_IS_VALID_OUTPUT_GPIO(clk) || !GPIO_IS_VALID_OUTPUT_GPIO(mosi) || (miso >= 0 && !GPIO_IS_VALID_GPIO(miso)))
    return "invalid pin";
  if (clk == mosi || clk == miso || (miso >= 0 && mosi == miso))
    return "same pin";
  if (preferences::nvs_slots_pin_in_use(clk, this) || preferences::nvs_slots_pin_in_use(mosi, this) ||
      preferences::nvs_slots_pin_in_use(miso, this))
    return "pin in use";
  char clk_text[4];
  char mosi_text[4];
  char miso_text[4];
  snprintf(clk_text, sizeof(clk_text), "%d", clk);
  snprintf(mosi_text, sizeof(mosi_text), "%d", mosi);
  snprintf(miso_text, sizeof(miso_text), "%d", miso < 0 ? -1 : miso);
  const char *values[13] = {};
  values[0] = clk_text;
  values[1] = mosi_text;
  values[2] = miso_text;
  return preferences::nvs_slots_save(&nvs_spi_buses, this, values, std::move(done), owner);
}

const char *SPIComponent::bus_remove(preferences::NvsSlotsDone &&done, const void *owner) {
  if (this->nvs_namespace_ == nullptr)
    return "not a bus slot";
  if (!this->slot_ready())
    return "bus not started";
  if (this->nvs_board_)
    return "board bus";
  return preferences::nvs_slots_clear(&nvs_spi_buses, this, std::move(done), owner);
}

const char *SPIComponent::bus_read(preferences::NvsSlotsDone &&done, const void *owner) {
  if (this->nvs_namespace_ == nullptr)
    return "not a bus slot";
  return preferences::nvs_slots_load(&nvs_spi_buses, this, std::move(done), owner);
}

uint8_t SPIComponent::bus_slots(SPIComponent **out, uint8_t max) {
  if (out == nullptr)
    return 0;
  void *slots[preferences::NvsSlots::MAX_SLOTS];
  const uint8_t found =
      preferences::nvs_slots_list(nvs_spi_buses.name, slots, nullptr, preferences::NvsSlots::MAX_SLOTS);
  uint8_t count = 0;
  for (uint8_t i = 0; i < found && count < max; i++) {
    if (slots[i] != nullptr)
      out[count++] = static_cast<SPIComponent *>(slots[i]);
  }
  return count;
}
#endif

bool SPIComponent::device_usable() const {
  return this->slot_ready() && this->is_configured() && !this->is_failed() && this->using_hw_ &&
         Utility::get_pin_no(this->sdi_pin_) >= 0;
}

const char *SPIComponent::slot_device_claim(const void *user, const char *name, bool exclusive) {
  const char *refusal = this->bus_claim(user, name, exclusive);
  if (refusal == nullptr)
    this->slot_device_ = user;
  return refusal;
}

bool SPIComponent::slot_value_allowed(const char *field, long value) const {
  const bool own_exclusive = this->slot_device_ != nullptr && this->exclusive_user_ == this->slot_device_;
  const bool own_shared = this->slot_device_ != nullptr && !own_exclusive;
  const bool other_exclusive = this->exclusive_user_ != nullptr && !own_exclusive;
  const bool others = other_exclusive || this->shared_users_ > (own_shared ? 1 : 0);
  const auto stored = static_cast<int8_t>(value);
  bool allowed = true;
  if (strcmp(field, "cs") == 0 && stored >= 0)
    allowed = !other_exclusive && !(others && nvs_pin(this->nvs_namespace_, "excl") == 1);
  else if (strcmp(field, "excl") == 0 && stored == 1)
    allowed = !others;
  if (!allowed)
    ESP_LOGW(TAG, "%s.%s=%d not taken: other devices use the bus", this->nvs_namespace_, field, stored);
  return allowed;
}

uint8_t SPIComponent::used_pins(int8_t *out, uint8_t max) const {
  if (this->nvs_namespace_ == nullptr || !this->slot_ready())
    return 0;
  uint8_t count = 0;
  for (GPIOPin *pin : {this->clk_pin_, this->sdo_pin_, this->sdi_pin_}) {
    const int number = Utility::get_pin_no(pin);
    if (number >= 0 && count < max)
      out[count++] = static_cast<int8_t>(number);
  }
  for (int8_t number : {this->nvs_data2_, this->nvs_data3_, this->nvs_cs_}) {
    if (number >= 0 && count < max)
      out[count++] = number;
  }
  return count;
}

void SPIComponent::set_nvs_pins(const char *ns, const char *clk_key, const char *mosi_key, const char *miso_key,
                                const char *data2_key, const char *data3_key, const char *lines_key) {
  this->nvs_namespace_ = ns;
  this->nvs_clk_key_ = clk_key;
  this->nvs_mosi_key_ = mosi_key;
  this->nvs_miso_key_ = miso_key;
  this->nvs_data2_key_ = data2_key;
  this->nvs_data3_key_ = data3_key;
  this->nvs_lines_key_ = lines_key;
#ifdef USE_PREFERENCES_BACKUP
  preferences::nvs_slots_add(&nvs_spi_buses, ns, this);
#endif
}

static void nvs_bus_pin(GPIOPin *&pin, int number, gpio::Flags flags) {
  if (pin == nullptr) {
    if (number >= 0 && number < GPIO_NUM_MAX)
      pin = internal_pin_from_number(number, flags);
    return;
  }
  override_pin(pin, number);
}

void SPIComponent::apply_nvs_pins_() {
  if (this->nvs_namespace_ == nullptr)
    return;
  this->nvs_board_ = nvs_pin(this->nvs_namespace_, "board") > 0;
  this->nvs_cs_ = static_cast<int8_t>(nvs_pin(this->nvs_namespace_, "cs"));
  this->nvs_data2_ = static_cast<int8_t>(nvs_pin(this->nvs_namespace_, this->nvs_data2_key_));
  this->nvs_data3_ = static_cast<int8_t>(nvs_pin(this->nvs_namespace_, this->nvs_data3_key_));
  nvs_bus_pin(this->clk_pin_, nvs_pin(this->nvs_namespace_, this->nvs_clk_key_), gpio::FLAG_OUTPUT);
  nvs_bus_pin(this->sdo_pin_, nvs_pin(this->nvs_namespace_, this->nvs_mosi_key_), gpio::FLAG_OUTPUT);
  nvs_bus_pin(this->sdi_pin_, nvs_pin(this->nvs_namespace_, this->nvs_miso_key_), gpio::FLAG_INPUT);
  const uint8_t lines =
      nvs_data_lines(this->nvs_namespace_, this->nvs_lines_key_, this->nvs_data2_key_, this->nvs_data3_key_);
  if (lines == 4 && this->sdo_pin_ != nullptr && this->sdi_pin_ != nullptr) {
    this->data_pins_ = {static_cast<uint8_t>(Utility::get_pin_no(this->sdo_pin_)),
                        static_cast<uint8_t>(Utility::get_pin_no(this->sdi_pin_)),
                        static_cast<uint8_t>(nvs_pin(this->nvs_namespace_, this->nvs_data2_key_)),
                        static_cast<uint8_t>(nvs_pin(this->nvs_namespace_, this->nvs_data3_key_))};
  } else if (lines == 1 || lines == 2) {
    this->data_pins_.clear();
  }
}
#endif

#ifdef USE_SPI_PSRAM_DMA
static uint32_t get_psram_dma_flags(bool enabled, const void *tx_buffer) {
  if (enabled && tx_buffer != nullptr && esp_ptr_dma_ext_capable(tx_buffer))
    return SPI_TRANS_DMA_USE_PSRAM;
  return 0;
}
#endif

class SPIDelegateHw : public SPIDelegate {
 public:
  SPIDelegateHw(SPIInterface channel, uint32_t data_rate, SPIBitOrder bit_order, SPIMode mode, GPIOPin *cs_pin,
                bool release_device, bool write_only)
      : SPIDelegate(data_rate, bit_order, mode, cs_pin),
        channel_(channel),
        release_device_(release_device),
        write_only_(write_only) {
    if (!this->release_device_)
      add_device_();

    if (this->write_only_) {
      ESP_LOGV(TAG, "SPI device with CS pin %d using half-duplex mode (write-only)",
               Utility::get_pin_no(this->cs_pin_));
    }
  }

  bool is_ready() override { return this->handle_ != nullptr; }

  void begin_transaction() override {
    if (this->release_device_)
      this->add_device_();
    if (this->is_ready()) {
      if (spi_device_acquire_bus(this->handle_, portMAX_DELAY) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to acquire SPI bus");
      }
      SPIDelegate::begin_transaction();
    } else {
      ESP_LOGW(TAG, "SPI device not ready, cannot begin transaction");
    }
  }

  void end_transaction() override {
    if (this->is_ready()) {
      SPIDelegate::end_transaction();
      spi_device_release_bus(this->handle_);
      if (this->release_device_) {
        spi_bus_remove_device(this->handle_);
        this->handle_ = nullptr;  // reset handle to indicate no device is registered
      }
    }
  }

  ~SPIDelegateHw() override {
    esp_err_t const err = spi_bus_remove_device(this->handle_);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Remove device failed - err %X", err);
    }
  }

  // do a transfer. either txbuf or rxbuf (but not both) may be null.
  // transfers above the maximum size will be split.
  // TODO - make use of the queue for interrupt transfers to provide a (short) pipeline of blocks
  // when splitting is required.
  void transfer(const uint8_t *txbuf, uint8_t *rxbuf, size_t length) override {
    if (rxbuf != nullptr && this->write_only_) {
      ESP_LOGE(TAG, "Attempted read from write-only channel");
      return;
    }
    if (length != 0 && length <= SHORT_TRANSFER_SIZE) {
      this->transfer_short_(txbuf, rxbuf, length);
      return;
    }
    size_t tail = 0;
#ifndef SOC_GDMA_SUPPORTED
    // Without GDMA, DMA writes an aligned receive buffer in 4-byte units, past its end unless the length is a
    // multiple of 4 (ESP-IDF copies an unaligned buffer). The last bytes go through the short path instead.
    if (rxbuf != nullptr && (reinterpret_cast<uintptr_t>(rxbuf) & 3) == 0)
      tail = length & 3;
    length -= tail;
#endif
    spi_transaction_t desc = {};
#ifdef USE_SPI_PSRAM_DMA
    const uint32_t psram_flags = rxbuf == nullptr ? get_psram_dma_flags(this->psram_dma_, txbuf) : 0;
#endif
    while (length != 0) {
#ifdef USE_SPI_PSRAM_DMA
      desc.flags = psram_flags;
#endif
      size_t const partial = std::min(length, MAX_TRANSFER_SIZE);
      desc.length = partial * 8;
      desc.rxlength = this->write_only_ ? 0 : partial * 8;
      desc.tx_buffer = txbuf;
      desc.rx_buffer = rxbuf;
      if (!this->transmit_(&desc))
        return;
#ifdef USE_SPI_PSRAM_DMA
      if ((desc.flags & SPI_TRANS_DMA_TX_FAIL) != 0) {
        ESP_LOGE(TAG, "PSRAM DMA TX underflow");
        return;
      }
#endif
      length -= partial;
      if (txbuf != nullptr)
        txbuf += partial;
      if (rxbuf != nullptr)
        rxbuf += partial;
    }
    if (tail != 0)
      this->transfer_short_(txbuf, rxbuf, tail);
  }

  void write(uint16_t data, size_t num_bits) override {
    spi_transaction_ext_t desc = {};
    desc.command_bits = num_bits;
    desc.base.flags = SPI_TRANS_VARIABLE_CMD;
    desc.base.cmd = data;
    esp_err_t err = spi_device_polling_start(this->handle_, (spi_transaction_t *) &desc, portMAX_DELAY);
    if (err == ESP_OK) {
      err = spi_device_polling_end(this->handle_, portMAX_DELAY);
    }

    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Transmit failed - err %X", err);
    }
  }

  /**
   * Write command, address and data
   * @param cmd_bits Number of bits to write in the command phase
   * @param cmd The command value to write
   * @param addr_bits Number of bits to write in addr phase
   * @param address Address data
   * @param data Remaining data bytes
   * @param length Number of data bytes
   * @param bus_width The number of data lines to use
   */
  void write_cmd_addr_data(size_t cmd_bits, uint32_t cmd, size_t addr_bits, uint32_t address, const uint8_t *data,
                           size_t length, uint8_t bus_width) override {
    spi_transaction_ext_t desc = {};
    if (length == 0 && cmd_bits == 0 && addr_bits == 0) {
      esph_log_w(TAG, "Nothing to transfer");
      return;
    }
    desc.base.flags = SPI_TRANS_VARIABLE_ADDR | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_DUMMY;
    if (bus_width == 4) {
      desc.base.flags |= SPI_TRANS_MODE_QIO;
    } else if (bus_width == 8) {
      desc.base.flags |= SPI_TRANS_MODE_OCT;
    }
    desc.command_bits = cmd_bits;
    desc.address_bits = addr_bits;
    desc.dummy_bits = 0;
    desc.base.rxlength = 0;
    desc.base.cmd = cmd;
    desc.base.addr = address;
#ifdef USE_SPI_PSRAM_DMA
    const uint32_t transaction_flags = desc.base.flags | get_psram_dma_flags(this->psram_dma_, data);
#endif
    do {
#ifdef USE_SPI_PSRAM_DMA
      desc.base.flags = transaction_flags;
#endif
      size_t chunk_size = std::min(length, MAX_TRANSFER_SIZE);
      if (data != nullptr && chunk_size != 0) {
        desc.base.length = chunk_size * 8;
        desc.base.tx_buffer = data;
        length -= chunk_size;
        data += chunk_size;
      } else {
        length = 0;
        desc.base.length = 0;
      }
      esp_err_t err = spi_device_polling_start(this->handle_, (spi_transaction_t *) &desc, portMAX_DELAY);
      if (err == ESP_OK) {
        err = spi_device_polling_end(this->handle_, portMAX_DELAY);
      }
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "Transmit failed - err %X", err);
        return;
      }
#ifdef USE_SPI_PSRAM_DMA
      if ((desc.base.flags & SPI_TRANS_DMA_TX_FAIL) != 0) {
        ESP_LOGE(TAG, "PSRAM DMA TX underflow");
        return;
      }
#endif
      // if more data is to be sent, skip the command and address phases.
      desc.command_bits = 0;
      desc.address_bits = 0;
    } while (length != 0);
  }

  void transfer(uint8_t *ptr, size_t length) override { this->transfer(ptr, ptr, length); }

  uint8_t transfer(uint8_t data) override {
    uint8_t rxbuf = 0;
    this->transfer(&data, &rxbuf, 1);
    return rxbuf;
  }

  void write16(uint16_t data) override { this->write(data, 16); }

  void write_array(const uint8_t *ptr, size_t length) override { this->transfer(ptr, nullptr, length); }

  void write_array16(const uint16_t *data, size_t length) override {
    if (this->bit_order_ == BIT_ORDER_LSB_FIRST) {
      this->write_array((uint8_t *) data, length * 2);
    } else {
      uint16_t buffer[MAX_TRANSFER_SIZE / 2];
      while (length != 0) {
        size_t const partial = std::min(length, MAX_TRANSFER_SIZE / 2);
        for (size_t i = 0; i != partial; i++) {
          buffer[i] = SPI_SWAP_DATA_TX(*data++, 16);
        }
        this->write_array((const uint8_t *) buffer, partial * 2);
        length -= partial;
      }
    }
  }

  void read_array(uint8_t *ptr, size_t length) override { this->transfer(nullptr, ptr, length); }

 protected:
  // A buffer on the stack is often not aligned for DMA, and ESP-IDF would allocate an aligned copy of it for every
  // transfer; the descriptor's own data fields need no copy
  void transfer_short_(const uint8_t *txbuf, uint8_t *rxbuf, size_t length) {
    spi_transaction_t desc = {};
    desc.length = length * 8;
    desc.rxlength = this->write_only_ ? 0 : length * 8;
    if (txbuf != nullptr) {
      desc.flags = SPI_TRANS_USE_TXDATA;
      memcpy(desc.tx_data, txbuf, length);
    }
    if (rxbuf != nullptr)
      desc.flags |= SPI_TRANS_USE_RXDATA;
    if (this->transmit_(&desc) && rxbuf != nullptr)
      memcpy(rxbuf, desc.rx_data, length);
  }

  // polling is used as it has about 10% less overhead than queuing an interrupt transfer
  bool transmit_(spi_transaction_t *desc) {
    esp_err_t err = spi_device_polling_start(this->handle_, desc, portMAX_DELAY);
    if (err == ESP_OK) {
      err = spi_device_polling_end(this->handle_, portMAX_DELAY);
    }
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Transmit failed - err %X", err);
      return false;
    }
    return true;
  }

  bool add_device_() {
    spi_device_interface_config_t config = {};
    config.mode = static_cast<uint8_t>(this->mode_);
    config.clock_speed_hz = static_cast<int>(this->data_rate_);
    config.spics_io_num = -1;
    config.flags = 0;
    config.queue_size = 1;
    config.pre_cb = nullptr;
    config.post_cb = nullptr;
    if (this->bit_order_ == BIT_ORDER_LSB_FIRST)
      config.flags |= SPI_DEVICE_BIT_LSBFIRST;
    if (this->write_only_)
      config.flags |= SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_NO_DUMMY;
    esp_err_t const err = spi_bus_add_device(this->channel_, &config, &this->handle_);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Add device failed - err %X", err);
      return false;
    }
    return true;
  }

  SPIInterface channel_{};
  spi_device_handle_t handle_{};
  bool release_device_{false};
  bool write_only_{false};
};

bool SPIComponent::setup_hw_bus_() {
  spi_bus_config_t buscfg = {};
  buscfg.sclk_io_num = Utility::get_pin_no(this->clk_pin_);
  buscfg.flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_SCLK;
  const auto &data_pins = this->data_pins_;
  if (data_pins.empty()) {
    buscfg.mosi_io_num = Utility::get_pin_no(this->sdo_pin_);
    buscfg.miso_io_num = Utility::get_pin_no(this->sdi_pin_);
    buscfg.quadwp_io_num = -1;
    buscfg.quadhd_io_num = -1;
  } else {
    buscfg.data0_io_num = data_pins[0];
    buscfg.data1_io_num = data_pins[1];
    buscfg.data2_io_num = data_pins[2];
    buscfg.data3_io_num = data_pins[3];
    if (data_pins.size() == 8) {
      buscfg.data4_io_num = data_pins[4];
      buscfg.data5_io_num = data_pins[5];
      buscfg.data6_io_num = data_pins[6];
      buscfg.data7_io_num = data_pins[7];
      buscfg.flags |= SPICOMMON_BUSFLAG_OCTAL;
    } else {
      buscfg.data4_io_num = -1;
      buscfg.data5_io_num = -1;
      buscfg.data6_io_num = -1;
      buscfg.data7_io_num = -1;
      buscfg.flags |= SPICOMMON_BUSFLAG_QUAD;
    }
  }
  buscfg.max_transfer_sz = MAX_TRANSFER_SIZE;
  auto err = spi_bus_initialize(this->interface_, &buscfg, SPI_DMA_CH_AUTO);
  // INVALID_STATE also means another driver claimed the peripheral; only an existing master bus can take devices
  if (err == ESP_ERR_INVALID_STATE && spi_bus_get_attr(this->interface_) != nullptr) {
    ESP_LOGW(TAG, "Bus already initialized by another driver, configured pins ignored");
  } else if (err != ESP_OK) {
    ESP_LOGE(TAG, "Bus init failed: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

SPIDelegate *SPIComponent::new_hw_delegate_(uint32_t data_rate, SPIBitOrder bit_order, SPIMode mode, GPIOPin *cs_pin,
                                            bool release_device, bool write_only) {
  return new SPIDelegateHw(this->interface_, data_rate, bit_order, mode, cs_pin, release_device,  // NOLINT
                           write_only || Utility::get_pin_no(this->sdi_pin_) == -1);
}

#endif  // USE_ESP32
}  // namespace esphome::spi
