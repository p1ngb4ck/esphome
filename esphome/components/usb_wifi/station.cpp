#include "station.h"

#ifdef USE_USB_WIFI

#include "usb_wifi.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cstring>

namespace esphome::usb_wifi {

static const char *const TAG = "usb_wifi.station";

static constexpr uint8_t MGMT_ASSOC_REQ = 0;
static constexpr uint8_t MGMT_ASSOC_RESP = 1;
static constexpr uint8_t MGMT_PROBE_REQ = 4;
static constexpr uint8_t MGMT_PROBE_RESP = 5;
static constexpr uint8_t MGMT_BEACON = 8;
static constexpr uint8_t MGMT_DISASSOC = 10;
static constexpr uint8_t MGMT_AUTH = 11;
static constexpr uint8_t MGMT_DEAUTH = 12;
static constexpr uint8_t MGMT_ACTION = 13;
static constexpr size_t HEADER_SIZE = 24;
static constexpr size_t BEACON_FIXED = 12;
static constexpr uint8_t IE_SSID = 0;
static constexpr uint8_t IE_RATES = 1;
static constexpr uint8_t IE_DS = 3;
static constexpr uint8_t IE_HT_CAP = 45;
static constexpr uint8_t IE_RSN = 48;
static constexpr uint8_t IE_EXT_RATES = 50;
static constexpr uint8_t IE_HT_OP = 61;
static constexpr uint8_t IE_VENDOR = 221;
static constexpr uint16_t CAP_PRIVACY = 1u << 4;
static constexpr uint16_t CAP_ESS = 1u << 0;
static constexpr uint16_t CAP_SHORT_PREAMBLE = 1u << 5;
static constexpr uint16_t CAP_SHORT_SLOT = 1u << 10;
static constexpr uint16_t HT_CAP_SGI20 = 1u << 5;
static constexpr uint16_t HT_CAP_SMPS_DISABLED = 3u << 2;
static constexpr uint16_t RSN_MFPR = 1u << 6;
static constexpr uint8_t FIRST_CHANNEL = 1;
static constexpr uint8_t LAST_CHANNEL = 13;
static constexpr uint32_t CHANNEL_DWELL_MS = 120;
static constexpr uint32_t SCAN_RETRY_MS = 2000;
static constexpr uint32_t AUTH_TIMEOUT_MS = 300;
static constexpr uint32_t ASSOC_TIMEOUT_MS = 500;
static constexpr uint32_t HANDSHAKE_TIMEOUT_MS = 8000;
static constexpr uint32_t REPORT_INTERVAL_MS = 2000;
static constexpr uint32_t BEACON_LOST_MS = 15000;
static constexpr uint8_t RETRIES = 3;
static constexpr uint8_t ACTION_BLOCK_ACK = 3;
static constexpr uint8_t BA_ADDBA_REQUEST = 0;
static constexpr uint8_t BA_ADDBA_RESPONSE = 1;
static constexpr uint16_t STATUS_DECLINED = 37;

static const uint8_t RSN_OUI[3] = {0x00, 0x0f, 0xac};
static const uint8_t WMM_OUI[3] = {0x00, 0x50, 0xf2};
static constexpr uint8_t CIPHER_CCMP = 4;
static constexpr uint8_t AKM_PSK = 2;

static uint16_t le16(const uint8_t *p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

static void put16(uint8_t *p, uint16_t value) {
  p[0] = static_cast<uint8_t>(value);
  p[1] = static_cast<uint8_t>(value >> 8);
}

static int rate_bit(uint8_t rate) {
  switch (rate & 0x7f) {
    case 2:
      return 0;
    case 4:
      return 1;
    case 11:
      return 2;
    case 22:
      return 3;
    case 12:
      return 4;
    case 18:
      return 5;
    case 24:
      return 6;
    case 36:
      return 7;
    case 48:
      return 8;
    case 72:
      return 9;
    case 96:
      return 10;
    case 108:
      return 11;
    default:
      return -1;
  }
}

static bool rsn_acceptable(const uint8_t *ie, size_t length) {
  if (length < 2 + 2 + 4 + 2 + 4 + 2 + 4)
    return false;
  const uint8_t *p = ie + 2;
  const uint8_t *end = ie + length;
  if (le16(p) != 1)
    return false;
  p += 2;
  if (std::memcmp(p, RSN_OUI, 3) != 0 || p[3] != CIPHER_CCMP)
    return false;
  p += 4;
  uint16_t count = le16(p);
  p += 2;
  if (p + count * 4u > end)
    return false;
  bool ccmp = false;
  for (uint16_t i = 0; i < count; i++, p += 4) {
    if (std::memcmp(p, RSN_OUI, 3) == 0 && p[3] == CIPHER_CCMP)
      ccmp = true;
  }
  if (!ccmp || p + 2 > end)
    return false;
  count = le16(p);
  p += 2;
  if (p + count * 4u > end)
    return false;
  bool psk = false;
  for (uint16_t i = 0; i < count; i++, p += 4) {
    if (std::memcmp(p, RSN_OUI, 3) == 0 && p[3] == AKM_PSK)
      psk = true;
  }
  if (!psk)
    return false;
  if (p + 2 <= end && (le16(p) & RSN_MFPR))
    return false;
  return true;
}

Station::Station(USBWifi &link, RtlChip &chip, const char *ssid, const char *password, const uint8_t *pmk)
    : link_(link),
      chip_(chip),
      ssid_(ssid),
      password_(password),
      pmk_(pmk),
      ssid_len_(std::strlen(ssid)),
      secured_(password != nullptr && password[0] != '\0') {
  static const uint8_t RSN_IE[22] = {0x30, 0x14, 0x01, 0x00, 0x00, 0x0f, 0xac, CIPHER_CCMP, 0x01, 0x00, 0x00,
                                     0x0f, 0xac, CIPHER_CCMP, 0x01, 0x00, 0x00, 0x0f, 0xac, AKM_PSK, 0x00, 0x00};
  std::memcpy(this->own_rsn_, RSN_IE, sizeof(RSN_IE));
}

void Station::run() {
  while (this->link_.running()) {
    if (this->link_.ssid_taken()) {
      this->link_.sleep(SCAN_RETRY_MS);
      continue;
    }
    if (!this->scan_()) {
      this->link_.sleep(SCAN_RETRY_MS);
      continue;
    }
    ESP_LOGI(TAG, "Found %s on channel %u, %d dBm", this->ssid_, this->best_.channel, this->best_.rssi);
    this->chip_.set_channel(this->best_.channel, this->best_.ht);
    this->chip_.set_bssid(this->best_.bssid);
    this->link_.set_bss(this->best_.bssid, this->best_.wmm, this->secured_);
    bool joined = this->authenticate_() && this->associate_();
    if (joined && this->secured_)
      joined = this->handshake_();
    if (joined) {
      this->link_.set_data_open(true);
      this->link_.set_link(true);
      this->monitor_();
      this->link_.set_link(false);
    }
    this->leave_();
    if (this->link_.running())
      this->link_.sleep(SCAN_RETRY_MS);
  }
}

void Station::leave_() {
  this->link_.set_data_open(false);
  this->link_.set_encrypted(false);
  this->chip_.clear_all_keys();
  this->chip_.leave_bss();
  this->link_.set_bss(nullptr, false, false);
  this->group_slot_ = 0;
}

size_t Station::put_ht_cap_(uint8_t *out) const {
  out[0] = IE_HT_CAP;
  out[1] = 26;
  std::memset(out + 2, 0, 26);
  put16(out + 2, static_cast<uint16_t>(HT_CAP_SMPS_DISABLED | HT_CAP_SGI20));
  out[4] = 0x03;
  out[5] = 0xff;
  out[6] = this->chip_.rx_paths() > 1 ? 0xff : 0x00;
  return 28;
}

size_t Station::put_common_ies_(uint8_t *out) const {
  static const uint8_t RATES[] = {IE_RATES, 8, 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24};
  static const uint8_t EXT_RATES[] = {IE_EXT_RATES, 4, 0x30, 0x48, 0x60, 0x6c};
  size_t pos = 0;
  std::memcpy(out + pos, RATES, sizeof(RATES));
  pos += sizeof(RATES);
  std::memcpy(out + pos, EXT_RATES, sizeof(EXT_RATES));
  pos += sizeof(EXT_RATES);
  pos += this->put_ht_cap_(out + pos);
  return pos;
}

bool Station::send_probe_request_() {
  uint8_t frame[HEADER_SIZE + 2 + 32 + 16 + 28];
  std::memset(frame, 0, HEADER_SIZE);
  frame[0] = MGMT_PROBE_REQ << 4;
  std::memset(frame + 4, 0xff, 6);
  std::memcpy(frame + 10, this->chip_.mac(), 6);
  std::memset(frame + 16, 0xff, 6);
  size_t pos = HEADER_SIZE;
  frame[pos++] = IE_SSID;
  frame[pos++] = static_cast<uint8_t>(this->ssid_len_);
  std::memcpy(frame + pos, this->ssid_, this->ssid_len_);
  pos += this->ssid_len_;
  pos += this->put_common_ies_(frame + pos);
  return this->link_.send_management(frame, pos);
}

void Station::parse_scan_frame_(const QueuedFrame *queued, uint8_t channel) {
  const uint8_t *frame = queued->data;
  if (queued->length < HEADER_SIZE + BEACON_FIXED)
    return;
  const uint8_t subtype = (frame[0] >> 4) & 0x0f;
  if (subtype != MGMT_BEACON && subtype != MGMT_PROBE_RESP)
    return;

  Bss bss{};
  std::memcpy(bss.bssid, frame + 16, 6);
  bss.capability = le16(frame + HEADER_SIZE + 10);
  bss.rssi = queued->rssi;
  bss.channel = channel;
  bool matched = false;

  size_t pos = HEADER_SIZE + BEACON_FIXED;
  while (pos + 2 <= queued->length) {
    const uint8_t id = frame[pos];
    const uint8_t len = frame[pos + 1];
    if (pos + 2u + len > queued->length)
      break;
    const uint8_t *body = frame + pos + 2;
    switch (id) {
      case IE_SSID:
        matched = len == this->ssid_len_ && std::memcmp(body, this->ssid_, len) == 0;
        break;
      case IE_RATES:
      case IE_EXT_RATES:
        for (uint8_t i = 0; i < len; i++) {
          const int bit = rate_bit(body[i]);
          if (bit >= 0) {
            bss.rates |= 1u << bit;
            if (body[i] & 0x80)
              bss.basic_rates |= 1u << bit;
          }
        }
        break;
      case IE_DS:
        if (len >= 1)
          bss.channel = body[0];
        break;
      case IE_HT_CAP:
        if (len >= 26) {
          bss.ht = true;
          bss.ht_cap = le16(body);
          bss.mcs[0] = body[3];
          bss.mcs[1] = body[4];
        }
        break;
      case IE_HT_OP:
        break;
      case IE_RSN:
        if (static_cast<size_t>(len) + 2 <= sizeof(bss.rsn)) {
          std::memcpy(bss.rsn, frame + pos, len + 2u);
          bss.rsn_len = static_cast<uint8_t>(len + 2);
        }
        break;
      case IE_VENDOR:
        if (len >= 6 && std::memcmp(body, WMM_OUI, 3) == 0 && body[3] == 2 && (body[4] == 0 || body[4] == 1))
          bss.wmm = true;
        break;
      default:
        break;
    }
    pos += 2u + len;
  }

  if (!matched || bss.channel != channel)
    return;
  if (this->secured_) {
    if (bss.rsn_len == 0 || !rsn_acceptable(bss.rsn, bss.rsn_len))
      return;
  } else if (bss.capability & CAP_PRIVACY) {
    return;
  }
  bss.valid = true;
  if (!this->best_.valid || bss.rssi > this->best_.rssi)
    this->best_ = bss;
}

bool Station::scan_() {
  this->best_.valid = false;
  this->link_.set_scanning(true);
  this->chip_.set_scan_mode(true);
  for (uint8_t channel = FIRST_CHANNEL; channel <= LAST_CHANNEL && this->link_.running(); channel++) {
    this->chip_.set_channel(channel, true);
    this->send_probe_request_();
    const uint32_t start = millis();
    uint32_t elapsed = 0;
    while (this->link_.running() && elapsed < CHANNEL_DWELL_MS) {
      QueuedFrame *frame = this->link_.wait_frame(CHANNEL_DWELL_MS - elapsed);
      if (frame != nullptr) {
        this->parse_scan_frame_(frame, channel);
        this->link_.free_frame(frame);
      }
      elapsed = millis() - start;
    }
  }
  this->link_.set_scanning(false);
  this->chip_.set_scan_mode(false);
  this->link_.flush_frames();
  return this->best_.valid;
}

bool Station::send_auth_() {
  uint8_t frame[HEADER_SIZE + 6];
  std::memset(frame, 0, sizeof(frame));
  frame[0] = MGMT_AUTH << 4;
  std::memcpy(frame + 4, this->best_.bssid, 6);
  std::memcpy(frame + 10, this->chip_.mac(), 6);
  std::memcpy(frame + 16, this->best_.bssid, 6);
  put16(frame + HEADER_SIZE + 2, 1);
  return this->link_.send_management(frame, sizeof(frame));
}

bool Station::send_assoc_() {
  uint8_t frame[HEADER_SIZE + 4 + 2 + 32 + 16 + 28 + 22 + 9];
  std::memset(frame, 0, HEADER_SIZE);
  frame[0] = MGMT_ASSOC_REQ << 4;
  std::memcpy(frame + 4, this->best_.bssid, 6);
  std::memcpy(frame + 10, this->chip_.mac(), 6);
  std::memcpy(frame + 16, this->best_.bssid, 6);
  size_t pos = HEADER_SIZE;
  uint16_t capability = CAP_ESS | CAP_SHORT_SLOT | CAP_SHORT_PREAMBLE;
  if (this->best_.capability & CAP_PRIVACY)
    capability |= CAP_PRIVACY;
  put16(frame + pos, capability);
  pos += 2;
  put16(frame + pos, 3);
  pos += 2;
  frame[pos++] = IE_SSID;
  frame[pos++] = static_cast<uint8_t>(this->ssid_len_);
  std::memcpy(frame + pos, this->ssid_, this->ssid_len_);
  pos += this->ssid_len_;
  pos += this->put_common_ies_(frame + pos);
  if (this->secured_) {
    std::memcpy(frame + pos, this->own_rsn_, sizeof(this->own_rsn_));
    pos += sizeof(this->own_rsn_);
  }
  if (this->best_.wmm) {
    static const uint8_t WMM_IE[] = {IE_VENDOR, 7, 0x00, 0x50, 0xf2, 0x02, 0x00, 0x01, 0x00};
    std::memcpy(frame + pos, WMM_IE, sizeof(WMM_IE));
    pos += sizeof(WMM_IE);
  }
  return this->link_.send_management(frame, pos);
}

bool Station::wait_response_(uint8_t subtype, uint32_t timeout_ms, uint16_t &status, uint16_t &aid) {
  const uint32_t start = millis();
  while (this->link_.running()) {
    const uint32_t elapsed = millis() - start;
    if (elapsed >= timeout_ms)
      return false;
    QueuedFrame *queued = this->link_.wait_frame(timeout_ms - elapsed);
    if (queued == nullptr)
      continue;
    const uint8_t *frame = queued->data;
    bool done = false;
    if (!queued->eapol && queued->length >= HEADER_SIZE + 6 && (frame[0] & 0x0c) == 0x00 &&
        ((frame[0] >> 4) & 0x0f) == subtype && std::memcmp(frame + 16, this->best_.bssid, 6) == 0) {
      if (subtype == MGMT_AUTH) {
        if (le16(frame + HEADER_SIZE + 2) == 2) {
          status = le16(frame + HEADER_SIZE + 4);
          done = true;
        }
      } else {
        status = le16(frame + HEADER_SIZE + 2);
        aid = le16(frame + HEADER_SIZE + 4) & 0x3fff;
        done = true;
      }
    }
    this->link_.free_frame(queued);
    if (done)
      return true;
  }
  return false;
}

bool Station::authenticate_() {
  uint16_t status = 0xffff;
  uint16_t aid = 0;
  for (uint8_t attempt = 0; attempt < RETRIES && this->link_.running(); attempt++) {
    this->send_auth_();
    if (this->wait_response_(MGMT_AUTH, AUTH_TIMEOUT_MS, status, aid)) {
      if (status == 0)
        return true;
      ESP_LOGW(TAG, "Authentication refused, status %u", status);
      return false;
    }
  }
  ESP_LOGW(TAG, "No authentication response");
  return false;
}

bool Station::associate_() {
  uint16_t status = 0xffff;
  uint16_t aid = 0;
  for (uint8_t attempt = 0; attempt < RETRIES && this->link_.running(); attempt++) {
    this->send_assoc_();
    if (this->wait_response_(MGMT_ASSOC_RESP, ASSOC_TIMEOUT_MS, status, aid)) {
      if (status != 0) {
        ESP_LOGW(TAG, "Association refused, status %u", status);
        return false;
      }
      this->chip_.set_erp((this->best_.capability & CAP_SHORT_PREAMBLE) != 0,
                          (this->best_.capability & CAP_SHORT_SLOT) != 0);
      this->chip_.set_basic_rates(this->best_.basic_rates);
      uint32_t ramask = this->best_.rates & 0xfff;
      if (this->best_.ht) {
        ramask |= static_cast<uint32_t>(this->best_.mcs[0]) << 12;
        if (this->chip_.tx_paths() > 1)
          ramask |= static_cast<uint32_t>(this->best_.mcs[1]) << 20;
      }
      const bool sgi = this->best_.ht && (this->best_.ht_cap & HT_CAP_SGI20) != 0;
      this->chip_.join_bss(ramask, sgi, aid);
      this->link_.set_sgi(sgi);
      this->update_rates_(true);
      ESP_LOGI(TAG, "Associated, AID %u", aid);
      return true;
    }
  }
  ESP_LOGW(TAG, "No association response");
  return false;
}

void Station::update_rates_(bool force) {
  uint16_t mode;
  const uint32_t rates = this->best_.rates;
  if (this->best_.ht)
    mode = B_WIRELESS_MODE_N_24G;
  else
    mode = 0;
  if (rates <= 0xf) {
    mode |= B_WIRELESS_MODE_B;
  } else if (rates & 0xf) {
    mode |= B_WIRELESS_MODE_B | B_WIRELESS_MODE_G;
  } else {
    mode |= B_WIRELESS_MODE_G;
  }
  uint32_t ramask = rates & 0xfff;
  if (this->best_.ht) {
    ramask |= static_cast<uint32_t>(this->best_.mcs[0]) << 12;
    if (this->chip_.tx_paths() > 1)
      ramask |= static_cast<uint32_t>(this->best_.mcs[1]) << 20;
  }
  const bool sgi = this->best_.ht && (this->best_.ht_cap & HT_CAP_SGI20) != 0;
  this->chip_.refresh_rate_mask(this->link_.average_rssi(), mode, ramask, sgi, force);
  this->last_rate_report_ = millis();
}

bool Station::is_disconnect_(const QueuedFrame *queued) const {
  if (queued->eapol || queued->length < HEADER_SIZE + 2)
    return false;
  const uint8_t *frame = queued->data;
  if ((frame[0] & 0x0c) != 0x00)
    return false;
  const uint8_t subtype = (frame[0] >> 4) & 0x0f;
  if (subtype != MGMT_DEAUTH && subtype != MGMT_DISASSOC)
    return false;
  if (std::memcmp(frame + 16, this->best_.bssid, 6) != 0)
    return false;
  ESP_LOGW(TAG, "Disconnected by the access point, reason %u", le16(frame + HEADER_SIZE));
  return true;
}

void Station::install_all_keys_() {
  this->chip_.write_key(0, 0, true, this->best_.bssid, this->wpa_.pairwise_key());
  this->link_.reset_rx_counters(this->wpa_.group_rsc());
  this->link_.set_encrypted(true);
  this->install_group_key_();
}

void Station::install_group_key_() {
  const uint8_t slot = this->group_slot_ == 1 ? 2 : 1;
  this->chip_.write_key(slot, this->wpa_.group_key_id(), false, this->best_.bssid, this->wpa_.group_key());
  if (this->group_slot_ != 0)
    this->chip_.clear_key(this->group_slot_);
  this->group_slot_ = slot;
  this->link_.set_group_counter(this->wpa_.group_rsc());
}

bool Station::handshake_() {
  this->wpa_.begin(this->pmk_, this->best_.bssid, this->chip_.mac(), this->own_rsn_, sizeof(this->own_rsn_),
                   this->best_.rsn, this->best_.rsn_len);
  const uint32_t start = millis();
  uint8_t reply[EAPOL_REPLY_MAX];
  while (this->link_.running()) {
    const uint32_t elapsed = millis() - start;
    if (elapsed >= HANDSHAKE_TIMEOUT_MS) {
      ESP_LOGW(TAG, "WPA2 handshake timed out");
      return false;
    }
    QueuedFrame *queued = this->link_.wait_frame(HANDSHAKE_TIMEOUT_MS - elapsed);
    if (queued == nullptr)
      continue;
    if (this->is_disconnect_(queued)) {
      this->link_.free_frame(queued);
      return false;
    }
    size_t reply_length = 0;
    Wpa2Handshake::Result result = Wpa2Handshake::Result::NONE;
    if (queued->eapol)
      result = this->wpa_.on_eapol(queued->data, queued->length, reply, reply_length);
    this->link_.free_frame(queued);
    switch (result) {
      case Wpa2Handshake::Result::SEND:
        this->link_.send_eapol(reply, reply_length);
        break;
      case Wpa2Handshake::Result::SEND_INSTALL_ALL:
        this->link_.send_eapol(reply, reply_length);
        this->install_all_keys_();
        ESP_LOGI(TAG, "WPA2 handshake done");
        return true;
      case Wpa2Handshake::Result::FAILED:
        ESP_LOGW(TAG, "WPA2 handshake failed");
        return false;
      default:
        break;
    }
  }
  return false;
}

void Station::handle_action_(const QueuedFrame *queued) {
  const uint8_t *frame = queued->data;
  if (queued->length < HEADER_SIZE + 9)
    return;
  const uint8_t *body = frame + HEADER_SIZE;
  if (body[0] != ACTION_BLOCK_ACK || body[1] != BA_ADDBA_REQUEST)
    return;
  uint8_t response[HEADER_SIZE + 9];
  std::memset(response, 0, HEADER_SIZE);
  response[0] = MGMT_ACTION << 4;
  std::memcpy(response + 4, this->best_.bssid, 6);
  std::memcpy(response + 10, this->chip_.mac(), 6);
  std::memcpy(response + 16, this->best_.bssid, 6);
  uint8_t *out = response + HEADER_SIZE;
  out[0] = ACTION_BLOCK_ACK;
  out[1] = BA_ADDBA_RESPONSE;
  out[2] = body[2];
  put16(out + 3, STATUS_DECLINED);
  std::memcpy(out + 5, body + 3, 4);
  this->link_.send_management(response, sizeof(response));
}

void Station::monitor_() {
  uint8_t reply[EAPOL_REPLY_MAX];
  this->link_.note_beacon();
  while (this->link_.running()) {
    QueuedFrame *queued = this->link_.wait_frame(REPORT_INTERVAL_MS);
    if (queued != nullptr) {
      if (this->is_disconnect_(queued)) {
        this->link_.free_frame(queued);
        return;
      }
      if (queued->eapol) {
        size_t reply_length = 0;
        const Wpa2Handshake::Result result =
            this->secured_ ? this->wpa_.on_eapol(queued->data, queued->length, reply, reply_length)
                           : Wpa2Handshake::Result::NONE;
        if (result == Wpa2Handshake::Result::SEND_INSTALL_GROUP) {
          this->link_.send_eapol(reply, reply_length);
          this->install_group_key_();
          ESP_LOGD(TAG, "Group key updated");
        } else if (result == Wpa2Handshake::Result::SEND || result == Wpa2Handshake::Result::SEND_INSTALL_ALL) {
          this->link_.send_eapol(reply, reply_length);
        }
      } else if (((queued->data[0] >> 4) & 0x0f) == MGMT_ACTION && (queued->data[0] & 0x0c) == 0x00) {
        this->handle_action_(queued);
      }
      this->link_.free_frame(queued);
    }
    const uint32_t now = millis();
    if (now - this->link_.last_beacon() > BEACON_LOST_MS) {
      ESP_LOGW(TAG, "Beacons lost");
      return;
    }
    if (now - this->last_rate_report_ >= REPORT_INTERVAL_MS)
      this->update_rates_(false);
  }
}

}

#endif
