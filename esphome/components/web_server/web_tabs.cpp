#include "web_tabs.h"

#ifdef USE_WEBSERVER_TABS

#include "web_server.h"

#include "esphome/core/helpers.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstring>

namespace esphome::web_server {

static const char *const LIST_URL = "/tabs";
static const char *const STRIP_URL = "/tabs.js";
static const char *const TAB_PREFIX = "/tab/";
static const char *const LIST_HEAD = "{\"strip\":";
static const char *const LIST_TABS = ",\"tabs\":[";
static const char *const ITEM_ID = "{\"id\":\"";
static const char *const ITEM_TITLE = "\",\"title\":\"";
static const char *const ITEM_URL = "\",\"url\":\"";
static const char *const ITEM_END = "\"}";

bool is_tab_url(const char *url) {
  return strcmp(url, LIST_URL) == 0 || strcmp(url, STRIP_URL) == 0 ||
         strncmp(url, TAB_PREFIX, strlen(TAB_PREFIX)) == 0;
}

static size_t escaped_size(const char *text) {
  size_t size = 0;
  for (const char *c = text; *c != '\0'; c++)
    size += *c == '"' || *c == '\\' ? 2 : 1;
  return size;
}

static char *put(char *at, const char *text) {
  const size_t length = strlen(text);
  memcpy(at, text, length);
  return at + length;
}

static char *put_escaped(char *at, const char *text) {
  for (const char *c = text; *c != '\0'; c++) {
    if (*c == '"' || *c == '\\')
      *at++ = '\\';
    *at++ = static_cast<uint8_t>(*c) < 0x20 ? ' ' : *c;
  }
  return at;
}

static size_t list_size(const WebTab *tabs) {
  size_t size = strlen(LIST_HEAD) + 5 + strlen(LIST_TABS) + 3;
  for (const WebTab *tab = tabs; tab != nullptr; tab = tab->next) {
    size += strlen(ITEM_ID) + strlen(ITEM_TITLE) + strlen(ITEM_URL) + strlen(ITEM_END) + 1;
    size += escaped_size(tab->id) + escaped_size(tab->title) + escaped_size(tab->url);
  }
  return size;
}

static void list_text(char *at, const WebTab *tabs, bool strip) {
  at = put(at, LIST_HEAD);
  at = put(at, strip ? "true" : "false");
  at = put(at, LIST_TABS);
  for (const WebTab *tab = tabs; tab != nullptr; tab = tab->next) {
    if (tab != tabs)
      *at++ = ',';
    at = put(at, ITEM_ID);
    at = put_escaped(at, tab->id);
    at = put(at, ITEM_TITLE);
    at = put_escaped(at, tab->title);
    at = put(at, ITEM_URL);
    at = put_escaped(at, tab->url);
    at = put(at, ITEM_END);
  }
  at = put(at, "]}");
  *at = '\0';
}

static void send_script(AsyncWebServerRequest *request, const uint8_t *script, size_t size) {
  auto *response = request->beginResponse(200, "text/javascript", script, size);
  response->addHeader("Content-Encoding", "gzip");
  response->addHeader("Cache-Control", "public, max-age=3600");
  request->send(response);
}

void WebServer::add_tab(WebTab *tab) {
  if (tab == nullptr || tab->id == nullptr || tab->title == nullptr || tab->url == nullptr)
    return;
  WebTab **link = &this->tabs_;
  while (*link != nullptr && *link != tab && (*link)->order <= tab->order)
    link = &(*link)->next;
  if (*link == tab)
    return;
  tab->next = *link;
  *link = tab;
  note_registration(&WebServer::undo_tab_, this, tab, nullptr);
}

void WebServer::remove_tab(WebTab *tab) {
  for (WebTab **link = &this->tabs_; *link != nullptr; link = &(*link)->next) {
    if (*link != tab)
      continue;
    *link = tab->next;
    tab->next = nullptr;
    return;
  }
}

void WebServer::undo_tab_(void *server, void *tab, void *) {
  static_cast<WebServer *>(server)->remove_tab(static_cast<WebTab *>(tab));
}

bool WebServer::tab_busy(const WebTab *tab) const {
  return this->tab_serving_[0].load() == tab || this->tab_serving_[1].load() == tab;
}

void WebServer::hold_config_entities(const void *holder) {
  if (holder == nullptr || this->config_holder_ != nullptr)
    return;
  this->config_holder_ = holder;
  note_registration(&WebServer::undo_hold_, this, const_cast<void *>(holder), nullptr);
  this->defer("relist", [this]() { this->events_.relist(); });
}

void WebServer::release_config_entities(const void *holder) {
  if (this->config_holder_ != holder || holder == nullptr)
    return;
  this->config_holder_ = nullptr;
  this->defer("relist", [this]() { this->events_.relist(); });
}

void WebServer::undo_hold_(void *server, void *holder, void *) {
  static_cast<WebServer *>(server)->release_config_entities(holder);
}

void WebServer::handle_tabs_request_(AsyncWebServerRequest *request, const char *url) {
  if (strcmp(url, STRIP_URL) == 0) {
    if (this->tabs_script_ == nullptr) {
      request->send(404);
      return;
    }
    send_script(request, this->tabs_script_, this->tabs_script_size_);
    return;
  }
  const bool list = strcmp(url, LIST_URL) == 0;
  TabRequest pending{
      xTaskGetCurrentTaskHandle(), url, list, nullptr, 0, nullptr, nullptr, {false}, this->tab_request_.load()};
  while (!this->tab_request_.compare_exchange_weak(pending.next, &pending)) {
  }
  this->defer([this]() { this->serve_tab_request_(); });
  do {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  } while (!pending.done.load());
  char *text = pending.text;
  const size_t text_size = pending.text_size;
  const WebTab *found = pending.found;
  if (list) {
    if (text == nullptr) {
      request->send(500);
      return;
    }
    auto *response = request->beginResponse(200, "application/json", reinterpret_cast<const uint8_t *>(text),
                                            strlen(text));
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
    RAMAllocator<char>().deallocate(text, text_size);
    return;
  }
  if (found == nullptr) {
    request->send(404);
    return;
  }
  send_script(request, found->script, found->script_size);
  pending.serving->store(nullptr);
}

void WebServer::serve_tab_request_() {
  TabRequest *pending = this->tab_request_.exchange(nullptr);
  while (pending != nullptr) {
    TabRequest *next = pending->next;
    if (pending->list) {
      pending->text_size = list_size(this->tabs_);
      pending->text = RAMAllocator<char>().allocate(pending->text_size);
      if (pending->text != nullptr)
        list_text(pending->text, this->tabs_, this->tab_strip_);
    } else {
      for (const WebTab *tab = this->tabs_; tab != nullptr && pending->found == nullptr; tab = tab->next) {
        if (tab->script != nullptr && strcmp(tab->url, pending->url) == 0)
          pending->found = tab;
      }
      if (pending->found != nullptr) {
        pending->serving = &this->tab_serving_[this->tab_serving_[0].load() == nullptr ? 0 : 1];
        pending->serving->store(pending->found);
      }
    }
    const TaskHandle_t waiter = pending->waiter;
    pending->done.store(true);
    xTaskNotifyGive(waiter);
    pending = next;
  }
}

void WebScriptTab::setup() {
  if (this->server_ != nullptr)
    this->server_->add_tab(&this->tab_);
}

bool WebScriptTab::teardown() {
  if (callback_change_begin == nullptr || this->server_ == nullptr)
    return true;
  this->server_->remove_tab(&this->tab_);
  return !this->server_->tab_busy(&this->tab_);
}

}

#endif
