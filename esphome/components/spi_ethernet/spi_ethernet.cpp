#include "spi_ethernet.h"

#ifdef USE_SPI_ETHERNET

#include "esphome/components/network/network_component.h"
#include "esphome/components/network/util.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_eth_mac.h"
#include "esp_idf_version.h"
#include "esp_mac.h"
#include "esp_netif_defaults.h"

#include <cinttypes>

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
#ifdef USE_SPI_ETHERNET_W5500
#include "esp_eth_mac_w5500.h"
#include "esp_eth_phy_w5500.h"
#endif
#ifdef USE_SPI_ETHERNET_DM9051
#include "esp_eth_mac_dm9051.h"
#include "esp_eth_phy_dm9051.h"
#endif
#ifdef USE_SPI_ETHERNET_KSZ8851SNL
#include "esp_eth_mac_ksz8851snl.h"
#include "esp_eth_phy_ksz8851snl.h"
#endif
#elif __has_include("esp_eth_mac_spi.h")
#include "esp_eth_mac_spi.h"
#endif

#ifdef USE_SPI_ETHERNET_ENC28J60
#include "esp_eth_enc28j60.h"
#endif

#ifdef USE_SPI_ETHERNET_CH390
#include "esp_eth_mac_ch390.h"
#include "esp_eth_phy_ch390.h"
#endif

