#include "network_component.h"

#include "esphome/core/defines.h"
#if defined(USE_NETWORK) && defined(USE_ESP32)
#include "esphome/core/log.h"
#include "esp_err.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "lwip/opt.h"

#ifdef USE_NETWORK_DEFAULT_ROUTE
#include <algorithm>
#include "util.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include <cstring>
#include "esp_netif_net_stack.h"
#include "lwip/dns.h"
#include "lwip/ip_addr.h"
#include "lwip/netif.h"
#endif
#ifdef USE_NETWORK_INTERFACE_EVENTS
#include "util.h"
#endif

namespace esphome::network {

ESPHOME_LOG_TAG(TAG, "network");

NetworkComponent *global_network_component = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

NetworkComponent::NetworkComponent() { global_network_component = this; }

#ifdef USE_NETWORK_INTERFACE_EVENTS
void interface_state_changed() {
  if (global_network_component != nullptr)
    global_network_component->enable_loop_soon_any_context();
}
#endif

#ifdef USE_NETWORK_DEFAULT_ROUTE
struct SavedNetworkOrder {
  uint8_t count;
  uint8_t order[NETWORK_INTERFACE_COUNT];
} PACKED;
#endif

void NetworkComponent::setup() {
  // Initialize ESP-IDF network interfaces and ensure the default event loop exists
  esp_err_t err;
  err = esp_netif_init();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_netif_init failed: (%d) %s", err, esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  err = esp_event_loop_create_default();
  // ESP_ERR_INVALID_STATE is returned if the default loop already exists,
  // which is fine since we just want to make sure it exists
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(TAG, "esp_event_loop_create_default failed: (%d) %s", err, esp_err_to_name(err));
    this->mark_failed();
    return;
  }
#ifdef USE_NETWORK_DEFAULT_ROUTE
  // A saved order is taken only when it holds exactly the configured interfaces
  this->order_pref_ = global_preferences->make_preference<SavedNetworkOrder>(fnv1_hash("network_order"), true);
  SavedNetworkOrder saved{};
  if (this->order_pref_.load(&saved) && saved.count == this->order_.size()) {
    StaticVector<NetworkInterface, NETWORK_INTERFACE_COUNT> order;
    for (size_t i = 0; i < saved.count; i++) {
      auto interface = static_cast<NetworkInterface>(saved.order[i]);
      if (std::find(this->order_.begin(), this->order_.end(), interface) == this->order_.end() ||
          std::find(order.begin(), order.end(), interface) != order.end())
        break;
      order.push_back(interface);
    }
    if (order.size() == this->order_.size())
      this->order_ = order;
  }
#endif
}

#ifdef USE_NETWORK_INTERFACE_EVENTS
void NetworkComponent::loop() {
  this->disable_loop();
  NetworkInterface active = NetworkInterface::NETWORK_INTERFACE_NONE;
  const bool wifi = addon_wifi != nullptr && addon_wifi->connected();
#ifdef USE_NETWORK_PRIMARY_INTERFACE_WIFI
  if (wifi)
    active = NetworkInterface::NETWORK_INTERFACE_WIFI;
#endif
  if (active == NetworkInterface::NETWORK_INTERFACE_NONE && addon_ethernet != nullptr && addon_ethernet->connected())
    active = NetworkInterface::NETWORK_INTERFACE_ETHERNET;
  if (active == NetworkInterface::NETWORK_INTERFACE_NONE && wifi)
    active = NetworkInterface::NETWORK_INTERFACE_WIFI;
  if (active == NetworkInterface::NETWORK_INTERFACE_NONE && addon_usb_ethernet != nullptr &&
      addon_usb_ethernet->connected())
    active = NetworkInterface::NETWORK_INTERFACE_USB_ETHERNET;
  if (active == NetworkInterface::NETWORK_INTERFACE_NONE && addon_spi_ethernet != nullptr &&
      addon_spi_ethernet->connected())
    active = NetworkInterface::NETWORK_INTERFACE_SPI_ETHERNET;
  if (active == NetworkInterface::NETWORK_INTERFACE_NONE && addon_usb_wifi != nullptr && addon_usb_wifi->connected())
    active = NetworkInterface::NETWORK_INTERFACE_USB_WIFI;
  if (active == this->active_interface_)
    return;
  this->active_interface_ = active;
  this->active_interface_callbacks_.call(active);
}
#endif

