#pragma once
#include "esphome/core/defines.h"
#ifdef USE_NETWORK
#include <span>
#include <string>
#include "esphome/core/helpers.h"
#include "esphome/core/string_ref.h"
#include "ip_address.h"

#if defined(USE_ETHERNET) && !defined(USE_ESP32)
#include "esphome/components/ethernet/ethernet_component.h"
#endif
#ifdef USE_MODEM
#include "esphome/components/modem/modem_component.h"
#endif
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif
#ifdef USE_OPENTHREAD
#include "esphome/components/openthread/openthread.h"
#endif
#ifdef USE_ESP32
#include "esp_netif.h"
#endif

namespace esphome::network {

#ifdef USE_ESP32
struct ManualIP {
  IPAddress static_ip;
  IPAddress gateway;
  IPAddress subnet;
  IPAddress dns1;
  IPAddress dns2;
};
struct AddOnInterface {
  bool (*connected)();
  bool (*link_up)();
  esp_netif_t *(*netif)();
  IPAddresses (*addresses)();
  bool (*disabled)();
  const char *(*use_address)();
  void (*set_enabled)(bool enabled);
  bool (*manual_ip)(ManualIP &out);
  void (*apply_manual_ip)(const ManualIP *manual_ip);
  bool (*link_info)(uint16_t &mbps, bool &full_duplex);
  const char *(*connected_ssid)();
  void (*hold)(bool held);
};
static constexpr size_t WIFI_SSID_SIZE = 33;
static constexpr size_t WIFI_PASSWORD_SIZE = 65;
struct WifiNetwork {
  char ssid[WIFI_SSID_SIZE];
  char password[WIFI_PASSWORD_SIZE];
  bool hidden;
  bool eap;
  bool manual;
  ManualIP manual_ip;
};
struct WifiAddOn {
  bool (*ready)();
  bool (*has_sta)();
  void (*start_scanning)();
  bool (*connected_to)(const char *ssid);
  void (*connect)(const char *ssid, const char *password, bool hidden, const ManualIP *manual);
  void (*save)(const char *ssid, const char *password);
  void (*clear)();
  void (*scan_results)(void (*entry)(void *context, const char *ssid, size_t length, int8_t rssi, bool auth),
                       void *context);
  IPAddress (*ap_address)();
  int8_t (*rssi)();
  const char *(*ssid)(char *buffer);
  int32_t (*channel)();
  size_t (*saved_count)();
  bool (*saved_at)(size_t index, WifiNetwork &out);
  bool (*saved_put)(int index, const WifiNetwork &network);
  bool (*saved_forget)(size_t index);
  bool (*saved_move)(size_t index, int delta);
  bool (*browse_scan)();
  bool (*browse_scanning)();
  void (*scan_each)(void (*entry)(void *context, const char *ssid, size_t length, int8_t rssi, uint8_t channel,
                                  bool auth),
                    void *context);
  uint8_t (*connect_attempts)();
};
extern const AddOnInterface *addon_ethernet;
extern const AddOnInterface *addon_wifi;
extern const WifiAddOn *wifi_addon;
extern const AddOnInterface *addon_usb_ethernet;
extern const AddOnInterface *addon_usb_wifi;
extern const AddOnInterface *addon_spi_ethernet;
#endif

#if defined(USE_ESP32) && USE_NETWORK_IPV6
/// Copies the IPv6 addresses of an esp_netif into `addresses[1..]`, warning once when some do not fit.
void fill_ip6_addresses(esp_netif_t *netif, IPAddresses &addresses);
#endif

// The order of the components is important: WiFi should come after any possible main interfaces (it may be used as
// an AP that uses a previous interface for NAT).

/// Return whether the node is connected to the network (through wifi, eth, ...)
ESPHOME_ALWAYS_INLINE inline bool is_connected() {
  // With a single interface enabled the checks below collapse to `if (x) return true; return false;`, which
  // clang-tidy wants folded into one return. Keep the per-interface form so every enabled interface is checked.
  // NOLINTBEGIN(readability-simplify-boolean-expr)
#if defined(USE_ETHERNET) && !defined(USE_ESP32)
  if (ethernet::global_eth_component != nullptr && ethernet::global_eth_component->is_connected())
    return true;
#endif

#ifdef USE_MODEM
  if (modem::global_modem_component != nullptr && modem::global_modem_component->is_connected())
    return true;
#endif

#if defined(USE_WIFI) && !defined(USE_ESP32)
  if (wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected())
    return true;
#endif

#ifdef USE_ESP32
  if (addon_ethernet != nullptr && addon_ethernet->connected())
    return true;
  if (addon_wifi != nullptr && addon_wifi->connected())
    return true;
  if (addon_usb_ethernet != nullptr && addon_usb_ethernet->connected())
    return true;
  if (addon_usb_wifi != nullptr && addon_usb_wifi->connected())
    return true;
  if (addon_spi_ethernet != nullptr && addon_spi_ethernet->connected())
    return true;
#endif

#if defined(USE_OPENTHREAD) && !defined(USE_OPENTHREAD_BORDER_ROUTER)
  // A border router is reached over its Wi-Fi backbone, so the Thread link alone does not count
  if (openthread::global_openthread_component != nullptr && openthread::global_openthread_component->is_connected())
    return true;
#endif

#ifdef USE_HOST
  return true;  // Assume it's connected
#endif
  return false;
  // NOLINTEND(readability-simplify-boolean-expr)
}

/// Return whether the network is disabled: every configured interface with a
/// disable() lifecycle (modem, wifi, ethernet) is disabled.
bool is_disabled();
/// Buffer size for get_use_address_to(): 63-char DNS label + ".local" + null terminator
static constexpr size_t USE_ADDRESS_BUFFER_SIZE = 70;
/// Get the active network address for logging. Returns the explicitly configured
/// use_address when one was set (from the highest-priority interface when
/// network: priority: is configured), otherwise formats "<name>.local" from the runtime
/// device name into buf (so it includes the MAC suffix from name_add_mac_suffix).
const char *get_use_address_to(std::span<char, USE_ADDRESS_BUFFER_SIZE> buf);
IPAddresses get_ip_addresses();
StringRef device_name();
StringRef device_friendly_name();
#ifdef USE_NETWORK_NAME_NVS
bool identity_string(const char *key, char *out, size_t len);
#endif

}  // namespace esphome::network
#endif
