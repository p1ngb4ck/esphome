#include "commands.h"

#ifdef USE_API_CORE_COMMANDS

#include "entity_settings.h"

#include "esphome/components/json/json_util.h"
#include "esphome/core/commands.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace esphome::api_core {

enum GroupRun : uint8_t {
  RUN_GROUPS,
  RUN_LIST,
  RUN_SET,
  RUN_PUBLISHING_LIST,
  RUN_PUBLISHING_SET,
  RUN_PUBLISHING_RESET,
  RUN_PUBLISHING_RESET_ALL,
  RUN_PUBLISHING_ALL,
  RUN_PUBLISHING_GROUP_ADD,
  RUN_PUBLISHING_GROUP_RENAME,
  RUN_PUBLISHING_GROUP_REMOVE,
  RUN_PUBLISHING_GROUP_MOVE,
};

static constexpr uint8_t COMMAND_ARGS_MAX = 4;
static constexpr uint16_t PAGE = 32;
static const char *const NOT_CHANGED = "not changed: unknown entity or group";

struct GroupCommand {
  const char *name;
  const char *args[COMMAND_ARGS_MAX];
  CommandArgType types[COMMAND_ARGS_MAX];
  uint8_t count;
  uint8_t run;
};

static constexpr GroupCommand COMMANDS[] = {
    {"entity_groups", {}, {}, 0, RUN_GROUPS},
    {"entity_group_list",
     {"kind", "offset", "category"},
     {COMMAND_ARG_STRING, COMMAND_ARG_INT, COMMAND_ARG_STRING},
     3,
     RUN_LIST},
    {"entity_group_set",
     {"kind", "key", "group"},
     {COMMAND_ARG_STRING, COMMAND_ARG_STRING, COMMAND_ARG_STRING},
     3,
     RUN_SET},
    {"publishing_list",
     {"kind", "group", "offset"},
     {COMMAND_ARG_STRING, COMMAND_ARG_INT, COMMAND_ARG_INT},
     3,
     RUN_PUBLISHING_LIST},
    {"publishing_set",
     {"kind", "key", "off", "group"},
     {COMMAND_ARG_STRING, COMMAND_ARG_STRING, COMMAND_ARG_INT, COMMAND_ARG_INT},
     4,
     RUN_PUBLISHING_SET},
    {"publishing_reset", {"kind", "key"}, {COMMAND_ARG_STRING, COMMAND_ARG_STRING}, 2, RUN_PUBLISHING_RESET},
    {"publishing_reset_all", {"kind", "group"}, {COMMAND_ARG_STRING, COMMAND_ARG_INT}, 2, RUN_PUBLISHING_RESET_ALL},
    {"publishing_all",
     {"way", "on", "kind", "group"},
     {COMMAND_ARG_INT, COMMAND_ARG_BOOL, COMMAND_ARG_STRING, COMMAND_ARG_INT},
     4,
     RUN_PUBLISHING_ALL},
    {"publishing_group_add", {"name"}, {COMMAND_ARG_STRING}, 1, RUN_PUBLISHING_GROUP_ADD},
    {"publishing_group_rename", {"id", "name"}, {COMMAND_ARG_INT, COMMAND_ARG_STRING}, 2, RUN_PUBLISHING_GROUP_RENAME},
    {"publishing_group_remove", {"id"}, {COMMAND_ARG_INT}, 1, RUN_PUBLISHING_GROUP_REMOVE},
    {"publishing_group_move", {"id", "by"}, {COMMAND_ARG_INT, COMMAND_ARG_INT}, 2, RUN_PUBLISHING_GROUP_MOVE},
};

static constexpr uint16_t COMMAND_COUNT = sizeof(COMMANDS) / sizeof(COMMANDS[0]);

static size_t copy_text(const char *text, char *buffer, size_t size) {
  if (size == 0)
    return 0;
  const size_t length = std::min<size_t>(strlen(text), size - 1);
  std::memcpy(buffer, text, length);
  buffer[length] = '\0';
  return length;
}

static const char *text_arg(JsonObjectConst args, const char *name) {
  const char *text = args[name].as<const char *>();
  return text != nullptr ? text : "";
}

static bool key_arg(JsonVariantConst value, uint32_t &key) {
  if (value.is<const char *>()) {
    const char *text = value.as<const char *>();
    char *end = nullptr;
    key = static_cast<uint32_t>(strtoul(text, &end, 10));
    return end != text && *end == '\0';
  }
  if (!value.is<uint32_t>())
    return false;
  key = value.as<uint32_t>();
  return true;
}