namespace esphome::spi_ethernet {

ESPHOME_LOG_TAG(TAG, "spi_ethernet");

SPIEthernet *global_spi_ethernet = nullptr;

static constexpr int32_t ETH_EVENT_IDS[] = {ETHERNET_EVENT_START, ETHERNET_EVENT_STOP, ETHERNET_EVENT_CONNECTED,
                                            ETHERNET_EVENT_DISCONNECTED};
static constexpr size_t MAC_SIZE = 6;
static constexpr int ROUTE_PRIO = 35;
static constexpr int SPI_QUEUE_SIZE = 20;

static int8_t pin_number(int number) {
  return number >= 0 && number < GPIO_NUM_MAX ? static_cast<int8_t>(number) : -1;
}

template<typename T> static auto &irq_config(T &chip) {
  if constexpr (requires { chip.base; }) {
    return chip.base;
  } else {
    return chip;
  }
}

template<typename T> static void set_irq(T &chip, int irq, uint32_t poll_ms) {
  irq_config(chip).int_gpio_num = irq;
#ifdef USE_SPI_ETHERNET_POLLING_SUPPORT
  irq_config(chip).poll_period_ms = poll_ms;
#endif
}

void SPIEthernet::set_cs_pin_number(int number) { this->cs_pin_ = pin_number(number); }

void SPIEthernet::set_interrupt_pin(int number) { this->interrupt_pin_ = pin_number(number); }

void SPIEthernet::set_reset_pin(int number) { this->reset_pin_ = pin_number(number); }

void SPIEthernet::set_clock_speed(float mhz) {
  const float hz = mhz * 1000000.0f;
  this->clock_speed_ = hz > static_cast<float>(MIN_CLOCK_HZ) ? static_cast<uint32_t>(hz + 0.5f) : MIN_CLOCK_HZ;
}

uint32_t SPIEthernet::max_clock_hz_() const {
  switch (this->type_) {
    case SPIEthernetType::SPI_ETHERNET_TYPE_W5500:
    case SPIEthernetType::SPI_ETHERNET_TYPE_DM9051:
      return 80000000;
    case SPIEthernetType::SPI_ETHERNET_TYPE_CH390:
      return 72000000;
    case SPIEthernetType::SPI_ETHERNET_TYPE_KSZ8851SNL:
      return 40000000;
    case SPIEthernetType::SPI_ETHERNET_TYPE_ENC28J60:
      return 20000000;
  }
  return MIN_CLOCK_HZ;
}

const char *SPIEthernet::type_name_() const {
  switch (this->type_) {
    case SPIEthernetType::SPI_ETHERNET_TYPE_W5500:
      return "W5500";
    case SPIEthernetType::SPI_ETHERNET_TYPE_DM9051:
      return "DM9051";
    case SPIEthernetType::SPI_ETHERNET_TYPE_ENC28J60:
      return "ENC28J60";
    case SPIEthernetType::SPI_ETHERNET_TYPE_CH390:
      return "CH390";
    case SPIEthernetType::SPI_ETHERNET_TYPE_KSZ8851SNL:
      return "KSZ8851SNL";
  }
  return "unknown";
}

void SPIEthernet::fail_(SPIEthernetState state, const LogString *reason) {
  this->release_();
  this->state_ = state;
  this->mark_failed(reason);
}

bool SPIEthernet::addon_connected_() { return global_spi_ethernet != nullptr && global_spi_ethernet->is_connected(); }

bool SPIEthernet::addon_link_up_() { return global_spi_ethernet != nullptr && global_spi_ethernet->link_is_up(); }

esp_netif_t *SPIEthernet::addon_netif_() {
  return global_spi_ethernet != nullptr ? global_spi_ethernet->get_esp_netif() : nullptr;
}

network::IPAddresses SPIEthernet::addon_addresses_() {
  return global_spi_ethernet != nullptr ? global_spi_ethernet->get_ip_addresses() : network::IPAddresses{};
}

bool SPIEthernet::addon_link_info_(uint16_t &mbps, bool &full_duplex) {
  return global_spi_ethernet != nullptr && global_spi_ethernet->get_link_info(mbps, full_duplex);
}

void SPIEthernet::addon_hold_(bool held) {
  if (global_spi_ethernet != nullptr)
    global_spi_ethernet->hold_(held);
}

int SPIEthernet::bus_host() const {
  return this->spi_parent_ != nullptr ? static_cast<int>(this->spi_parent_->get_interface()) : -1;
}

const char *SPIEthernet::state_text() const {
  switch (this->state_) {
    case SPIEthernetState::SPI_ETHERNET_STATE_STOPPED:
      return "Stopped";
    case SPIEthernetState::SPI_ETHERNET_STATE_NOT_CONFIGURED:
      return "Not configured";
    case SPIEthernetState::SPI_ETHERNET_STATE_BUS_IN_USE:
      return "Bus in use by another device";
    case SPIEthernetState::SPI_ETHERNET_STATE_NO_HARDWARE_BUS:
      return "No hardware bus";
    case SPIEthernetState::SPI_ETHERNET_STATE_DRIVER_FAILED:
      return "Chip not found";
    case SPIEthernetState::SPI_ETHERNET_STATE_STARTING:
      return "Starting";
    case SPIEthernetState::SPI_ETHERNET_STATE_RUNNING:
      break;
  }
  if (!this->link_up_)
    return "No link";
  if (this->held_)
    return "Standby";
  return this->is_connected() ? "Connected" : "No address";
}

void SPIEthernet::setup() {
  if (!this->release_()) {
    this->state_ = SPIEthernetState::SPI_ETHERNET_STATE_DRIVER_FAILED;
    this->mark_failed(LOG_STR("Previous driver still installed"));
    return;
  }

  spi::SPIComponent *bus = this->spi_parent_;
  if (bus == nullptr || this->cs_pin_ < 0) {
    this->fail_(SPIEthernetState::SPI_ETHERNET_STATE_NOT_CONFIGURED, LOG_STR("SPI bus or chip select pin not set"));
    return;
  }
  const char *refusal = bus->bus_claim(this, "an SPI Ethernet chip has the bus alone", false);
  if (refusal != nullptr) {
    ESP_LOGE(TAG, "SPI bus not available: %s", refusal);
    this->fail_(SPIEthernetState::SPI_ETHERNET_STATE_BUS_IN_USE, LOG_STR("SPI bus in use"));
    return;
  }
  this->claimed_bus_ = bus;
#ifdef USE_SPI_NVS_PINS
  const bool usable = bus->device_usable();
#else
  const bool usable = bus->is_ready() && bus->has_pins();
#endif
  if (!usable) {
    this->fail_(SPIEthernetState::SPI_ETHERNET_STATE_NO_HARDWARE_BUS,
                LOG_STR("SPI bus not usable (needs a hardware host that is set up and has MISO)"));
    return;
  }

  this->hostname_ = network::device_name().c_str();

  esp_netif_inherent_config_t base = *ESP_NETIF_BASE_DEFAULT_ETH;
  base.if_key = "SPI_ETH";
  base.if_desc = "spi_eth";
  base.route_prio = ROUTE_PRIO;
  esp_netif_config_t cfg = {.base = &base, .driver = nullptr, .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH};
  this->netif_ = esp_netif_new(&cfg);
  if (this->netif_ == nullptr) {
    this->fail_(SPIEthernetState::SPI_ETHERNET_STATE_DRIVER_FAILED, LOG_STR("esp_netif_new failed"));
    return;
  }

  this->start_ok_.store(false, std::memory_order_release);
  this->state_ = SPIEthernetState::SPI_ETHERNET_STATE_STARTING;
  if (!this->start_worker_.create(&SPIEthernet::start_task_, "spi_eth_start", START_TASK_STACK, this, 1, true))
    this->fail_(SPIEthernetState::SPI_ETHERNET_STATE_DRIVER_FAILED, LOG_STR("Start task not created"));
}

void SPIEthernet::start_task_(void *arg) {
  auto *self = static_cast<SPIEthernet *>(arg);
  self->start_ok_.store(self->start_driver_(), std::memory_order_release);
  self->defer(START_DONE_ID, [self]() { self->start_done_(); });
  vTaskSuspend(nullptr);
}

bool SPIEthernet::start_driver_() {
  if (!this->install_driver_(this->claimed_bus_->get_interface()))
    return false;
  this->glue_ = esp_eth_new_netif_glue(this->eth_handle_);
  if (this->glue_ == nullptr) {
    ESP_LOGE(TAG, "esp_eth_new_netif_glue failed");
    return false;
  }
  esp_err_t err = esp_netif_attach(this->netif_, this->glue_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_netif_attach failed: %s", esp_err_to_name(err));
    return false;
  }
  this->eth_handlers_registered_ = true;
  for (int32_t id : ETH_EVENT_IDS) {
    err = esp_event_handler_register(ETH_EVENT, id, &SPIEthernet::eth_event_handler_, this);
    if (err != ESP_OK)
      break;
  }
  if (err == ESP_OK) {
    err = esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, &SPIEthernet::ip_event_handler_, this);
    this->ip_handler_registered_ = err == ESP_OK;
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Event handler: %s", esp_err_to_name(err));
    return false;
  }
  err = esp_eth_start(this->eth_handle_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_eth_start failed: %s", esp_err_to_name(err));
    return false;
  }
  this->started_ = true;
  return true;
}

