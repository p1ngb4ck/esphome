#include "wpa2.h"

#ifdef USE_USB_WIFI

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include "esp_idf_version.h"

#include <cstring>

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
#define USB_WIFI_PSA_CRYPTO
#include <psa/crypto.h>
#else
#include <mbedtls/aes.h>
#include <mbedtls/md.h>
#endif

namespace esphome::usb_wifi {

static const char *const TAG = "usb_wifi.wpa2";

static constexpr size_t SHA1_SIZE = 20;
static constexpr size_t EAPOL_HEADER = 4;
static constexpr size_t KEY_FRAME_SIZE = 95;
static constexpr size_t KEY_INFO = 1;
static constexpr size_t KEY_LENGTH = 3;
static constexpr size_t KEY_REPLAY = 5;
static constexpr size_t KEY_NONCE = 13;
static constexpr size_t KEY_RSC = 61;
static constexpr size_t KEY_MIC = 77;
static constexpr size_t KEY_DATA_LENGTH = 93;
static constexpr size_t KEY_DATA = 95;
static constexpr size_t KEY_DATA_MAX = 256;
static constexpr uint8_t EAPOL_VERSION = 1;
static constexpr uint8_t EAPOL_KEY = 3;
static constexpr uint8_t KEY_DESCRIPTOR_RSN = 2;
static constexpr uint16_t INFO_VERSION_MASK = 0x0007;
static constexpr uint16_t INFO_VERSION_HMAC_SHA1_AES = 2;
static constexpr uint16_t INFO_PAIRWISE = 0x0008;
static constexpr uint16_t INFO_INSTALL = 0x0040;
static constexpr uint16_t INFO_ACK = 0x0080;
static constexpr uint16_t INFO_MIC = 0x0100;
static constexpr uint16_t INFO_SECURE = 0x0200;
static constexpr uint16_t INFO_ENCRYPTED = 0x1000;
static constexpr uint8_t IE_RSN = 0x30;
static constexpr uint8_t IE_VENDOR = 0xdd;
static constexpr int PBKDF2_ROUNDS = 4096;

struct Segment {
  const uint8_t *data;
  size_t length;
};

#ifdef USB_WIFI_PSA_CRYPTO

static bool hmac_key_import(const uint8_t *key, size_t key_len, psa_key_id_t &id) {
  psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);
  psa_set_key_bits(&attributes, PSA_BYTES_TO_BITS(key_len));
  psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
  psa_set_key_algorithm(&attributes, PSA_ALG_HMAC(PSA_ALG_SHA_1));
  return psa_import_key(&attributes, key, key_len, &id) == PSA_SUCCESS;
}

static bool hmac_sha1(const uint8_t *key, size_t key_len, const Segment *segments, size_t count, uint8_t *mac) {
  psa_key_id_t id = PSA_KEY_ID_NULL;
  if (!hmac_key_import(key, key_len, id))
    return false;
  psa_mac_operation_t operation = PSA_MAC_OPERATION_INIT;
  size_t mac_length = 0;
  psa_status_t status = psa_mac_sign_setup(&operation, id, PSA_ALG_HMAC(PSA_ALG_SHA_1));
  for (size_t i = 0; status == PSA_SUCCESS && i < count; i++)
    status = psa_mac_update(&operation, segments[i].data, segments[i].length);
  if (status == PSA_SUCCESS)
    status = psa_mac_sign_finish(&operation, mac, SHA1_SIZE, &mac_length);
  psa_mac_abort(&operation);
  psa_destroy_key(id);
  return status == PSA_SUCCESS;
}

static bool pbkdf2_block(const uint8_t *key, size_t key_len, const uint8_t *ssid, size_t ssid_len, uint32_t block_index,
                         uint8_t *out) {
  psa_key_id_t id = PSA_KEY_ID_NULL;
  if (!hmac_key_import(key, key_len, id))
    return false;
  uint8_t input[32 + 4];
  std::memcpy(input, ssid, ssid_len);
  input[ssid_len] = static_cast<uint8_t>(block_index >> 24);
  input[ssid_len + 1] = static_cast<uint8_t>(block_index >> 16);
  input[ssid_len + 2] = static_cast<uint8_t>(block_index >> 8);
  input[ssid_len + 3] = static_cast<uint8_t>(block_index);
  uint8_t u[SHA1_SIZE];
  size_t mac_length = 0;
  psa_status_t status =
      psa_mac_compute(id, PSA_ALG_HMAC(PSA_ALG_SHA_1), input, ssid_len + 4, u, sizeof(u), &mac_length);
  std::memcpy(out, u, SHA1_SIZE);
  uint8_t next[SHA1_SIZE];
  for (int round = 1; status == PSA_SUCCESS && round < PBKDF2_ROUNDS; round++) {
    status = psa_mac_compute(id, PSA_ALG_HMAC(PSA_ALG_SHA_1), u, sizeof(u), next, sizeof(next), &mac_length);
    std::memcpy(u, next, sizeof(u));
    for (size_t i = 0; i < SHA1_SIZE; i++)
      out[i] ^= u[i];
  }
  psa_destroy_key(id);
  return status == PSA_SUCCESS;
}

