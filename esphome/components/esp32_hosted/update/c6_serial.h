#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32_HOSTED_SERIAL

#include "esphome/components/uart/uart_component.h"
#include "esphome/core/component.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace esphome::esp32_hosted {

using SerialProgress = void (*)(void *ctx, uint8_t percent);

class Esp32HostedUpdate;

class C6Serial {
 public:
  static constexpr uint8_t PORTS_MAX = 12;

  void set_owner(Esp32HostedUpdate *owner) { this->owner_ = owner; }
  void set_port(uint32_t port) { this->port_ = port; }
  void set_boot_pin(int pin) { this->boot_pin_ = pin; }
  void set_baud_rate(uint32_t baud_rate) { this->baud_rate_ = baud_rate; }
  uint32_t get_port() const { return this->port_; }
  int get_boot_pin() const { return this->boot_pin_; }

  static uint32_t port_id(const char *name);
  static uint8_t ports(const char **names, uart::UARTComponent **uarts, uint8_t max);
  static uart::UARTComponent *port_find(uint32_t id);
  static const char *wire_problem(uint32_t port, int boot_pin);
  bool has_route() const { return this->boot_pin_ >= 0 && wire_problem(this->port_, this->boot_pin_) == nullptr; }

  static bool image_ok(const uint8_t *image, uint32_t size);

  bool attach();
  void detach();
  void enter_bootloader();
  void leave_bootloader();
  bool flash(const uint8_t *image, uint32_t size, SerialProgress progress, void *ctx);
  void read_log(const std::atomic<bool> &stop);
  /// Bytes, as read before the last flash(); 0: not known
  uint32_t get_flash_size() const { return this->flash_size_; }

 protected:
  bool write_reg_(uint32_t address, uint32_t value);
  bool read_reg_(uint32_t address, uint32_t *value);
  uint32_t read_flash_size_();
  bool write_(const uint8_t *data, size_t len, uint32_t timeout_ms);
  bool send_(uint8_t op, const uint8_t *head, size_t head_len, const uint8_t *data, size_t data_len,
             uint32_t checksum, size_t fill = 0);
  bool receive_(uint8_t op, uint32_t timeout_ms, uint8_t *out, size_t out_max, size_t *out_len);
  bool command_(uint8_t op, const uint8_t *head, size_t head_len, const uint8_t *data, size_t data_len,
                uint32_t checksum, uint8_t *answer, size_t answer_len, uint32_t timeout_ms, size_t fill = 0);
  bool sync_();
  bool write_block_(uint32_t seq);
  void flush_input_();
  bool set_port_baud_(uint32_t baud_rate);

  Esp32HostedUpdate *owner_{nullptr};
  uart::UARTComponent *uart_{nullptr};
  const uint8_t *image_{nullptr};
  TaskHandle_t waiter_{nullptr};
  uint32_t size_{0};
  uint32_t port_{0};
  uint32_t baud_rate_{460800};
  uint32_t port_baud_{0};
  uint32_t answer_value_{0};
  uint32_t flash_size_{0};
  int boot_pin_{-1};
};

}  // namespace esphome::esp32_hosted

#endif
