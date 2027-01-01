#pragma once

#include "esphome/core/defines.h"

#ifdef USE_USB_WIFI

#include "rtl_chip.h"
#include "wpa2.h"

#include <cstddef>
#include <cstdint>

namespace esphome::usb_wifi {

class USBWifi;
struct QueuedFrame;

class Station {
 public:
  Station(USBWifi &link, RtlChip &chip, const char *ssid, const char *password, const uint8_t *pmk);
  void run();

 protected:
  struct Bss {
    uint8_t bssid[6];
    uint8_t rsn[WPA_RSN_IE_MAX];
    uint8_t rsn_len;
    uint8_t channel;
    int8_t rssi;
    uint16_t capability;
    uint32_t rates;
    uint32_t basic_rates;
    uint8_t mcs[2];
    uint16_t ht_cap;
    bool ht;
    bool wmm;
    bool valid;
  };

  bool scan_();
  void parse_scan_frame_(const QueuedFrame *frame, uint8_t channel);
  bool send_probe_request_();
  bool send_auth_();
  bool send_assoc_();
  bool wait_response_(uint8_t subtype, uint32_t timeout_ms, uint16_t &status, uint16_t &aid);
  bool authenticate_();
  bool associate_();
  bool handshake_();
  void install_all_keys_();
  void install_group_key_();
  void monitor_();
  void leave_();
  void update_rates_(bool force);
  void handle_action_(const QueuedFrame *frame);
  bool is_disconnect_(const QueuedFrame *frame) const;
  size_t put_common_ies_(uint8_t *out) const;
  size_t put_ht_cap_(uint8_t *out) const;

  USBWifi &link_;
  RtlChip &chip_;
  const char *ssid_;
  const char *password_;
  const uint8_t *pmk_;
  size_t ssid_len_;
  bool secured_;
  Bss best_{};
  Wpa2Handshake wpa_{};
  uint8_t own_rsn_[22]{};
  uint32_t last_rate_report_{0};
  uint8_t group_slot_{0};
};

}

#endif
