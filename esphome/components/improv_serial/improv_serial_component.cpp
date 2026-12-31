#include "improv_serial_component.h"
#ifdef USE_IMPROV_SERIAL
#include "esphome/core/application.h"
#include "esphome/core/commands.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include "esphome/core/util.h"
#include "esphome/core/version.h"

#include "esphome/components/logger/logger.h"
#include "esphome/components/network/util.h"
#if defined(USE_WIFI) && !defined(USE_ESP32)
#include "esphome/components/wifi/scan_list.h"
#endif

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef IMPROV_SERIAL_IDENTITY_NAMESPACE
#include <cstdlib>
#include <cstring>
#include <nvs.h>
#include <nvs_flash.h>
#include <esp_app_desc.h>
#include <esp_ota_ops.h>
#include "esphome/components/esp32/nvs_browse.h"
#include "esphome/components/esp32/system_info.h"
#ifdef USE_ESP32_NVS_GUARD
#include "esphome/components/esp32/nvs_guard.h"
#endif
#endif
#if defined(IMPROV_SERIAL_IDENTITY_NAMESPACE) && defined(USE_PREFERENCES_BACKUP)
#include "esphome/components/preferences/preferences_backup.h"
#endif
#include "esphome/core/entity_base.h"

namespace esphome::improv_serial {

ESPHOME_LOG_TAG(TAG, "improv_serial");

static constexpr uint32_t WIFI_CONNECT_TIMEOUT_ID = 0;
static constexpr uint8_t RPC_GET_NETWORK_CONFIG = 0x80;
static constexpr uint8_t RPC_SET_NETWORK_PRIORITY = 0x81;
static constexpr uint8_t RPC_SET_INTERFACE_ENABLED = 0x82;
static constexpr uint8_t RPC_SET_ETHERNET_IP = 0x83;
static constexpr uint8_t RPC_SET_WIFI_NETWORK = 0x84;
static constexpr uint8_t RPC_COMMAND_BEGIN = 0x93;
static constexpr uint8_t RPC_COMMAND_ARGS = 0x94;
static constexpr uint8_t RPC_COMMAND_RUN = 0x95;
static constexpr uint8_t RPC_COMMAND_READ = 0x96;
static constexpr uint8_t RPC_SERIAL_SPEED = 0x97;
static constexpr size_t COMMAND_CHUNK = 180;
static constexpr size_t COMMAND_REQUEST_MAX = 65536;

#ifdef USE_ESP32
static bool wifi_present() { return network::addon_wifi != nullptr && network::wifi_addon != nullptr; }
static bool wifi_ready() { return network::wifi_addon->ready(); }
static bool wifi_has_sta() { return network::wifi_addon->has_sta(); }
static bool wifi_disabled() { return network::addon_wifi->disabled(); }
static bool wifi_connected() { return network::addon_wifi->connected(); }
static void wifi_start_scanning() { network::wifi_addon->start_scanning(); }
static bool wifi_connected_to(const std::string &ssid) { return network::wifi_addon->connected_to(ssid.c_str()); }
static void wifi_connect(const std::string &ssid, const std::string &password, bool hidden,
                         const network::IPAddress *manual) {
  if (manual == nullptr) {
    network::wifi_addon->connect(ssid.c_str(), password.c_str(), hidden, nullptr);
    return;
  }
  const network::ManualIP ip{manual[0], manual[2], manual[1], manual[3], manual[4]};
  network::wifi_addon->connect(ssid.c_str(), password.c_str(), hidden, &ip);
}
static void wifi_save(const std::string &ssid, const std::string &password) {
  network::wifi_addon->save(ssid.c_str(), password.c_str());
}
static void wifi_clear() { network::wifi_addon->clear(); }
static network::IPAddresses wifi_addresses() { return network::addon_wifi->addresses(); }
static bool wifi_manual_ip(network::IPAddress *out) {
  network::ManualIP ip{};
  if (network::addon_wifi->manual_ip == nullptr || !network::addon_wifi->manual_ip(ip))
    return false;
  out[0] = ip.static_ip;
  out[1] = ip.subnet;
  out[2] = ip.gateway;
  out[3] = ip.dns1;
  out[4] = ip.dns2;
  return true;
}
static void wifi_set_enabled(bool on) { network::addon_wifi->set_enabled(on); }
static void wifi_scan_results(void (*entry)(void *context, const char *ssid, size_t length, int8_t rssi, bool auth),
                              void *context) {
  network::wifi_addon->scan_results(entry, context);
}
static uint8_t wifi_connect_attempts() { return network::wifi_addon->connect_attempts(); }
#elif defined(USE_WIFI)
static bool wifi_present() { return wifi::global_wifi_component != nullptr; }
static bool wifi_ready() { return wifi::global_wifi_component->is_ready(); }
static bool wifi_has_sta() { return wifi::global_wifi_component->has_sta(); }
static bool wifi_disabled() { return wifi::global_wifi_component->is_disabled(); }
static bool wifi_connected() { return wifi::global_wifi_component->is_connected(); }
static void wifi_start_scanning() { wifi::global_wifi_component->start_scanning(); }
static bool wifi_connected_to(const std::string &ssid) {
  char ssid_buf[wifi::SSID_BUFFER_SIZE];
  return wifi::global_wifi_component->is_connected() &&
         strcmp(wifi::global_wifi_component->wifi_ssid_to(ssid_buf), ssid.c_str()) == 0;
}
static void wifi_connect(const std::string &ssid, const std::string &password, bool hidden,
                         const network::IPAddress *manual) {
  wifi::WiFiAP sta{};
  sta.set_ssid(ssid.c_str());
  sta.set_password(password.c_str());
  sta.set_hidden(hidden);
#ifdef USE_WIFI_MANUAL_IP
  if (manual != nullptr)
    sta.set_manual_ip(wifi::ManualIP{manual[0], manual[2], manual[1], manual[3], manual[4]});
#endif
  wifi::global_wifi_component->set_sta(sta);
  wifi::global_wifi_component->start_connecting(sta);
}
static void wifi_save(const std::string &ssid, const std::string &password) {
  wifi::global_wifi_component->save_wifi_sta(ssid, password);
}
static void wifi_clear() { wifi::global_wifi_component->clear_sta(); }
static network::IPAddresses wifi_addresses() { return wifi::global_wifi_component->get_ip_addresses(); }
static bool wifi_manual_ip(network::IPAddress *out) {
#if defined(USE_WIFI_SAVED_NETWORKS) && defined(USE_WIFI_MANUAL_IP)
  if (wifi::global_wifi_component->network_count() == 0)
    return false;
  const auto manual = wifi::global_wifi_component->network_at(0).get_manual_ip();
  if (!manual.has_value())
    return false;
  out[0] = manual->static_ip;
  out[1] = manual->subnet;
  out[2] = manual->gateway;
  out[3] = manual->dns1;
  out[4] = manual->dns2;
  return true;
#else
  return false;
#endif
}
static void wifi_set_enabled(bool on) {
#ifdef USE_WIFI_SAVED_NETWORKS
  wifi::global_wifi_component->set_enabled(on);
#endif
}
static void wifi_scan_results(void (*entry)(void *context, const char *ssid, size_t length, int8_t rssi, bool auth),
                              void *context) {
  const auto &results = wifi::global_wifi_component->get_scan_result();
  for (const auto &scan : results) {
    bool with_auth = false;
    if (!wifi::should_show_scan_entry(results, scan, with_auth))
      continue;
    const auto &ssid = scan.get_ssid();
    entry(context, ssid.c_str(), ssid.size(), scan.get_rssi(), with_auth);
  }
}
static uint8_t wifi_connect_attempts() { return wifi::global_wifi_component->get_connect_attempts(); }
#endif

static RAMAllocator<char> command_allocator() {
#ifdef USE_PSRAM
  return RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL);
#else
  return RAMAllocator<char>(RAMAllocator<char>::ALLOC_INTERNAL);
#endif
}
#ifdef IMPROV_SERIAL_IDENTITY_NAMESPACE
static constexpr uint8_t RPC_GET_IDENTITY = 0x85;
static constexpr uint8_t RPC_SET_IDENTITY = 0x86;
static constexpr uint8_t RPC_GET_AP = 0x89;
static constexpr uint8_t RPC_SET_AP = 0x8A;
static constexpr uint8_t RPC_GET_SYSTEM = 0x8C;
static constexpr uint8_t RPC_NVS_LIST = 0x8D;
static constexpr uint8_t RPC_NVS_ERASE = 0x8E;
static constexpr uint8_t RPC_NVS_REQUEST = 0x8F;
static constexpr uint8_t RPC_NVS_RESET = 0x90;
static constexpr uint8_t RPC_GET_PUBLISH = 0x91;
static constexpr uint8_t RPC_SET_PUBLISH = 0x92;
static constexpr size_t NVS_LIST_SCAN_MAX = 256;
static constexpr size_t IDENTITY_NAME_MAX = 31;
static constexpr size_t IDENTITY_FRIENDLY_NAME_MAX = 63;
static constexpr size_t IDENTITY_SECRET_MAX = 63;
static constexpr size_t IDENTITY_AP_PASSWORD_MIN = 8;
static constexpr size_t IDENTITY_AP_NAME_MAX = 32;