void SPIEthernet::start_done_() {
  if (!this->start_worker_.deallocate()) {
    this->defer(START_DONE_ID, [this]() { this->start_done_(); });
    return;
  }
  if (!this->start_ok_.load(std::memory_order_acquire)) {
    this->release_();
    this->state_ = SPIEthernetState::SPI_ETHERNET_STATE_DRIVER_FAILED;
    this->status_set_error();
    return;
  }

  static const network::AddOnInterface ADDON = {
      &SPIEthernet::addon_connected_,
      &SPIEthernet::addon_link_up_,
      &SPIEthernet::addon_netif_,
      &SPIEthernet::addon_addresses_,
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      &SPIEthernet::addon_link_info_,
      nullptr,
      &SPIEthernet::addon_hold_,
  };
  global_spi_ethernet = this;
  network::addon_spi_ethernet = &ADDON;
  note_registration(&SPIEthernet::release_registration_, this, nullptr, nullptr);
  this->state_ = SPIEthernetState::SPI_ETHERNET_STATE_RUNNING;
  network::interface_state_changed();
}

bool SPIEthernet::install_driver_(SPIInterface host) {
  uint32_t poll_ms = 0;
  if (this->interrupt_pin_ >= 0) {
    const esp_err_t isr = gpio_install_isr_service(0);
    if (isr != ESP_OK && isr != ESP_ERR_INVALID_STATE) {
      ESP_LOGE(TAG, "GPIO interrupt service: %s", esp_err_to_name(isr));
      return false;
    }
  } else {
#ifdef USE_SPI_ETHERNET_POLLING_SUPPORT
    if (this->type_ != SPIEthernetType::SPI_ETHERNET_TYPE_ENC28J60)
      poll_ms = this->polling_interval_;
#endif
    if (poll_ms == 0) {
      ESP_LOGE(TAG, "%s needs an interrupt pin", this->type_name_());
      return false;
    }
  }

  spi_device_interface_config_t devcfg{};
  devcfg.mode = 0;
  const uint32_t clock_hz = this->clock_speed_ < this->max_clock_hz_() ? this->clock_speed_ : this->max_clock_hz_();
  devcfg.clock_speed_hz = static_cast<int>(clock_hz);
  devcfg.spics_io_num = this->cs_pin_;
  devcfg.queue_size = SPI_QUEUE_SIZE;

  eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
  mac_config.flags |= ETH_MAC_FLAG_PIN_TO_CORE;
  eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
  phy_config.phy_addr = -1;
  phy_config.reset_gpio_num = this->reset_pin_;

  esp_eth_mac_t *mac = nullptr;
  esp_eth_phy_t *phy = nullptr;
  switch (this->type_) {
#ifdef USE_SPI_ETHERNET_W5500
    case SPIEthernetType::SPI_ETHERNET_TYPE_W5500: {
      eth_w5500_config_t chip = ETH_W5500_DEFAULT_CONFIG(host, &devcfg);
      set_irq(chip, this->interrupt_pin_, poll_ms);
      mac = esp_eth_mac_new_w5500(&chip, &mac_config);
      phy = esp_eth_phy_new_w5500(&phy_config);
      break;
    }
#endif
#ifdef USE_SPI_ETHERNET_DM9051
    case SPIEthernetType::SPI_ETHERNET_TYPE_DM9051: {
      eth_dm9051_config_t chip = ETH_DM9051_DEFAULT_CONFIG(host, &devcfg);
      set_irq(chip, this->interrupt_pin_, poll_ms);
      mac = esp_eth_mac_new_dm9051(&chip, &mac_config);
      phy = esp_eth_phy_new_dm9051(&phy_config);
      break;
    }
#endif
#ifdef USE_SPI_ETHERNET_ENC28J60
    case SPIEthernetType::SPI_ETHERNET_TYPE_ENC28J60: {
      devcfg.cs_ena_posttrans = enc28j60_cal_spi_cs_hold_time((clock_hz + 999999) / 1000000);
      eth_enc28j60_config_t chip = ETH_ENC28J60_DEFAULT_CONFIG(host, &devcfg);
      chip.int_gpio_num = this->interrupt_pin_;
      mac = esp_eth_mac_new_enc28j60(&chip, &mac_config);
      phy = esp_eth_phy_new_enc28j60(&phy_config);
      break;
    }
#endif
#ifdef USE_SPI_ETHERNET_CH390
    case SPIEthernetType::SPI_ETHERNET_TYPE_CH390: {
      eth_ch390_config_t chip = ETH_CH390_DEFAULT_CONFIG(host, &devcfg);
      set_irq(chip, this->interrupt_pin_, poll_ms);
      mac = esp_eth_mac_new_ch390(&chip, &mac_config);
      phy = esp_eth_phy_new_ch390(&phy_config);
      break;
    }
#endif
#ifdef USE_SPI_ETHERNET_KSZ8851SNL
    case SPIEthernetType::SPI_ETHERNET_TYPE_KSZ8851SNL: {
      eth_ksz8851snl_config_t chip = ETH_KSZ8851SNL_DEFAULT_CONFIG(host, &devcfg);
      set_irq(chip, this->interrupt_pin_, poll_ms);
      mac = esp_eth_mac_new_ksz8851snl(&chip, &mac_config);
      phy = esp_eth_phy_new_ksz8851snl(&phy_config);
      break;
    }
#endif
    default:
      break;
  }
  if (mac == nullptr || phy == nullptr) {
    ESP_LOGE(TAG, "No %s on SPI host %d, CS GPIO%d", this->type_name_(), static_cast<int>(host), this->cs_pin_);
    if (mac != nullptr)
      mac->del(mac);
    if (phy != nullptr)
      phy->del(phy);
    return false;
  }

  esp_eth_config_t eth_config = ETH_DEFAULT_CONFIG(mac, phy);
  esp_eth_handle_t handle = nullptr;
  esp_err_t err = esp_eth_driver_install(&eth_config, &handle);
  if (err != ESP_OK || handle == nullptr) {
    ESP_LOGE(TAG, "esp_eth_driver_install failed: %s", esp_err_to_name(err));
    mac->del(mac);
    phy->del(phy);
    return false;
  }
  this->mac_ = mac;
  this->phy_ = phy;
  this->eth_handle_ = handle;

  uint8_t base[MAC_SIZE];
  uint8_t address[MAC_SIZE];
  err = esp_read_mac(base, ESP_MAC_ETH);
  if (err == ESP_OK)
    err = esp_derive_local_mac(address, base);
  if (err == ESP_OK)
    err = esp_eth_ioctl(this->eth_handle_, ETH_CMD_S_MAC_ADDR, address);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "MAC address: %s", esp_err_to_name(err));
    return false;
  }
