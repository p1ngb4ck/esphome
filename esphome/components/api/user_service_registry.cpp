#include "user_service_registry.h"
#ifdef USE_API_USER_DEFINED_ACTIONS
#include "api_server.h"
#include "user_services.h"
#include "esphome/core/application.h"
#ifdef USE_API_COMMANDS
#include <cstdlib>
#include <cstring>
#include <new>
#include "esphome/components/json/json_util.h"
#endif

namespace esphome::api {

static constexpr uint32_t COMMAND_CALL = 0x80000000;

UserServiceRegistry global_user_services;

#ifdef USE_API_COMMANDS
struct CarriedArg {
  const char *name;
  CommandArgType type;
};

class CommandService final : public UserServiceDescriptor {
 public:
  CommandService(const char *name, const CarriedArg *args, uint8_t count)
      : UserServiceDescriptor(fnv1_hash(name)), name_(name), args_(args), count_(count) {}

  ListEntitiesServicesResponse encode_list_service_response() override {
    ListEntitiesServicesResponse msg;
    msg.name = ProgmemStringRef(StringRef(this->name_));
    msg.key = this->key_;
    msg.supports_response = enums::SUPPORTS_RESPONSE_OPTIONAL;
    msg.args.init(this->count_);
    for (uint8_t i = 0; i < this->count_; i++) {
      auto &arg = msg.args.emplace_back();
      arg.type = static_cast<enums::ServiceArgType>(this->args_[i].type);
      arg.name = ProgmemStringRef(StringRef(this->args_[i].name));
    }
    return msg;
  }

  bool execute_service(const ExecuteServiceRequest &req, uint32_t action_call_id, bool /*return_response*/) override {
    return this->execute_(req, action_call_id);
  }

  static void answer(void *context, bool success, const char *error, const uint8_t *data, size_t length) {
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
    const auto action_call_id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(context));
    if (action_call_id == 0 || global_api_server == nullptr)
      return;
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
    if (data != nullptr && length != 0) {
      global_api_server->send_action_response(action_call_id, success, StringRef(error), data, length);
    } else {
      global_api_server->send_action_response(action_call_id, success, StringRef(error));
    }
#else
    global_api_server->send_action_response(action_call_id, success, StringRef(error));
#endif
    global_api_server->unregister_active_action_call(action_call_id);
#endif
  }

 protected:
  bool execute_(const ExecuteServiceRequest &req, uint32_t action_call_id) {
    const uint8_t count = this->count_;
    if (req.key != this->key_ || req.args.size() != count)
      return false;
    json::JsonBuilder builder;
    JsonObject root = builder.root();
    for (uint8_t i = 0; i < count; i++) {
      const ExecuteServiceArgument &arg = req.args[i];
      const char *name = this->args_[i].name;
      switch (this->args_[i].type) {
        case COMMAND_ARG_BOOL:
          root[name] = arg.bool_;
          break;
        case COMMAND_ARG_INT:
          root[name] = arg.legacy_int != 0 ? arg.legacy_int : arg.int_;
          break;
        case COMMAND_ARG_FLOAT:
          root[name] = arg.float_;
          break;
        case COMMAND_ARG_STRING:
          root[name] = std::string(arg.string_.c_str(), arg.string_.size());
          break;
        case COMMAND_ARG_BOOL_ARRAY: {
          JsonArray items = root[name].to<JsonArray>();
          for (const bool item : arg.bool_array)
            items.add(item);
          break;
        }
        case COMMAND_ARG_INT_ARRAY: {
          JsonArray items = root[name].to<JsonArray>();
          for (const int32_t item : arg.int_array)
            items.add(item);
          break;
        }
        case COMMAND_ARG_FLOAT_ARRAY: {
          JsonArray items = root[name].to<JsonArray>();
          for (const float item : arg.float_array)
            items.add(item);
          break;
        }
        case COMMAND_ARG_STRING_ARRAY: {
          JsonArray items = root[name].to<JsonArray>();
          for (const std::string &item : arg.string_array)
            items.add(item);
          break;
        }
      }
    }
    auto text = builder.serialize();
    global_commands.call(this->name_, text.data(), text.size(), &CommandService::answer,
                         reinterpret_cast<void *>(static_cast<uintptr_t>(action_call_id)));
    return true;
  }

