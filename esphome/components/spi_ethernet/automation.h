#pragma once

#include "esphome/core/defines.h"

#ifdef USE_SPI_ETHERNET

#include "esphome/components/network/ip_address.h"
#include "esphome/core/automation.h"
#include "spi_ethernet.h"

#include <string>

namespace esphome::spi_ethernet {

template<typename... Ts> class IsConnectedCondition : public Condition<Ts...> {
 public:
  explicit IsConnectedCondition(SPIEthernet *parent) : parent_(parent) {}

  bool check(const Ts &...x) override { return this->parent_ != nullptr && this->parent_->is_connected(); }

 protected:
  SPIEthernet *parent_;
};

template<typename... Ts> class LinkUpCondition : public Condition<Ts...> {
 public:
  explicit LinkUpCondition(SPIEthernet *parent) : parent_(parent) {}

  bool check(const Ts &...x) override { return this->parent_ != nullptr && this->parent_->link_is_up(); }

 protected:
  SPIEthernet *parent_;
};

template<typename... Ts> class ReadAction : public Action<Ts...> {
 public:
  explicit ReadAction(SPIEthernet *parent) : parent_(parent) {}

  Trigger<bool, bool, std::string, int, bool, int, int, std::string> *get_read_trigger() {
    return &this->read_trigger_;
  }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    uint16_t mbps = 0;
    bool full_duplex = false;
    if (!this->parent_->get_link_info(mbps, full_duplex)) {
      mbps = 0;
      full_duplex = false;
    }
    std::string ip;
    const network::IPAddresses addresses = this->parent_->get_ip_addresses();
    if (addresses[0].is_set()) {
      char buffer[network::IP_ADDRESS_BUFFER_SIZE];
      ip = addresses[0].str_to(buffer);
    }
    this->read_trigger_.trigger(this->parent_->is_connected(), this->parent_->link_is_up(), ip,
                                static_cast<int>(mbps), full_duplex, this->parent_->bus_host(),
                                this->parent_->cs_number(), std::string(this->parent_->state_text()));
  }

 protected:
  SPIEthernet *parent_;
  Trigger<bool, bool, std::string, int, bool, int, int, std::string> read_trigger_;
};

}

#endif
