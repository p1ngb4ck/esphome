#pragma once

#include "esphome/core/defines.h"
#ifdef USE_BROWSER

#include "esphome/components/remote_desktop/remote_desktop.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <atomic>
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
  Trigger<> *get_change_trigger() { return &this->change_trigger_; }

  bool open();
  void close();
  bool owns_session() const { return this->session_ != 0 && this->session_ == this->desktop_->session(); }
  bool is_open() const { return this->owns_session() && this->desktop_->is_connected(); }
  bool is_opening() const { return this->asking_; }
  bool failed() const { return this->failed_ || (this->owns_session() && this->desktop_->failed()); }
  bool is_starting_there() const { return this->starting_; }
  bool teardown() override;

 protected:
  static constexpr size_t TEXT_MAX = 64;
  struct Answer {
    char host[TEXT_MAX]{};
    uint16_t port{0};
    char password[TEXT_MAX]{};
    bool starting{false};
  };
  static void copy_text_(char *to, const char *from) {
    const size_t length = from != nullptr ? std::strlen(from) : TEXT_MAX;
    if (length < TEXT_MAX)
      std::memcpy(to, from, length + 1);
  }
  bool connect_(remote_desktop::RemoteDesktop::Protocol protocol, const char *host, uint16_t port,
                const char *password);
  bool ask_relay_();
  static void ask_job_(void *ctx, uint16_t index);
  void answered_();

  remote_desktop::RemoteDesktop *desktop_{nullptr};
  remote_desktop::RemoteDesktop::Protocol protocol_{remote_desktop::RemoteDesktop::PROTOCOL_AUTO};
  char host_[TEXT_MAX]{};
  uint16_t port_{5900};
  char password_[TEXT_MAX]{};
  uint32_t session_{0};
  std::atomic<bool> job_done_{true};
  bool job_asked_{false};
  bool asking_{false};
  bool failed_{false};
  bool starting_{false};
  uint32_t asked_session_{0};
  uint32_t width_{0};
  uint32_t height_{0};
  Answer answer_;
  Trigger<> change_trigger_;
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
