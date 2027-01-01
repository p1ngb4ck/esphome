#include "command_api.h"

#if defined(USE_WEBSERVER_COMMAND_API) && defined(USE_ESP_IDF)

#include "esphome/components/json/json_util.h"
#include "esphome/core/commands.h"
#include "esphome/core/helpers.h"

#include <cstring>

namespace esphome::web_server {

static const char *const LIST_URL = "/commands";
static const char *const CALL_PREFIX = "/command/";
static const char *const JSON_TYPE = "application/json";
static const char *const NO_MEMORY = "{\"success\":false,\"error\":\"no memory\",\"data\":null}";
static const char *const NO_NAME = "{\"success\":false,\"error\":\"no command name\",\"data\":null}";
static const char *const NO_BODY =
    "{\"success\":false,\"error\":\"arguments need a JSON body with Content-Type application/json\",\"data\":null}";

static char *json_buffer(size_t size) {
  return RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(size + 1);
}

static void json_free(char *json) {
  if (json != nullptr)
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(json, 0);
}

static char *answer_json(bool success, const char *error, const uint8_t *data, size_t length) {
  if (error == nullptr)
    error = "";
  const size_t size = CommandRegistry::envelope_size(error, length);
  char *json = json_buffer(size);
  if (json == nullptr)
    return nullptr;
  CommandRegistry::envelope(json, size + 1, success, error, data, length);
  return json;
}

void WebServerCommandApi::setup() { this->base_->add_handler(this); }

bool WebServerCommandApi::teardown() {
  if (callback_change_begin == nullptr)
    return true;
  this->base_->remove_handler(this);
  for (Call *call = this->calls_.exchange(nullptr); call != nullptr;) {
    Call *next = call->next;
    this->done_(call, answer_json(false, "stopped", nullptr, 0));
    call = next;
  }
  while (this->running_ != nullptr) {
    const CommandHooks *hooks = command_hooks;
    if (hooks != nullptr)
      hooks->drop(this->running_);
    this->done_(this->running_, answer_json(false, "stopped", nullptr, 0));
  }
  return !this->base_->handler_busy(this);
}

bool WebServerCommandApi::canHandle(AsyncWebServerRequest *request) const {
  char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(url_buf);
  const auto method = request->method();
  if (method == HTTP_GET)
    return url == LIST_URL;
  return method == HTTP_POST && strncmp(url.c_str(), CALL_PREFIX, strlen(CALL_PREFIX)) == 0;
}

WebServerCommandApi::Body *WebServerCommandApi::body_of_(const AsyncWebServerRequest *request) {
  for (Body &body : this->bodies_) {
    if (body.request.load() == request)
      return &body;
  }
  return nullptr;
}

void WebServerCommandApi::free_body_(const AsyncWebServerRequest *request) {
  Body *body = this->body_of_(request);
  if (body == nullptr)
    return;
  if (body->data != nullptr)
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(body->data, body->size);
  body->data = nullptr;
  body->size = 0;
  body->filled = 0;
  body->request.store(nullptr);
}

void WebServerCommandApi::handleBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index,
                                     size_t total) {
  if (index == 0) {
    for (Body &body : this->bodies_) {
      const AsyncWebServerRequest *empty = nullptr;
      if (!body.request.compare_exchange_strong(empty, request))
        continue;
      body.data = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(total);
      body.size = total;
      request->onDisconnect([this, request]() { this->free_body_(request); });
      break;
    }
  }
  Body *body = this->body_of_(request);
  if (body == nullptr || body->data == nullptr || index != body->filled || index > body->size ||
      len > body->size - index)
    return;
  memcpy(body->data + index, data, len);
  body->filled = index + len;
}

void WebServerCommandApi::handleRequest(AsyncWebServerRequest *request) {
  char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(url_buf);
  const bool list = request->method() == HTTP_GET;
  const char *name = list ? nullptr : url.c_str() + strlen(CALL_PREFIX);
  const size_t length = list ? 0 : request->contentLength();
  if (!list && name[0] == '\0') {
    request->send(404, JSON_TYPE, NO_NAME);
    return;
  }
  const Body *body = this->body_of_(request);
  const bool whole = body != nullptr && body->data != nullptr && body->size == length && body->filled == length;
  if (length != 0 && !whole) {
    const bool no_memory = body != nullptr && body->data == nullptr && body->size == length;
    request->send(no_memory ? 500 : 400, JSON_TYPE, no_memory ? NO_MEMORY : NO_BODY);
    return;
  }

  Call call;
  call.api = this;
  call.waiter = xTaskGetCurrentTaskHandle();
  call.name = name;
  call.args = length != 0 ? body->data : nullptr;
  call.length = length;
  call.json = nullptr;
  call.done.store(false);
  call.next = this->calls_.load();
  while (!this->calls_.compare_exchange_weak(call.next, &call)) {
  }
  this->defer([this]() { this->start_(); });
  do {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  } while (!call.done.load());

  this->free_body_(request);
  if (call.json == nullptr) {
    request->send(500, JSON_TYPE, NO_MEMORY);
    return;
  }
  request->send(200, JSON_TYPE, call.json);
  json_free(call.json);
}

void WebServerCommandApi::start_() {
  for (Call *call = this->calls_.exchange(nullptr); call != nullptr;) {
    Call *next = call->next;
    const CommandHooks *hooks = command_hooks;
    if (call->name == nullptr) {
      this->done_(call, list_());
    } else if (hooks == nullptr) {
      this->done_(call, answer_json(false, "no commands", nullptr, 0));
    } else {
      call->next = this->running_;
      this->running_ = call;
      hooks->call(call->name, call->args, call->length, &WebServerCommandApi::answer_, call);
    }
    call = next;
  }
}

char *WebServerCommandApi::list_() {
  json::JsonBuilder builder;
  JsonObject root = builder.root();
  JsonArray names = root["commands"].to<JsonArray>();
  const CommandHooks *hooks = command_hooks;
  const uint16_t count = hooks != nullptr ? hooks->count() : 0;
  for (uint16_t i = 0; i < count; i++) {
    char name[NAME_SIZE];
    if (hooks->name(i, name, sizeof(name)) != 0)
      names.add(static_cast<char *>(name));
  }
  const auto text = builder.serialize();
  char *json = json_buffer(text.size());
  if (json != nullptr) {
    memcpy(json, text.data(), text.size());
    json[text.size()] = '\0';
  }
  return json;
}

void WebServerCommandApi::answer_(void *context, bool success, const char *error, const uint8_t *data,
                                  size_t length) {
  auto *call = static_cast<Call *>(context);
  call->api->done_(call, answer_json(success, error, data, length));
}

void WebServerCommandApi::done_(Call *call, char *json) {
  for (Call **link = &this->running_; *link != nullptr; link = &(*link)->next) {
    if (*link == call) {
      *link = call->next;
      break;
    }
  }
  call->json = json;
  const TaskHandle_t waiter = call->waiter;
  call->done.store(true);
  xTaskNotifyGive(waiter);
}

}

#endif
