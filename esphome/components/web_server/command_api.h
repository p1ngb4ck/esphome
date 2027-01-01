#pragma once

#include "esphome/core/defines.h"

#if defined(USE_WEBSERVER_COMMAND_API) && defined(USE_ESP_IDF)

#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/core/component.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>

namespace esphome::web_server {

class WebServerCommandApi : public Component, public AsyncWebHandler {
 public:
  void setup() override;
  bool teardown() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void set_web_server_base(web_server_base::WebServerBase *base) { this->base_ = base; }

  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;
  void handleBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) override;
  bool isRequestHandlerTrivial() const override { return false; }

 protected:
  static constexpr size_t NAME_SIZE = 64;

  struct Call {
    WebServerCommandApi *api;
    TaskHandle_t waiter;
    const char *name;
    const char *args;
    size_t length;
    char *json;
    std::atomic<bool> done;
    Call *next;
  };
  struct Body {
    std::atomic<const AsyncWebServerRequest *> request{nullptr};
    char *data{nullptr};
    size_t size{0};
    size_t filled{0};
  };

  static void answer_(void *context, bool success, const char *error, const uint8_t *data, size_t length);
  void start_();
  static char *list_();
  void done_(Call *call, char *json);
  Body *body_of_(const AsyncWebServerRequest *request);
  void free_body_(const AsyncWebServerRequest *request);

  web_server_base::WebServerBase *base_{nullptr};
  std::atomic<Call *> calls_{nullptr};
  // Main loop: the started calls
  Call *running_{nullptr};
  // One for the HTTP task, one for the HTTPS task
  Body bodies_[2];
};

}

#endif