static int int_arg(JsonVariantConst value, int fallback) {
  if (value.is<int>())
    return value.as<int>();
  if (value.is<const char *>()) {
    const char *text = value.as<const char *>();
    char *end = nullptr;
    const long parsed = strtol(text, &end, 10);
    if (end != text && *end == '\0')
      return static_cast<int>(parsed);
  }
  return fallback;
}

static bool category_matches(const EntityBase *entity, const char *category) {
  if (category[0] == '\0')
    return true;
  const EntityCategory value = entity->get_entity_category();
  if (strcmp(category, "config") == 0)
    return value == ENTITY_CATEGORY_CONFIG;
  if (strcmp(category, "diagnostic") == 0)
    return value == ENTITY_CATEGORY_DIAGNOSTIC;
  return value == ENTITY_CATEGORY_NONE;
}

static void respond_json(uint32_t call_id, json::JsonBuilder &builder) {
  auto text = builder.serialize();
  global_commands.respond(call_id, true, "", reinterpret_cast<const uint8_t *>(text.data()), text.size());
}

__attribute__((noinline)) static bool answer_groups(uint32_t call_id, const char **problem) {
  const EntitySettings &settings = global_entity_settings;
  RAMAllocator<const char *> allocator(RAMAllocator<const char *>::ALLOC_EXTERNAL);
  const char **names = allocator.allocate(EntitySettings::DEFAULT_GROUPS_MAX);
  if (names == nullptr) {
    *problem = "no memory";
    return false;
  }
  const uint8_t used = settings.default_groups(names, EntitySettings::DEFAULT_GROUPS_MAX);
  {
    json::JsonBuilder builder;
    JsonObject root = builder.root();
    JsonArray groups = root["groups"].to<JsonArray>();
    for (uint8_t i = 0; i < settings.group_count(); i++) {
      JsonObject group = groups.add<JsonObject>();
      group["id"] = settings.group_id(i);
      group["name"] = settings.group_name(i);
    }
    JsonArray defaults = root["defaults"].to<JsonArray>();
    for (uint8_t i = 0; i < used; i++)
      defaults.add(names[i]);
    respond_json(call_id, builder);
  }
  allocator.deallocate(names, EntitySettings::DEFAULT_GROUPS_MAX);
  return true;
}

__attribute__((noinline)) static void answer_list(uint32_t call_id, const char *kind, uint16_t offset,
                                                  const char *category) {
  const EntitySettings &settings = global_entity_settings;
  if (kind[0] == '\0')
    kind = nullptr;
  json::JsonBuilder builder;
  JsonObject root = builder.root();
  const uint16_t total = settings.entity_count(kind);
  root["offset"] = offset;
  root["page"] = PAGE;
  JsonArray entities = root["entities"].to<JsonArray>();
  char name[ENTITY_NAME_BUF_SIZE];
  uint16_t count = 0;
  for (uint16_t i = 0; i < total; i++) {
    const char *entity_kind = nullptr;
    EntityBase *entity = settings.entity_at(i, &entity_kind, kind);
    if (entity == nullptr)
      break;
    if (!category_matches(entity, category))
      continue;
    const uint16_t at = count++;
    if (at < offset || at >= static_cast<uint32_t>(offset) + PAGE)
      continue;
    const uint8_t id = settings.web_group(entity);
    JsonObject item = entities.add<JsonObject>();
    item["key"] = EntitySettings::key_of(entity);
    item["kind"] = entity_kind;
    item["name"] = entity->get_name_to(name).c_str();
    item["group"] = settings.group_of(entity);
    item["id"] = settings.group_index(id) >= 0 ? id : EntitySettings::GROUP_DEFAULT;
    item["off"] = settings.off(entity);
  }
  root["count"] = count;
  respond_json(call_id, builder);
}

static bool set_group(JsonObjectConst args, const GroupCommand &command, const char **problem) {
  EntitySettings &settings = global_entity_settings;
  uint32_t key = 0;
  if (!key_arg(args[command.args[1]], key) || args[command.args[2]].isNull()) {
    *problem = "missing argument";
    return false;
  }
  EntityBase *entity = settings.entity_by_key(text_arg(args, command.args[0]), key);
  if (entity == nullptr) {
    *problem = "unknown entity";
    return false;
  }
  const char *name = text_arg(args, command.args[2]);
  uint8_t group = EntitySettings::GROUP_DEFAULT;
  if (name[0] != '\0') {
    for (uint8_t i = 0; i < settings.group_count() && group == EntitySettings::GROUP_DEFAULT; i++) {
      if (strcmp(settings.group_name(i), name) == 0)
        group = settings.group_id(i);
    }
    if (group == EntitySettings::GROUP_DEFAULT) {
      *problem = "unknown group";
      return false;
    }
  }
  settings.set_web_group(entity, group);
  return true;
}

