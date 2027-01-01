#pragma once

#include "esphome/core/defines.h"
#ifdef USE_BROWSER

#include "esphome/components/remote_desktop/remote_desktop.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cstring>
#include <new>

namespace esphome::browser {

class Browser : public Component {
 public:
  static Browser *create() {
    void *mem = RAMAllocator<Browser>(RAMAllocator<Browser>::ALLOC_EXTERNAL).allocate(1);
    return mem != nullptr ? new (mem) Browser() : new Browser();
  }
  void set_remote_desktop(remote_desktop::RemoteDesktop *desktop) { this->desktop_ = desktop; }
  void set_protocol(remote_desktop::RemoteDesktop::Protocol protocol) { this->protocol_ = protocol; }
  void set_host(const char *host) { copy_text_(this->host_, host); }
  void set_port(uint16_t port) { this->port_ = port; }
  void set_password(const char *password) { copy_text_(this->password_, password); }

  bool open() {
    if (this->host_[0] == '\0') {
      ESP_LOGI("browser", "No host set");
      return false;
    }
    if (!this->desktop_->connect(this->protocol_, this->host_, this->port_, this->password_))
      return false;
    this->session_ = this->desktop_->session();
    return true;
  }
  void close() {
    if (this->owns_session())
      this->desktop_->disconnect();
  }
  bool owns_session() const { return this->session_ != 0 && this->session_ == this->desktop_->session(); }
  bool is_open() const { return this->owns_session() && this->desktop_->is_connected(); }
  bool teardown() override {
    this->close();
    return true;
  }

 protected:
  static constexpr size_t TEXT_MAX = 64;
  static void copy_text_(char *to, const char *from) {
    const size_t length = from != nullptr ? std::strlen(from) : TEXT_MAX;
    if (length < TEXT_MAX)
      std::memcpy(to, from, length + 1);
  }

  remote_desktop::RemoteDesktop *desktop_{nullptr};
  remote_desktop::RemoteDesktop::Protocol protocol_{remote_desktop::RemoteDesktop::PROTOCOL_AUTO};
  char host_[TEXT_MAX]{};
  uint16_t port_{5900};
  char password_[TEXT_MAX]{};
  uint32_t session_{0};
};

template<typename... Ts> class OpenAction : public Action<Ts...>, public Parented<Browser> {
 public:
  void play(const Ts &...x) override { this->parent_->open(); }
};

template<typename... Ts> class CloseAction : public Action<Ts...>, public Parented<Browser> {
 public:
  void play(const Ts &...x) override { this->parent_->close(); }
};

template<typename... Ts> class IsOpenCondition : public Condition<Ts...>, public Parented<Browser> {
 public:
  bool check(const Ts &...x) override { return this->parent_->is_open(); }
};

}

#endif
