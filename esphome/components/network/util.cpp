#include "util.h"
#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <utility>
#ifdef USE_NETWORK
#if defined(USE_ESP32) && defined(USE_NETWORK_DEFAULT_ROUTE)
#include "network_component.h"
#endif
#ifdef USE_NETWORK_NAME_NVS
#include <cstring>
#include <nvs.h>
#include <nvs_flash.h>
#endif

namespace esphome::network {

#ifdef USE_ESP32
const AddOnInterface *addon_ethernet = nullptr;
const AddOnInterface *addon_wifi = nullptr;
const WifiAddOn *wifi_addon = nullptr;
const AddOnInterface *addon_usb_ethernet = nullptr;
const AddOnInterface *addon_usb_wifi = nullptr;
const AddOnInterface *addon_spi_ethernet = nullptr;
#endif

#if defined(USE_ESP32) && USE_NETWORK_IPV6
ESPHOME_LOG_TAG(TAG, "network");

void fill_ip6_addresses(esp_netif_t *netif, IPAddresses &addresses) {
  esp_ip6_addr_t ip6s[CONFIG_LWIP_IPV6_NUM_ADDRESSES];
  size_t count = esp_netif_get_all_ip6(netif, ip6s);
  // Slot 0 holds the IPv4 address; without IPv4 the first IPv6 address takes it, so it reads as the primary one
  constexpr size_t first = USE_NETWORK_IPV4 ? 1 : 0;
  if constexpr (first == 0) {
    // Lead with a routable address; the link-local one comes first from esp-netif and is useless off-link
    for (size_t i = 1; i < count; i++) {
      if (esp_netif_ip6_get_addr_type(&ip6s[0]) != ESP_IP6_ADDR_IS_LINK_LOCAL)
        break;
      std::swap(ip6s[0], ip6s[i]);
    }
  }
  if (count > addresses.size() - first) {
    // Warn once per interface
    static esp_netif_t *warned[3]{};
    for (auto &slot : warned) {
      if (slot == netif) {
        break;
      }
      if (slot == nullptr) {
        slot = netif;
        ESP_LOGW(TAG, "%s has %zu IPv6 addresses, only %zu are reported", esp_netif_get_desc(netif), count,
                 addresses.size() - first);
        break;
      }
    }
    count = addresses.size() - first;
  }
  for (size_t i = 0; i < count; i++) {
    addresses[i + first] = IPAddress(&ip6s[i]);
  }
}
#endif

// The order of the components is important: WiFi should come after any possible main interfaces (it may be used as
// an AP that uses a previous interface for NAT).

bool is_disabled() {
  // The network is disabled only when every configured interface with a
  // disable() lifecycle is disabled; one enabled interface means traffic can flow.
  bool disabled = false;
#ifdef USE_MODEM
  if (modem::global_modem_component != nullptr) {
    if (!modem::global_modem_component->is_disabled())
      return false;
    disabled = true;
  }
#endif

#if defined(USE_WIFI) && !defined(USE_ESP32)
  if (wifi::global_wifi_component != nullptr) {
    if (!wifi::global_wifi_component->is_disabled())
      return false;
    disabled = true;
  }
#endif
#ifdef USE_ESP32
  if (addon_wifi != nullptr && addon_wifi->disabled != nullptr) {
    if (!addon_wifi->disabled())
      return false;
    disabled = true;
  }
#endif

#if defined(USE_ETHERNET) && !defined(USE_ESP32)
  if (ethernet::global_eth_component != nullptr) {
    if (!ethernet::global_eth_component->is_disabled())
      return false;
    disabled = true;
  }
#endif
#ifdef USE_ESP32
  if (addon_ethernet != nullptr && addon_ethernet->disabled != nullptr) {
    if (!addon_ethernet->disabled())
      return false;
    disabled = true;
  }
#endif
  return disabled;
}

static const char *configured_use_address() {
#ifdef USE_ESP32
#ifdef USE_NETWORK_PRIMARY_INTERFACE_WIFI
  if (addon_wifi != nullptr && addon_wifi->use_address != nullptr)
    return addon_wifi->use_address();
#endif
  if (addon_ethernet != nullptr && addon_ethernet->use_address != nullptr)
    return addon_ethernet->use_address();
  if (addon_wifi != nullptr && addon_wifi->use_address != nullptr)
    return addon_wifi->use_address();
#endif
#if defined(USE_NETWORK_PRIMARY_INTERFACE_WIFI) && defined(USE_WIFI) && !defined(USE_ESP32)
  return wifi::global_wifi_component->get_use_address();
#else
#if defined(USE_ETHERNET) && !defined(USE_ESP32)
  return ethernet::global_eth_component->get_use_address();
#elif defined(USE_MODEM)
  return modem::global_modem_component->get_use_address();
#elif defined(USE_WIFI) && !defined(USE_ESP32)
  return wifi::global_wifi_component->get_use_address();
#elif defined(USE_OPENTHREAD)
  return openthread::global_openthread_component->get_use_address();
#else
  return nullptr;
#endif
#endif
}

const char *get_use_address_to(std::span<char, USE_ADDRESS_BUFFER_SIZE> buf) {
  // Global component pointers are guaranteed to be set by component constructors when USE_* is defined.
  // A wifi-first network: priority: list sets USE_NETWORK_PRIMARY_INTERFACE_WIFI to lift
  // wifi ahead of the fixed ethernet-first order below; an ethernet-first list already
  // matches that order, so no define exists for it.
  const char *addr = configured_use_address();
  if (addr != nullptr && addr[0] != '\0')
    return addr;
  // No explicit use_address configured: the address is the runtime device name
  // (which includes the MAC suffix when name_add_mac_suffix is enabled) plus ".local"
  const StringRef name = device_name();
  make_name_with_suffix_to(buf.data(), buf.size(), name.c_str(), name.size(), '.', "local", 5);
  return buf.data();
}

network::IPAddresses get_ip_addresses() {
#if defined(USE_ESP32) && defined(USE_NETWORK_DEFAULT_ROUTE)
  // The interface holding the default route, as the runtime priority order chose it
  if (global_network_component != nullptr) {
    switch (global_network_component->get_active_interface()) {
      case NetworkInterface::NETWORK_INTERFACE_ETHERNET:
        if (addon_ethernet != nullptr)
          return addon_ethernet->addresses();
        break;
      case NetworkInterface::NETWORK_INTERFACE_WIFI:
        if (addon_wifi != nullptr)
          return addon_wifi->addresses();
        break;
      case NetworkInterface::NETWORK_INTERFACE_USB_ETHERNET:
        if (addon_usb_ethernet != nullptr)
          return addon_usb_ethernet->addresses();
        break;
      case NetworkInterface::NETWORK_INTERFACE_USB_WIFI:
        if (addon_usb_wifi != nullptr)
          return addon_usb_wifi->addresses();
        break;
      case NetworkInterface::NETWORK_INTERFACE_SPI_ETHERNET:
        if (addon_spi_ethernet != nullptr)
          return addon_spi_ethernet->addresses();
        break;
      default:
        break;
    }
  }
#endif
  // With a wifi-first network: priority: list, prefer wifi while it has a valid IP;
  // otherwise fall through to the fixed ethernet-first order below.
#if defined(USE_NETWORK_PRIMARY_INTERFACE_WIFI) && defined(USE_ESP32)
  if (addon_wifi != nullptr) {
    auto ips = addon_wifi->addresses();
    for (const auto &ip : ips) {
      if (ip.is_set())
        return ips;
    }
  }
#elif defined(USE_NETWORK_PRIMARY_INTERFACE_WIFI) && defined(USE_WIFI)
  if (wifi::global_wifi_component != nullptr) {
    auto ips = wifi::global_wifi_component->get_ip_addresses();
    for (const auto &ip : ips) {
      if (ip.is_set())
        return ips;
    }
  }
#endif

#ifdef USE_ESP32
  if (addon_ethernet != nullptr)
    return addon_ethernet->addresses();
#elif defined(USE_ETHERNET)
  if (ethernet::global_eth_component != nullptr)
    return ethernet::global_eth_component->get_ip_addresses();
#endif

#ifdef USE_MODEM
  if (modem::global_modem_component != nullptr)
    return modem::global_modem_component->get_ip_addresses();
#endif

#ifdef USE_ESP32
  if (addon_wifi != nullptr)
    return addon_wifi->addresses();
#elif defined(USE_WIFI)
  if (wifi::global_wifi_component != nullptr)
    return wifi::global_wifi_component->get_ip_addresses();
#endif
#ifdef USE_OPENTHREAD
  if (openthread::global_openthread_component != nullptr)
    return openthread::global_openthread_component->get_ip_addresses();
#endif
  return {};
}

#ifdef USE_NETWORK_NAME_NVS
namespace {
struct NvsNames {
  char name[32 + sizeof(NETWORK_NAME_NVS_SUFFIX)]{};
  char friendly[64 + sizeof(NETWORK_FRIENDLY_NAME_NVS_SUFFIX)]{};
  size_t name_len{0};
  size_t friendly_len{0};

