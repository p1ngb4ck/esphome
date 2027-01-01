#include "c6_serial.h"

#ifdef USE_ESP32_HOSTED_SERIAL

#include "esp32_hosted_update.h"
#include "esphome/components/md5/md5.h"
#include "esphome/components/preferences/nvs_slots.h"
#include "esphome/components/uart/uart_component_esp_idf.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_PACKAGE_MANAGER
#include "esphome/components/package_manager/ids.h"
#endif

#include <driver/gpio.h>
#include <soc/uart_pins.h>

#include <algorithm>
#include <cinttypes>
#include <cstring>

extern "C" int eh_host_port_reset_slave(void);

namespace esphome::esp32_hosted {

ESPHOME_LOG_TAG(TAG, "esp32_hosted.serial");

static constexpr uint8_t SLIP_END = 0xC0;
static constexpr uint8_t SLIP_ESC = 0xDB;
static constexpr uint8_t SLIP_ESC_END = 0xDC;
static constexpr uint8_t SLIP_ESC_ESC = 0xDD;

static constexpr uint8_t OP_FLASH_BEGIN = 0x02;
static constexpr uint8_t OP_FLASH_DATA = 0x03;
static constexpr uint8_t OP_SYNC = 0x08;
static constexpr uint8_t OP_WRITE_REG = 0x09;
static constexpr uint8_t OP_READ_REG = 0x0A;
static constexpr uint8_t OP_SPI_SET_PARAMS = 0x0B;
static constexpr uint8_t OP_SPI_ATTACH = 0x0D;
static constexpr uint8_t OP_CHANGE_BAUDRATE = 0x0F;
static constexpr uint8_t OP_SPI_FLASH_MD5 = 0x13;

static constexpr uint32_t SPI_BASE = 0x60003000;
static constexpr uint32_t SPI_CMD = SPI_BASE;
static constexpr uint32_t SPI_USR = SPI_BASE + 0x18;
static constexpr uint32_t SPI_USR2 = SPI_BASE + 0x20;
static constexpr uint32_t SPI_MISO_DLEN = SPI_BASE + 0x28;
static constexpr uint32_t SPI_W0 = SPI_BASE + 0x58;
static constexpr uint32_t SPI_CMD_USR = 1u << 18;
static constexpr uint32_t SPI_USR_COMMAND_MISO = (1u << 31) | (1u << 28);
static constexpr uint32_t SPI_USR2_RDID = (7u << 28) | 0x9F;
static constexpr int SPI_DONE_READS = 10;
static constexpr uint32_t ID_SIZE_MIN = 0x14;
static constexpr uint32_t ID_SIZE_MAX = 0x1B;

static constexpr uint8_t IMAGE_MAGIC = 0xE9;
static constexpr uint32_t IMAGE_CHIP_OFFSET = 12;
static constexpr uint8_t IMAGE_CHIP_C6 = 0x0D;
static constexpr uint32_t PARTITION_TABLE_OFFSET = 0x8000;
static constexpr uint32_t PARTITION_TABLE_MAX = 0xC00;
static constexpr uint32_t PARTITION_ENTRY = 32;
static constexpr uint8_t PARTITION_MAGIC_0 = 0xAA;
static constexpr uint8_t PARTITION_MAGIC_1 = 0x50;
static constexpr uint32_t ROM_BAUD = 115200;
static constexpr size_t SLIP_CHUNK = 128;
static constexpr size_t READ_CHUNK = 64;
static constexpr size_t FRAME_MAX = 64;
static constexpr uint32_t FLASH_BLOCK = 0x400;
static constexpr uint32_t CHECKSUM_START = 0xEF;
static constexpr uint32_t FLASH_LIMIT = 16u * 1024u * 1024u;
static constexpr uint32_t FLASH_ERASE_BLOCK = 64u * 1024u;
static constexpr uint32_t FLASH_SECTOR = 4096;
static constexpr uint32_t FLASH_PAGE = 256;
static constexpr uint32_t FLASH_STATUS_MASK = 0xFFFF;
static constexpr int SYNC_ATTEMPTS = 40;
static constexpr int WRITE_ATTEMPTS = 3;
static constexpr uint32_t SYNC_TIMEOUT_MS = 100;
static constexpr uint32_t COMMAND_TIMEOUT_MS = 3000;
static constexpr uint32_t ERASE_MS_PER_MB = 40000;
static constexpr uint32_t MD5_MS_PER_MB = 8000;
static constexpr uint32_t BAUD_SETTLE_MS = 50;
static constexpr uint32_t BAUD_APPLY_MS = 1000;
static constexpr uint32_t SYNC_SETTLE_MS = 100;
static constexpr uint32_t BOOT_SETTLE_MS = 100;
static constexpr uint32_t LOG_IDLE_MS = 20;
static constexpr size_t MD5_HEX_LEN = 32;
static constexpr size_t LOG_LINE = 128;
static constexpr char ONBOARD_SET[] = "uart_ports";

static uint32_t scaled_timeout(uint32_t ms_per_mb, uint32_t size) {
  const uint64_t timeout = static_cast<uint64_t>(ms_per_mb) * size / 1000000u;
  return std::max<uint32_t>(static_cast<uint32_t>(timeout), COMMAND_TIMEOUT_MS);
}

static void put_u32(uint8_t *out, uint32_t value) { std::memcpy(out, &value, sizeof(value)); }

static bool onboard_usable(uart::IDFUARTComponent *uart) {
  if (uart == nullptr || uart->is_failed())
    return false;
#ifdef USE_UART_NVS_PINS
  if (!uart->is_configured())
    return false;
#endif
  const uint8_t num = uart->get_hw_serial_number();
  return num != UART_NUM_0 && num < UART_NUM_MAX;
}

uint32_t C6Serial::port_id(const char *name) { return fnv1_hash(name); }

uint8_t C6Serial::ports(const char **names, uart::UARTComponent **uarts, uint8_t max) {
  uint8_t count = 0;
#if defined(USE_PREFERENCES_BACKUP) && defined(USE_UART_NVS_PINS)
  void *slots[PORTS_MAX];
  const char *namespaces[PORTS_MAX];
  const uint8_t onboard = preferences::nvs_slots_list(ONBOARD_SET, slots, namespaces, PORTS_MAX);
  for (uint8_t i = 0; i < onboard && count < max; i++) {
    auto *uart = static_cast<uart::IDFUARTComponent *>(slots[i]);
    if (!onboard_usable(uart))
      continue;
    names[count] = namespaces[i];
    uarts[count++] = uart;
  }
#endif
#ifdef USE_PACKAGE_MANAGER
  const char *usb[PORTS_MAX];
  const uint8_t found = package_manager::list_ids(UART_PORT_ID_TYPE, usb, PORTS_MAX);
  for (uint8_t i = 0; i < found && count < max; i++) {
    auto *uart = static_cast<uart::UARTComponent *>(package_manager::query(usb[i], UART_PORT_ID_TYPE));
    if (uart == nullptr || !uart->is_connected())
      continue;
    names[count] = usb[i];
    uarts[count++] = uart;
  }
#endif
  return count;
}

uart::UARTComponent *C6Serial::port_find(uint32_t id) {
  const char *names[PORTS_MAX];
  uart::UARTComponent *uarts[PORTS_MAX];
  const uint8_t count = ports(names, uarts, PORTS_MAX);
  for (uint8_t i = 0; i < count; i++) {
    if (port_id(names[i]) == id)
      return uarts[i];
  }
  return nullptr;
}

const char *C6Serial::wire_problem(uint32_t port, int boot_pin) {
  if (port_find(port) == nullptr)
    return "UART not available";
  if (boot_pin >= 0 && (boot_pin >= GPIO_NUM_MAX || !GPIO_IS_VALID_OUTPUT_GPIO(boot_pin) ||
                        boot_pin == U0TXD_GPIO_NUM || boot_pin == U0RXD_GPIO_NUM))
    return "invalid boot pin";
  return nullptr;
}

bool C6Serial::image_ok(const uint8_t *image, uint32_t size) {
  if (size <= PARTITION_TABLE_OFFSET + 1 || size > FLASH_LIMIT || image[0] != IMAGE_MAGIC ||
      image[IMAGE_CHIP_OFFSET] != IMAGE_CHIP_C6 || image[IMAGE_CHIP_OFFSET + 1] != 0 ||
      image[PARTITION_TABLE_OFFSET] != PARTITION_MAGIC_0 || image[PARTITION_TABLE_OFFSET + 1] != PARTITION_MAGIC_1) {
    ESP_LOGE(TAG, "No C6 factory image (%" PRIu32 " bytes): nothing stopped, nothing written", size);
    return false;
  }
  return true;
}

bool C6Serial::attach() {
  uart::UARTComponent *uart = port_find(this->port_);
  if (uart == nullptr || !uart->hold()) {
    ESP_LOGE(TAG, "C6 wire: UART not available");
    return false;
  }
  this->uart_ = uart;
  this->port_baud_ = uart->get_baud_rate();
  if (this->port_baud_ != ROM_BAUD) {
    uart->set_baud_rate(ROM_BAUD);
    uart->load_settings(false);
  }
  return true;
}

void C6Serial::detach() {
  if (this->uart_ == nullptr)
    return;
  if (this->uart_->is_connected() && this->uart_->get_baud_rate() != this->port_baud_) {
    this->uart_->set_baud_rate(this->port_baud_);
    this->uart_->load_settings(false);
  }
  this->uart_->release();
  this->uart_ = nullptr;
}

void C6Serial::enter_bootloader() {
  const auto pin = static_cast<gpio_num_t>(this->boot_pin_);
  gpio_set_level(pin, 0);
  gpio_set_direction(pin, GPIO_MODE_OUTPUT_OD);
  gpio_set_level(pin, 0);
  eh_host_port_reset_slave();
  vTaskDelay(pdMS_TO_TICKS(BOOT_SETTLE_MS));
}

void C6Serial::leave_bootloader() {
  gpio_reset_pin(static_cast<gpio_num_t>(this->boot_pin_));
  eh_host_port_reset_slave();
}

bool C6Serial::set_port_baud_(uint32_t baud_rate) {
  this->waiter_ = xTaskGetCurrentTaskHandle();
  ulTaskNotifyTake(pdTRUE, 0);
  this->owner_->serial_defer([this, baud_rate]() {
    if (this->uart_->is_connected()) {
      this->uart_->set_baud_rate(baud_rate);
      this->uart_->load_settings(false);
    }
    xTaskNotifyGive(this->waiter_);
  });
  if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(BAUD_APPLY_MS)) == 0)
    return false;
  vTaskDelay(pdMS_TO_TICKS(BAUD_SETTLE_MS));
  this->flush_input_();
  return this->uart_->is_connected();
}

