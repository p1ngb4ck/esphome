#pragma once

#include "esphome/core/defines.h"

#if defined(USE_PACKAGE_MANAGER) && defined(USE_JSON)

#include "package_manager.h"
#include "pin_hub.h"

#include "esphome/components/json/json_util.h"
#include "esphome/core/automation.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace esphome::package_manager {

static constexpr const char *HUB_TITLE_PREFIX = "IO expander ";
static constexpr int I2C_ADDRESS_FIRST = 0x08;
static constexpr int I2C_ADDRESS_LAST = 0x77;

struct HubBusName {
  const char *id;
  const char *label;
};

struct HubWiring {
  std::string bus_path;
  std::string bus;
  std::string value_path;
  std::string value;
  std::vector<std::string> buses;
  std::vector<std::string> pins;
  bool spi{false};
};

inline std::string hub_user_title(PackageManager *pm, const char *name) {
  std::string title = name;
  pm->for_each([&](const Package &p) {
    if (std::strcmp(p.name, name) == 0)
      title = pm->title(p);
  });
  return title;
}

inline std::string hub_title(PackageManager *pm, const char *name) {
  std::string title = hub_user_title(pm, name);
  if (title.rfind(HUB_TITLE_PREFIX, 0) == 0)
    title.erase(0, std::strlen(HUB_TITLE_PREFIX));
  return title;
}

inline std::vector<PinHub *> hubs_sorted(PackageManager *pm) {
  std::vector<PinHub *> hubs;
  for (PinHub *hub = pin_hub_first(); hub != nullptr; hub = hub->next)
    hubs.push_back(hub);
  std::sort(hubs.begin(), hubs.end(), [pm](const PinHub *a, const PinHub *b) {
    const bool board_a = pm->is_core(a->name());
    const bool board_b = pm->is_core(b->name());
    return board_a != board_b ? board_a : std::strcmp(a->name(), b->name()) < 0;
  });
  return hubs;
}

inline HubWiring hub_wiring(PackageManager *pm, const std::string &name) {
  HubWiring wiring;
  json::JsonBuilder doc;
  JsonObject root = doc.root();
  pm->dump_options(name, root);
  JsonArray options = root["options"].as<JsonArray>();
  for (JsonObject o : options) {
    const std::string path = o["path"] | "";
    const size_t at = path.find(".0.");
    if (at == std::string::npos)
      continue;
    const std::string key = path.substr(at + 3);
    const bool bus = key == "i2c_id" || key == "spi_id";
    if (!bus && key != "address" && key != "cs_pin")
      continue;
    const char *set = o["set"] | "";
    const std::string current = set[0] != '\0' ? std::string(set) : std::string(o["value"] | "");
    std::vector<std::string> allowed;
    if (key != "address") {
      JsonArray list = o["allowed"].as<JsonArray>();
      for (JsonVariant v : list)
        allowed.push_back(v.as<std::string>());
    }
    if (bus) {
      wiring.spi = key == "spi_id";
      wiring.bus_path = path;
      wiring.bus = current;
      wiring.buses = std::move(allowed);
    } else {
      wiring.spi = wiring.spi || key == "cs_pin";
      wiring.value_path = path;
      wiring.value = current;
      wiring.pins = std::move(allowed);
    }
  }
  return wiring;
}

inline std::string hub_bus_label(const std::vector<HubBusName> &names, const std::string &id) {
  for (const HubBusName &name : names) {
    if (id == name.id)
      return name.label;
  }
  return id;
}

inline std::string hub_bus_id(const std::vector<HubBusName> &names, const std::string &label) {
  for (const HubBusName &name : names) {
    if (label == name.label)
      return name.id;
  }
  return label;
}

inline void hub_add_choice(std::string &choices, int &count, int &selected, const std::string &item, bool chosen) {
  if (count > 0)
    choices += '\n';
  choices += item;
  if (chosen)
    selected = count;
  count++;
}

template<typename... Ts> class PinHubsReadAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(int, row)
  void add_bus(const char *id, const char *label) { this->buses_.push_back(HubBusName{id, label}); }
  Trigger<std::string, std::string, bool, bool, bool> *get_expander_trigger() { return &this->expander_trigger_; }
  Trigger<int, std::string, bool> *get_pin_trigger() { return &this->pin_trigger_; }
  TEMPLATABLE_VALUE(std::string, name)
  Trigger<int, std::string, std::string, bool> *get_done_trigger() { return &this->done_trigger_; }

  void play(const Ts &...x) override {
    PackageManager *pm = this->parent_;
    if (pm == nullptr)
      return;
    const std::vector<PinHub *> hubs = hubs_sorted(pm);
    const int count = static_cast<int>(hubs.size());
    if (count == 0) {
      this->done_trigger_.trigger(0, std::string(), std::string(), false);
      return;
    }
    int row = std::min(this->row_.value(x...), count - 1);
    if (row < 0) {
      const std::string shown = this->name_.value(x...);
      row = 0;
      for (int i = 0; i < count; i++) {
        if (shown == hubs[i]->name())
          row = i;
      }
    }
    for (int i = 0; i < count; i++) {
      const char *name = hubs[i]->name();
      const HubWiring wiring = hub_wiring(pm, name);
      const bool board = pm->is_core(name);
      std::string detail = hub_bus_label(this->buses_, wiring.bus);
      if (!wiring.value.empty())
        detail += (detail.empty() ? "" : ", ") + wiring.value;
      const bool editable = !board && !(wiring.bus_path.empty() && wiring.value_path.empty());
      this->expander_trigger_.trigger(hub_title(pm, name), detail, board, editable, i == row);
    }
    const PinHub *hub = hubs[row];
    for (int pin = 0; pin < PIN_HUB_PINS_MAX; pin++) {
      if (!hub->has(pin))
        continue;
      const char *user = hub->holder(pin);
      const bool fixed = user != nullptr && std::strcmp(user, hub->name()) == 0;
      this->pin_trigger_.trigger(pin, user != nullptr && !fixed ? hub_user_title(pm, user) : std::string(), fixed);
    }
    this->done_trigger_.trigger(count, hub->name(), hub_title(pm, hub->name()), pm->is_core(hub->name()));
  }

 protected:
  std::vector<HubBusName> buses_;
  Trigger<std::string, std::string, bool, bool, bool> expander_trigger_;
  Trigger<int, std::string, bool> pin_trigger_;
  Trigger<int, std::string, std::string, bool> done_trigger_;
};

