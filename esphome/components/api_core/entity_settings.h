#pragma once

#include "esphome/core/defines.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

namespace esphome {

class EntitySettings {
 public:
  static constexpr uint8_t GROUP_DEFAULT = 0xFF;
  static constexpr uint8_t GROUP_NAME_SIZE = 23;
  static constexpr uint8_t DEFAULT_GROUPS_MAX = 128;

  void load();
  bool loaded() const { return this->loaded_; }
  bool has_saved() const { return this->had_saved_; }
  void apply(EntityBase *entity);
  uint8_t off(const EntityBase *entity) const;
  uint8_t default_off(const EntityBase *entity) const;
  uint8_t web_group(const EntityBase *entity) const;
  const char *default_group(const EntityBase *entity) const;
  const char *group_of(const EntityBase *entity) const;
  uint8_t default_groups(const char **names, uint8_t size, uint8_t off_mask = 0) const;
  EntityBase *entity_by_key(const char *kind, uint32_t key) const;
  static uint32_t key_of(const EntityBase *entity) { return key_of_(entity); }
  using ConfigGroup = const char *(*)(void *context, const EntityBase *entity);
  void set_config_group(ConfigGroup lookup, void *context);
  void set_off(EntityBase *entity, uint8_t off, bool save = true);
  void set_web_group(EntityBase *entity, uint8_t group, bool save = true);
  void reset(EntityBase *entity, bool save = true);
  void save();

  uint16_t entity_count(const char *kind = nullptr, int group = -1) const;
  EntityBase *entity_at(uint16_t index, const char **kind_out = nullptr, const char *kind = nullptr,
                        int group = -1) const;
  static const char *kind_at(uint8_t index);
  static const char *kind_title(const char *kind);
  int group_id_at(int index) const;
  uint16_t revision() const { return this->revision_; }
  uint8_t ways() const { return this->ways_; }
  void sign_on(uint8_t way, bool publish_all = true);

  uint8_t group_count() const { return this->group_count_; }
  uint8_t group_id(uint8_t index) const { return this->groups_[index].id; }
  const char *group_name(uint8_t index) const { return this->groups_[index].name; }
  int group_index(uint8_t id) const;
  bool add_group(const char *name);
  bool rename_group(uint8_t index, const char *name);
  void remove_group(uint8_t index);
  void move_group(uint8_t index, int8_t by);

  template<typename F> void add_on_change_callback(F &&callback) { this->callbacks_.add(std::forward<F>(callback)); }
  template<typename F> void add_on_revision_callback(F &&callback) {
    this->revision_callbacks_.add(std::forward<F>(callback));
  }

 protected:
  void bump_();
  struct __attribute__((packed)) Record {
    uint32_t key;
    uint8_t off;
    uint8_t default_off;
    uint8_t group;
  };
  struct Group {
    uint8_t id;
    char name[GROUP_NAME_SIZE];
  };
  struct Store {
    ESPPreferenceObject *prefs{nullptr};
    uint16_t count{0};
  };
  static constexpr uint16_t CHUNK = 16;
  static constexpr uint8_t GROUP_CHUNK = 4;

  static uint32_t key_of_(const EntityBase *entity);
  uint8_t base_(const EntityBase *entity) const {
    return entity->get_publish_off() | (this->default_off_ & ENTITY_WEB_OFF);
  }
  Record *find_(const EntityBase *entity) const;
  Record *add_(const EntityBase *entity);
  void drop_(Record *record);
  void changed_(EntityBase *entity, uint8_t before, bool save);
  ESPPreferenceObject *chunk_(Store &store, uint16_t chunk, size_t size, const char *name);
  void load_groups_();
  void save_groups_();
  void apply_all_();
  void default_all_(uint8_t way, bool off);
  void default_one_(EntityBase *entity, uint8_t way, bool off);
  static void sign_off_(void *target, void *first, void *second);
  static void clear_config_group_(void *target, void *first, void *second);

  Record *records_{nullptr};
  Group *groups_{nullptr};
  ConfigGroup config_group_{nullptr};
  void *config_group_context_{nullptr};
  Store record_store_;
  Store group_store_;
  LazyCallbackManager<void(EntityBase *)> callbacks_;
  LazyCallbackManager<void()> revision_callbacks_;
  uint16_t count_{0};
  uint16_t capacity_{0};
  uint16_t revision_{0};
  uint8_t group_count_{0};
  uint8_t group_capacity_{0};
  bool loaded_{false};
  bool had_saved_{false};
  uint8_t ways_{0};
  uint8_t default_off_{0};
};

extern EntitySettings global_entity_settings;

}
