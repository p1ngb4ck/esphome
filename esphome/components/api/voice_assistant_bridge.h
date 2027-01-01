#pragma once

#include "esphome/core/defines.h"

#ifdef USE_VOICE_ASSISTANT

#include <cstdint>
#include <string>
#include <vector>

#include "api_pb2.h"

struct sockaddr_storage;

namespace esphome::voice_assistant {

struct WakeWord {
  std::string id;
  std::string wake_word;
  std::vector<std::string> trained_languages;
};

struct Configuration {
  std::vector<WakeWord> available_wake_words;
  std::vector<std::string> active_wake_words;
  uint32_t max_active_wake_words;
};

}

namespace esphome::api {

class APIConnection;

class VoiceAssistantBridge {
 public:
  virtual APIConnection *get_api_connection() const = 0;
  virtual void client_subscription(APIConnection *client, bool subscribe, uint32_t flags) = 0;
  virtual void failed_to_start() = 0;
  virtual void start_streaming() = 0;
  virtual void start_streaming(struct sockaddr_storage *addr, uint16_t port) = 0;
  virtual void on_event(const VoiceAssistantEventResponse &msg) = 0;
  virtual void on_audio(const VoiceAssistantAudio &msg) = 0;
  virtual void on_timer_event(const VoiceAssistantTimerEventResponse &msg) = 0;
  virtual void on_announce(const VoiceAssistantAnnounceRequest &msg) = 0;
  virtual void on_set_configuration(const std::vector<std::string> &active_wake_words) = 0;
  virtual const voice_assistant::Configuration &get_configuration() = 0;
  virtual uint32_t get_feature_flags() const = 0;

 protected:
  ~VoiceAssistantBridge() = default;
};

extern VoiceAssistantBridge *global_voice_assistant_bridge;

}

#endif