#if USE_NETWORK_IPV6 && ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
  uint8_t all_nodes[MAC_SIZE] = {0x33, 0x33, 0x00, 0x00, 0x00, 0x01};
  err = esp_eth_ioctl(this->eth_handle_, ETH_CMD_ADD_MAC_FILTER, all_nodes);
  if (err != ESP_OK)
    ESP_LOGD(TAG, "IPv6 all-nodes multicast filter not added: %s", esp_err_to_name(err));
#endif
  ESP_LOGI(TAG, "%s on SPI host %d, MAC %02X:%02X:%02X:%02X:%02X:%02X", this->type_name_(), static_cast<int>(host),
           address[0], address[1], address[2], address[3], address[4], address[5]);
  return true;
}

bool SPIEthernet::release_() {
  if (this->start_worker_.is_created())
    return false;
  this->cancel_defer(START_DONE_ID);
  if (global_spi_ethernet == this) {
    network::addon_spi_ethernet = nullptr;
    global_spi_ethernet = nullptr;
    network::interface_state_changed();
  }
  if (this->ip_handler_registered_) {
    esp_event_handler_unregister(IP_EVENT, ESP_EVENT_ANY_ID, &SPIEthernet::ip_event_handler_);
    this->ip_handler_registered_ = false;
  }
  if (this->eth_handlers_registered_) {
    for (int32_t id : ETH_EVENT_IDS)
      esp_event_handler_unregister(ETH_EVENT, id, &SPIEthernet::eth_event_handler_);
    this->eth_handlers_registered_ = false;
  }
  this->cancel_defer(APPLY_LINK_ID);
  this->cancel_defer(LOG_ADDRESS_ID);

  if (this->started_) {
    if (this->eth_handle_ != nullptr)
      esp_eth_stop(this->eth_handle_);
    if (this->netif_ != nullptr)
      esp_netif_action_stop(this->netif_, nullptr, 0, nullptr);
    this->started_ = false;
  }
  if (this->glue_ != nullptr) {
    esp_eth_del_netif_glue(this->glue_);
    this->glue_ = nullptr;
  }
  if (this->eth_handle_ != nullptr) {
    const esp_err_t err = esp_eth_driver_uninstall(this->eth_handle_);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Driver uninstall failed: %s", esp_err_to_name(err));
      return false;
    }
    this->eth_handle_ = nullptr;
  }
  if (this->mac_ != nullptr) {
    this->mac_->del(this->mac_);
    this->mac_ = nullptr;
  }
  if (this->phy_ != nullptr) {
    this->phy_->del(this->phy_);
    this->phy_ = nullptr;
  }
  if (this->netif_ != nullptr) {
    esp_netif_destroy(this->netif_);
    this->netif_ = nullptr;
  }
  if (this->claimed_bus_ != nullptr) {
    this->claimed_bus_->bus_release(this, false);
    this->claimed_bus_ = nullptr;
  }
  this->link_target_.store(false, std::memory_order_release);
  this->got_ip4_.store(false, std::memory_order_release);
  this->got_ip6_.store(false, std::memory_order_release);
  this->link_up_ = false;
  this->held_ = false;
  this->state_ = SPIEthernetState::SPI_ETHERNET_STATE_STOPPED;
  return true;
}