  const char *name_;
  const CarriedArg *args_;
  uint8_t count_;
};

#ifdef USE_API_USER_DEFINED_ACTION_OPTIONAL_ARGS
static void fill_default(ExecuteServiceArgument &arg, const ListEntitiesServicesArgument &spec) {
  char text[32];
  spec.default_value.write_to(text, sizeof(text));
  switch (spec.type) {
    case enums::SERVICE_ARG_TYPE_BOOL:
      arg.bool_ = strcmp(text, "true") == 0;
      break;
    case enums::SERVICE_ARG_TYPE_INT:
      arg.int_ = static_cast<int32_t>(strtol(text, nullptr, 10));
      break;
    case enums::SERVICE_ARG_TYPE_FLOAT:
      arg.float_ = strtof(text, nullptr);
      break;
    case enums::SERVICE_ARG_TYPE_STRING:
      arg.string_ = StringRef(spec.default_value.progmem_ptr(), spec.default_value.size());
      break;
    default:
      break;
  }
}
#endif
#endif

void UserServiceRegistry::assign(std::initializer_list<UserServiceDescriptor *> services) {
  this->services_.assign(services);
#ifdef USE_API_COMMANDS
  this->offer_();
#endif
}

void UserServiceRegistry::add(UserServiceDescriptor *descriptor) {
  this->services_.push_back(descriptor);
  note_registration(&UserServiceRegistry::remove_, this, descriptor, nullptr);
#ifdef USE_API_COMMANDS
  this->offer_();
#endif
}

void UserServiceRegistry::remove_(void *registry, void *descriptor, void *) {
  auto *self = static_cast<UserServiceRegistry *>(registry);
  for (auto it = self->services_.begin(); it != self->services_.end(); ++it) {
    if (*it != descriptor)
      continue;
    self->services_.erase(it);
    if (self->services_.empty())
      std::vector<UserServiceDescriptor *>().swap(self->services_);
    App.notify_entities_changed();
    return;
  }
}

#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
void UserServiceRegistry::respond(uint32_t call_id, bool success, StringRef error_message, const uint8_t *data,
                                  size_t length) {
  if ((call_id & COMMAND_CALL) != 0) {
    global_commands.respond(call_id & ~COMMAND_CALL, success, error_message.c_str(), data, length);
    return;
  }
  if (global_api_server == nullptr)
    return;
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
  if (data != nullptr) {
    global_api_server->send_action_response(call_id, success, error_message, data, length);
    return;
  }
#endif
  global_api_server->send_action_response(call_id, success, error_message);
}

void UserServiceRegistry::finish(uint32_t call_id) {
  if ((call_id & COMMAND_CALL) != 0) {
    global_commands.finish(call_id & ~COMMAND_CALL);
    return;
  }
  if (global_api_server != nullptr)
    global_api_server->unregister_active_action_call(call_id);
}
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES_JSON
void UserServiceRegistry::respond_json_(uint32_t call_id, bool success, StringRef error_message,
                                        void (*build)(void *ctx, JsonObject root), void *ctx, bool with_data) {
  if (!with_data) {
    this->respond(call_id, success, error_message);
    return;
  }
  const auto json = json::build_json([build, ctx](JsonObject root) { build(ctx, root); });
  this->respond(call_id, success, error_message, reinterpret_cast<const uint8_t *>(json.data()), json.size());
}
#endif
#endif

#ifdef USE_API_COMMANDS
void UserServiceRegistry::offer_() {
  if (this->offered_)
    return;
  this->offered_ = true;
  global_commands.add_provider(this);
  note_registration(&UserServiceRegistry::unoffer_, this, nullptr, nullptr);
}

void UserServiceRegistry::unoffer_(void *registry, void *, void *) {
  static_cast<UserServiceRegistry *>(registry)->offered_ = false;
}

bool UserServiceRegistry::carried_(const UserServiceDescriptor *descriptor) const {
  const auto *service = static_cast<const CommandService *>(descriptor);
  return this->carried_services_ != nullptr && service >= this->carried_services_ &&
         service < this->carried_services_ + this->carried_count_;
}

