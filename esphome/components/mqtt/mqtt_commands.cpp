#include "mqtt_commands.h"

#ifdef USE_MQTT

#include <cstring>

#include "esphome/core/commands.h"
#include "esphome/core/helpers.h"
#include "mqtt_client.h"

namespace esphome::mqtt {

static const char COMMAND_LEVEL[] = "/command/";
static const char ANSWER_LEVEL[] = "/answer/";
static const char NO_MEMORY[] = "{\"success\":false,\"error\":\"no memory\",\"data\":null}";

struct CommandCall {
  CommandCall *next;
  uint16_t size;
  uint16_t name;
  bool calling;
  bool answered;
};

static CommandCall *pending = nullptr;

static char *call_text(CommandCall *call) { return reinterpret_cast<char *>(call + 1); }

static void release(CommandCall *call) {
  RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL)
      .deallocate(reinterpret_cast<uint8_t *>(call), call->size);
}

static void forget(CommandCall *call) {
  for (CommandCall **link = &pending; *link != nullptr; link = &(*link)->next) {
    if (*link != call)
      continue;
    *link = call->next;
    return;
  }
}

static void publish_answer(const char *topic, bool success, const char *error, const uint8_t *data, size_t length) {
  MQTTClientComponent *client = global_mqtt_client;
  if (client == nullptr)
    return;
  if (error == nullptr)
    error = "";
  const size_t size = CommandRegistry::envelope_size(error, length);
  RAMAllocator<char> allocator(RAMAllocator<char>::ALLOC_EXTERNAL);
  char *json = allocator.allocate(size);
  if (json == nullptr) {
    client->publish(topic, NO_MEMORY, sizeof(NO_MEMORY) - 1, 0, false);
    return;
  }
  const size_t used = CommandRegistry::envelope(json, size, success, error, data, length);
  client->publish(topic, json, used, 0, false);
  allocator.deallocate(json, size);
}

static void answer(void *context, bool success, const char *error, const uint8_t *data, size_t length) {
  auto *call = static_cast<CommandCall *>(context);
  publish_answer(call_text(call), success, error, data, length);
  forget(call);
  if (call->calling) {
    call->answered = true;
    return;
  }
  release(call);
}

__attribute__((noinline)) static CommandCall *begin_call(MQTTClientComponent *client, StringRef topic) {
  const std::string &prefix = client->get_topic_prefix();
  const size_t head = prefix.size() + sizeof(COMMAND_LEVEL) - 1;
  if (topic.size() <= head)
    return nullptr;
  const char *rest = topic.c_str() + head;
  const size_t rest_size = topic.size() - head;
  const char *slash = strchr(rest, '/');
  if (slash == nullptr || slash == rest || slash[1] == '\0')
    return nullptr;
  const size_t name_size = static_cast<size_t>(slash - rest);
  const size_t answer_head = prefix.size() + sizeof(ANSWER_LEVEL) - 1;
  const size_t topic_size = answer_head + rest_size;
  char answer_topic[MQTT_DEFAULT_TOPIC_MAX_LEN];
  if (topic_size >= sizeof(answer_topic))
    return nullptr;
  memcpy(answer_topic, prefix.data(), prefix.size());
  memcpy(answer_topic + prefix.size(), ANSWER_LEVEL, sizeof(ANSWER_LEVEL) - 1);
  memcpy(answer_topic + answer_head, rest, rest_size + 1);
  const size_t size = sizeof(CommandCall) + topic_size + 1 + name_size + 1;
  auto *call = reinterpret_cast<CommandCall *>(
      RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(size));
  if (call == nullptr) {
    client->publish(answer_topic, NO_MEMORY, sizeof(NO_MEMORY) - 1, 0, false);
    return nullptr;
  }
  call->next = pending;
  call->size = static_cast<uint16_t>(size);
  call->name = static_cast<uint16_t>(topic_size + 1);
  call->calling = false;
  call->answered = false;
  char *text = call_text(call);
  memcpy(text, answer_topic, topic_size + 1);
  memcpy(text + call->name, rest, name_size);
  text[call->name + name_size] = '\0';
  pending = call;
  return call;
}

static void on_command(MQTTClientComponent *client, StringRef topic, StringRef payload) {
  CommandCall *call = begin_call(client, topic);
  if (call == nullptr)
    return;
  const CommandHooks *hooks = command_hooks;
  if (hooks == nullptr) {
    answer(call, false, "no commands", nullptr, 0);
    return;
  }
  call->calling = true;
  hooks->call(call_text(call) + call->name, payload.data(), payload.size(), &answer, call);
  if (call->answered) {
    release(call);
    return;
  }
  call->calling = false;
}

static void commands_stop(void *client, void *first, void *second) {
  while (pending != nullptr) {
    CommandCall *call = pending;
    pending = call->next;
    const CommandHooks *hooks = command_hooks;
    if (hooks != nullptr)
      hooks->drop(call);
    release(call);
  }
}

static StringRef command_topic(const void *context, std::span<char, MQTT_DEFAULT_TOPIC_MAX_LEN> buf) {
  const auto *client = static_cast<const MQTTClientComponent *>(context);
  const size_t length =
      buf_append_printf(buf.data(), buf.size(), 0, "%s%s+/+", client->get_topic_prefix().c_str(), COMMAND_LEVEL);
  return StringRef(buf.data(), length);
}

void commands_setup(MQTTClientComponent *client) {
  if (client->get_topic_prefix().empty())
    return;
  client->subscribe(
      MQTTTopicSource{&command_topic, client},
      [client](StringRef topic, StringRef payload) { on_command(client, topic, payload); }, 0);
  note_registration(&commands_stop, client, nullptr, nullptr);
}

}

#endif
