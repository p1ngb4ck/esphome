#pragma once

#if defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || defined(USE_ESP32_VARIANT_ESP32P4) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)
#include "esphome/components/usb_uart/usb_uart.h"

namespace esphome::usb_uart {

class USBUartTypeFT23XX : public USBUartTypeCdcAcm {
 public:
  USBUartTypeFT23XX(USBUartClient *client, usb_host::UsbDevice *dev) : USBUartTypeCdcAcm(client, dev) {}

  void start_input(USBUartChannelBase *channel) override;
  void on_rx_overflow(USBUartChannelBase *channel) override;

 protected:
  std::vector<CdcEps> parse_descriptors(usb_device_handle_t dev_hdl) override;
  bool config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok, const uint8_t *response) override;
  void modem_control_transfer(USBUartChannelBase *channel) override;

  uint8_t chip_type_{255};
};

USBUartComponent *make_ft23xx(USBUartClient *client, usb_host::UsbDevice *dev);

}

#endif
