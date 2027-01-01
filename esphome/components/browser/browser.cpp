#include "browser.h"

#ifdef USE_BROWSER

#ifdef USE_BROWSER_RELAY
#include "esphome/components/json/json_util.h"
#include "esphome/components/relay_link/relay_link.h"

#include <esp_heap_caps.h>

#include <algorithm>
#include <string>
#endif

namespace esphome::browser {

static const char *const TAG = "browser";

bool Browser::connect_(remote_desktop::RemoteDesktop::Protocol protocol, const char *host, uint16_t port,
                       const char *password) {
  if (!this->desktop_->connect(protocol, host, port, password))
    return false;
  this->session_ = this->desktop_->session();
  return true;
}

bool Browser::open() {
  if (this->is_opening())
    return true;
  this->failed_ = false;
  this->starting_ = false;
  if (this->host_[0] != '\0')
    return this->connect_(this->protocol_, this->host_, this->port_, this->password_);
  this->failed_ = !this->ask_relay_();
  this->change_trigger_.trigger();
  return !this->failed_;
}

void Browser::close() {
  if (this->asking_) {
    this->asking_ = false;
    this->change_trigger_.trigger();
  }
  if (this->owns_session())
    this->desktop_->disconnect();
}

void Browser::answered_() {
  const bool wanted = this->asking_ && this->asked_session_ == this->desktop_->session();
  this->asking_ = false;
  if (wanted) {
    this->starting_ = this->answer_.starting;
    this->failed_ = this->answer_.port == 0 ||
                    !this->connect_(remote_desktop::RemoteDesktop::PROTOCOL_VNC, this->answer_.host,
                                    this->answer_.port, this->answer_.password);
  }
  this->answer_ = Answer{};
  this->job_asked_ = false;
  this->change_trigger_.trigger();
}

#ifdef USE_BROWSER_RELAY
bool Browser::ask_relay_() {
  relay_link::RelayLink *relay = relay_link::global_relay_link;
  if (relay == nullptr || !relay->has_url() || !this->desktop_->page_size(&this->width_, &this->height_)) {
    ESP_LOGW(TAG, "No Media Relay to ask for its browser");
    return false;
  }
  this->asked_session_ = this->desktop_->session();
  this->asking_ = true;
  if (this->job_asked_)
    return true;
  this->job_done_.store(false);
  this->job_asked_ = relay->submit(&Browser::ask_job_, this, 0);
  if (this->job_asked_)
    return true;
  this->job_done_.store(true);
  this->asking_ = false;
  return false;
}

void Browser::ask_job_(void *ctx, uint16_t index) {
  auto *self = static_cast<Browser *>(ctx);
  relay_link::RelayLink *relay = relay_link::global_relay_link;
  if (relay != nullptr) {
    const std::string payload = json::build_json([&](JsonObject root) {
      root["port"] = relay->get_stream_port();
      root["action"] = "vnc";
      root["width"] = self->width_;
      root["height"] = self->height_;
    });
    std::string host = relay->get_url();
    const size_t scheme = host.find("://");
    if (scheme != std::string::npos)
      host.erase(0, scheme + 3);
    host.resize(std::min(host.size(), host.find_first_of(":/")));
    copy_text_(self->answer_.host, host.c_str());
    char *body = nullptr;
    size_t len = 0;
    if (relay->http("/desktop", payload.c_str(), &body, &len, nullptr, 0,
                    relay_link::RelayLink::SLOW_TIMEOUT_MS)) {
      json::parse_json(reinterpret_cast<const uint8_t *>(body), len, [&](JsonObject root) -> bool {
        self->answer_.port = root["port"] | 0;
        self->answer_.starting = root["starting"] | false;
        copy_text_(self->answer_.password, root["password"] | "");
        return true;
      });
      heap_caps_free(body);
    }
  }
  self->defer([self]() { self->answered_(); });
  self->job_done_.store(true);
}
#else
bool Browser::ask_relay_() {
  ESP_LOGI(TAG, "No host set");
  return false;
}
#endif

bool Browser::teardown() {
  this->close();
#ifdef USE_BROWSER_RELAY
  const relay_link::RelayLink *relay = relay_link::global_relay_link;
  if (relay != nullptr && (!this->job_done_.load() || relay->runs_job_of(this)))
    return false;
#endif
  return true;
}

}

#endif