template<typename... Ts> class PinHubWiringReadAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(int, row)
  void add_bus(const char *id, const char *label) { this->buses_.push_back(HubBusName{id, label}); }
  using ReadTrigger = Trigger<std::string, std::string, bool, std::string, int, std::string, int>;
  ReadTrigger *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    PackageManager *pm = this->parent_;
    if (pm == nullptr)
      return;
    const std::vector<PinHub *> hubs = hubs_sorted(pm);
    const int row = this->row_.value(x...);
    if (row < 0 || row >= static_cast<int>(hubs.size()) || pm->is_core(hubs[row]->name()))
      return;
    const std::string name = hubs[row]->name();
    const HubWiring wiring = hub_wiring(pm, name);

    std::string buses;
    int bus_count = 0;
    int bus = 0;
    bool listed = wiring.bus_path.empty();
    for (const std::string &id : wiring.buses) {
      const bool current = id == wiring.bus;
      const std::string label = hub_bus_label(this->buses_, id);
      if (label == id && !current)
        continue;
      listed = listed || current;
      hub_add_choice(buses, bus_count, bus, label, current);
    }
    if (!listed)
      hub_add_choice(buses, bus_count, bus, hub_bus_label(this->buses_, wiring.bus), true);

    std::string values;
    int value_count = 0;
    int value = 0;
    if (!wiring.value_path.empty() && wiring.spi) {
      const std::string own = name + ":";
      if (std::find(wiring.pins.begin(), wiring.pins.end(), wiring.value) == wiring.pins.end())
        hub_add_choice(values, value_count, value, wiring.value, true);
      for (const std::string &pin : wiring.pins) {
        if (pin.rfind(own, 0) != 0)
          hub_add_choice(values, value_count, value, pin, pin == wiring.value);
      }
    } else if (!wiring.value_path.empty()) {
      const long current = std::strtol(wiring.value.c_str(), nullptr, 0);
      for (int address = I2C_ADDRESS_FIRST; address <= I2C_ADDRESS_LAST; address++) {
        char text[8];
        snprintf(text, sizeof(text), "0x%02X", address);
        hub_add_choice(values, value_count, value, text, address == current);
      }
    }
    this->read_trigger_.trigger(name, hub_title(pm, name.c_str()), wiring.spi, buses, bus, values, value);
  }

 protected:
  std::vector<HubBusName> buses_;
  ReadTrigger read_trigger_;
};

template<typename... Ts> class PinHubWiringSaveAction : public Action<Ts...>, public Parented<PackageManager> {
 public:
  TEMPLATABLE_VALUE(std::string, name)
  TEMPLATABLE_VALUE(std::string, bus)
  TEMPLATABLE_VALUE(std::string, value)
  void add_bus(const char *id, const char *label) { this->buses_.push_back(HubBusName{id, label}); }
  Trigger<> *get_saved_trigger() { return &this->saved_trigger_; }
  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }

  void play(const Ts &...x) override {
    PackageManager *pm = this->parent_;
    if (pm == nullptr) {
      this->error_trigger_.trigger(std::string("no package manager"));
      return;
    }
    const std::string name = this->name_.value(x...);
    const std::string bus = hub_bus_id(this->buses_, this->bus_.value(x...));
    const std::string value = this->value_.value(x...);
    const HubWiring wiring = hub_wiring(pm, name);
    if (wiring.bus_path.empty() && wiring.value_path.empty()) {
      this->error_trigger_.trigger(name + " is not installed");
      return;
    }
    if (!this->store_(pm, name, wiring.bus_path, wiring.bus, bus) ||
        !this->store_(pm, name, wiring.value_path, wiring.value, value)) {
      this->error_trigger_.trigger(std::string(pm->last_error()));
      return;
    }
    this->saved_trigger_.trigger();
  }

 protected:
  bool store_(PackageManager *pm, const std::string &name, const std::string &path, const std::string &current,
              const std::string &wanted) {
    return path.empty() || wanted.empty() || wanted == current || pm->set_option(name, path, wanted);
  }

  std::vector<HubBusName> buses_;
  Trigger<> saved_trigger_;
  Trigger<std::string> error_trigger_;
};

}

#endif