__attribute__((noinline)) static void answer_publishing(uint32_t call_id, const char *kind, int group,
                                                        uint16_t offset) {
  const EntitySettings &settings = global_entity_settings;
  if (kind[0] == '\0')
    kind = nullptr;
  json::JsonBuilder builder;
  JsonObject root = builder.root();
  const uint16_t count = settings.entity_count(kind, group);
  root["revision"] = settings.revision();
  root["count"] = count;
  root["offset"] = offset;
  root["page"] = PAGE;
  JsonObject ways = root["ways"].to<JsonObject>();
  if ((settings.ways() & ENTITY_API_OFF) != 0)
    ways["api"] = ENTITY_API_OFF;
  if ((settings.ways() & ENTITY_MQTT_OFF) != 0)
    ways["mqtt"] = ENTITY_MQTT_OFF;
  if ((settings.ways() & ENTITY_WEB_OFF) != 0)
    ways["web"] = ENTITY_WEB_OFF;
  JsonArray kinds = root["kinds"].to<JsonArray>();
  for (uint8_t i = 0; EntitySettings::kind_at(i) != nullptr; i++) {
    if (settings.entity_count(EntitySettings::kind_at(i)) > 0)
      kinds.add(EntitySettings::kind_at(i));
  }
  JsonArray groups = root["groups"].to<JsonArray>();
  for (uint8_t i = 0; i < settings.group_count(); i++) {
    JsonObject item = groups.add<JsonObject>();
    item["id"] = settings.group_id(i);
    item["name"] = settings.group_name(i);
  }
  JsonArray entities = root["entities"].to<JsonArray>();
  char name[ENTITY_NAME_BUF_SIZE];
  for (uint32_t i = offset; i < count && i < static_cast<uint32_t>(offset) + PAGE; i++) {
    const char *entity_kind = nullptr;
    EntityBase *entity = settings.entity_at(static_cast<uint16_t>(i), &entity_kind, kind, group);
    if (entity == nullptr)
      break;
    JsonObject item = entities.add<JsonObject>();
    item["key"] = EntitySettings::key_of(entity);
    item["kind"] = entity_kind;
    item["name"] = entity->get_name_to(name).c_str();
    item["off"] = settings.off(entity);
    item["default"] = settings.default_off(entity);
    item["group"] = settings.web_group(entity);
    item["group_name"] = settings.group_of(entity);
  }
  respond_json(call_id, builder);
}

static EntityBase *entity_arg(JsonObjectConst args) {
  uint32_t key = 0;
  if (!key_arg(args["key"], key))
    return nullptr;
  return global_entity_settings.entity_by_key(text_arg(args, "kind"), key);
}

static bool publishing_set(JsonObjectConst args) {
  EntitySettings &settings = global_entity_settings;
  EntityBase *entity = entity_arg(args);
  if (entity == nullptr)
    return false;
  const int off = int_arg(args["off"], -1);
  const int group = int_arg(args["group"], -1);
  if (group >= 0 && group != EntitySettings::GROUP_DEFAULT && settings.group_index(static_cast<uint8_t>(group)) < 0)
    return false;
  if (off >= 0)
    settings.set_off(entity, static_cast<uint8_t>(off) & 7, false);
  if (group >= 0)
    settings.set_web_group(entity, static_cast<uint8_t>(group), false);
  settings.save();
  return true;
}

static bool publishing_all(JsonObjectConst args, bool reset) {
  EntitySettings &settings = global_entity_settings;
  const uint8_t way = static_cast<uint8_t>(int_arg(args["way"], 0)) & 7;
  const bool on = args["on"].as<bool>();
  if (!reset && way == 0)
    return false;
  const char *kind = text_arg(args, "kind");
  if (kind[0] == '\0')
    kind = nullptr;
  const int group = int_arg(args["group"], -1);
  const uint16_t count = settings.entity_count(kind, group);
  for (uint16_t i = count; i > 0; i--) {
    EntityBase *entity = settings.entity_at(i - 1, nullptr, kind, group);
    if (entity == nullptr)
      continue;
    if (reset) {
      settings.reset(entity, false);
    } else {
      const uint8_t off = settings.off(entity);
      settings.set_off(entity, on ? off & ~way : off | way, false);
    }
  }
  settings.save();
  return true;
}

