#pragma once

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)
#include "esphome/core/component.h"
#include "esphome/components/remote_base/remote_base.h"
#include "esphome/components/usb_uart/usb_uart.h"

namespace esphome::irtoy {

class IRToy final : public remote_base::RemoteReceiverBase, public remote_base::RemoteTransmitterBase, public Component {
 public:
  explicit IRToy(usb_uart::USBUartChannelBase *channel)
      : remote_base::RemoteReceiverBase(nullptr), remote_base::RemoteTransmitterBase(nullptr), channel_(channel) {}

  void setup() override;
  void on_shutdown() override { this->on_connection_(false); }
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void set_idle_us(uint32_t idle_us) { this->idle_us_ = idle_us; }

 protected:
  enum class State : uint8_t {
    OFFLINE,
    RESET,
    VERSION,
    SAMPLE,
    RECEIVING,
    TX_SAMPLE,
    TX_DATA,
    TX_RESULT,
    TX_GAP,
  };

  void send_internal(uint32_t send_times, uint32_t send_wait) override;
  void flush_pending_completion() override;

  void on_connection_(bool connected);
  void on_rx_();
  void on_byte_(uint8_t byte);

  void start_();
  void fail_start_();
  void on_version_byte_(uint8_t byte);
  void on_sample_byte_(uint8_t byte, bool transmitting);
  bool collect_reply_(uint8_t byte, uint8_t first, uint8_t length);
  uint16_t reply_number_(uint8_t length) const;

  void on_sample_value_(uint16_t value);
  void end_frame_();

  bool build_frame_();
  void free_frame_();
  void begin_frame_();
  void send_block_(uint8_t space);
  void on_result_byte_(uint8_t byte);
  void finish_frame_(bool sent);
  void arm_timeout_();

  usb_uart::USBUartChannelBase *channel_;
  uint8_t *frame_{nullptr};
  size_t frame_capacity_{0};
  uint32_t idle_us_{10000};
  uint32_t carrier_{0};
  uint32_t repeat_wait_us_{0};
  uint32_t repeats_left_{0};
  uint16_t frame_size_{0};
  uint16_t frame_sent_{0};
  uint16_t emitted_{0};
  State state_{State::OFFLINE};
  uint8_t reply_[4]{};
  uint8_t reply_length_{0};
  uint8_t result_step_{0};
  uint8_t sample_high_{0};
  uint8_t start_attempts_{0};
  bool sample_half_{false};
  bool pulse_{true};
};

}

#endif
