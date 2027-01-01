#pragma once

#include "esphome/core/defines.h"

#ifdef USE_SPI_ETHERNET

#include "esphome/components/network/ip_address.h"
#include "esphome/components/spi/spi.h"
#include "esphome/core/component.h"
#include "esphome/core/optional.h"
#include "esphome/core/static_task.h"

#include "esp_eth.h"
#include "esp_event.h"
#include "esp_netif.h"

#include <atomic>
#include <cstdint>

namespace esphome::spi_ethernet {

struct ManualIP {
  network::IPAddress static_ip;
  network::IPAddress gateway;
  network::IPAddress subnet;
  network::IPAddress dns1;
  network::IPAddress dns2;
};

enum class SPIEthernetType : uint8_t {
  SPI_ETHERNET_TYPE_W5500,
  SPI_ETHERNET_TYPE_DM9051,
  SPI_ETHERNET_TYPE_ENC28J60,
  SPI_ETHERNET_TYPE_CH390,
  SPI_ETHERNET_TYPE_KSZ8851SNL,
};

enum class SPIEthernetState : uint8_t {
  SPI_ETHERNET_STATE_STOPPED,
  SPI_ETHERNET_STATE_NOT_CONFIGURED,
  SPI_ETHERNET_STATE_BUS_IN_USE,
  SPI_ETHERNET_STATE_NO_HARDWARE_BUS,
  SPI_ETHERNET_STATE_DRIVER_FAILED,
  SPI_ETHERNET_STATE_STARTING,
  SPI_ETHERNET_STATE_RUNNING,
};

class SPIEthernet final : public Component {
 public:
  void setup() override;
  bool teardown() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::ETHERNET; }

  void set_type(SPIEthernetType type) { this->type_ = type; }
  void set_spi_parent(spi::SPIComponent *parent) { this->spi_parent_ = parent; }
  void set_cs_pin_number(int number);
  void set_interrupt_pin(int number);
  void set_reset_pin(int number);
  void set_polling_interval(uint32_t polling_interval) { this->polling_interval_ = polling_interval; }
  void set_clock_speed(float mhz);
#ifdef USE_SPI_ETHERNET_MANUAL_IP
  void set_manual_ip(const ManualIP &manual_ip) { this->manual_ip_ = manual_ip; }
#endif

  bool is_connected() const;
  bool link_is_up() const { return this->link_up_; }
  esp_netif_t *get_esp_netif() const { return this->netif_; }
  network::IPAddresses get_ip_addresses();
  bool get_link_info(uint16_t &mbps, bool &full_duplex) const;
  int bus_host() const;
  int cs_number() const { return this->cs_pin_; }
  const char *state_text() const;

 protected:
  static constexpr uint32_t APPLY_LINK_ID = 0;
  static constexpr uint32_t LOG_ADDRESS_ID = 1;
  static constexpr uint32_t START_DONE_ID = 2;
  static constexpr uint32_t MIN_CLOCK_HZ = 8000000;
  static constexpr uint32_t START_TASK_STACK = 4096;

  bool install_driver_(SPIInterface host);
  bool start_driver_();
  void start_done_();
  uint32_t max_clock_hz_() const;
  static void start_task_(void *arg);
  bool release_();
  void fail_(SPIEthernetState state, const LogString *reason);
  void prepare_netif_();
  void apply_manual_ip_();
  void apply_link_();
  void link_up_actions_();
  void link_down_actions_();
  void log_address_();
  void hold_(bool held);
  const char *type_name_() const;

  static void eth_event_handler_(void *arg, esp_event_base_t base, int32_t id, void *data);
  static void ip_event_handler_(void *arg, esp_event_base_t base, int32_t id, void *data);
  static void release_registration_(void *target, void *first, void *second);
  static bool addon_connected_();
  static bool addon_link_up_();
  static esp_netif_t *addon_netif_();
  static network::IPAddresses addon_addresses_();
  static bool addon_link_info_(uint16_t &mbps, bool &full_duplex);
  static void addon_hold_(bool held);

  spi::SPIComponent *spi_parent_{nullptr};
  spi::SPIComponent *claimed_bus_{nullptr};
  esp_netif_t *netif_{nullptr};
  esp_eth_handle_t eth_handle_{nullptr};
  esp_eth_mac_t *mac_{nullptr};
  esp_eth_phy_t *phy_{nullptr};
  esp_eth_netif_glue_handle_t glue_{nullptr};
  const char *hostname_{nullptr};
#ifdef USE_SPI_ETHERNET_MANUAL_IP
  optional<ManualIP> manual_ip_{};
#endif
  uint32_t polling_interval_{0};
  uint32_t clock_speed_{MIN_CLOCK_HZ};
  StaticTask start_worker_;
  std::atomic<bool> link_target_{false};
  std::atomic<bool> got_ip4_{false};
  std::atomic<bool> got_ip6_{false};
  std::atomic<bool> start_ok_{false};
  SPIEthernetType type_{SPIEthernetType::SPI_ETHERNET_TYPE_W5500};
  SPIEthernetState state_{SPIEthernetState::SPI_ETHERNET_STATE_STOPPED};
  int8_t cs_pin_{-1};
  int8_t interrupt_pin_{-1};
  int8_t reset_pin_{-1};
  bool eth_handlers_registered_{false};
  bool ip_handler_registered_{false};
  bool started_{false};
  bool link_up_{false};
  bool held_{false};
};

extern SPIEthernet *global_spi_ethernet;

}

#endif
