#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_I2C_NVS_PINS) && defined(USE_PREFERENCES_BACKUP)

#include <cstdlib>
#include <string>

#include "esphome/core/automation.h"
#include "i2c_bus_esp_idf.h"

namespace esphome::i2c {

class BusActionBase {
 public:
  explicit BusActionBase(const char *slot) : slot_(slot) {}
  ~BusActionBase() { preferences::nvs_slots_cancel(this); }
  BusActionBase(const BusActionBase &) = delete;
  BusActionBase &operator=(const BusActionBase &) = delete;

  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }

 protected:
  const void *owner_() const { return this; }
  IDFI2CBus *bus_() const { return static_cast<IDFI2CBus *>(preferences::nvs_slots_find("i2c_buses", this->slot_)); }
  void fail_(const char *problem) { this->error_trigger_.trigger(std::string(problem != nullptr ? problem : "")); }

  const char *slot_;
  Trigger<std::string> error_trigger_;
};

template<typename... Ts> class BusSaveAction : public Action<Ts...>, public BusActionBase {
 public:
  explicit BusSaveAction(const char *slot) : BusActionBase(slot) {}
  TEMPLATABLE_VALUE(int, sda)
  TEMPLATABLE_VALUE(int, scl)
  TEMPLATABLE_VALUE(uint32_t, frequency)
  TEMPLATABLE_VALUE(bool, pullup)

  Trigger<> *get_saved_trigger() { return &this->saved_trigger_; }

  void play(const Ts &...x) override {
    IDFI2CBus *bus = this->bus_();
    if (bus == nullptr) {
      this->fail_("no bus");
      return;
    }
    const char *problem = bus->bus_save(
        this->sda_.value(x...), this->scl_.value(x...), this->frequency_.value(x...), this->pullup_.value(x...),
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
    IDFI2CBus *bus = this->bus_();
    if (bus == nullptr) {
      this->fail_("no bus");
      return;
    }
    const char *problem = bus->bus_remove(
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

  Trigger<int, int, uint32_t, bool, bool, bool> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    IDFI2CBus *bus = this->bus_();
    if (bus == nullptr) {
      this->fail_("no bus");
      return;
    }
    const char *problem = bus->bus_read(
        [this, bus](const char *error, const char *const *values) {
          if (error != nullptr || values == nullptr) {
            this->fail_(error != nullptr ? error : "no values");
            return;
          }
          const int sda = values[0][0] != '\0' ? std::atoi(values[0]) : -1;
          const int scl = values[1][0] != '\0' ? std::atoi(values[1]) : -1;
          const uint32_t frequency = static_cast<uint32_t>(std::strtoul(values[2], nullptr, 10));
          const bool pullup = values[3][0] == '1';
          const bool board = values[4][0] == '1';
          this->read_trigger_.trigger(sda, scl, frequency, pullup, board, bus->slot_ready() && bus->is_configured());
        },
        this->owner_());
    if (problem != nullptr)
      this->fail_(problem);
  }

 protected:
  Trigger<int, int, uint32_t, bool, bool, bool> read_trigger_;
};

}

#endif