void SPIEthernet::release_registration_(void *target, void *first, void *second) {
  if (target != nullptr && !static_cast<SPIEthernet *>(target)->release_())
    retry_registration_undo();
}

bool SPIEthernet::teardown() { return this->release_(); }

void SPIEthernet::dump_config() {
  ESP_LOGCONFIG(TAG,
                "SPI Ethernet:\n"
                "  Type: %s\n"
                "  CS Pin: %d\n"
                "  IRQ Pin: %d\n"
                "  Polling Interval: %" PRIu32 " ms\n"
                "  Reset Pin: %d\n"
                "  Clock Speed: %" PRIu32 " kHz",
                this->type_name_(), this->cs_pin_, this->interrupt_pin_, this->polling_interval_, this->reset_pin_,
                this->clock_speed_ / 1000);
#ifdef USE_SPI_ETHERNET_MANUAL_IP
  if (this->manual_ip_.has_value()) {
    char ip[network::IP_ADDRESS_BUFFER_SIZE];
    ESP_LOGCONFIG(TAG, "  Static IP: %s", this->manual_ip_->static_ip.str_to(ip));
  }
#endif
}

bool SPIEthernet::is_connected() const {
  return this->eth_handle_ != nullptr && this->link_up_ &&
         (this->got_ip4_.load(std::memory_order_acquire) || this->got_ip6_.load(std::memory_order_acquire));
}