void C6Serial::flush_input_() {
  uint8_t chunk[READ_CHUNK];
  size_t left = this->uart_->available();
  while (left > 0) {
    const size_t take = std::min(left, sizeof(chunk));
    this->uart_->read_array(chunk, take);
    left -= take;
  }
}

bool C6Serial::write_(const uint8_t *data, size_t len, uint32_t timeout_ms) {
  const uint32_t start = millis();
  while (len > 0) {
    if (!this->uart_->is_connected())
      return false;
    const size_t room = this->uart_->available_for_write();
    if (room == 0) {
      if (millis() - start >= timeout_ms)
        return false;
      vTaskDelay(1);
      continue;
    }
    const size_t take = std::min(len, room);
    this->uart_->write_array(data, take);
    data += take;
    len -= take;
  }
  return true;
}

bool C6Serial::send_(uint8_t op, const uint8_t *head, size_t head_len, const uint8_t *data, size_t data_len,
                     uint32_t checksum, size_t fill) {
  const size_t total = head_len + data_len + fill;
  const uint8_t header[8] = {0,
                             op,
                             static_cast<uint8_t>(total & 0xFF),
                             static_cast<uint8_t>(total >> 8),
                             static_cast<uint8_t>(checksum & 0xFF),
                             static_cast<uint8_t>((checksum >> 8) & 0xFF),
                             static_cast<uint8_t>((checksum >> 16) & 0xFF),
                             static_cast<uint8_t>(checksum >> 24)};
  uint8_t out[SLIP_CHUNK];
  size_t used = 0;
  bool ok = true;
  auto put_byte = [&](uint8_t byte) {
    if (used + 2 > sizeof(out)) {
      ok = ok && this->write_(out, used, COMMAND_TIMEOUT_MS);
      used = 0;
    }
    if (byte == SLIP_END) {
      out[used++] = SLIP_ESC;
      out[used++] = SLIP_ESC_END;
    } else if (byte == SLIP_ESC) {
      out[used++] = SLIP_ESC;
      out[used++] = SLIP_ESC_ESC;
    } else {
      out[used++] = byte;
    }
  };
  out[used++] = SLIP_END;
  for (uint8_t byte : header)
    put_byte(byte);
  for (size_t i = 0; i < head_len; i++)
    put_byte(head[i]);
  for (size_t i = 0; i < data_len; i++)
    put_byte(data[i]);
  for (size_t i = 0; i < fill; i++)
    put_byte(0xFF);
  if (used + 1 > sizeof(out)) {
    ok = ok && this->write_(out, used, COMMAND_TIMEOUT_MS);
    used = 0;
  }
  out[used++] = SLIP_END;
  return ok && this->write_(out, used, COMMAND_TIMEOUT_MS);
}