uint16_t UserServiceRegistry::command_count() const {
  return static_cast<uint16_t>(this->services_.size() - this->carried_count_);
}

size_t UserServiceRegistry::command_name(uint16_t index, char *buffer, size_t size) const {
  for (auto *service : this->services_) {
    if (this->carried_(service))
      continue;
    if (index-- == 0)
      return service->encode_list_service_response().name.write_to(buffer, size);
  }
  if (size != 0)
    buffer[0] = '\0';
  return 0;
}

bool UserServiceRegistry::run_command(const char *name, const char *args, size_t length, uint32_t call_id,
                                      const char **problem) {
  const StringRef wanted(name);
  for (auto *service : this->services_) {
    if (this->carried_(service))
      continue;
    ListEntitiesServicesResponse description = service->encode_list_service_response();
    if (!description.name.equals(wanted))
      continue;
    const size_t count = description.args.size();
    JsonDocument document;
    if (count != 0 && args != nullptr && length != 0)
      document = json::parse_json(reinterpret_cast<const uint8_t *>(args), length);
    const JsonObjectConst root = document.as<JsonObjectConst>();
    ExecuteServiceRequest request;
    request.key = description.key;
    request.args.init(count);
    for (size_t i = 0; i < count; i++) {
      const ListEntitiesServicesArgument &spec = description.args[i];
      char key[64];
      if (spec.name.size() >= sizeof(key)) {
        *problem = "argument name too long";
        return false;
      }
      spec.name.write_to(key, sizeof(key));
      const JsonVariantConst value = root[static_cast<const char *>(key)];
      ExecuteServiceArgument &arg = request.args.emplace_back();
      if (value.isNull()) {
#ifdef USE_API_USER_DEFINED_ACTION_OPTIONAL_ARGS
        if (spec.optional) {
          fill_default(arg, spec);
          continue;
        }
#endif
        *problem = "missing argument";
        return false;
      }
      switch (spec.type) {
        case enums::SERVICE_ARG_TYPE_BOOL:
          arg.bool_ = value.as<bool>();
          break;
        case enums::SERVICE_ARG_TYPE_INT:
          arg.int_ = value.as<int32_t>();
          break;
        case enums::SERVICE_ARG_TYPE_FLOAT:
          arg.float_ = value.as<float>();
          break;
        case enums::SERVICE_ARG_TYPE_STRING: {
          const char *text = value.as<const char *>();
          arg.string_ = StringRef(text != nullptr ? text : "");
          break;
        }
        case enums::SERVICE_ARG_TYPE_BOOL_ARRAY: {
          const JsonArrayConst items = value.as<JsonArrayConst>();
          arg.bool_array.init(items.size());
          for (const JsonVariantConst item : items)
            arg.bool_array.push_back(item.as<bool>());
          break;
        }
        case enums::SERVICE_ARG_TYPE_INT_ARRAY: {
          const JsonArrayConst items = value.as<JsonArrayConst>();
          arg.int_array.init(items.size());
          for (const JsonVariantConst item : items)
            arg.int_array.push_back(item.as<int32_t>());
          break;
        }
        case enums::SERVICE_ARG_TYPE_FLOAT_ARRAY: {
          const JsonArrayConst items = value.as<JsonArrayConst>();
          arg.float_array.init(items.size());
          for (const JsonVariantConst item : items)
            arg.float_array.push_back(item.as<float>());
          break;
        }
        case enums::SERVICE_ARG_TYPE_STRING_ARRAY: {
          const JsonArrayConst items = value.as<JsonArrayConst>();
          arg.string_array.init(items.size());
          for (const JsonVariantConst item : items) {
            const char *text = item.as<const char *>();
            arg.string_array.push_back(std::string(text != nullptr ? text : ""));
          }
          break;
        }
        default:
          *problem = "unknown argument type";
          return false;
      }
    }
#ifdef USE_API_USER_DEFINED_ACTION_RESPONSES
    if (description.supports_response != enums::SUPPORTS_RESPONSE_NONE) {
      request.call_id = call_id | COMMAND_CALL;
      request.return_response = true;
      if (!service->execute_service(request, call_id | COMMAND_CALL, true)) {
        *problem = "wrong arguments";
        return false;
      }
      return true;
    }
#endif
    if (!service->execute_service(request, 0, false)) {
      *problem = "wrong arguments";
      return false;
    }
    global_commands.finish(call_id);
    return true;
  }
  return false;
}

