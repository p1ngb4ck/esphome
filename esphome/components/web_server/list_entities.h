#pragma once

#include "esphome/core/defines.h"
#if defined(USE_WEBSERVER) && (defined(USE_ESP32) || defined(USE_ARDUINO))
#include "esphome/core/component.h"
#include "esphome/core/component_iterator.h"
#include "esphome/components/api_core/entity_settings.h"
namespace esphome::json {
class JsonBuilder;
}  // namespace esphome::json

namespace esphome::web_server {

// The /events session the iterator lists entities to
class AsyncEventSourceResponse;
class WebServer;

class ListEntitiesIterator final : public ComponentIterator {
 public:
  explicit ListEntitiesIterator(AsyncEventSourceResponse *session) : session_(session) {}

// Entity overrides (generated from entity_types.h).
// Implementations live in list_entities.cpp.
// NOLINTBEGIN(bugprone-macro-parentheses)
#define ENTITY_TYPE_(type, singular, plural, count, upper) bool on_##singular(type *obj) override;
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
  // NOLINTEND(bugprone-macro-parentheses)

 protected:
  // Same type as message_generator_t, which this header cannot include
  void send_all_(void *source, void (*generator)(WebServer *, void *, json::JsonBuilder &));
  template<typename T> void send_entity_(T *obj, void (*generator)(WebServer *, void *, json::JsonBuilder &)) {
    if ((global_entity_settings.off(obj) & ENTITY_WEB_OFF) == 0 && this->listed_(obj))
      this->send_all_(obj, generator);
  }
  bool listed_(const EntityBase *entity) const;

  AsyncEventSourceResponse *session_;
};

}  // namespace esphome::web_server
#endif