static bool aes_unwrap_blocks(const uint8_t *kek, uint8_t *block_a, uint8_t *buffer, size_t blocks) {
  psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attributes, PSA_KEY_TYPE_AES);
  psa_set_key_bits(&attributes, 128);
  psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_DECRYPT);
  psa_set_key_algorithm(&attributes, PSA_ALG_ECB_NO_PADDING);
  psa_key_id_t id = PSA_KEY_ID_NULL;
  if (psa_import_key(&attributes, kek, 16, &id) != PSA_SUCCESS)
    return false;
  bool ok = true;
  uint8_t block[16];
  for (int j = 5; ok && j >= 0; j--) {
    for (size_t i = blocks; ok && i >= 1; i--) {
      const uint64_t t = static_cast<uint64_t>(blocks) * j + i;
      std::memcpy(block, block_a, 8);
      for (int b = 0; b < 8; b++)
        block[7 - b] ^= static_cast<uint8_t>(t >> (b * 8));
      std::memcpy(block + 8, buffer + (i - 1) * 8, 8);
      psa_cipher_operation_t operation = PSA_CIPHER_OPERATION_INIT;
      size_t produced = 0;
      size_t total = 0;
      uint8_t out[16];
      ok = psa_cipher_decrypt_setup(&operation, id, PSA_ALG_ECB_NO_PADDING) == PSA_SUCCESS &&
           psa_cipher_update(&operation, block, 16, out, 16, &produced) == PSA_SUCCESS;
      total = produced;
      if (ok)
        ok = psa_cipher_finish(&operation, out + total, 16 - total, &produced) == PSA_SUCCESS;
      psa_cipher_abort(&operation);
      if (ok) {
        std::memcpy(block_a, out, 8);
        std::memcpy(buffer + (i - 1) * 8, out + 8, 8);
      }
    }
  }
  psa_destroy_key(id);
  return ok;
}

#else

static bool hmac_sha1(const uint8_t *key, size_t key_len, const Segment *segments, size_t count, uint8_t *mac) {
  mbedtls_md_context_t context;
  mbedtls_md_init(&context);
  bool ok = mbedtls_md_setup(&context, mbedtls_md_info_from_type(MBEDTLS_MD_SHA1), 1) == 0 &&
            mbedtls_md_hmac_starts(&context, key, key_len) == 0;
  for (size_t i = 0; ok && i < count; i++)
    ok = mbedtls_md_hmac_update(&context, segments[i].data, segments[i].length) == 0;
  if (ok)
    ok = mbedtls_md_hmac_finish(&context, mac) == 0;
  mbedtls_md_free(&context);
  return ok;
}

static bool pbkdf2_block(const uint8_t *key, size_t key_len, const uint8_t *ssid, size_t ssid_len, uint32_t block_index,
                         uint8_t *out) {
  mbedtls_md_context_t context;
  mbedtls_md_init(&context);
  bool ok = mbedtls_md_setup(&context, mbedtls_md_info_from_type(MBEDTLS_MD_SHA1), 1) == 0 &&
            mbedtls_md_hmac_starts(&context, key, key_len) == 0;
  const uint8_t counter[4] = {static_cast<uint8_t>(block_index >> 24), static_cast<uint8_t>(block_index >> 16),
                              static_cast<uint8_t>(block_index >> 8), static_cast<uint8_t>(block_index)};
  uint8_t u[SHA1_SIZE];
  if (ok) {
    ok = mbedtls_md_hmac_update(&context, ssid, ssid_len) == 0 && mbedtls_md_hmac_update(&context, counter, 4) == 0 &&
         mbedtls_md_hmac_finish(&context, u) == 0;
  }
  if (ok)
    std::memcpy(out, u, SHA1_SIZE);
  for (int round = 1; ok && round < PBKDF2_ROUNDS; round++) {
    ok = mbedtls_md_hmac_reset(&context) == 0 && mbedtls_md_hmac_update(&context, u, sizeof(u)) == 0 &&
         mbedtls_md_hmac_finish(&context, u) == 0;
    for (size_t i = 0; ok && i < SHA1_SIZE; i++)
      out[i] ^= u[i];
  }
  mbedtls_md_free(&context);
  return ok;
}