void NetworkComponent::dump_config() {
  // The effective compile-time lwIP value, so the log reflects tcp_send_buffer
  // or the high performance bundle when either changed it.
  ESP_LOGCONFIG(TAG,
                "Network:\n"
                "  TCP send buffer: %d bytes",
                TCP_SND_BUF);
}

#ifdef USE_NETWORK_DEFAULT_ROUTE
static esp_netif_t *connected_wifi_netif() {
  if (addon_wifi != nullptr && addon_wifi->connected())
    return addon_wifi->netif();
  return nullptr;
}

static esp_netif_t *connected_ethernet_netif() {
  if (addon_ethernet != nullptr && addon_ethernet->connected())
    return addon_ethernet->netif();
  return nullptr;
}

static esp_netif_t *connected_usb_ethernet_netif() {
  if (addon_usb_ethernet != nullptr && addon_usb_ethernet->connected())
    return addon_usb_ethernet->netif();
  return nullptr;
}

static esp_netif_t *connected_usb_wifi_netif() {
  if (addon_usb_wifi != nullptr && addon_usb_wifi->connected())
    return addon_usb_wifi->netif();
  return nullptr;
}

static esp_netif_t *connected_spi_ethernet_netif() {
  if (addon_spi_ethernet != nullptr && addon_spi_ethernet->connected())
    return addon_spi_ethernet->netif();
  return nullptr;
}

static esp_netif_t *connected_netif(NetworkInterface interface) {
  switch (interface) {
    case NetworkInterface::NETWORK_INTERFACE_ETHERNET:
      return connected_ethernet_netif();
    case NetworkInterface::NETWORK_INTERFACE_WIFI:
      return connected_wifi_netif();
    case NetworkInterface::NETWORK_INTERFACE_USB_ETHERNET:
      return connected_usb_ethernet_netif();
    case NetworkInterface::NETWORK_INTERFACE_USB_WIFI:
      return connected_usb_wifi_netif();
    case NetworkInterface::NETWORK_INTERFACE_SPI_ETHERNET:
      return connected_spi_ethernet_netif();
    default:
      return nullptr;
  }
}

static const AddOnInterface *addon_of(NetworkInterface interface) {
  switch (interface) {
    case NetworkInterface::NETWORK_INTERFACE_ETHERNET:
      return addon_ethernet;
    case NetworkInterface::NETWORK_INTERFACE_WIFI:
      return addon_wifi;
    case NetworkInterface::NETWORK_INTERFACE_USB_ETHERNET:
      return addon_usb_ethernet;
    case NetworkInterface::NETWORK_INTERFACE_USB_WIFI:
      return addon_usb_wifi;
    case NetworkInterface::NETWORK_INTERFACE_SPI_ETHERNET:
      return addon_spi_ethernet;
    default:
      return nullptr;
  }
}