bool C6Serial::receive_(uint8_t op, uint32_t timeout_ms, uint8_t *out, size_t out_max, size_t *out_len) {
  const uint32_t start = millis();
  uint8_t frame[FRAME_MAX];
  uint8_t chunk[READ_CHUNK];
  size_t len = 0;
  bool in_frame = false;
  bool escaped = false;
  while (millis() - start < timeout_ms) {
    if (!this->uart_->is_connected())
      return false;
    const size_t got = std::min(this->uart_->available(), sizeof(chunk));
    if (got == 0 || !this->uart_->read_array(chunk, got)) {
      vTaskDelay(1);
      continue;
    }
    for (size_t i = 0; i < got; i++) {
      uint8_t byte = chunk[i];
      if (!in_frame) {
        if (byte == SLIP_END) {
          in_frame = true;
          len = 0;
          escaped = false;
        }
        continue;
      }
      if (byte == SLIP_END) {
        if (len >= 8 && frame[0] == 1 && frame[1] == op) {
          std::memcpy(&this->answer_value_, frame + 4, sizeof(this->answer_value_));
          const size_t data_len = std::min<size_t>(len - 8, out_max);
          if (out != nullptr && data_len > 0)
            std::memcpy(out, frame + 8, data_len);
          if (out_len != nullptr)
            *out_len = data_len;
          return true;
        }
        len = 0;
        escaped = false;
        continue;
      }
      if (escaped) {
        byte = byte == SLIP_ESC_END ? SLIP_END : SLIP_ESC;
        escaped = false;
      } else if (byte == SLIP_ESC) {
        escaped = true;
        continue;
      }
      if (len < sizeof(frame))
        frame[len++] = byte;
    }
  }
  return false;
}

