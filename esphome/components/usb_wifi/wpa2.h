#pragma once

#include "esphome/core/defines.h"

#ifdef USE_USB_WIFI

#include <cstddef>
#include <cstdint>

namespace esphome::usb_wifi {

static constexpr size_t WPA_PMK_SIZE = 32;
static constexpr size_t WPA_TK_SIZE = 16;
static constexpr size_t WPA_GTK_SIZE = 16;
static constexpr size_t WPA_RSN_IE_MAX = 64;
static constexpr size_t EAPOL_REPLY_MAX = 160;

bool wpa_derive_pmk(const char *passphrase, const uint8_t *ssid, size_t ssid_len, uint8_t *pmk);

class Wpa2Handshake {
 public:
  enum class Result : uint8_t { NONE, SEND, SEND_INSTALL_ALL, SEND_INSTALL_GROUP, FAILED };

  void begin(const uint8_t *pmk, const uint8_t *authenticator, const uint8_t *supplicant, const uint8_t *own_rsn,
             size_t own_rsn_len, const uint8_t *ap_rsn, size_t ap_rsn_len);
  Result on_eapol(const uint8_t *frame, size_t length, uint8_t *reply, size_t &reply_length);

  const uint8_t *pairwise_key() const { return this->ptk_ + 32; }
  const uint8_t *group_key() const { return this->gtk_; }
  uint8_t group_key_id() const { return this->gtk_id_; }
  uint64_t group_rsc() const { return this->gtk_rsc_; }

 protected:
  bool mic_valid_(const uint8_t *frame, size_t length) const;
  void build_reply_(uint16_t key_info, const uint8_t *replay, const uint8_t *nonce, const uint8_t *key_data,
                    size_t key_data_length, uint8_t *reply, size_t &reply_length);
  bool replay_fresh_(const uint8_t *replay) const;
  bool parse_key_data_(const uint8_t *data, size_t length, bool check_rsn);
  void derive_ptk_();

  const uint8_t *pmk_{nullptr};
  const uint8_t *own_rsn_{nullptr};
  size_t own_rsn_len_{0};
  uint8_t ap_rsn_[WPA_RSN_IE_MAX]{};
  size_t ap_rsn_len_{0};
  uint8_t aa_[6]{};
  uint8_t spa_[6]{};
  uint8_t anonce_[32]{};
  uint8_t snonce_[32]{};
  uint8_t ptk_[48]{};
  uint8_t gtk_[WPA_GTK_SIZE]{};
  uint8_t replay_[8]{};
  uint64_t gtk_rsc_{0};
  uint8_t gtk_id_{0};
  bool have_snonce_{false};
  bool have_ptk_{false};
  bool replay_set_{false};
};

}

#endif