void NetworkComponent::hold_same_subnets_() {
  uint32_t nets[INTERFACE_SLOTS];
  uint32_t masks[INTERFACE_SLOTS];
  size_t kept = 0;
  auto in_kept = [&](uint32_t ip) {
    for (size_t i = 0; i < kept; i++) {
      if ((ip & masks[i]) == nets[i])
        return true;
    }
    return false;
  };
  for (NetworkInterface interface : this->order_) {
    const size_t slot = static_cast<size_t>(interface);
    if (slot >= INTERFACE_SLOTS)
      continue;
    const uint8_t bit = 1u << slot;
    const AddOnInterface *addon = addon_of(interface);
    if (addon == nullptr) {
      this->held_mask_ &= ~bit;
      continue;
    }
    if (this->held_mask_ & bit) {
      if (in_kept(this->held_ip_[slot])) {
        if (connected_netif(interface) != nullptr)
          addon->hold(true);
        continue;
      }
      this->held_mask_ &= ~bit;
      ESP_LOGI(TAG, "Interface %u back in use", static_cast<unsigned>(slot));
      addon->hold(false);
      continue;
    }
    esp_netif_t *netif = connected_netif(interface);
    if (netif == nullptr)
      continue;
    esp_netif_ip_info_t info{};
    if (esp_netif_get_ip_info(netif, &info) != ESP_OK || info.ip.addr == 0)
      continue;
    if (in_kept(info.ip.addr) && addon->hold != nullptr) {
      this->held_mask_ |= bit;
      this->held_ip_[slot] = info.ip.addr;
      ESP_LOGI(TAG, "Interface %u on standby: same subnet as a preferred one", static_cast<unsigned>(slot));
      addon->hold(true);
      continue;
    }
    if (kept < INTERFACE_SLOTS) {
      nets[kept] = info.ip.addr & info.netmask.addr;
      masks[kept] = info.netmask.addr;
      kept++;
    }
  }
}

void restore_default_dns(esp_netif_t *changed) {
#ifdef CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF
  esp_netif_t *def = esp_netif_get_default_netif();
  if (def == nullptr || def == changed)
    return;
  for (int type = ESP_NETIF_DNS_MAIN; type <= ESP_NETIF_DNS_BACKUP; type++) {
    esp_netif_dns_info_t dns{};
    // The default netif's own servers, written to lwIP again (it is the default).
    if (esp_netif_get_dns_info(def, static_cast<esp_netif_dns_type_t>(type), &dns) == ESP_OK && !ESP_IP_IS_ANY(dns.ip))
      esp_netif_set_dns_info(def, static_cast<esp_netif_dns_type_t>(type), &dns);
  }
#endif
}

#ifdef CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF
// Whether lwIP's global DNS servers are the ones the netif holds. IDF clears the global servers
// whenever any netif gets a static address or starts DHCP (dns_clear_servers), and writes a non-default
// netif's servers only into that netif; the global ones come back only when the default netif is set.
static bool dns_is_netifs(esp_netif_t *netif) {
  for (int type = ESP_NETIF_DNS_MAIN; type <= ESP_NETIF_DNS_BACKUP; type++) {
    esp_netif_dns_info_t own{};
    if (esp_netif_get_dns_info(netif, static_cast<esp_netif_dns_type_t>(type), &own) != ESP_OK ||
        ESP_IP_IS_ANY(own.ip))
      continue;  // the netif has none here: whatever lwIP has stays
    LwIPLock lock;
    const ip_addr_t *global = dns_getserver(type);
    if (own.ip.type == ESP_IPADDR_TYPE_V4) {
      if (!IP_IS_V4(global) || ip_2_ip4(global)->addr != own.ip.u_addr.ip4.addr)
        return false;
#if LWIP_IPV6
    } else if (!IP_IS_V6(global) || memcmp(ip_2_ip6(global)->addr, own.ip.u_addr.ip6.addr, sizeof(own.ip.u_addr.ip6.addr)) != 0) {
      return false;
#endif
    }
  }
  return true;
}
#endif

bool NetworkComponent::move_interface(NetworkInterface interface, int delta) {
  auto it = std::find(this->order_.begin(), this->order_.end(), interface);
  if (it == this->order_.end())
    return false;
  const int from = static_cast<int>(it - this->order_.begin());
  const int to = from + delta;
  if (delta == 0 || to < 0 || to >= static_cast<int>(this->order_.size()))
    return false;
  this->order_[from] = this->order_[to];
  this->order_[to] = interface;
  SavedNetworkOrder saved{};
  saved.count = static_cast<uint8_t>(this->order_.size());
  for (size_t i = 0; i < this->order_.size(); i++)
    saved.order[i] = static_cast<uint8_t>(this->order_[i]);
  this->order_pref_.save(&saved);
  global_preferences->sync();
  ESP_LOGI(TAG, "Interface priority changed");
  return true;
}