bool C6Serial::command_(uint8_t op, const uint8_t *head, size_t head_len, const uint8_t *data, size_t data_len,
                        uint32_t checksum, uint8_t *answer, size_t answer_len, uint32_t timeout_ms, size_t fill) {
  if (!this->send_(op, head, head_len, data, data_len, checksum, fill)) {
    ESP_LOGW(TAG, "Command 0x%02X not sent", op);
    return false;
  }
  uint8_t reply[FRAME_MAX];
  size_t reply_len = 0;
  if (!this->receive_(op, timeout_ms, reply, sizeof(reply), &reply_len)) {
    ESP_LOGW(TAG, "No answer to command 0x%02X", op);
    return false;
  }
  if (reply_len < answer_len + 2 || reply[answer_len] != 0) {
    ESP_LOGW(TAG, "Command 0x%02X refused (%u bytes, status 0x%02X, reason 0x%02X)", op,
             static_cast<unsigned>(reply_len), reply_len > answer_len ? reply[answer_len] : 0,
             reply_len > answer_len + 1 ? reply[answer_len + 1] : 0);
    return false;
  }
  if (answer != nullptr && answer_len > 0)
    std::memcpy(answer, reply, answer_len);
  return true;
}

bool C6Serial::sync_() {
  static const uint8_t HEAD[4] = {0x07, 0x07, 0x12, 0x20};
  uint8_t body[32];
  std::memset(body, 0x55, sizeof(body));
  for (int attempt = 0; attempt < SYNC_ATTEMPTS; attempt++) {
    if (!this->uart_->is_connected())
      return false;
    this->flush_input_();
    if (this->send_(OP_SYNC, HEAD, sizeof(HEAD), body, sizeof(body), 0) &&
        this->receive_(OP_SYNC, SYNC_TIMEOUT_MS, nullptr, 0, nullptr)) {
      vTaskDelay(pdMS_TO_TICKS(SYNC_SETTLE_MS));
      this->flush_input_();
      return true;
    }
  }
  return false;
}

