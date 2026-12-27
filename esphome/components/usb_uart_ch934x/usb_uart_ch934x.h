#pragma once

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)
#include "esphome/components/usb_uart/usb_uart.h"

namespace esphome::usb_uart {

struct Ch934xEps {
  const usb_ep_desc_t *in_ep{nullptr};
  const usb_ep_desc_t *out_ep{nullptr};
  const usb_ep_desc_t *ep_cmd_read{nullptr};
  const usb_ep_desc_t *ep_cmd_write{nullptr};
  uint8_t data_interface{0};
};

enum CH934xChipType : uint8_t {
  CHIP_CH9344L = 0,
  CHIP_CH9344Q,
  CHIP_CH348L,
  CHIP_CH348Q,
  CHIP_CH934X_UNKNOWN = 0xFF,
};

class USBUartTypeCH934X : public USBUartComponent {
 public:
  USBUartTypeCH934X(USBUartClient *client, usb_host::UsbDevice *dev) : USBUartComponent(client, dev) {}

  void start_input(USBUartChannelBase *channel) override;
  void set_init_lanes(uint8_t lanes) override { this->init_lanes_ = lanes; }

 protected:
  void on_connected() override;
  void on_disconnected() override;
  bool config_device_step(uint8_t step, bool ok, const uint8_t *response) override;
  bool config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok, const uint8_t *response) override;
  void modem_control_transfer(USBUartChannelBase *channel) override;

  bool parse_descriptors_(usb_device_handle_t dev_hdl);
  USBUartChannelBase *make_channel_(uint8_t index, uint16_t buffer_size) override;
  bool build_channel_write_(USBUartChannelBase *channel, uint8_t idx, uint8_t *buffer, uint8_t *len);
  bool build_flow_write_(USBUartChannelBase *channel, uint8_t idx, uint8_t *buffer, uint8_t *len);
  void find_modem_pins_(USBUartChannelBase *channel) const;
  void take_flow_control_(USBUartChannelBase *channel);
  uint8_t flow_modes_() const;
  bool config_bulk_write_(USBUartChannelBase *channel, const uint8_t *data, uint16_t len);
  void finalize_init_();
  uint8_t get_reg_address_(uint8_t portnum);

  void start_rx_reader_();
  bool demux_rx_data_(const uint8_t *data, size_t len);
  void start_command_reader_();
  void handle_command_data_(const uint8_t *data, size_t len);

  Ch934xEps uart_host_dev_{};
  CH934xChipType chiptype_{CHIP_CH934X_UNKNOWN};
  uint8_t num_ports_{0};
  uint8_t port_offset_{0};
  std::atomic<bool> rx_running_{false};
  std::atomic<bool> cmd_running_{false};

  uint8_t init_lanes_{1};
  uint8_t channel_write_count_{0};
  uint8_t init_group_start_{0};
  uint8_t init_write_idx_{0};
  std::atomic<int> init_pending_{0};
  std::atomic<uint8_t> init_failed_mask_{0};
  std::atomic<bool> init_device_failed_{false};
};

class CH934XChannel final : public USBUartChannelBase {
  friend class USBUartTypeCH934X;

 public:
  static constexpr size_t TX_HEADER_SIZE = 3;
  static constexpr size_t TX_MAX_DATA = UsbOutputChunk::MAX_CHUNK_SIZE - TX_HEADER_SIZE;

  CH934XChannel(uint8_t index, uint16_t buffer_size) : USBUartChannelBase(index, buffer_size) {
    // The setup of these chips asserts neither line
    this->dtr_on_connect_ = false;
    this->rts_on_connect_ = false;
    this->reset_modem_lines_();
  }
  void write_array(const uint8_t *data, size_t len) override;
  uart::UARTFlushResult flush() override;

 protected:
  void reset_modem_lines_() {
    this->dtr_ = this->dtr_on_connect_;
    this->rts_ = this->rts_on_connect_;
    this->rts_by_flow_ = false;
    this->flow_on_ = false;
    this->flow_write_ = false;
  }

  USBUartChannelBase *tx_shared_channel_{nullptr};
  uint8_t tx_port_byte_{0};
  bool flow_on_{false};
  // The chip still has to be told flow_on_
  bool flow_write_{false};
};

USBUartComponent *make_ch934x(USBUartClient *client, usb_host::UsbDevice *dev);

}

#endif