void NetworkComponent::loop() {
  uint8_t connected = 0;
  for (NetworkInterface interface : this->order_) {
    if (static_cast<size_t>(interface) < INTERFACE_SLOTS && connected_netif(interface) != nullptr)
      connected |= 1u << static_cast<size_t>(interface);
  }
  if (connected != this->connected_mask_) {
    this->connected_mask_ = connected;
    this->hold_same_subnets_();
  }
  // Pin the default route to the first connected interface in the priority order
  // (order_); ESP-IDF's own route_prio selection would always favor WiFi.
  esp_netif_t *best = nullptr;
  NetworkInterface active = NetworkInterface::NETWORK_INTERFACE_NONE;
  for (NetworkInterface interface : this->order_) {
    best = connected_netif(interface);
    if (best != nullptr) {
      active = interface;
      break;
    }
  }
  if (active != this->active_interface_) {
    this->active_interface_ = active;
#ifdef NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT
    this->active_interface_callbacks_.call(active);
#endif
  }
  if (best == nullptr) {
    // Forget the last winner: stopping its netif cleared lwIP's default route and
    // IDF's manual override suppresses re-election, so reconnect must re-assert it.
    this->default_netif_ = nullptr;
    return;
  }
  // Set when only lwIP's DNS table needs repairing; logged at debug, not as an interface change.
  bool dns_only = false;
  if (best == this->default_netif_) {
    // Same winner as the last assert. Still re-assert if lwIP's default route is
    // not the winner's netif: a winner whose netif bounced down and up between two
    // polls would otherwise stay routeless (stopping a netif nulls lwIP's
    // netif_default). Checking lwIP directly keeps this independent of IDF's
    // re-election bookkeeping (esp_netif_get_default_netif() cannot detect it).
    // Throttled: LwIPLock is the global lwIP core mutex, and this branch runs on
    // every pass once the route has settled.
    const uint32_t now = App.get_loop_component_start_time();
    if (now - this->last_route_check_ < ROUTE_CHECK_INTERVAL_MS)
      return;
    this->last_route_check_ = now;
    bool route_is_ours;
    bool dns_is_ours;
    {
      LwIPLock lock;
      route_is_ours = static_cast<void *>(netif_default) == esp_netif_get_netif_impl(best);
    }
    // DHCP starting on another netif empties lwIP's DNS table, and the manual default
    // stops ESP-IDF from refilling it (espressif/esp-idf#19082); re-asserting copies it back.
#ifdef CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF
    dns_is_ours = route_is_ours && dns_is_netifs(best);
    if (route_is_ours && !dns_is_ours)
      ESP_LOGV(TAG, "DNS servers lost; restoring those of %s", esp_netif_get_desc(best));
#else
    dns_is_ours = route_is_ours;
#endif
    if (dns_is_ours)
      return;
    dns_only = route_is_ours;
  }
  esp_err_t err = esp_netif_set_default_netif(best);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Failed to set default interface: (%d) %s", err, esp_err_to_name(err));
    // Cache the intent anyway: subsequent passes take the same-winner branch
    // above, so retries are throttled to ROUTE_CHECK_INTERVAL_MS and the lwIP
    // verification keeps re-attempting until the route is actually ours.
    this->default_netif_ = best;
    this->last_route_check_ = App.get_loop_component_start_time();
    return;
  }
  this->default_netif_ = best;
  if (dns_only) {
    ESP_LOGD(TAG, "DNS servers restored from %s", esp_netif_get_desc(best));
  } else {
    ESP_LOGI(TAG, "Default interface: %s", esp_netif_get_desc(best));
  }
}
#endif  // USE_NETWORK_DEFAULT_ROUTE

}  // namespace esphome::network
#endif