bool C6Serial::write_block_(uint32_t seq) {
  const uint32_t at = seq * FLASH_BLOCK;
  const uint32_t len = std::min(this->size_ - at, FLASH_BLOCK);
  const uint8_t *block = this->image_ + at;
  uint8_t head[16];
  put_u32(head, FLASH_BLOCK);
  put_u32(head + 4, seq);
  put_u32(head + 8, 0);
  put_u32(head + 12, 0);
  uint32_t checksum = CHECKSUM_START;
  for (uint32_t i = 0; i < len; i++)
    checksum ^= block[i];
  for (uint32_t i = len; i < FLASH_BLOCK; i++)
    checksum ^= 0xFF;
  for (int attempt = 0; attempt < WRITE_ATTEMPTS; attempt++) {
    if (this->command_(OP_FLASH_DATA, head, sizeof(head), block, len, checksum, nullptr, 0, COMMAND_TIMEOUT_MS,
                       FLASH_BLOCK - len))
      return true;
    if (!this->uart_->is_connected())
      return false;
    this->flush_input_();
  }
  return false;
}

bool C6Serial::write_reg_(uint32_t address, uint32_t value) {
  uint8_t params[16];
  put_u32(params, address);
  put_u32(params + 4, value);
  put_u32(params + 8, UINT32_MAX);
  put_u32(params + 12, 0);
  return this->command_(OP_WRITE_REG, params, sizeof(params), nullptr, 0, 0, nullptr, 0, COMMAND_TIMEOUT_MS);
}

bool C6Serial::read_reg_(uint32_t address, uint32_t *value) {
  uint8_t params[4];
  put_u32(params, address);
  if (!this->command_(OP_READ_REG, params, sizeof(params), nullptr, 0, 0, nullptr, 0, COMMAND_TIMEOUT_MS))
    return false;
  *value = this->answer_value_;
  return true;
}

uint32_t C6Serial::read_flash_size_() {
  uint32_t usr = 0;
  uint32_t usr2 = 0;
  uint32_t id = 0;
  uint32_t state = SPI_CMD_USR;
  if (!this->read_reg_(SPI_USR, &usr) || !this->read_reg_(SPI_USR2, &usr2) || !this->write_reg_(SPI_MISO_DLEN, 23) ||
      !this->write_reg_(SPI_USR, SPI_USR_COMMAND_MISO) || !this->write_reg_(SPI_USR2, SPI_USR2_RDID) ||
      !this->write_reg_(SPI_W0, 0) || !this->write_reg_(SPI_CMD, SPI_CMD_USR))
    return 0;
  for (int i = 0; i < SPI_DONE_READS && (state & SPI_CMD_USR) != 0; i++) {
    if (!this->read_reg_(SPI_CMD, &state))
      return 0;
  }
  const bool read = (state & SPI_CMD_USR) == 0 && this->read_reg_(SPI_W0, &id);
  if (!this->write_reg_(SPI_USR, usr) || !this->write_reg_(SPI_USR2, usr2) || !read)
    return 0;
  const uint32_t code = (id >> 16) & 0xFF;
  return code >= ID_SIZE_MIN && code <= ID_SIZE_MAX ? 1u << code : 0;
}

static uint32_t flash_needed(const uint8_t *image, uint32_t size) {
  uint32_t end = size;
  for (uint32_t at = PARTITION_TABLE_OFFSET;
       at < PARTITION_TABLE_OFFSET + PARTITION_TABLE_MAX && at + PARTITION_ENTRY <= size; at += PARTITION_ENTRY) {
    if (image[at] != PARTITION_MAGIC_0 || image[at + 1] != PARTITION_MAGIC_1)
      break;
    uint32_t offset;
    uint32_t length;
    std::memcpy(&offset, image + at + 4, sizeof(offset));
    std::memcpy(&length, image + at + 8, sizeof(length));
    end = std::max(end, offset + length);
  }
  return end;
}

