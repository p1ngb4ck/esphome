#pragma once

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)
#include "esphome/components/usb_uart/usb_uart.h"

namespace esphome::usb_uart {

enum Pl2303ChipType : uint8_t {
  PL2303_TYPE_H = 0,
  PL2303_TYPE_HX,
  PL2303_TYPE_TA,
  PL2303_TYPE_TB,
  PL2303_TYPE_HXD,
  PL2303_TYPE_HXN,
  PL2303_TYPE_UNKNOWN = 0xFF,
};

class USBUartTypePL2303 : public USBUartTypeCdcAcm {
  friend class USBUartChannelBase;

 public:
  USBUartTypePL2303(USBUartClient *client, usb_host::UsbDevice *dev) : USBUartTypeCdcAcm(client, dev) {}

 protected:
  std::vector<CdcEps> parse_descriptors(usb_device_handle_t dev_hdl) override;
  bool config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok, const uint8_t *response) override;
  void modem_control_transfer(USBUartChannelBase *channel) override;

  Pl2303ChipType chip_type_{PL2303_TYPE_UNKNOWN};
};

USBUartComponent *make_pl2303(USBUartClient *client, usb_host::UsbDevice *dev);

}

#endif
