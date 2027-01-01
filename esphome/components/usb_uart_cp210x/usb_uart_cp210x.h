#pragma once

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)
#include "esphome/components/usb_uart/usb_uart.h"

namespace esphome::usb_uart {

struct CP210xFlowBlock {
  uint32_t control_handshake;
  uint32_t flow_replace;
  uint32_t xon_limit;
  uint32_t xoff_limit;
};

class USBUartTypeCP210X : public USBUartTypeCdcAcm {
 public:
  USBUartTypeCP210X(USBUartClient *client, usb_host::UsbDevice *dev) : USBUartTypeCdcAcm(client, dev) {}

 protected:
  static constexpr uint8_t MAX_CHANNELS = 3;

  std::vector<CdcEps> parse_descriptors(usb_device_handle_t dev_hdl) override;
  bool config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok, const uint8_t *response) override;
  void modem_control_transfer(USBUartChannelBase *channel) override;
  bool config_device_step(uint8_t step, bool ok, const uint8_t *response) override;
  void set_flow_transfer_(USBUartChannelBase *channel);

  std::array<CP210xFlowBlock, MAX_CHANNELS> flow_blocks_{};
  bool no_flow_control_{false};
};

USBUartComponent *make_cp210x(USBUartClient *client, usb_host::UsbDevice *dev);

}

#endif
