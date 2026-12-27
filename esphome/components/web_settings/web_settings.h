#pragma once

#include "esphome/core/defines.h"

#if defined(USE_WEB_SETTINGS) && defined(USE_WEBSERVER_TABS)

#include "esphome/components/web_server/web_tabs.h"

namespace esphome::web_settings {

class WebSettings : public web_server::WebScriptTab {
 public:
  void setup() override;
  bool teardown() override;
};

}

#endif