static bool aes_unwrap_blocks(const uint8_t *kek, uint8_t *block_a, uint8_t *buffer, size_t blocks) {
  mbedtls_aes_context context;
  mbedtls_aes_init(&context);
  bool ok = mbedtls_aes_setkey_dec(&context, kek, 128) == 0;
  uint8_t block[16];
  uint8_t out[16];
  for (int j = 5; ok && j >= 0; j--) {
    for (size_t i = blocks; ok && i >= 1; i--) {
      const uint64_t t = static_cast<uint64_t>(blocks) * j + i;
      std::memcpy(block, block_a, 8);
      for (int b = 0; b < 8; b++)
        block[7 - b] ^= static_cast<uint8_t>(t >> (b * 8));
      std::memcpy(block + 8, buffer + (i - 1) * 8, 8);
      ok = mbedtls_aes_crypt_ecb(&context, MBEDTLS_AES_DECRYPT, block, out) == 0;
      if (ok) {
        std::memcpy(block_a, out, 8);
        std::memcpy(buffer + (i - 1) * 8, out + 8, 8);
      }
    }
  }
  mbedtls_aes_free(&context);
  return ok;
}

#endif

static uint16_t be16(const uint8_t *p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

static void put_be16(uint8_t *p, uint16_t value) {
  p[0] = static_cast<uint8_t>(value >> 8);
  p[1] = static_cast<uint8_t>(value);
}

bool wpa_derive_pmk(const char *passphrase, const uint8_t *ssid, size_t ssid_len, uint8_t *pmk) {
  const size_t pass_len = std::strlen(passphrase);
  if (pass_len < 8 || pass_len > 63 || ssid_len > 32)
    return false;
  uint8_t block[SHA1_SIZE];
  if (!pbkdf2_block(reinterpret_cast<const uint8_t *>(passphrase), pass_len, ssid, ssid_len, 1, block))
    return false;
  std::memcpy(pmk, block, SHA1_SIZE);
  if (!pbkdf2_block(reinterpret_cast<const uint8_t *>(passphrase), pass_len, ssid, ssid_len, 2, block))
    return false;
  std::memcpy(pmk + SHA1_SIZE, block, WPA_PMK_SIZE - SHA1_SIZE);
  return true;
}

void Wpa2Handshake::begin(const uint8_t *pmk, const uint8_t *authenticator, const uint8_t *supplicant,
                          const uint8_t *own_rsn, size_t own_rsn_len, const uint8_t *ap_rsn, size_t ap_rsn_len) {
  this->pmk_ = pmk;
  this->own_rsn_ = own_rsn;
  this->own_rsn_len_ = own_rsn_len;
  std::memcpy(this->aa_, authenticator, 6);
  std::memcpy(this->spa_, supplicant, 6);
  this->ap_rsn_len_ = ap_rsn_len > WPA_RSN_IE_MAX ? 0 : ap_rsn_len;
  if (this->ap_rsn_len_ != 0)
    std::memcpy(this->ap_rsn_, ap_rsn, this->ap_rsn_len_);
  this->have_snonce_ = false;
  this->have_ptk_ = false;
  this->replay_set_ = false;
}

void Wpa2Handshake::derive_ptk_() {
  static const char LABEL[] = "Pairwise key expansion";
  uint8_t data[76];
  const bool aa_first = std::memcmp(this->aa_, this->spa_, 6) < 0;
  std::memcpy(data, aa_first ? this->aa_ : this->spa_, 6);
  std::memcpy(data + 6, aa_first ? this->spa_ : this->aa_, 6);
  const bool anonce_first = std::memcmp(this->anonce_, this->snonce_, 32) < 0;
  std::memcpy(data + 12, anonce_first ? this->anonce_ : this->snonce_, 32);
  std::memcpy(data + 44, anonce_first ? this->snonce_ : this->anonce_, 32);

  uint8_t digest[SHA1_SIZE];
  size_t produced = 0;
  for (uint8_t counter = 0; produced < sizeof(this->ptk_); counter++) {
    const uint8_t zero = 0;
    const Segment segments[] = {
        {reinterpret_cast<const uint8_t *>(LABEL), sizeof(LABEL) - 1},
        {&zero, 1},
        {data, sizeof(data)},
        {&counter, 1},
    };
    if (!hmac_sha1(this->pmk_, WPA_PMK_SIZE, segments, 4, digest)) {
      ESP_LOGE(TAG, "HMAC failed");
      return;
    }
    const size_t chunk = sizeof(this->ptk_) - produced < SHA1_SIZE ? sizeof(this->ptk_) - produced : SHA1_SIZE;
    std::memcpy(this->ptk_ + produced, digest, chunk);
    produced += chunk;
  }
  this->have_ptk_ = true;
}

bool Wpa2Handshake::mic_valid_(const uint8_t *frame, size_t length) const {
  static const uint8_t ZERO[16] = {};
  const size_t mic_at = EAPOL_HEADER + KEY_MIC;
  const Segment segments[] = {
      {frame, mic_at},
      {ZERO, sizeof(ZERO)},
      {frame + mic_at + 16, length - mic_at - 16},
  };
  uint8_t digest[SHA1_SIZE];
  if (!hmac_sha1(this->ptk_, 16, segments, 3, digest))
    return false;
  uint8_t diff = 0;
  for (size_t i = 0; i < 16; i++)
    diff |= digest[i] ^ frame[mic_at + i];
  return diff == 0;
}

void Wpa2Handshake::build_reply_(uint16_t key_info, const uint8_t *replay, const uint8_t *nonce,
                                 const uint8_t *key_data, size_t key_data_length, uint8_t *reply,
                                 size_t &reply_length) {
  const size_t body = KEY_FRAME_SIZE + key_data_length;
  reply_length = EAPOL_HEADER + body;
  std::memset(reply, 0, reply_length);
  reply[0] = EAPOL_VERSION;
  reply[1] = EAPOL_KEY;
  put_be16(reply + 2, static_cast<uint16_t>(body));
  uint8_t *key = reply + EAPOL_HEADER;
  key[0] = KEY_DESCRIPTOR_RSN;
  put_be16(key + KEY_INFO, key_info);
  put_be16(key + KEY_LENGTH, 0);
  std::memcpy(key + KEY_REPLAY, replay, 8);
  if (nonce != nullptr)
    std::memcpy(key + KEY_NONCE, nonce, 32);
  put_be16(key + KEY_DATA_LENGTH, static_cast<uint16_t>(key_data_length));
  if (key_data_length != 0)
    std::memcpy(key + KEY_DATA, key_data, key_data_length);

  const Segment segment = {reply, reply_length};
  uint8_t digest[SHA1_SIZE];
  if (hmac_sha1(this->ptk_, 16, &segment, 1, digest))
    std::memcpy(key + KEY_MIC, digest, 16);
}

bool Wpa2Handshake::replay_fresh_(const uint8_t *replay) const {
  return !this->replay_set_ || std::memcmp(replay, this->replay_, 8) > 0;
}

bool Wpa2Handshake::parse_key_data_(const uint8_t *data, size_t length, bool check_rsn) {
  bool found_gtk = false;
  size_t pos = 0;
  while (pos + 2 <= length) {
    const uint8_t id = data[pos];
    const uint8_t len = data[pos + 1];
    if (id == IE_VENDOR && len == 0) {
      break;
    }
    if (pos + 2u + len > length)
      break;
    const uint8_t *body = data + pos + 2;
    if (id == IE_RSN) {
      if (check_rsn && this->ap_rsn_len_ != 0 &&
          (static_cast<size_t>(len) + 2 != this->ap_rsn_len_ || std::memcmp(data + pos, this->ap_rsn_, this->ap_rsn_len_) != 0)) {
        ESP_LOGW(TAG, "RSN element in message 3 differs from the beacon");
        return false;
      }
    } else if (id == IE_VENDOR && len >= 6 && body[0] == 0x00 && body[1] == 0x0f && body[2] == 0xac &&
               body[3] == 0x01) {
      if (len - 6 != WPA_GTK_SIZE) {
        ESP_LOGW(TAG, "Unsupported group key length");
        return false;
      }
      this->gtk_id_ = body[4] & 0x03;
      std::memcpy(this->gtk_, body + 6, WPA_GTK_SIZE);
      found_gtk = true;
    }
    pos += 2u + len;
  }
  return found_gtk;
}

Wpa2Handshake::Result Wpa2Handshake::on_eapol(const uint8_t *frame, size_t length, uint8_t *reply,
                                              size_t &reply_length) {
  if (length < EAPOL_HEADER + KEY_FRAME_SIZE || frame[1] != EAPOL_KEY)
    return Result::NONE;
  const size_t body = be16(frame + 2);
  if (EAPOL_HEADER + body > length || body < KEY_FRAME_SIZE)
    return Result::NONE;
  length = EAPOL_HEADER + body;
  const uint8_t *key = frame + EAPOL_HEADER;
  if (key[0] != KEY_DESCRIPTOR_RSN)
    return Result::NONE;
  const uint16_t info = be16(key + KEY_INFO);
  if ((info & INFO_VERSION_MASK) != INFO_VERSION_HMAC_SHA1_AES) {
    ESP_LOGW(TAG, "Unsupported key descriptor version %u", static_cast<unsigned>(info & INFO_VERSION_MASK));
    return Result::NONE;
  }
  const size_t data_length = be16(key + KEY_DATA_LENGTH);
  if (KEY_DATA + data_length > body)
    return Result::NONE;

  const bool pairwise = (info & INFO_PAIRWISE) != 0;
  const bool ack = (info & INFO_ACK) != 0;
  const bool mic = (info & INFO_MIC) != 0;

  if (pairwise && ack && !mic) {
    std::memcpy(this->anonce_, key + KEY_NONCE, 32);
    if (!this->have_snonce_) {
      random_bytes(this->snonce_, sizeof(this->snonce_));
      this->have_snonce_ = true;
    }
    this->derive_ptk_();
    if (!this->have_ptk_)
      return Result::FAILED;
    this->build_reply_(INFO_VERSION_HMAC_SHA1_AES | INFO_PAIRWISE | INFO_MIC, key + KEY_REPLAY, this->snonce_,
                       this->own_rsn_, this->own_rsn_len_, reply, reply_length);
    return Result::SEND;
  }

  if (!this->have_ptk_ || !mic || !ack)
    return Result::NONE;
  if (!this->mic_valid_(frame, length)) {
    ESP_LOGW(TAG, "EAPOL MIC check failed");
    return pairwise ? Result::FAILED : Result::NONE;
  }
  if (!this->replay_fresh_(key + KEY_REPLAY))
    return Result::NONE;
  std::memcpy(this->replay_, key + KEY_REPLAY, 8);
  this->replay_set_ = true;

  uint8_t plain[KEY_DATA_MAX];
  size_t plain_length = 0;
  if (info & INFO_ENCRYPTED) {
    if (data_length < 16 || data_length > KEY_DATA_MAX || data_length % 8 != 0)
      return Result::FAILED;
    uint8_t a[8];
    std::memcpy(a, key + KEY_DATA, 8);
    plain_length = data_length - 8;
    std::memcpy(plain, key + KEY_DATA + 8, plain_length);
    if (!aes_unwrap_blocks(this->ptk_ + 16, a, plain, plain_length / 8))
      return Result::FAILED;
    static const uint8_t IV[8] = {0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6, 0xA6};
    if (std::memcmp(a, IV, 8) != 0) {
      ESP_LOGW(TAG, "Key data unwrap failed");
      return Result::FAILED;
    }
  }

  if (pairwise) {
    if ((info & INFO_INSTALL) == 0 || (info & INFO_SECURE) == 0 ||
        std::memcmp(this->anonce_, key + KEY_NONCE, 32) != 0)
      return Result::FAILED;
    if ((info & INFO_ENCRYPTED) == 0 || !this->parse_key_data_(plain, plain_length, true))
      return Result::FAILED;
    this->gtk_rsc_ = 0;
    for (int i = 5; i >= 0; i--)
      this->gtk_rsc_ = (this->gtk_rsc_ << 8) | key[KEY_RSC + i];
    this->build_reply_(INFO_VERSION_HMAC_SHA1_AES | INFO_PAIRWISE | INFO_MIC | INFO_SECURE, key + KEY_REPLAY, nullptr,
                       nullptr, 0, reply, reply_length);
    return Result::SEND_INSTALL_ALL;
  }

  if ((info & INFO_ENCRYPTED) == 0 || !this->parse_key_data_(plain, plain_length, false))
    return Result::FAILED;
  this->gtk_rsc_ = 0;
  for (int i = 5; i >= 0; i--)
    this->gtk_rsc_ = (this->gtk_rsc_ << 8) | key[KEY_RSC + i];
  this->build_reply_(INFO_VERSION_HMAC_SHA1_AES | INFO_MIC | INFO_SECURE, key + KEY_REPLAY, nullptr, nullptr, 0, reply,
                     reply_length);
  return Result::SEND_INSTALL_GROUP;
}

}

#endif