network::IPAddresses SPIEthernet::get_ip_addresses() {
  network::IPAddresses addresses;
  if (this->netif_ == nullptr)
    return addresses;
  esp_netif_ip_info_t ip;
  if (esp_netif_get_ip_info(this->netif_, &ip) == ESP_OK)
    addresses[0] = network::IPAddress(&ip.ip);
#if USE_NETWORK_IPV6
  network::fill_ip6_addresses(this->netif_, addresses);
#endif
  return addresses;
}

bool SPIEthernet::get_link_info(uint16_t &mbps, bool &full_duplex) const {
  if (this->eth_handle_ == nullptr || !this->link_up_)
    return false;
  eth_speed_t speed = ETH_SPEED_10M;
  eth_duplex_t duplex = ETH_DUPLEX_HALF;
  if (esp_eth_ioctl(this->eth_handle_, ETH_CMD_G_SPEED, &speed) != ESP_OK ||
      esp_eth_ioctl(this->eth_handle_, ETH_CMD_G_DUPLEX_MODE, &duplex) != ESP_OK)
    return false;
  mbps = speed == ETH_SPEED_10M ? 10 : speed == ETH_SPEED_100M ? 100 : 1000;
  full_duplex = duplex == ETH_DUPLEX_FULL;
  return true;
}

void SPIEthernet::prepare_netif_() {
  if (this->netif_ == nullptr)
    return;
  if (this->hostname_ != nullptr)
    esp_netif_set_hostname(this->netif_, this->hostname_);
  this->apply_manual_ip_();
}

void SPIEthernet::apply_manual_ip_() {
#ifdef USE_SPI_ETHERNET_MANUAL_IP
  if (this->netif_ == nullptr || !this->manual_ip_.has_value())
    return;
  esp_netif_ip_info_t info{};
  info.ip = this->manual_ip_->static_ip;
  info.gw = this->manual_ip_->gateway;
  info.netmask = this->manual_ip_->subnet;
  esp_netif_ip_info_t current{};
  if (esp_netif_get_ip_info(this->netif_, &current) == ESP_OK && current.ip.addr == info.ip.addr &&
      current.gw.addr == info.gw.addr && current.netmask.addr == info.netmask.addr)
    return;
  esp_netif_dhcpc_stop(this->netif_);
  esp_netif_set_ip_info(this->netif_, &info);
#endif
}

void SPIEthernet::apply_link_() {
  const bool target = this->link_target_.load(std::memory_order_acquire);
  if (target == this->link_up_ || this->eth_handle_ == nullptr)
    return;
  this->link_up_ = target;
  if (target) {
    this->link_up_actions_();
  } else {
    this->link_down_actions_();
  }
  network::interface_state_changed();
}

