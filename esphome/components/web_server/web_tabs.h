#pragma once

#include "esphome/core/defines.h"

#ifdef USE_WEBSERVER_TABS

#include <cstddef>
#include <cstdint>

#include "esphome/core/component.h"

namespace esphome::web_server {

class WebServer;

struct WebTab {
  const char *id{nullptr};
  const char *title{nullptr};
  const char *url{nullptr};
  const uint8_t *script{nullptr};
  size_t script_size{0};
  uint8_t order{0};
  WebTab *next{nullptr};
};

bool is_tab_url(const char *url);

class WebScriptTab : public Component {
 public:
  void set_web_server(WebServer *server) { this->server_ = server; }
  void set_tab(const char *id, const char *title, const char *url, uint8_t order) {
    this->tab_.id = id;
    this->tab_.title = title;
    this->tab_.url = url;
    this->tab_.order = order;
  }
  void set_script(const uint8_t *script, size_t size) {
    this->tab_.script = script;
    this->tab_.script_size = size;
  }
  void setup() override;
  bool teardown() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

 protected:
  WebServer *server_{nullptr};
  WebTab tab_{};
};

}

#endif
