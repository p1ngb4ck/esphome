#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_UART_NVS_PINS) && defined(USE_PREFERENCES_BACKUP)

#include <cstdlib>
#include <string>

#include "esphome/core/automation.h"
#include "uart_component_esp_idf.h"

namespace esphome::uart {

class BusActionBase {
 public:
  explicit BusActionBase(const char *slot) : slot_(slot) {}
  ~BusActionBase() { preferences::nvs_slots_cancel(this); }
  BusActionBase(const BusActionBase &) = delete;
  BusActionBase &operator=(const BusActionBase &) = delete;

  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }

 protected:
  const void *owner_() const { return this; }
  IDFUARTComponent *port_() const {
    return static_cast<IDFUARTComponent *>(preferences::nvs_slots_find("uart_ports", this->slot_));
  }
  void fail_(const char *problem) { this->error_trigger_.trigger(std::string(problem != nullptr ? problem : "")); }

  const char *slot_;
  Trigger<std::string> error_trigger_;
};

template<typename... Ts> class BusSaveAction : public Action<Ts...>, public BusActionBase {
 public:
  explicit BusSaveAction(const char *slot) : BusActionBase(slot) {}
  TEMPLATABLE_VALUE(int, tx)
  TEMPLATABLE_VALUE(int, rx)
  TEMPLATABLE_VALUE(int, de)
  TEMPLATABLE_VALUE(uint32_t, baud_rate)

  Trigger<> *get_saved_trigger() { return &this->saved_trigger_; }

  void play(const Ts &...x) override {
    IDFUARTComponent *port = this->port_();
    if (port == nullptr) {
      this->fail_("no port");
      return;
    }
    const char *problem = port->bus_save(
        this->tx_.value(x...), this->rx_.value(x...), this->de_.value(x...), this->baud_rate_.value(x...),
        [this](const char *error, const char *const *) {
          if (error != nullptr) {
            this->fail_(error);
          } else {
            this->saved_trigger_.trigger();
          }
        },
        this->owner_());
    if (problem != nullptr)
      this->fail_(problem);
  }

 protected:
  Trigger<> saved_trigger_;
};

template<typename... Ts> class BusRemoveAction : public Action<Ts...>, public BusActionBase {
 public:
  explicit BusRemoveAction(const char *slot) : BusActionBase(slot) {}

  Trigger<> *get_removed_trigger() { return &this->removed_trigger_; }

  void play(const Ts &...x) override {
    IDFUARTComponent *port = this->port_();
    if (port == nullptr) {
      this->fail_("no port");
      return;
    }
    const char *problem = port->bus_remove(
        [this](const char *error, const char *const *) {
          if (error != nullptr) {
            this->fail_(error);
          } else {
            this->removed_trigger_.trigger();
          }
        },
        this->owner_());
    if (problem != nullptr)
      this->fail_(problem);
  }

 protected:
  Trigger<> removed_trigger_;
};

template<typename... Ts> class BusReadAction : public Action<Ts...>, public BusActionBase {
 public:
  explicit BusReadAction(const char *slot) : BusActionBase(slot) {}

  Trigger<int, int, int, uint32_t, bool, bool> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    IDFUARTComponent *port = this->port_();
    if (port == nullptr) {
      this->fail_("no port");
      return;
    }
    const char *problem = port->bus_read(
        [this, port](const char *error, const char *const *values) {
          if (error != nullptr || values == nullptr) {
            this->fail_(error != nullptr ? error : "no values");
            return;
          }
          const int tx = values[0][0] != '\0' ? std::atoi(values[0]) : -1;
          const int rx = values[1][0] != '\0' ? std::atoi(values[1]) : -1;
          const int de = values[2][0] != '\0' ? std::atoi(values[2]) : -1;
          const uint32_t baud = static_cast<uint32_t>(std::strtoul(values[3], nullptr, 10));
          const bool board = values[4][0] == '1';
          this->read_trigger_.trigger(tx, rx, de, baud, board, port->is_configured());
        },
        this->owner_());
    if (problem != nullptr)
      this->fail_(problem);
  }

 protected:
  Trigger<int, int, int, uint32_t, bool, bool> read_trigger_;
};

}  // namespace esphome::uart

#endif
