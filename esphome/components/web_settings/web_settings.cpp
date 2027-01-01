#include "web_settings.h"

#if defined(USE_WEB_SETTINGS) && defined(USE_WEBSERVER_TABS)

#include "esphome/components/web_server/web_server.h"
#include "esphome/core/helpers.h"

namespace esphome::web_settings {

void WebSettings::setup() {
  WebScriptTab::setup();
  if (this->server_ != nullptr)
    this->server_->hold_config_entities(this);
}

bool WebSettings::teardown() {
  if (callback_change_begin == nullptr || this->server_ == nullptr)
    return true;
  this->server_->release_config_entities(this);
  return WebScriptTab::teardown();
}

}

#endif
