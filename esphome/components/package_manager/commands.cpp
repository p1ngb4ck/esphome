#include "package_manager.h"

#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)

#include "esphome/components/json/json_util.h"
#include "esphome/core/commands.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>

namespace esphome::package_manager {

enum PackageRun : uint8_t {
  RUN_LIST,
  RUN_INFO,
  RUN_FILES,
  RUN_OPTIONS,
  RUN_FEATURES,
  RUN_FIND,
  RUN_DEPENDS,
  RUN_WHATDEPENDS,
  RUN_WHATDEPENDSREC,
  RUN_ARCHITECTURE,
#ifdef USE_PACKAGE_MANAGER_HTTP
  RUN_AVAILABLE,
#endif
  RUN_INSTALL,
  RUN_ENABLE,
  RUN_DISABLE,
  RUN_REMOVE,
  RUN_OPEN,
  RUN_CLOSE_APPS,
  RUN_RESET,
  RUN_FORMAT,
  RUN_RECOVERY,
  RUN_HOLD,
  RUN_HOLD_START,
  RUN_DOWNLOAD_FOLDER,
  RUN_INSTALL_DIR,
  RUN_OPTION_SET,
  RUN_FEATURES_SET,
  RUN_RECORD_SET,
  RUN_RECORD_REMOVE,
  RUN_DISK_CREATE,
  RUN_DISK_ADD,
  RUN_DISK_FORGET,
  RUN_DEFAULT_STORE,
  RUN_INSTALL_STORE,
  RUN_DEFAULTS,
  RUN_CORE,
  RUN_PUT,
  RUN_CORE_BUNDLE,
  RUN_CORE_INSTALL,
  RUN_TREE,
  RUN_BUNDLE_RELEASE,
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  RUN_UPDATE_FILE,
#endif
#ifdef USE_PACKAGE_MANAGER_HTTP
  RUN_REFRESH,
  RUN_REPO_ADD,
  RUN_REPO_DELETE,
  RUN_REPO_ENABLE,
  RUN_DOWNLOAD,
  RUN_INSTALL_FEATURES,
  RUN_DOWNLOAD_OVERRIDE,
  RUN_RESTORE,
  RUN_AUTO_RESTORE,
#endif
};

static constexpr uint8_t FIRST_STATUS_RUN = RUN_INSTALL;
static constexpr uint8_t COMMAND_ARGS_MAX = 6;

struct PackageCommand {
  const char *name;
  const char *args[COMMAND_ARGS_MAX];
  uint8_t count;
  uint8_t bools;
  uint8_t run;
};

static constexpr PackageCommand COMMANDS[] = {
    {"package_list", {}, 0, 0, RUN_LIST},
    {"package_install", {"source", "name", "package_version", "abi", "target", "deps"}, 6, 0x20, RUN_INSTALL},
    {"package_enable", {"name"}, 1, 0, RUN_ENABLE},
    {"package_disable", {"name"}, 1, 0, RUN_DISABLE},
    {"package_remove", {"name"}, 1, 0, RUN_REMOVE},
    {"package_open", {"name"}, 1, 0, RUN_OPEN},
    {"package_close_apps", {}, 0, 0, RUN_CLOSE_APPS},
    {"package_manager_reset", {}, 0, 0, RUN_RESET},
    {"package_partition_format", {}, 0, 0, RUN_FORMAT},
    {"package_recovery", {"name", "recovery"}, 2, 0x02, RUN_RECOVERY},
    {"package_hold", {"name", "hold"}, 2, 0x02, RUN_HOLD},
    {"package_hold_start", {"name"}, 1, 0, RUN_HOLD_START},
    {"package_info", {"name"}, 1, 0, RUN_INFO},
    {"package_files", {"name"}, 1, 0, RUN_FILES},
    {"package_options", {"name"}, 1, 0, RUN_OPTIONS},
    {"package_download_folder", {"folder"}, 1, 0, RUN_DOWNLOAD_FOLDER},
    {"package_install_dir", {"folder"}, 1, 0, RUN_INSTALL_DIR},
    {"package_option_set", {"name", "path", "value"}, 3, 0, RUN_OPTION_SET},
    {"package_features", {"name"}, 1, 0, RUN_FEATURES},
    {"package_features_set", {"name", "features", "prefer"}, 3, 0, RUN_FEATURES_SET},
    {"package_record_set", {"name", "list", "record", "field", "value"}, 5, 0, RUN_RECORD_SET},
    {"package_record_remove", {"name", "list", "record"}, 3, 0, RUN_RECORD_REMOVE},
    {"package_find", {"query"}, 1, 0, RUN_FIND},
    {"package_depends", {"name"}, 1, 0, RUN_DEPENDS},
    {"package_whatdepends", {"name"}, 1, 0, RUN_WHATDEPENDS},
    {"package_whatdependsrec", {"name"}, 1, 0, RUN_WHATDEPENDSREC},
    {"package_architecture", {}, 0, 0, RUN_ARCHITECTURE},
    {"package_disk_create", {"path", "size_mb"}, 2, 0, RUN_DISK_CREATE},
    {"package_disk_add", {"path"}, 1, 0, RUN_DISK_ADD},
    {"package_disk_forget", {"path"}, 1, 0, RUN_DISK_FORGET},
    {"package_default_store", {"store"}, 1, 0, RUN_DEFAULT_STORE},
    {"package_install_store", {"store"}, 1, 0, RUN_INSTALL_STORE},
    {"package_defaults", {"names", "override"}, 2, 0x02, RUN_DEFAULTS},
    {"package_core", {"names", "size"}, 2, 0, RUN_CORE},
    {"package_put", {"name", "size", "offset", "data"}, 4, 0, RUN_PUT},
    {"package_core_bundle", {"size"}, 1, 0, RUN_CORE_BUNDLE},
    {"package_core_install", {}, 0, 0, RUN_CORE_INSTALL},
    {"package_tree", {"text"}, 1, 0, RUN_TREE},
    {"package_bundle_release", {}, 0, 0, RUN_BUNDLE_RELEASE},
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
    {"firmware_update_file", {"path"}, 1, 0, RUN_UPDATE_FILE},
#endif
#ifdef USE_PACKAGE_MANAGER_HTTP
    {"package_available", {}, 0, 0, RUN_AVAILABLE},
    {"package_refresh", {}, 0, 0, RUN_REFRESH},
    {"package_repo_add", {"name", "url", "public_key"}, 3, 0, RUN_REPO_ADD},
    {"package_repo_delete", {"name"}, 1, 0, RUN_REPO_DELETE},
    {"package_repo_enable", {"name", "enabled"}, 2, 0x02, RUN_REPO_ENABLE},
    {"package_download", {"name", "folder"}, 2, 0, RUN_DOWNLOAD},
    {"package_install_features", {"name", "features", "prefer"}, 3, 0, RUN_INSTALL_FEATURES},
    {"package_download_override", {"enabled", "keep"}, 2, 0x03, RUN_DOWNLOAD_OVERRIDE},
    {"package_restore", {"names"}, 1, 0, RUN_RESTORE},
    {"package_auto_restore", {"enabled"}, 1, 0x01, RUN_AUTO_RESTORE},
#endif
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

static std::string text_arg(JsonObjectConst args, const char *name) {
  const char *text = args[name].as<const char *>();
  return text != nullptr ? std::string(text) : std::string();
}

__attribute__((noinline)) static void answer_data(PackageManager &pm, const PackageCommand &command,
                                                  JsonObjectConst args, uint32_t call_id) {
  json::JsonBuilder builder;
  JsonObject root = builder.root();
  switch (command.run) {
    case RUN_LIST:
      pm.dump_installed(root);
      break;
    case RUN_INFO:
      pm.dump_info(text_arg(args, command.args[0]), root);
      break;
    case RUN_FILES:
      pm.dump_files(text_arg(args, command.args[0]), root);
      break;
    case RUN_OPTIONS:
      pm.dump_options(text_arg(args, command.args[0]), root);
      break;
    case RUN_FEATURES:
      pm.dump_features(text_arg(args, command.args[0]), root);
      break;
    case RUN_FIND:
      pm.dump_find(text_arg(args, command.args[0]), root);
      break;
    case RUN_DEPENDS:
      pm.dump_depends(text_arg(args, command.args[0]), false, false, root);
      break;
    case RUN_WHATDEPENDS:
      pm.dump_depends(text_arg(args, command.args[0]), true, false, root);
      break;
    case RUN_WHATDEPENDSREC:
      pm.dump_depends(text_arg(args, command.args[0]), true, true, root);
      break;
    case RUN_ARCHITECTURE:
      pm.dump_architecture(root);
      break;
#ifdef USE_PACKAGE_MANAGER_HTTP
    case RUN_AVAILABLE:
      pm.dump_available(root);
      break;
#endif
    default:
      break;
  }
  auto text = builder.serialize();
  global_commands.respond(call_id, true, "", reinterpret_cast<const uint8_t *>(text.data()), text.size());
}

static bool run_status(PackageManager &pm, const PackageCommand &command, JsonObjectConst args) {
  const auto text = [&](uint8_t index) { return text_arg(args, command.args[index]); };
  const auto flag = [&](uint8_t index) { return args[command.args[index]].as<bool>(); };
  const auto number = [&](uint8_t index) { return strtoul(text(index).c_str(), nullptr, 10); };
  switch (command.run) {
    case RUN_INSTALL: {
      const std::string source = text(0);
      if (flag(5))
        return pm.install_with_deps(source, text(1), text(2), static_cast<uint32_t>(number(3)), text(4));
#ifdef USE_PACKAGE_MANAGER_HTTP
      if (source.empty())
        return pm.install_from_repo(text(1));
#endif
      return pm.install(source, text(1), text(2), static_cast<uint32_t>(number(3)), SettingsTarget::PREFERENCES,
                        text(4));
    }
    case RUN_ENABLE:
      return pm.set_enabled(text(0), true);
    case RUN_DISABLE:
      return pm.set_enabled(text(0), false);
    case RUN_REMOVE:
      return pm.remove(text(0));
    case RUN_OPEN:
      return pm.app_open(text(0));
    case RUN_CLOSE_APPS:
      pm.apps_close();
      return true;
    case RUN_RESET:
      return pm.reset_manager();
    case RUN_FORMAT:
      return pm.format_internal();
    case RUN_RECOVERY:
      return pm.set_recovery(text(0), flag(1));
    case RUN_HOLD:
      return pm.set_hold(text(0), flag(1));
    case RUN_HOLD_START:
      pm.hold_start(text(0), true);
      return true;
    case RUN_DOWNLOAD_FOLDER:
      return pm.set_download_folder(text(0));
    case RUN_INSTALL_DIR:
      return pm.set_install_dir(text(0));
    case RUN_OPTION_SET:
      return pm.set_option(text(0), text(1), text(2));
    case RUN_FEATURES_SET:
      return pm.set_features(text(0), text(1), text(2));
    case RUN_RECORD_SET:
      return pm.set_record(text(0), text(1), text(2), text(3), text(4));
    case RUN_RECORD_REMOVE:
      return pm.remove_record(text(0), text(1), text(2));
    case RUN_DISK_CREATE:
      return pm.disk_create(text(0), static_cast<uint32_t>(number(1)));
    case RUN_DISK_ADD:
      return pm.disk_add(text(0));
    case RUN_DISK_FORGET:
      return pm.disk_forget(text(0));
    case RUN_DEFAULT_STORE:
      return number(0) == 0 && text(0)[0] != '0' ? pm.set_default_store(std::string(text(0)))
                                                 : pm.set_default_store(static_cast<uint8_t>(number(0)));
    case RUN_INSTALL_STORE:
      pm.set_install_store(static_cast<uint8_t>(number(0)));
      return true;
    case RUN_DEFAULTS:
      return pm.set_defaults(text(0), flag(1));
    case RUN_CORE:
      return pm.core_select(text(0), static_cast<uint32_t>(number(1)));
    case RUN_BUNDLE_RELEASE:
      pm.bundle_release();
      return true;
#ifdef USE_PACKAGE_MANAGER_HTTP
    case RUN_REFRESH:
      return pm.refresh();
    case RUN_REPO_ADD:
      return pm.repo_add(text(0), text(1), text(2));
    case RUN_REPO_DELETE:
      return pm.repo_delete(text(0));
    case RUN_REPO_ENABLE:
      return pm.repo_enable(text(0), flag(1));
    case RUN_DOWNLOAD:
      return pm.download(text(0), text(1));
    case RUN_INSTALL_FEATURES:
      return pm.install_selected(text(0), text(1), text(2));
    case RUN_DOWNLOAD_OVERRIDE:
      return pm.set_download_override(flag(0), flag(1));
    case RUN_AUTO_RESTORE:
      return pm.set_auto_restore(flag(0));
    case RUN_RESTORE: {
      std::string names = text(0);
      if (names.empty()) {
        for (size_t i = 0; i < pm.restore_count(); i++) {
          if (i > 0)
            names += ',';
          names += pm.restore_name(i);
        }
      }
      return pm.restore(names);
    }
#endif
    default:
      return false;
  }
}

uint16_t PackageManager::command_count() const { return COMMAND_COUNT; }

size_t PackageManager::command_name(uint16_t index, char *buffer, size_t size) const {
  return copy_text(index < COMMAND_COUNT ? COMMANDS[index].name : "", buffer, size);
}

uint8_t PackageManager::command_arg_count(uint16_t index) const {
  return index < COMMAND_COUNT ? COMMANDS[index].count : 0;
}

size_t PackageManager::command_arg_name(uint16_t index, uint8_t arg, char *buffer, size_t size) const {
  const bool known = index < COMMAND_COUNT && arg < COMMANDS[index].count;
  return copy_text(known ? COMMANDS[index].args[arg] : "", buffer, size);
}

CommandArgType PackageManager::command_arg_type(uint16_t index, uint8_t arg) const {
  const bool flag = index < COMMAND_COUNT && arg < COMMANDS[index].count && ((COMMANDS[index].bools >> arg) & 1) != 0;
  return flag ? COMMAND_ARG_BOOL : COMMAND_ARG_STRING;
}

bool PackageManager::run_command(const char *name, const char *args, size_t length, uint32_t call_id,
                                 const char **problem) {
  const PackageCommand *command = nullptr;
  for (const PackageCommand &candidate : COMMANDS) {
    if (strcmp(candidate.name, name) == 0) {
      command = &candidate;
      break;
    }
  }
  if (command == nullptr)
    return false;
  JsonDocument document;
  if (command->count != 0 && args != nullptr && length != 0)
    document = json::parse_json(reinterpret_cast<const uint8_t *>(args), length);
  const JsonObjectConst root = document.as<JsonObjectConst>();
  for (uint8_t i = 0; i < command->count; i++) {
    if (root[command->args[i]].isNull()) {
      *problem = "missing argument";
      return false;
    }
  }
  if (command->run < FIRST_STATUS_RUN) {
    answer_data(*this, *command, root, call_id);
    return true;
  }
  if (command->run == RUN_PUT) {
    if (!this->put_chunk(text_arg(root, "name"), static_cast<uint32_t>(strtoul(text_arg(root, "size").c_str(), nullptr, 10)),
                         static_cast<uint32_t>(strtoul(text_arg(root, "offset").c_str(), nullptr, 10)),
                         text_arg(root, "data"), call_id))
      global_commands.respond(call_id, false, this->last_error());
    return true;
  }
  if (command->run == RUN_CORE_BUNDLE) {
    if (!this->core_bundle(static_cast<uint32_t>(strtoul(text_arg(root, "size").c_str(), nullptr, 10)), call_id))
      global_commands.respond(call_id, false, this->last_error());
    return true;
  }
  if (command->run == RUN_CORE_INSTALL) {
    if (!this->core_install(call_id))
      global_commands.respond(call_id, false, this->last_error());
    return true;
  }
  if (command->run == RUN_TREE) {
    if (!this->tree_store(text_arg(root, "text"), call_id))
      global_commands.respond(call_id, false, this->last_error());
    return true;
  }
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  if (command->run == RUN_UPDATE_FILE) {
    if (!this->firmware_file_check(text_arg(root, "path"), [this, call_id](FirmwareFile &&file) {
          const bool started = file.problem.empty() && this->firmware_update_file(file.path);
          const char *error = file.problem.empty() ? this->last_error() : file.problem.c_str();
          global_commands.respond(call_id, started, started ? "" : error);
        }))
      global_commands.respond(call_id, false, this->last_error());
    return true;
  }
#endif
  const bool ok = run_status(*this, *command, root);
  global_commands.respond(call_id, ok, ok ? "" : this->last_error());
  return true;
}

}

#endif