void SPIEthernet::link_up_actions_() {
  uint16_t mbps = 0;
  bool full_duplex = false;
  if (this->get_link_info(mbps, full_duplex)) {
    ESP_LOGI(TAG, "Link up, %u Mbit/s, %s duplex", mbps,
             full_duplex ? LOG_STR_LITERAL("full") : LOG_STR_LITERAL("half"));
  } else {
    ESP_LOGI(TAG, "Link up");
  }
  if (this->netif_ == nullptr)
    return;
#ifdef USE_SPI_ETHERNET_MANUAL_IP
  if (this->manual_ip_.has_value()) {
    this->apply_manual_ip_();
    esp_netif_dns_info_t dns{};
    if (this->manual_ip_->dns1.is_set()) {
      dns.ip = this->manual_ip_->dns1;
      esp_netif_set_dns_info(this->netif_, ESP_NETIF_DNS_MAIN, &dns);
    }
    if (this->manual_ip_->dns2.is_set()) {
      dns.ip = this->manual_ip_->dns2;
      esp_netif_set_dns_info(this->netif_, ESP_NETIF_DNS_BACKUP, &dns);
    }
  } else
#endif
  {
    esp_netif_dhcp_status_t status = ESP_NETIF_DHCP_INIT;
    if (esp_netif_dhcpc_get_status(this->netif_, &status) == ESP_OK && status != ESP_NETIF_DHCP_STARTED)
      esp_netif_dhcpc_start(this->netif_);
  }
#ifdef USE_NETWORK_DEFAULT_ROUTE
  network::restore_default_dns(this->netif_);
#endif
#if USE_NETWORK_IPV6
  esp_netif_create_ip6_linklocal(this->netif_);
#endif
}

void SPIEthernet::link_down_actions_() {
  ESP_LOGI(TAG, "Link down");
  this->held_ = false;
}

void SPIEthernet::hold_(bool held) {
  if (held == this->held_ || this->netif_ == nullptr)
    return;
  this->held_ = held;
  if (!held) {
    ESP_LOGI(TAG, "Standby ended");
    if (this->link_up_)
      this->link_up_actions_();
    return;
  }
  ESP_LOGI(TAG, "Standby: a preferred interface is in the same subnet");
  esp_netif_dhcpc_stop(this->netif_);
  esp_netif_ip_info_t info{};
  esp_netif_set_ip_info(this->netif_, &info);
#ifdef USE_NETWORK_DEFAULT_ROUTE
  network::restore_default_dns(this->netif_);
#endif
  this->got_ip4_.store(false, std::memory_order_release);
  this->got_ip6_.store(false, std::memory_order_release);
  network::interface_state_changed();
}

void SPIEthernet::log_address_() {
  esp_netif_ip_info_t info{};
  if (this->netif_ != nullptr && esp_netif_get_ip_info(this->netif_, &info) == ESP_OK)
    ESP_LOGI(TAG, "Got IP " IPSTR, IP2STR(&info.ip));
}

void SPIEthernet::eth_event_handler_(void *arg, esp_event_base_t base, int32_t id, void *data) {
  auto *self = static_cast<SPIEthernet *>(arg);
  if (self == nullptr || data == nullptr || *static_cast<esp_eth_handle_t *>(data) != self->eth_handle_)
    return;
  switch (id) {
    case ETHERNET_EVENT_START:
      self->prepare_netif_();
      return;
    case ETHERNET_EVENT_CONNECTED:
      self->link_target_.store(true, std::memory_order_release);
      break;
    case ETHERNET_EVENT_DISCONNECTED:
    case ETHERNET_EVENT_STOP:
      self->link_target_.store(false, std::memory_order_release);
      self->got_ip4_.store(false, std::memory_order_release);
      self->got_ip6_.store(false, std::memory_order_release);
      break;
    default:
      return;
  }
  self->defer(APPLY_LINK_ID, [self]() { self->apply_link_(); });
}

void SPIEthernet::ip_event_handler_(void *arg, esp_event_base_t base, int32_t id, void *data) {
  auto *self = static_cast<SPIEthernet *>(arg);
  if (self == nullptr || data == nullptr)
    return;
  if (id == IP_EVENT_ETH_GOT_IP) {
    const auto *event = static_cast<const ip_event_got_ip_t *>(data);
    if (event->esp_netif != self->netif_)
      return;
    self->got_ip4_.store(true, std::memory_order_release);
    self->defer(LOG_ADDRESS_ID, [self]() { self->log_address_(); });
  } else if (id == IP_EVENT_ETH_LOST_IP) {
    const auto *event = static_cast<const ip_event_got_ip_t *>(data);
    if (event->esp_netif != self->netif_)
      return;
    self->got_ip4_.store(false, std::memory_order_release);
#if USE_NETWORK_IPV6
  } else if (id == IP_EVENT_GOT_IP6) {
    const auto *event = static_cast<const ip_event_got_ip6_t *>(data);
    if (event->esp_netif != self->netif_)
      return;
    self->got_ip6_.store(true, std::memory_order_release);
#endif
  } else {
    return;
  }
  network::interface_state_changed();
}

}

#endif