static bool identity_read_(const char *key, std::string &out) {
  out.clear();
  nvs_flash_init();
  nvs_handle_t handle;
  if (nvs_open(IMPROV_SERIAL_IDENTITY_NAMESPACE, NVS_READONLY, &handle) != ESP_OK)
    return false;
  size_t len = 0;
  esp_err_t err = nvs_get_str(handle, key, nullptr, &len);
  if (err == ESP_OK && len > 0) {
    out.resize(len);
    err = nvs_get_str(handle, key, out.data(), &len);
    if (err == ESP_OK)
      out.resize(len > 0 ? len - 1 : 0);
    else
      out.clear();
  }
  nvs_close(handle);
  return err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND;
}

static bool identity_write_(const char *key, const std::string &value) {
  nvs_handle_t handle;
  if (nvs_open(IMPROV_SERIAL_IDENTITY_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK)
    return false;
  esp_err_t err = value.empty() ? nvs_erase_key(handle, key) : nvs_set_str(handle, key, value.c_str());
  if (err == ESP_ERR_NVS_NOT_FOUND)
    err = ESP_OK;
  if (err == ESP_OK)
    err = nvs_commit(handle);
  nvs_close(handle);
  return err == ESP_OK;
}

#ifdef USE_PREFERENCES_BACKUP
static constexpr size_t IDENTITY_VALUE_MAX = 63;

struct IdentityKey {
  const char *key;
  uint8_t limit;
  bool on_off;
};

static constexpr IdentityKey IDENTITY_KEYS[] = {
    {"name", IDENTITY_NAME_MAX, false},
    {"friendly_name", IDENTITY_FRIENDLY_NAME_MAX, false},
    {"ap_enable", 3, true},
    {"ap_name", IDENTITY_AP_NAME_MAX, false},
    {"ap_pw", IDENTITY_SECRET_MAX, false},
    {"ap_popup", 3, true},
};

static void identity_section_write_(void *, std::string &out, bool json) {
  out += json ? "\"identity\":{" : "[identity]\n";
  nvs_handle_t handle;
  if (nvs_open(IMPROV_SERIAL_IDENTITY_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
    bool first = true;
    for (const auto &item : IDENTITY_KEYS) {
      char value[IDENTITY_VALUE_MAX + 1];
      size_t len = sizeof(value);
      if (nvs_get_str(handle, item.key, value, &len) != ESP_OK || len <= 1)
        continue;
      if (json) {
        if (!first)
          out += ',';
        first = false;
        out += '"';
        out += item.key;
        out += "\":\"";
        for (const char *c = value; *c != '\0'; c++) {
          if (*c == '"' || *c == '\\') {
            out += '\\';
            out += *c;
          } else if (static_cast<uint8_t>(*c) < 0x20) {
            char code[8];
            snprintf(code, sizeof(code), "\\u%04x", static_cast<unsigned>(static_cast<uint8_t>(*c)));
            out += code;
          } else {
            out += *c;
          }
        }
        out += '"';
      } else if (std::strpbrk(value, "\r\n") == nullptr) {
        out += item.key;
        out += '=';
        out += value;
        out += '\n';
      }
    }
    nvs_close(handle);
  }
  if (json)
    out += '}';
}

static bool identity_section_read_(void *, const char *, const char *key, size_t key_len, const char *value,
                                   size_t value_len) {
  for (const auto &item : IDENTITY_KEYS) {
    if (std::strlen(item.key) != key_len || std::memcmp(item.key, key, key_len) != 0)
      continue;
    if (value_len > item.limit)
      return false;
    if (std::strcmp(item.key, "ap_pw") == 0 && value_len != 0 && value_len < IDENTITY_AP_PASSWORD_MIN)
      return false;
    const std::string text(value, value_len);
    if (item.on_off && !text.empty() && text != "on" && text != "off")
      return false;
    return identity_write_(item.key, text);
  }
  return false;
}

static void identity_section_end_(void *) {}

static const preferences::SettingsSection IDENTITY_SECTION = {
    .name = "identity",
    .write = identity_section_write_,
    .read = identity_section_read_,
    .end = identity_section_end_,
    .ctx = nullptr,
};
#endif
#endif

#if defined(IMPROV_SERIAL_IDENTITY_NAMESPACE) && defined(USE_PREFERENCES_BACKUP)
ImprovSerialComponent::ImprovSerialComponent() { preferences::register_settings_section(&IDENTITY_SECTION); }
#endif

static constexpr uint8_t FRAME_PREFIX[] PROGMEM = {'I', 'M', 'P', 'R', 'O', 'V', improv::IMPROV_SERIAL_VERSION};
static_assert(sizeof(FRAME_PREFIX) + 2 == FRAME_HEADER_SIZE, "type and length follow the prefix");

#if defined(USE_NETWORK_PRIMARY_INTERFACE_WIFI) && defined(USE_WIFI)
static constexpr bool WIFI_URL_FIRST = true;
#else
static constexpr bool WIFI_URL_FIRST = false;
#endif

/// Fill the frame header and return its checksum.
static uint8_t write_header(uint8_t *frame, improv::ImprovSerialType type, uint8_t length) {
  progmem_memcpy(frame, FRAME_PREFIX, sizeof(FRAME_PREFIX));
  frame[FRAME_HEADER_SIZE - 2] = type;
  frame[FRAME_HEADER_SIZE - 1] = length;
  return sum_bytes(frame, FRAME_HEADER_SIZE);
}

void ImprovSerialComponent::setup() {
  global_improv_serial_component = this;
  global_commands.set_serial_answer(&ImprovSerialComponent::command_answer_);

#ifdef IMPROV_SERIAL_WIFI
  if (wifi_present() && !wifi_ready()) {
    this->wifi_state_pending_ = true;
    return;
  }
#endif
  this->wifi_state_();
}

void ImprovSerialComponent::wifi_state_() {
  // The Improv state machine tracks Wi-Fi provisioning only. General device
  // connectivity (e.g. Ethernet) is reported separately via GET_NETWORK_STATE.
#ifdef IMPROV_SERIAL_WIFI
  if (wifi_present() && wifi_has_sta()) {
    this->state_ = improv::STATE_PROVISIONED;
  } else if (wifi_present() && !wifi_disabled()) {
    // Respect Wi-Fi's disabled state; forcing a scan while disabled throws
    // the wifi component into an invalid state from which it cannot recover.
    wifi_start_scanning();
  }
#endif
}

void ImprovSerialComponent::loop() {
  const uint32_t now = App.get_loop_component_start_time();
#ifdef IMPROV_SERIAL_WIFI
  if (this->wifi_state_pending_ && wifi_present() && wifi_ready()) {
    this->wifi_state_pending_ = false;
    this->wifi_state_();
  }
#endif
  // The timeout only covers a frame still arriving
  if (this->rx_len_ != 0 && now - this->last_read_byte_ > IMPROV_SERIAL_TIMEOUT) {
    this->reset_rx_buffer_();
    ESP_LOGV(TAG, "Timeout");
  }

  uint8_t byte;
  while (this->read_byte_(byte)) {
    if (this->parse_improv_serial_byte_(byte)) {
      this->last_read_byte_ = now;
    } else {
      this->reset_rx_buffer_();
    }
  }

#ifdef IMPROV_SERIAL_WIFI
  if (this->state_ == improv::STATE_PROVISIONING && wifi_present() && wifi_connected()) {
    // Being connected is not enough: re-provisioning a device that is already online leaves the
    // prior network up until it drops, so check that the joined network is the requested one
    // before reporting success. Same test as the wifi.connect action.
    if (wifi_connected_to(this->connecting_ssid_)) {
      wifi_save(this->connecting_ssid_, this->connecting_password_);
      std::string().swap(this->connecting_ssid_);
      std::string().swap(this->connecting_password_);
      this->cancel_timeout(WIFI_CONNECT_TIMEOUT_ID);
      if (this->set_state_(improv::STATE_PROVISIONED))
        this->send_settings_response_(improv::WIFI_SETTINGS);
    }
  }
  // Checked after success, so a connection made in the same pass wins
  if (this->state_ == improv::STATE_PROVISIONING && wifi_present() &&
      wifi_connect_attempts() > WIFI_CONNECT_ATTEMPT_LIMIT) {
    this->cancel_timeout(WIFI_CONNECT_TIMEOUT_ID);
    this->on_wifi_connect_failed_();
  }
#endif
}

void ImprovSerialComponent::take_frame(const uint8_t *data, size_t size) {
  this->reset_rx_buffer_();
  for (size_t i = 0; i < size && this->parse_improv_serial_byte_(data[i]); i++) {
  }
  this->reset_rx_buffer_();
}

void ImprovSerialComponent::dump_config() { ESP_LOGCONFIG(TAG, "Improv Serial:"); }

#if defined(USE_WEBSERVER) || defined(USE_PACKAGE_MANAGER)
void ImprovSerialComponent::add_webserver_urls_(improv::RpcResponseBuilder &builder, [[maybe_unused]] bool wifi_first) {
#ifdef USE_WEBSERVER
  const unsigned port = USE_WEBSERVER_PORT;
#else
  const unsigned port = webserver_port_hook != nullptr ? webserver_port_hook() : 0;
  if (port == 0)
    return;
#endif
  // The webserver listens on every interface, so advertise each one that has a usable IPv4.
  // network::get_ip_addresses() can't be used here: it returns only the highest-priority
  // interface's addresses, which are all-unset (0.0.0.0) when e.g. Ethernet has no link while
  // the device is online via Wi-Fi, and 0.0.0.0 must not become the advertised URL. OpenThread
  // is omitted: it only ever has IPv6 addresses, which cannot form an IPv4 http:// URL.
  const auto append_urls = [&builder, port](const network::IPAddresses &addresses) {
    for (const auto &ip : addresses) {
      if (!ip.is_ip4() || !ip.is_set())
        continue;
      char ip_buf[network::IP_ADDRESS_BUFFER_SIZE];
      ip.str_to(ip_buf);
      // "http://" (7) + IP (40) + ":" (1) + port (5) + null (1) = 54
      char webserver_url[7 + network::IP_ADDRESS_BUFFER_SIZE + 1 + 5 + 1];
      // buf_append_printf keeps the format string in flash on ESP8266
      size_t len =
          buf_append_printf(webserver_url, sizeof(webserver_url), 0, "http://%s:%u", ip_buf, port);
      if (!builder.add_string(webserver_url, len)) {
        ESP_LOGW(TAG, "Response full; URL dropped");
      }
    }
  };
#ifdef IMPROV_SERIAL_WIFI
  // Clients redirect to the first URL, so the interface the client just configured has to lead:
  // another interface's address can be on a subnet that client cannot reach.
  const auto append_wifi_urls = [&append_urls]() {
    if (wifi_present())
      append_urls(wifi_addresses());
  };
  if (wifi_first)
    append_wifi_urls();
#endif
#ifdef USE_ESP32
  if (network::addon_ethernet != nullptr)
    append_urls(network::addon_ethernet->addresses());
#elif defined(USE_ETHERNET)
  if (ethernet::global_eth_component != nullptr)
    append_urls(ethernet::global_eth_component->get_ip_addresses());
#endif
#ifdef USE_MODEM
  if (modem::global_modem_component != nullptr)
    append_urls(modem::global_modem_component->get_ip_addresses());
#endif
#ifdef IMPROV_SERIAL_WIFI
  if (!wifi_first)
    append_wifi_urls();
#endif
}
#endif

void ImprovSerialComponent::send_settings_response_(improv::Command command) {
  std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
  improv::RpcResponseBuilder builder(buf, command);
#ifdef USE_IMPROV_NEXT_URL
  this->add_next_url_(builder, MAX_NEXT_URL_LEN);
#endif
#if defined(USE_WEBSERVER) || defined(USE_PACKAGE_MANAGER)
  // This response only ever answers Wi-Fi provisioning, so lead with the Wi-Fi URL as it did
  // before other interfaces were reported.
  this->add_webserver_urls_(builder, /*wifi_first=*/true);
#endif
  this->send_response_(builder.finish(false));
}

void ImprovSerialComponent::send_version_info_() {
// Entry cost per field is sizeof(lit): a length byte plus the string
#ifdef ESPHOME_PROJECT_NAME
  static constexpr size_t INFO_ENTRIES_LEN =
      sizeof(ESPHOME_PROJECT_NAME) + sizeof(ESPHOME_PROJECT_VERSION) + sizeof(ESPHOME_VARIANT);
#else
  static constexpr size_t INFO_ENTRIES_LEN = sizeof("ESPHome") + sizeof(ESPHOME_VERSION) + sizeof(ESPHOME_VARIANT);
#endif
  static_assert(INFO_ENTRIES_LEN < MAX_SERIAL_PAYLOAD,
                "esphome project name and version too long for the improv_serial device info frame");
  std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
  improv::RpcResponseBuilder builder(buf, improv::GET_DEVICE_INFO);
#ifdef USE_ESP8266
  // Keep each literal in flash and copy it through an exact size stack buffer,
  // so a long project name or version can never be truncated
#define IMPROV_ADD_INFO(lit) \
  do { \
    static const char progmem_str[] PROGMEM = lit; \
    char tmp[sizeof(lit)]; \
    progmem_memcpy(tmp, progmem_str, sizeof(lit)); \
    builder.add_string(tmp, sizeof(lit) - 1); \
  } while (0)
#else
  // Literals are directly flash mapped on all other platforms
#define IMPROV_ADD_INFO(lit) builder.add_string(lit, sizeof(lit) - 1)
#endif
#ifdef ESPHOME_PROJECT_NAME
  IMPROV_ADD_INFO(ESPHOME_PROJECT_NAME);
  IMPROV_ADD_INFO(ESPHOME_PROJECT_VERSION);
#else
  IMPROV_ADD_INFO("ESPHome");
  IMPROV_ADD_INFO(ESPHOME_VERSION);
#endif
  IMPROV_ADD_INFO(ESPHOME_VARIANT);
#undef IMPROV_ADD_INFO
  // Only the device name length is unknown at compile time
#ifdef USE_NETWORK
  const StringRef name = network::device_name();
#else
  const auto &name = App.get_name();
#endif
  if (INFO_ENTRIES_LEN + 1 + name.size() <= MAX_SERIAL_PAYLOAD) {
    builder.add_string(name.c_str(), name.size());
  } else {
    ESP_LOGW(TAG, "Response full; device name dropped");
  }
  this->send_response_(builder.finish(false));
}

bool ImprovSerialComponent::parse_improv_serial_byte_(uint8_t byte) {
  const size_t at = this->rx_len_;
  ESP_LOGV(TAG, "Byte: 0x%02X", byte);
  if (at == 0) {
    // The parser's own first test; a stray byte then costs no heap block
    if (byte != 'I')
      return false;
    // RAMAllocator, so exhaustion drops the frame instead of aborting
    this->rx_buffer_ = RAMAllocator<uint8_t>().make_unique_array_for_overwrite(MAX_FRAME_SIZE);
    if (!this->rx_buffer_) {
      ESP_LOGW(TAG, "No memory for a frame");
      return false;
    }
  }
  this->rx_buffer_[at] = byte;
  this->rx_len_ = at + 1;

  const bool ok = improv::parse_improv_serial_byte(
      at, byte, this->rx_buffer_.get(),
      [this](improv::ImprovCommand command) -> bool { return this->parse_improv_payload_(command); },
      [this](improv::Error error) -> void {
        ESP_LOGW(TAG, "Error decoding payload");
        this->send_state_byte_(improv::TYPE_ERROR_STATE, error);
      });
  // Frame complete, valid or not: free it so the next 'I' starts a new one without waiting for the timeout
  if (at >= FRAME_HEADER_SIZE && at == FRAME_HEADER_SIZE + this->rx_buffer_[FRAME_HEADER_SIZE - 1])
    this->reset_rx_buffer_();
  return ok;
}

#ifdef IMPROV_SERIAL_WIFI
void ImprovSerialComponent::provision_(const std::string &ssid, const std::string &password, bool hidden,
                                       const network::IPAddress *manual) {
  this->connecting_ssid_ = ssid;
  this->connecting_password_ = password;

  // Sampled before start_connecting(): the old connection drops asynchronously after it.
  const bool switching = wifi_connected();
  wifi_connect(ssid, password, hidden, manual);
  this->set_state_(improv::STATE_PROVISIONING);

  this->set_timeout(WIFI_CONNECT_TIMEOUT_ID, switching ? WIFI_SWITCH_TIMEOUT_MS : WIFI_CONNECT_TIMEOUT_MS,
                    [this]() { this->on_wifi_connect_failed_(); });
}
#endif

std::vector<std::string> ImprovSerialComponent::rpc_strings_() const {
  std::vector<std::string> out;
  if (!this->rx_buffer_ || this->rx_len_ < 11)
    return out;
  const size_t end = std::min<size_t>(this->rx_len_, 11 + this->rx_buffer_[10]);
  size_t pos = 11;
  while (pos < end) {
    const size_t len = this->rx_buffer_[pos++];
    if (pos + len > end)
      break;
    out.emplace_back(reinterpret_cast<const char *>(&this->rx_buffer_[pos]), len);
    pos += len;
  }
  return out;
}

void ImprovSerialComponent::send_ack_(uint8_t code) {
  std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
  improv::RpcResponseBuilder builder(buf, static_cast<improv::Command>(code));
  this->send_response_(builder.finish(false));
}

bool ImprovSerialComponent::network_rpc_(uint8_t code) {
  const std::vector<std::string> args = this->rpc_strings_();
  auto ip_of = [](const std::string &text, network::IPAddress &out) -> bool {
    out = network::IPAddress(text);
    return out.is_set() && out.is_ip4();
  };
  auto optional_ip = [](const std::string &text, network::IPAddress &out) -> bool {
    out = network::IPAddress(text);
    return text.empty() || (out.is_set() && out.is_ip4());
  };
  switch (code) {
    case RPC_GET_NETWORK_CONFIG: {
      std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
      improv::RpcResponseBuilder builder(buf, static_cast<improv::Command>(code));
      char ip[network::IP_ADDRESS_BUFFER_SIZE];
      auto add_ip = [&builder, &ip](const network::IPAddress &address) {
        builder.add_string(address.is_set() ? address.str_to(ip) : "");
      };
      std::vector<network::NetworkInterface> order;
#ifdef USE_NETWORK_DEFAULT_ROUTE
      if (network::global_network_component != nullptr) {
        for (size_t i = 0; i < network::global_network_component->interface_count(); i++)
          order.push_back(network::global_network_component->interface_at(i));
      }
#else
#ifdef USE_ESP32
      if (network::addon_ethernet != nullptr)
        order.push_back(network::NetworkInterface::NETWORK_INTERFACE_ETHERNET);
#endif
#ifdef IMPROV_SERIAL_WIFI
      if (wifi_present())
        order.push_back(network::NetworkInterface::NETWORK_INTERFACE_WIFI);
#endif
#endif
      for (const auto interface : order) {
#ifdef USE_ESP32
        if (interface == network::NetworkInterface::NETWORK_INTERFACE_ETHERNET) {
          const auto *eth = network::addon_ethernet;
          network::ManualIP manual{};
          const bool is_static = eth != nullptr && eth->manual_ip != nullptr && eth->manual_ip(manual);
          builder.add_string("ethernet");
          builder.add_string(eth != nullptr && eth->disabled != nullptr && !eth->disabled() ? "1" : "0");
          builder.add_string(is_static ? "static" : "dhcp");
          if (is_static) {
            add_ip(manual.static_ip);
            add_ip(manual.subnet);
            add_ip(manual.gateway);
            add_ip(manual.dns1);
            add_ip(manual.dns2);
          } else {
            for (int n = 0; n < 5; n++)
              builder.add_string("");
          }
          continue;
        }
#endif
#ifdef IMPROV_SERIAL_WIFI
        if (interface == network::NetworkInterface::NETWORK_INTERFACE_WIFI && wifi_present()) {
          builder.add_string("wifi");
          builder.add_string(wifi_disabled() ? "0" : "1");
          network::IPAddress manual[5];
          const bool is_static = wifi_manual_ip(manual);
          builder.add_string(is_static ? "static" : "dhcp");
          if (is_static) {
            for (const auto &address : manual)
              add_ip(address);
          } else {
            for (int n = 0; n < 5; n++)
              builder.add_string("");
          }
        }
#endif
      }
      this->send_response_(builder.finish(false));
      return true;
    }
    case RPC_SET_NETWORK_PRIORITY: {
#ifdef USE_NETWORK_DEFAULT_ROUTE
      auto *net = network::global_network_component;
      if (net == nullptr) {
        this->set_error_(improv::ERROR_INVALID_RPC);
        return true;
      }
      for (size_t target = 0; target < args.size(); target++) {
        const auto interface = args[target] == "ethernet" ? network::NetworkInterface::NETWORK_INTERFACE_ETHERNET
                                                          : network::NetworkInterface::NETWORK_INTERFACE_WIFI;
        for (size_t guard = 0; guard < net->interface_count(); guard++) {
          size_t at = 0;
          while (at < net->interface_count() && net->interface_at(at) != interface)
            at++;
          if (at >= net->interface_count() || at <= target)
            break;
          net->move_interface(interface, -1);
        }
      }
#endif
      this->send_ack_(code);
      return true;
    }
    case RPC_SET_INTERFACE_ENABLED: {
      if (args.size() < 2) {
        this->set_error_(improv::ERROR_INVALID_RPC);
        return true;
      }
      const bool on = args[1] == "1";
#ifdef USE_ESP32
      if (args[0] == "ethernet" && network::addon_ethernet != nullptr && network::addon_ethernet->set_enabled != nullptr)
        network::addon_ethernet->set_enabled(on);
#endif
#ifdef IMPROV_SERIAL_WIFI
      if (args[0] == "wifi" && wifi_present())
        wifi_set_enabled(on);
#endif
      this->send_ack_(code);
      return true;
    }
    case RPC_SET_ETHERNET_IP: {
#ifdef USE_ESP32
      const auto *eth = network::addon_ethernet;
      if (eth != nullptr && eth->apply_manual_ip != nullptr) {
        if (args.empty()) {
          this->set_error_(improv::ERROR_INVALID_RPC);
          return true;
        }
        if (args[0] != "static") {
          eth->apply_manual_ip(nullptr);
          this->send_ack_(code);
          return true;
        }
        network::ManualIP manual{};
        if (args.size() < 4 || !ip_of(args[1], manual.static_ip) || !ip_of(args[2], manual.subnet) ||
            !ip_of(args[3], manual.gateway) || !optional_ip(args.size() > 4 ? args[4] : "", manual.dns1) ||
            !optional_ip(args.size() > 5 ? args[5] : "", manual.dns2)) {
          this->set_error_(improv::ERROR_INVALID_RPC);
          return true;
        }
        eth->apply_manual_ip(&manual);
      }
#endif
      this->send_ack_(code);
      return true;
    }
    case RPC_SET_WIFI_NETWORK: {
#ifdef IMPROV_SERIAL_WIFI
      if (args.size() < 4 || args[0].empty() || !wifi_present() || wifi_disabled()) {
        this->set_error_(args.size() < 4 || args[0].empty() ? improv::ERROR_INVALID_RPC
                                                             : improv::ERROR_UNABLE_TO_CONNECT);
        return true;
      }
      network::IPAddress manual[5];
      const bool is_static = args[3] == "static";
      if (is_static && (args.size() < 7 || !ip_of(args[4], manual[0]) || !ip_of(args[5], manual[1]) ||
                        !ip_of(args[6], manual[2]) || !optional_ip(args.size() > 7 ? args[7] : "", manual[3]) ||
                        !optional_ip(args.size() > 8 ? args[8] : "", manual[4]))) {
        this->set_error_(improv::ERROR_INVALID_RPC);
        return true;
      }
      ESP_LOGD(TAG, "Received network settings: SSID=%s", args[0].c_str());
      this->provision_(args[0], args[1], args[2] == "1", is_static ? manual : nullptr);
#else
      this->set_error_(improv::ERROR_UNABLE_TO_CONNECT);
#endif
      return true;
    }
    default:
      this->set_error_(improv::ERROR_UNKNOWN_RPC);
      return false;
  }
}

void ImprovSerialComponent::command_free_(bool request, bool answer) {
  if (request && this->command_request_ != nullptr) {
    command_allocator().deallocate(this->command_request_, this->command_request_size_);
    this->command_request_ = nullptr;
    this->command_request_size_ = 0;
    this->command_filled_ = 0;
  }
  if (answer && this->command_answer_text_ != nullptr) {
    command_allocator().deallocate(this->command_answer_text_, this->command_answer_size_);
    this->command_answer_text_ = nullptr;
    this->command_answer_size_ = 0;
    this->command_answer_length_ = 0;
  }
}

void ImprovSerialComponent::command_send_(uint8_t code, size_t offset) {
  if (this->command_answer_text_ == nullptr || offset > this->command_answer_length_) {
    this->set_error_(improv::ERROR_INVALID_RPC);
    return;
  }
  const size_t chunk = std::min<size_t>(COMMAND_CHUNK, this->command_answer_length_ - offset);
  std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
  improv::RpcResponseBuilder builder(buf, static_cast<improv::Command>(code));
  char total[12];
  const int total_len = snprintf(total, sizeof(total), "%u", static_cast<unsigned>(this->command_answer_length_));
  if (!builder.add_string(total, static_cast<size_t>(total_len)) ||
      !builder.add_string(this->command_answer_text_ + offset, chunk)) {
    this->set_error_(improv::ERROR_UNKNOWN);
    return;
  }
  this->send_response_(builder.finish(false));
  if (offset + chunk >= this->command_answer_length_)
    this->command_free_(false, true);
}

void ImprovSerialComponent::command_answer_(void *context, bool success, const char *error, const uint8_t *data,
                                            size_t length) {
  auto *self = static_cast<ImprovSerialComponent *>(context);
  self->command_running_ = false;
  self->command_free_(false, true);
  const size_t size = CommandRegistry::envelope_size(error, length);
  self->command_answer_text_ = command_allocator().allocate(size);
  if (self->command_answer_text_ == nullptr) {
    self->set_error_(improv::ERROR_UNKNOWN);
    return;
  }
  self->command_answer_size_ = size;
  self->command_answer_length_ =
      CommandRegistry::envelope(self->command_answer_text_, size, success, error, data, length);
  self->command_send_(RPC_COMMAND_RUN, 0);
}

bool ImprovSerialComponent::command_rpc_(uint8_t code) {
  const std::vector<std::string> args = this->rpc_strings_();
  switch (code) {
    case RPC_COMMAND_BEGIN: {
      if (args.size() < 2 || args[0].empty()) {
        this->set_error_(improv::ERROR_INVALID_RPC);
        return true;
      }
      const size_t total = std::strtoul(args[1].c_str(), nullptr, 10);
      if (total > COMMAND_REQUEST_MAX) {
        this->set_error_(improv::ERROR_INVALID_RPC);
        return true;
      }
      const CommandHooks *hooks = command_hooks;
      if (this->command_running_ && hooks != nullptr)
        hooks->drop(this);
      this->command_running_ = false;
      this->command_free_(true, true);
      this->command_name_size_ = args[0].size() + 1;
      const size_t size = this->command_name_size_ + total + 1;
      this->command_request_ = command_allocator().allocate(size);
      if (this->command_request_ == nullptr) {
        this->set_error_(improv::ERROR_UNKNOWN);
        return true;
      }
      this->command_request_size_ = size;
      std::memcpy(this->command_request_, args[0].c_str(), this->command_name_size_);
      this->send_ack_(code);
      return true;
    }
    case RPC_COMMAND_ARGS: {
      if (this->command_request_ == nullptr || args.empty() ||
          this->command_name_size_ + this->command_filled_ + args[0].size() + 1 > this->command_request_size_) {
        this->set_error_(improv::ERROR_INVALID_RPC);
        return true;
      }
      std::memcpy(this->command_request_ + this->command_name_size_ + this->command_filled_, args[0].data(),
                  args[0].size());
      this->command_filled_ += args[0].size();
      this->send_ack_(code);
      return true;
    }
    case RPC_COMMAND_RUN: {
      if (this->command_request_ == nullptr || this->command_running_) {
        this->set_error_(improv::ERROR_INVALID_RPC);
        return true;
      }
      const CommandHooks *hooks = command_hooks;
      this->command_running_ = true;
      if (hooks == nullptr) {
        command_answer_(this, false, "no commands", nullptr, 0);
      } else {
        this->command_request_[this->command_name_size_ + this->command_filled_] = '\0';
        hooks->call(this->command_request_, this->command_request_ + this->command_name_size_,
                    this->command_filled_, &ImprovSerialComponent::command_answer_, this);
      }
      this->command_free_(true, false);
      return true;
    }
    case RPC_COMMAND_READ: {
      this->command_send_(code, args.empty() ? 0 : std::strtoul(args[0].c_str(), nullptr, 10));
      return true;
    }
    default:
      return false;
  }
}

#ifdef IMPROV_SERIAL_IDENTITY_NAMESPACE
bool ImprovSerialComponent::identity_rpc_(uint8_t code) {
  const std::vector<std::string> args = this->rpc_strings_();
  auto stored = [](const char *key) {
    std::string value;
    identity_read_(key, value);
    return value;
  };
  switch (code) {
    case RPC_GET_IDENTITY: {
      std::string name = stored("name");
      if (name.empty())
        name = App.get_name().str();
      std::string friendly_name = stored("friendly_name");
      if (friendly_name.empty())
        friendly_name = App.get_friendly_name().str();
      std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
      improv::RpcResponseBuilder builder(buf, static_cast<improv::Command>(code));
      if (!builder.add_string(name.c_str(), name.size()) ||
          !builder.add_string(friendly_name.c_str(), friendly_name.size())) {
        this->set_error_(improv::ERROR_UNKNOWN);
        return true;
      }
      this->send_response_(builder.finish(false));
      return true;
    }
    case RPC_SET_IDENTITY: {
      if (args.size() < 2 || args[0].size() > IDENTITY_NAME_MAX ||
          args[1].size() > IDENTITY_FRIENDLY_NAME_MAX ||
          !identity_write_("name", args[0]) ||
          !identity_write_("friendly_name", args[1])) {
        this->set_error_(improv::ERROR_INVALID_RPC);
        return true;
      }
      this->send_ack_(code);
      return true;
    }
    case RPC_GET_PUBLISH: {
      const EntityPublishHooks *publish = entity_publish_hooks;
      const uint16_t count = publish != nullptr ? publish->count() : 0;
      const unsigned long index = args.empty() ? 0 : std::strtoul(args[0].c_str(), nullptr, 10);
      std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
      improv::RpcResponseBuilder builder(buf, static_cast<improv::Command>(code));
      char total[8];
      const int total_len = snprintf(total, sizeof(total), "%u", static_cast<unsigned>(count));
      bool ok = builder.add_string(total, static_cast<size_t>(total_len));
      if (ok && index < count) {
        static const char *const WAYS[] = {"both", "mqtt", "api", "none"};
        const char *kind = "";
        const EntityBase *entity = publish->at(static_cast<uint16_t>(index), &kind);
        std::array<char, ENTITY_NAME_BUF_SIZE> name_buf;
        const StringRef name = entity->get_name_to(name_buf);
        const char *way = WAYS[publish->off(entity) & (ENTITY_API_OFF | ENTITY_MQTT_OFF)];
        ok = builder.add_string(name.c_str(), name.size()) && builder.add_string(kind, std::strlen(kind)) &&
             builder.add_string(way, std::strlen(way));
      }
      if (!ok) {
        this->set_error_(improv::ERROR_UNKNOWN);
        return true;
      }
      this->send_response_(builder.finish(false));
      return true;
    }
    case RPC_SET_PUBLISH: {
      const std::string way_text = args.size() >= 2 ? args[1] : "";
      const int off = way_text == "both" ? 0 : way_text == "api" ? ENTITY_MQTT_OFF
                      : way_text == "mqtt"       ? ENTITY_API_OFF
                                                 : -1;
      const EntityPublishHooks *publish = entity_publish_hooks;
      if (off < 0 || publish == nullptr) {
        this->set_error_(improv::ERROR_INVALID_RPC);
        return true;
      }
      const uint16_t count = publish->count();
      if (args[0] == "all") {
        for (uint16_t i = 0; i < count; i++) {
          EntityBase *entity = publish->at(i, nullptr);
          publish->set_off(entity, static_cast<uint8_t>(off) | (publish->off(entity) & ENTITY_WEB_OFF), false);
        }
        publish->save();
      } else {
        char *end = nullptr;
        const unsigned long index = std::strtoul(args[0].c_str(), &end, 10);
        if (end == args[0].c_str() || *end != '\0' || index >= count) {
          this->set_error_(improv::ERROR_INVALID_RPC);
          return true;
        }
        EntityBase *entity = publish->at(static_cast<uint16_t>(index), nullptr);
        publish->set_off(entity, static_cast<uint8_t>(off) | (publish->off(entity) & ENTITY_WEB_OFF), true);
      }
      this->send_ack_(code);
      return true;
    }
    case RPC_GET_AP: {
      const std::string enable = stored("ap_enable") == "off" ? "off" : "on";
      const std::string name = stored("ap_name");
      const std::string popup = stored("ap_popup") == "off" ? "off" : "on";
      const bool password_set = !stored("ap_pw").empty();
      std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
      improv::RpcResponseBuilder builder(buf, static_cast<improv::Command>(code));
      if (!builder.add_string(enable.c_str(), enable.size()) ||
          !builder.add_string(name.c_str(), name.size()) ||
          !builder.add_string(popup.c_str(), popup.size()) ||
          !builder.add_string(password_set ? "1" : "0", 1)) {
        this->set_error_(improv::ERROR_UNKNOWN);
        return true;
      }
      this->send_response_(builder.finish(false));
      return true;
    }
    case RPC_SET_AP: {
      if (args.size() < 4 || (args[0] != "on" && args[0] != "off") ||
          args[1].size() > IDENTITY_AP_NAME_MAX || args[2].size() > IDENTITY_SECRET_MAX ||
          (!args[2].empty() && args[2].size() < IDENTITY_AP_PASSWORD_MIN) ||
          (args[3] != "on" && args[3] != "off") ||
          !identity_write_("ap_enable", args[0]) ||
          !identity_write_("ap_name", args[1]) ||
          (!args[2].empty() && !identity_write_("ap_pw", args[2])) ||
          !identity_write_("ap_popup", args[3])) {
        this->set_error_(improv::ERROR_INVALID_RPC);
        return true;
      }
      this->send_ack_(code);
      return true;
    }
    case RPC_GET_SYSTEM: {
      const esp_partition_t *running = esp_ota_get_running_partition();
      const esp_partition_t *boot = esp32::system_info::has_otadata() ? esp_ota_get_boot_partition() : running;
      char usage[48];
      esp32::nvs_browse::usage_text(usage, sizeof(usage));
#ifdef USE_ESP32_NVS_GUARD
      const char *guard = esp32::nvs_guard::result_name(esp32::nvs_guard::state().result);
#else
      const char *guard = "";
#endif
      const esp_app_desc_t *app = esp_app_get_description();
      char uptime[12];
      snprintf(uptime, sizeof(uptime), "%" PRIu32, millis() / 1000);
      char compiled[32];
      snprintf(compiled, sizeof(compiled), "%s %s", app->date, app->time);
      std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
      improv::RpcResponseBuilder builder(buf, static_cast<improv::Command>(code));
      if (!builder.add_string(running != nullptr ? running->label : "") ||
          !builder.add_string(boot != nullptr ? boot->label : "") || !builder.add_string(app->version) ||
          !builder.add_string(usage) || !builder.add_string(guard) || !builder.add_string(uptime) ||
          !builder.add_string(compiled)) {
        this->set_error_(improv::ERROR_UNKNOWN);
        return true;
      }
      this->send_response_(builder.finish(false));
      return true;
    }
    case RPC_NVS_LIST: {
      const std::string name = args.empty() ? std::string() : args[0];
      const size_t start = args.size() > 1 ? strtoul(args[1].c_str(), nullptr, 10) : 0;
      std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
      improv::RpcResponseBuilder builder(buf, static_cast<improv::Command>(code));
      char line[NVS_KEY_NAME_MAX_SIZE + 8 + 48];
      size_t total = 0;
      bool full = false;
      if (name.empty()) {
        esp32::nvs_browse::Namespace found[esp32::nvs_browse::MAX_NAMESPACES];
        total = esp32::nvs_browse::namespaces(found, esp32::nvs_browse::MAX_NAMESPACES);
        snprintf(line, sizeof(line), "%u", static_cast<unsigned>(total));
        full = !builder.add_string(line);
        for (size_t i = start; i < total && !full; i++) {
          snprintf(line, sizeof(line), "%s\t%u", found[i].name, static_cast<unsigned>(found[i].count));
          full = !builder.add_string(line);
        }
      } else {
        total = esp32::nvs_browse::entries(name.c_str(), 0, 0, [](const char *, const char *, const char *) {});
        snprintf(line, sizeof(line), "%u", static_cast<unsigned>(total));
        full = !builder.add_string(line);
        esp32::nvs_browse::entries(name.c_str(), start, NVS_LIST_SCAN_MAX,
                                   [&](const char *key, const char *type, const char *value) {
                                     if (full)
                                       return;
                                     snprintf(line, sizeof(line), "%s\t%s\t%s", key, type, value);
                                     full = !builder.add_string(line);
                                   });
      }
      this->send_response_(builder.finish(false));
      return true;
    }
    case RPC_NVS_ERASE: {
      if (args.empty() || args[0].empty() || args[0].size() >= NVS_NS_NAME_MAX_SIZE ||
          !esp32::nvs_browse::erase(args[0].c_str(), args.size() > 1 ? args[1].c_str() : "")) {
        this->set_error_(improv::ERROR_INVALID_RPC);
        return true;
      }
      this->send_ack_(code);
      return true;
    }
    case RPC_NVS_REQUEST: {
#ifdef USE_ESP32_NVS_GUARD
      esp32::nvs_guard::Policy policy;
      if (args.empty() || !esp32::nvs_guard::parse_policy(args[0].c_str(), &policy) ||
          !esp32::nvs_guard::request(policy)) {
        this->set_error_(improv::ERROR_INVALID_RPC);
        return true;
      }
      this->send_ack_(code);
#else
      this->set_error_(improv::ERROR_UNKNOWN_RPC);
#endif
      return true;
    }
    case RPC_NVS_RESET: {
#ifdef USE_ESP32_NVS_GUARD
      uint16_t restored = 0;
      if (!esp32::nvs_guard::reset(args.empty() || args[0] != "0", &restored)) {
        this->set_error_(improv::ERROR_UNKNOWN);
        return true;
      }
      this->send_ack_(code);
      this->defer([]() { App.safe_reboot(); });
#else
      this->set_error_(improv::ERROR_UNKNOWN_RPC);
#endif
      return true;
    }
    default:
      this->set_error_(improv::ERROR_UNKNOWN_RPC);
      return false;
  }
}
#endif

bool ImprovSerialComponent::parse_improv_payload_(improv::ImprovCommand &command) {
  const auto code = static_cast<uint8_t>(command.command);
  if (code >= RPC_COMMAND_BEGIN && code <= RPC_COMMAND_READ && command.command != improv::BAD_CHECKSUM)
    return this->command_rpc_(code);
#if defined(USE_ESP32) && !defined(USE_IMPROV_SERIAL_UART)
  if (code == RPC_SERIAL_SPEED && command.command != improv::BAD_CHECKSUM) {
    const std::vector<std::string> args = this->rpc_strings_();
    const uint32_t baud = args.empty() ? 0 : std::strtoul(args[0].c_str(), nullptr, 10);
    if (baud < 9600 || baud > 5000000 ||
        (logger::global_logger->get_uart() != logger::UART_SELECTION_UART0 &&
         logger::global_logger->get_uart() != logger::UART_SELECTION_UART1)) {
      this->set_error_(improv::ERROR_INVALID_RPC);
      return true;
    }
    this->send_ack_(code);
    uart_wait_tx_done(logger::global_logger->get_uart_num(), pdMS_TO_TICKS(100));
    uart_set_baudrate(logger::global_logger->get_uart_num(), baud);
    return true;
  }
#endif
#ifdef IMPROV_SERIAL_IDENTITY_NAMESPACE
  if (code >= RPC_GET_IDENTITY && command.command != improv::BAD_CHECKSUM)
    return this->identity_rpc_(code);
#endif
  if (code >= RPC_GET_NETWORK_CONFIG && command.command != improv::BAD_CHECKSUM)
    return this->network_rpc_(code);
  switch (command.command) {
    case improv::WIFI_SETTINGS: {
#ifdef IMPROV_SERIAL_WIFI
      if (!wifi_present() || wifi_disabled()) {
        // Wi-Fi is disabled, so we can't provision. Respond immediately
        // instead of letting the client wait out its provisioning timeout.
        ESP_LOGW(TAG, "Wi-Fi is disabled; cannot provision");
        this->send_state_byte_(improv::TYPE_ERROR_STATE, improv::ERROR_UNABLE_TO_CONNECT);
        return true;
      }
      ESP_LOGD(TAG, "Received settings: SSID=%s, password=" LOG_SECRET("%s"), command.ssid.c_str(),
               command.password.c_str());
      this->provision_(command.ssid, command.password, false, nullptr);
#else
      // No Wi-Fi support compiled in; there is nothing to provision.
      ESP_LOGW(TAG, "Wi-Fi not supported; cannot provision");
      this->send_state_byte_(improv::TYPE_ERROR_STATE, improv::ERROR_UNABLE_TO_CONNECT);
#endif
      return true;
    }
    case improv::GET_CURRENT_STATE: {
      // This state machine tracks Wi-Fi provisioning only. When Wi-Fi is disabled or not
      // compiled in, provisioning is unavailable -> report STOPPED so the client doesn't
      // offer a Wi-Fi form. General connectivity (e.g. Ethernet) is reported separately
      // via GET_NETWORK_STATE.
#ifdef IMPROV_SERIAL_WIFI
      if (!wifi_present() || wifi_disabled()) {
        // Reported transiently without disturbing our internal provisioning state machine,
        // so a later `wifi.enable` still reports the correct state.
        this->send_state_byte_(improv::TYPE_CURRENT_STATE, improv::STATE_STOPPED);
        return true;
      }
      if (this->send_state_() && this->state_ == improv::STATE_PROVISIONED) {
        this->send_settings_response_(improv::GET_CURRENT_STATE);
      }
#else
      this->send_state_byte_(improv::TYPE_CURRENT_STATE, improv::STATE_STOPPED);
#endif
      return true;
    }
    case improv::GET_DEVICE_INFO: {
      this->send_version_info_();
      return true;
    }
    case improv::GET_WIFI_NETWORKS: {
      // Declared out here because the terminating empty response is sent with or without Wi-Fi
      std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
#ifdef IMPROV_SERIAL_WIFI
      if (wifi_present()) {
        struct ScanContext {
          ImprovSerialComponent *self;
          std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> *buf;
          bool failed;
        } context{this, &buf, false};
        wifi_scan_results(
            [](void *raw, const char *ssid, size_t length, int8_t rssi, bool with_auth) {
              auto *ctx = static_cast<ScanContext *>(raw);
              if (ctx->failed)
                return;
              char rssi_buf[5];
              char *rssi_end = int8_to_str(rssi_buf, rssi);
              *rssi_end = '\0';
              improv::RpcResponseBuilder builder(*ctx->buf, improv::GET_WIFI_NETWORKS);
              builder.add_string(ssid, length);
              builder.add_string(rssi_buf, rssi_end - rssi_buf);
              // YESNO points to flash on ESP8266
              char auth[4];
              ESPHOME_strncpy_P(auth, YESNO(with_auth), sizeof(auth));
              builder.add_string(auth, strlen(auth));
              // The request was valid, but don't send more entries or mark a partial list complete.
              ctx->failed = !ctx->self->send_response_(builder.finish(false));
            },
            &context);
        if (context.failed)
          return true;
      }
#endif
      // Send empty response to signify the end of the list.
      improv::RpcResponseBuilder builder(buf, improv::GET_WIFI_NETWORKS);
      this->send_response_(builder.finish(false));
      return true;
    }
    case improv::GET_NETWORK_STATE: {
      // Reports general device connectivity and which network interfaces are present, decoupled
      // from the Wi-Fi-only provisioning state machine. data[0] is a decimal flags byte;
      // when online, the reachable device URL(s) follow.
      uint8_t flags = 0;
      if (network::is_connected())
        flags |= improv::NETWORK_IS_ONLINE;
#ifdef IMPROV_SERIAL_WIFI
      if (wifi_present())
        flags |= improv::NETWORK_SUPPORTS_WIFI;
#endif
#ifdef USE_ESP32
      if (network::addon_ethernet != nullptr)
        flags |= improv::NETWORK_SUPPORTS_ETHERNET;
#elif defined(USE_ETHERNET)
      flags |= improv::NETWORK_SUPPORTS_ETHERNET;
#endif
#ifdef USE_OPENTHREAD
      flags |= improv::NETWORK_SUPPORTS_THREAD;
#endif
#ifdef USE_MODEM
      flags |= improv::NETWORK_SUPPORTS_MODEM;
#endif
      std::array<uint8_t, improv::RPC_RESPONSE_MAX_SIZE> buf;
      improv::RpcResponseBuilder builder(buf, improv::GET_NETWORK_STATE);
      // Every flag bit fits int8_t's positive range, so int8_to_str renders the byte
      static_assert(improv::NETWORK_SUPPORTS_MODEM <= 0x7F, "network flags no longer fit int8_to_str");
      char flags_buf[4];  // uint8_t: max "255" + null
      char *flags_end = int8_to_str(flags_buf, static_cast<int8_t>(flags));
      builder.add_string(flags_buf, flags_end - flags_buf);
#if defined(USE_WEBSERVER) || defined(USE_PACKAGE_MANAGER)
      // Not tied to one interface, so follow the configured priority the way
      // network::get_ip_addresses() does: a wifi-first network priority list leads with Wi-Fi.
      if (flags & improv::NETWORK_IS_ONLINE) {
#if defined(USE_NETWORK_PRIMARY_INTERFACE_WIFI) && defined(IMPROV_SERIAL_WIFI)
        this->add_webserver_urls_(builder, /*wifi_first=*/true);
#else
        this->add_webserver_urls_(builder, /*wifi_first=*/false);
#endif
      }
#endif
      this->send_response_(builder.finish(false));
      return true;
    }
    default: {
      ESP_LOGW(TAG, "Unknown payload");
      this->send_state_byte_(improv::TYPE_ERROR_STATE, improv::ERROR_UNKNOWN_RPC);
      return false;
    }
  }
}

bool ImprovSerialComponent::set_state_(improv::State state) {
  this->state_ = state;
  return this->send_state_();
}

bool ImprovSerialComponent::send_state_byte_(improv::ImprovSerialType type, uint8_t value) {
  uint8_t frame[FRAME_HEADER_SIZE + 3];
  const uint8_t checksum = write_header(frame, type, 1) + value;
  frame[FRAME_HEADER_SIZE] = value;
  frame[FRAME_HEADER_SIZE + 1] = checksum;
  frame[FRAME_HEADER_SIZE + 2] = '\n';
  return this->write_(frame);
}

bool ImprovSerialComponent::send_response_(std::span<const uint8_t> response) {
  // The serial frame length field is a single byte
  if (response.size() > MAX_SERIAL_RESPONSE) {
    ESP_LOGE(TAG, "Response too long");
    // Fail fast instead of leaving the client to wait out its timeout
    this->send_state_byte_(improv::TYPE_ERROR_STATE, improv::ERROR_UNKNOWN);
    return false;
  }
  uint8_t header[FRAME_HEADER_SIZE];
  const uint8_t footer[2] = {
      sum_bytes(response.data(), response.size(), write_header(header, improv::TYPE_RPC_RESPONSE, response.size())),
      '\n'};
  return this->write_(header) && this->write_(response) && this->write_(footer);
}

#ifdef IMPROV_SERIAL_WIFI
void ImprovSerialComponent::on_wifi_connect_failed_() {
  std::string().swap(this->connecting_ssid_);
  std::string().swap(this->connecting_password_);
  this->state_ = improv::STATE_AUTHORIZED;
  if (this->send_state_byte_(improv::TYPE_ERROR_STATE, improv::ERROR_UNABLE_TO_CONNECT))
    this->send_state_();
  ESP_LOGW(TAG, "Unable to connect to Wi-Fi network");
  if (wifi_present())
    wifi_clear();
}
#endif

ImprovSerialComponent *global_improv_serial_component =  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
    nullptr;                                             // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::improv_serial

#endif