void UserServiceRegistry::carry_commands() {
  if (this->carrying_)
    return;
  this->carrying_ = true;
  global_commands.add_on_change_callback([]() { global_user_services.sync_commands_(); });
  note_registration(&UserServiceRegistry::uncarry_, this, nullptr, nullptr);
  this->sync_commands_();
}

void UserServiceRegistry::uncarry_(void *registry, void *, void *) {
  auto *self = static_cast<UserServiceRegistry *>(registry);
  self->carrying_ = false;
  global_commands.drop_answers(&CommandService::answer);
  self->drop_carried_();
}

void UserServiceRegistry::drop_carried_() {
  if (this->carried_services_ == nullptr)
    return;
  std::erase_if(this->services_, [this](const UserServiceDescriptor *service) { return this->carried_(service); });
  for (uint16_t i = 0; i < this->carried_count_; i++)
    this->carried_services_[i].~CommandService();
  RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL)
      .deallocate(reinterpret_cast<uint8_t *>(this->carried_services_), this->carried_bytes_);
  this->carried_services_ = nullptr;
  this->carried_count_ = 0;
  this->carried_bytes_ = 0;
  this->carried_hash_ = 0;
}

void UserServiceRegistry::sync_commands_() {
  if (!this->carrying_)
    return;
  const void *self = static_cast<const CommandProvider *>(this);
  const uint16_t total = global_commands.count();
  char text[64];
  uint16_t commands = 0;
  size_t args = 0;
  size_t chars = 0;
  uint32_t hash = 1;
  const auto mix = [&hash](const char *value, size_t length) {
    for (size_t i = 0; i < length; i++)
      hash = hash * 31 + static_cast<uint8_t>(value[i]);
    hash = hash * 31 + 0xFF;
  };
  for (uint16_t i = 0; i < total; i++) {
    if (global_commands.owner(i) == self)
      continue;
    commands++;
    size_t length = global_commands.name(i, text, sizeof(text));
    chars += length + 1;
    mix(text, length);
    const uint8_t count = global_commands.arg_count(i);
    args += count;
    for (uint8_t a = 0; a < count; a++) {
      length = global_commands.arg_name(i, a, text, sizeof(text));
      chars += length + 1;
      mix(text, length);
      hash = hash * 31 + global_commands.arg_type(i, a);
    }
  }
  if (commands == this->carried_count_ && (commands == 0 || hash == this->carried_hash_))
    return;
  this->drop_carried_();
  if (commands != 0) {
    const size_t bytes = commands * sizeof(CommandService) + args * sizeof(CarriedArg) + chars;
    auto *block = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(bytes);
    if (block == nullptr)
      return;
    this->carried_services_ = reinterpret_cast<CommandService *>(block);
    this->carried_bytes_ = bytes;
    this->carried_hash_ = hash;
    auto *arg_slot = reinterpret_cast<CarriedArg *>(block + commands * sizeof(CommandService));
    char *pool = reinterpret_cast<char *>(arg_slot + args);
    for (uint16_t i = 0; i < total; i++) {
      if (global_commands.owner(i) == self)
        continue;
      const char *name = pool;
      pool += global_commands.name(i, pool, sizeof(text)) + 1;
      const uint8_t count = global_commands.arg_count(i);
      const CarriedArg *first = arg_slot;
      for (uint8_t a = 0; a < count; a++) {
        arg_slot->name = pool;
        arg_slot->type = global_commands.arg_type(i, a);
        pool += global_commands.arg_name(i, a, pool, sizeof(text)) + 1;
        arg_slot++;
      }
      new (&this->carried_services_[this->carried_count_]) CommandService(name, first, count);
      this->services_.push_back(&this->carried_services_[this->carried_count_]);
      this->carried_count_++;
    }
  }
  App.notify_entities_changed();
}
#endif

}
#endif