static bool publishing_group(JsonObjectConst args, uint8_t run) {
  EntitySettings &settings = global_entity_settings;
  const char *name = text_arg(args, "name");
  if (run == RUN_PUBLISHING_GROUP_ADD)
    return name[0] != '\0' && settings.add_group(name);
  const int id = int_arg(args["id"], -1);
  const int index = id >= 0 ? settings.group_index(static_cast<uint8_t>(id)) : -1;
  if (index < 0)
    return false;
  if (run == RUN_PUBLISHING_GROUP_RENAME) {
    if (name[0] == '\0')
      return false;
    return settings.rename_group(static_cast<uint8_t>(index), name);
  }
  if (run == RUN_PUBLISHING_GROUP_REMOVE) {
    settings.remove_group(static_cast<uint8_t>(index));
    return true;
  }
  settings.move_group(static_cast<uint8_t>(index), static_cast<int8_t>(int_arg(args["by"], 0)));
  return true;
}

static bool run_publishing(JsonObjectConst args, uint8_t run) {
  switch (run) {
    case RUN_PUBLISHING_SET:
      return publishing_set(args);
    case RUN_PUBLISHING_RESET: {
      EntityBase *entity = entity_arg(args);
      if (entity == nullptr)
        return false;
      global_entity_settings.reset(entity);
      return true;
    }
    case RUN_PUBLISHING_RESET_ALL:
      return publishing_all(args, true);
    case RUN_PUBLISHING_ALL:
      return publishing_all(args, false);
    default:
      return publishing_group(args, run);
  }
}

class GroupCommands final : public CommandProvider {
 public:
  uint16_t command_count() const override { return COMMAND_COUNT; }

  size_t command_name(uint16_t index, char *buffer, size_t size) const override {
    return copy_text(index < COMMAND_COUNT ? COMMANDS[index].name : "", buffer, size);
  }

  uint8_t command_arg_count(uint16_t index) const override {
    return index < COMMAND_COUNT ? COMMANDS[index].count : 0;
  }

  size_t command_arg_name(uint16_t index, uint8_t arg, char *buffer, size_t size) const override {
    const bool known = index < COMMAND_COUNT && arg < COMMANDS[index].count;
    return copy_text(known ? COMMANDS[index].args[arg] : "", buffer, size);
  }

  CommandArgType command_arg_type(uint16_t index, uint8_t arg) const override {
    const bool known = index < COMMAND_COUNT && arg < COMMANDS[index].count;
    return known ? COMMANDS[index].types[arg] : COMMAND_ARG_STRING;
  }

  bool run_command(const char *name, const char *args, size_t length, uint32_t call_id,
                   const char **problem) override {
    const GroupCommand *command = nullptr;
    for (const GroupCommand &candidate : COMMANDS) {
      if (strcmp(candidate.name, name) == 0) {
        command = &candidate;
        break;
      }
    }
    if (command == nullptr)
      return false;
    if (command->run == RUN_GROUPS)
      return answer_groups(call_id, problem);
    JsonDocument document;
    if (args != nullptr && length != 0)
      document = json::parse_json(reinterpret_cast<const uint8_t *>(args), length);
    const JsonObjectConst root = document.as<JsonObjectConst>();
    if (command->run == RUN_LIST) {
      uint32_t offset = 0;
      if (!key_arg(root[command->args[1]], offset) || offset > UINT16_MAX)
        offset = 0;
      answer_list(call_id, text_arg(root, command->args[0]), static_cast<uint16_t>(offset),
                  text_arg(root, command->args[2]));
      return true;
    }
    if (command->run == RUN_SET) {
      if (!set_group(root, *command, problem))
        return false;
      global_commands.finish(call_id);
      return true;
    }
    global_entity_settings.load();
    if (command->run == RUN_PUBLISHING_LIST) {
      const int offset = int_arg(root["offset"], 0);
      answer_publishing(call_id, text_arg(root, "kind"), int_arg(root["group"], -1),
                        offset < 0 || offset > UINT16_MAX ? 0 : static_cast<uint16_t>(offset));
      return true;
    }
    const bool ok = run_publishing(root, command->run);
    global_commands.respond(call_id, ok, ok ? "" : NOT_CHANGED);
    return true;
  }
};

static GroupCommands provider;

void register_commands() { global_commands.add_provider(&provider); }

}

#endif
