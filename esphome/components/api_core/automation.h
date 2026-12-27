#pragma once

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "esphome/core/automation.h"
#include "esphome/core/entity_base.h"
#include "entity_settings.h"

namespace esphome::api_core {

inline const char *settings_kind(int kind) {
  return kind >= 0 && kind < 256 ? EntitySettings::kind_at(static_cast<uint8_t>(kind)) : nullptr;
}

inline uint8_t settings_way_bit(int way) {
  static const uint8_t BITS[] = {ENTITY_API_OFF, ENTITY_MQTT_OFF, ENTITY_WEB_OFF};
  return way >= 0 && way < 3 ? BITS[way] : 0;
}

inline EntityBase *settings_entity(int index, int kind, int group, const char **kind_out = nullptr) {
  if (index < 0 || index > 0xFFFF)
    return nullptr;
  return global_entity_settings.entity_at(static_cast<uint16_t>(index), kind_out, settings_kind(kind),
                                          global_entity_settings.group_id_at(group));
}

template<typename... Ts> class WatchAction : public Action<Ts...> {
 public:
  Trigger<> *get_change_trigger() { return &this->change_trigger_; }
  void play(const Ts &...x) override {
    if (this->hooked_)
      return;
    this->hooked_ = true;
    global_entity_settings.add_on_revision_callback([this]() { this->change_trigger_.trigger(); });
  }

 protected:
  bool hooked_{false};
  Trigger<> change_trigger_;
};

template<typename... Ts> class SettingsReadAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, kind)
  TEMPLATABLE_VALUE(int, group)
  TEMPLATABLE_VALUE(int, page)
  TEMPLATABLE_VALUE(int, page_size)
  TEMPLATABLE_VALUE(bool, groups)

  Trigger<bool, bool, bool, int, int, int, int, int> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<bool, bool, bool> *get_groups_trigger() { return &this->groups_trigger_; }
  Trigger<> *get_empty_trigger() { return &this->empty_trigger_; }

  void play(const Ts &...x) override {
    auto &settings = global_entity_settings;
    settings.load();
    const uint8_t ways = settings.ways();
    if (ways == 0) {
      this->empty_trigger_.trigger();
      return;
    }
    if (this->groups_.value(x...)) {
      this->groups_trigger_.trigger((ways & ENTITY_API_OFF) != 0, (ways & ENTITY_MQTT_OFF) != 0,
                                    (ways & ENTITY_WEB_OFF) != 0);
      return;
    }
    const int count = settings.entity_count(settings_kind(this->kind_.value(x...)),
                                            settings.group_id_at(this->group_.value(x...)));
    const int size = std::max(1, this->page_size_.value(x...));
    const int pages = std::max(1, (count + size - 1) / size);
    const int page = std::clamp(this->page_.value(x...), 0, pages - 1);
    const int first = page * size;
    this->read_trigger_.trigger((ways & ENTITY_API_OFF) != 0, (ways & ENTITY_MQTT_OFF) != 0,
                                (ways & ENTITY_WEB_OFF) != 0, count, page, pages, first,
                                std::min(count, first + size));
  }

 protected:
  Trigger<bool, bool, bool, int, int, int, int, int> read_trigger_;
  Trigger<bool, bool, bool> groups_trigger_;
  Trigger<> empty_trigger_;
};

template<typename... Ts> class GroupsReadAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, page)
  TEMPLATABLE_VALUE(int, page_size)
  TEMPLATABLE_VALUE(std::string, first_option)

  Trigger<int, int, int, int, int, std::string> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    auto &settings = global_entity_settings;
    settings.load();
    const int count = settings.group_count();
    const int size = std::max(1, this->page_size_.value(x...));
    const int pages = std::max(1, (count + size - 1) / size);
    const int page = std::clamp(this->page_.value(x...), 0, pages - 1);
    const int first = page * size;
    std::string options = this->first_option_.value(x...);
    for (uint8_t g = 0; g < settings.group_count(); g++) {
      options += '\n';
      options += settings.group_name(g);
    }
    this->read_trigger_.trigger(count, page, pages, first, std::min(count, first + size), options);
  }

 protected:
  Trigger<int, int, int, int, int, std::string> read_trigger_;
};

template<typename... Ts> class EntityReadAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, kind)
  TEMPLATABLE_VALUE(int, group)

  Trigger<std::string, std::string, bool, bool, bool, int> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<> *get_empty_trigger() { return &this->empty_trigger_; }

  void play(const Ts &...x) override {
    auto &settings = global_entity_settings;
    const char *kind = nullptr;
    EntityBase *entity = settings_entity(this->index_.value(x...), this->kind_.value(x...), this->group_.value(x...),
                                         &kind);
    if (entity == nullptr) {
      this->empty_trigger_.trigger();
      return;
    }
    char name_buffer[ENTITY_NAME_BUF_SIZE];
    const StringRef name = entity->get_name_to(name_buffer);
    const uint8_t off = settings.off(entity);
    this->read_trigger_.trigger(std::string(name.c_str(), name.size()), std::string(EntitySettings::kind_title(kind)),
                                (off & ENTITY_API_OFF) == 0, (off & ENTITY_MQTT_OFF) == 0, (off & ENTITY_WEB_OFF) == 0,
                                settings.group_index(settings.web_group(entity)));
  }

 protected:
  Trigger<std::string, std::string, bool, bool, bool, int> read_trigger_;
  Trigger<> empty_trigger_;
};

template<typename... Ts> class KindReadAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, kind)

  Trigger<std::string, int> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<> *get_empty_trigger() { return &this->empty_trigger_; }

  void play(const Ts &...x) override {
    const char *kind = settings_kind(this->kind_.value(x...));
    if (kind == nullptr) {
      this->empty_trigger_.trigger();
      return;
    }
    this->read_trigger_.trigger(std::string(EntitySettings::kind_title(kind)),
                                global_entity_settings.entity_count(kind));
  }

 protected:
  Trigger<std::string, int> read_trigger_;
  Trigger<> empty_trigger_;
};