bool C6Serial::flash(const uint8_t *image, uint32_t size, SerialProgress progress, void *ctx) {
  this->image_ = image;
  this->size_ = size;
  this->flash_size_ = 0;
  if (!this->sync_()) {
    ESP_LOGE(TAG, "The C6 bootloader does not answer");
    return false;
  }
  uint8_t params[24]{};
  if (!this->command_(OP_SPI_ATTACH, params, 8, nullptr, 0, 0, nullptr, 0, COMMAND_TIMEOUT_MS))
    return false;
  put_u32(params, 0);
  put_u32(params + 4, FLASH_LIMIT);
  put_u32(params + 8, FLASH_ERASE_BLOCK);
  put_u32(params + 12, FLASH_SECTOR);
  put_u32(params + 16, FLASH_PAGE);
  put_u32(params + 20, FLASH_STATUS_MASK);
  if (!this->command_(OP_SPI_SET_PARAMS, params, 24, nullptr, 0, 0, nullptr, 0, COMMAND_TIMEOUT_MS))
    return false;
  this->flash_size_ = this->read_flash_size_();
  const uint32_t needed = flash_needed(image, size);
  if (this->flash_size_ != 0 && needed > this->flash_size_) {
    ESP_LOGE(TAG, "The image needs %" PRIu32 " bytes of flash, the coprocessor has %" PRIu32 ": nothing written",
             needed, this->flash_size_);
    return false;
  }
  put_u32(params, this->baud_rate_);
  put_u32(params + 4, 0);
  if (!this->send_(OP_CHANGE_BAUDRATE, params, 8, nullptr, 0, 0) ||
      !this->receive_(OP_CHANGE_BAUDRATE, COMMAND_TIMEOUT_MS, nullptr, 0, nullptr))
    return false;
  if (!this->set_port_baud_(this->baud_rate_)) {
    ESP_LOGE(TAG, "C6 wire: baud rate not applied");
    return false;
  }

  const uint32_t blocks = (size + FLASH_BLOCK - 1) / FLASH_BLOCK;
  put_u32(params, size);
  put_u32(params + 4, blocks);
  put_u32(params + 8, FLASH_BLOCK);
  put_u32(params + 12, 0);
  put_u32(params + 16, 0);
  ESP_LOGI(TAG, "Erasing %" PRIu32 " bytes", size);
  if (!this->command_(OP_FLASH_BEGIN, params, 20, nullptr, 0, 0, nullptr, 0, scaled_timeout(ERASE_MS_PER_MB, size)))
    return false;

  uint32_t reported = 0;
  for (uint32_t seq = 0; seq < blocks; seq++) {
    if (!this->write_block_(seq)) {
      ESP_LOGE(TAG, "Writing failed at %" PRIu32, seq * FLASH_BLOCK);
      return false;
    }
    const uint32_t percent = (seq + 1) * 100 / blocks;
    if (percent >= reported + 5) {
      reported = percent;
      progress(ctx, static_cast<uint8_t>(percent));
    }
  }

  put_u32(params, 0);
  put_u32(params + 4, size);
  put_u32(params + 8, 0);
  put_u32(params + 12, 0);
  char answer[MD5_HEX_LEN + 1]{};
  if (!this->command_(OP_SPI_FLASH_MD5, params, 16, nullptr, 0, 0, reinterpret_cast<uint8_t *>(answer), MD5_HEX_LEN,
                      scaled_timeout(MD5_MS_PER_MB, size)))
    return false;
  md5::MD5Digest digest;
  digest.init();
  digest.add(image, size);
  digest.calculate();
  if (!digest.equals_hex(answer)) {
    ESP_LOGE(TAG, "MD5 of the written image differs");
    return false;
  }
  ESP_LOGI(TAG, "%" PRIu32 " bytes written and verified", size);
  return true;
}

void C6Serial::read_log(const std::atomic<bool> &stop) {
  char line[LOG_LINE];
  size_t len = 0;
  uint8_t chunk[READ_CHUNK];
  while (!stop.load(std::memory_order_acquire) && this->uart_->is_connected()) {
    const size_t got = std::min(this->uart_->available(), sizeof(chunk));
    if (got == 0 || !this->uart_->read_array(chunk, got)) {
      vTaskDelay(pdMS_TO_TICKS(LOG_IDLE_MS));
      continue;
    }
    for (size_t i = 0; i < got; i++) {
      const char c = static_cast<char>(chunk[i]);
      if (c == '\n' || c == '\r' || len == sizeof(line) - 1) {
        if (len > 0) {
          line[len] = '\0';
          ESP_LOGI(TAG, "C6 uart: %s", line);
          len = 0;
        }
      }
      if (c >= ' ' && c <= '~')
        line[len++] = c;
    }
  }
}

}  // namespace esphome::esp32_hosted

#endif