  NvsNames() {
    if (nvs_flash_init() != ESP_OK)
      return;
    nvs_handle_t handle;
    if (nvs_open(NETWORK_NAME_NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK)
      return;
    size_t len = 32;
    if (nvs_get_str(handle, NETWORK_NAME_NVS_KEY, this->name, &len) == ESP_OK && len > 1 && this->name[0] != '-') {
      bool valid = true;
      for (const char *c = this->name; *c != '\0' && valid; c++)
        valid = (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-';
      if (valid) {
        std::strcat(this->name, NETWORK_NAME_NVS_SUFFIX);
        this->name_len = std::strlen(this->name);
      }
    }
    len = 64;
    if (nvs_get_str(handle, NETWORK_FRIENDLY_NAME_NVS_KEY, this->friendly, &len) == ESP_OK && len > 1) {
      std::strcat(this->friendly, NETWORK_FRIENDLY_NAME_NVS_SUFFIX);
      this->friendly_len = std::strlen(this->friendly);
    }
    nvs_close(handle);
  }
};

const NvsNames &nvs_names() {
  static const NvsNames NAMES;
  return NAMES;
}
}

bool identity_string(const char *key, char *out, size_t len) {
  if (len == 0)
    return false;
  out[0] = '\0';
  if (nvs_flash_init() != ESP_OK)
    return false;
  nvs_handle_t handle;
  if (nvs_open(NETWORK_NAME_NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK)
    return false;
  const bool found = nvs_get_str(handle, key, out, &len) == ESP_OK && len > 1;
  nvs_close(handle);
  if (!found)
    out[0] = '\0';
  return found;
}
#endif

StringRef device_name() {
#ifdef USE_NETWORK_NAME_NVS
  const NvsNames &names = nvs_names();
  if (names.name_len > 0)
    return StringRef(names.name, names.name_len);
#endif
  return App.get_name();
}

StringRef device_friendly_name() {
#ifdef USE_NETWORK_NAME_NVS
  const NvsNames &names = nvs_names();
  if (names.friendly_len > 0)
    return StringRef(names.friendly, names.friendly_len);
#endif
  return App.get_friendly_name();
}

}  // namespace esphome::network
#endif