template<typename... Ts> class GroupReadAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, group)

  Trigger<std::string, int, int> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<> *get_empty_trigger() { return &this->empty_trigger_; }

  void play(const Ts &...x) override {
    auto &settings = global_entity_settings;
    const int group = this->group_.value(x...);
    if (group < 0 || group >= settings.group_count()) {
      this->empty_trigger_.trigger();
      return;
    }
    this->read_trigger_.trigger(std::string(settings.group_name(static_cast<uint8_t>(group))), group,
                                settings.group_count());
  }

 protected:
  Trigger<std::string, int, int> read_trigger_;
  Trigger<> empty_trigger_;
};

template<typename... Ts> class EntityToggleAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, kind)
  TEMPLATABLE_VALUE(int, group)
  TEMPLATABLE_VALUE(int, way)

  void play(const Ts &...x) override {
    const uint8_t bit = settings_way_bit(this->way_.value(x...));
    EntityBase *entity = settings_entity(this->index_.value(x...), this->kind_.value(x...), this->group_.value(x...));
    if (bit == 0 || entity == nullptr)
      return;
    global_entity_settings.set_off(entity, global_entity_settings.off(entity) ^ bit);
  }
};

template<typename... Ts> class EntitiesToggleAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, kind)
  TEMPLATABLE_VALUE(int, group)
  TEMPLATABLE_VALUE(int, way)

  void play(const Ts &...x) override {
    auto &settings = global_entity_settings;
    const uint8_t bit = settings_way_bit(this->way_.value(x...));
    if (bit == 0)
      return;
    const char *kind = settings_kind(this->kind_.value(x...));
    const int group = settings.group_id_at(this->group_.value(x...));
    const int count = settings.entity_count(kind, group);
    bool all_on = true;
    for (int i = 0; i < count && all_on; i++) {
      EntityBase *entity = settings.entity_at(static_cast<uint16_t>(i), nullptr, kind, group);
      all_on = entity == nullptr || (settings.off(entity) & bit) == 0;
    }
    for (int i = 0; i < count; i++) {
      EntityBase *entity = settings.entity_at(static_cast<uint16_t>(i), nullptr, kind, group);
      if (entity == nullptr)
        continue;
      const uint8_t off = settings.off(entity);
      settings.set_off(entity, all_on ? static_cast<uint8_t>(off | bit) : static_cast<uint8_t>(off & ~bit), false);
    }
    settings.save();
  }
};

template<typename... Ts> class EntitiesResetAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, kind)
  TEMPLATABLE_VALUE(int, group)

  void play(const Ts &...x) override {
    auto &settings = global_entity_settings;
    const char *kind = settings_kind(this->kind_.value(x...));
    const int group = settings.group_id_at(this->group_.value(x...));
    for (int i = settings.entity_count(kind, group) - 1; i >= 0; i--) {
      EntityBase *entity = settings.entity_at(static_cast<uint16_t>(i), nullptr, kind, group);
      if (entity != nullptr)
        settings.reset(entity, false);
    }
    settings.save();
  }
};

template<typename... Ts> class EntityWebGroupAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, index)
  TEMPLATABLE_VALUE(int, kind)
  TEMPLATABLE_VALUE(int, group)
  TEMPLATABLE_VALUE(int, web_group)

  void play(const Ts &...x) override {
    auto &settings = global_entity_settings;
    EntityBase *entity = settings_entity(this->index_.value(x...), this->kind_.value(x...), this->group_.value(x...));
    if (entity == nullptr)
      return;
    const int id = settings.group_id_at(this->web_group_.value(x...));
    settings.set_web_group(entity, id < 0 ? EntitySettings::GROUP_DEFAULT : static_cast<uint8_t>(id));
  }
};

template<typename... Ts> class GroupAddAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(std::string, prefix)

  void play(const Ts &...x) override {
    auto &settings = global_entity_settings;
    char name[EntitySettings::GROUP_NAME_SIZE];
    snprintf(name, sizeof(name), "%s %u", this->prefix_.value(x...).c_str(),
             static_cast<unsigned>(settings.group_count() + 1));
    settings.add_group(name);
  }
};

template<typename... Ts> class GroupRenameAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, group)
  TEMPLATABLE_VALUE(std::string, name)

  void play(const Ts &...x) override {
    auto &settings = global_entity_settings;
    const int group = this->group_.value(x...);
    const std::string name = this->name_.value(x...);
    if (group < 0 || group >= settings.group_count() ||
        std::strcmp(name.c_str(), settings.group_name(static_cast<uint8_t>(group))) == 0)
      return;
    settings.rename_group(static_cast<uint8_t>(group), name.c_str());
  }
};

template<typename... Ts> class GroupMoveAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, group)
  TEMPLATABLE_VALUE(int, by)

  void play(const Ts &...x) override {
    const int group = this->group_.value(x...);
    const int by = this->by_.value(x...);
    if (group < 0 || group >= global_entity_settings.group_count() || by < -1 || by > 1)
      return;
    global_entity_settings.move_group(static_cast<uint8_t>(group), static_cast<int8_t>(by));
  }
};

template<typename... Ts> class GroupRemoveAction : public Action<Ts...> {
 public:
  TEMPLATABLE_VALUE(int, group)

  void play(const Ts &...x) override {
    const int group = this->group_.value(x...);
    if (group < 0 || group >= global_entity_settings.group_count())
      return;
    global_entity_settings.remove_group(static_cast<uint8_t>(group));
  }
};

}
