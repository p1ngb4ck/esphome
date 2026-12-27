#pragma once

#ifdef USE_ESP32

#include "sip_phone.h"

#include "esphome/core/automation.h"

#include <string>

namespace esphome::sip_phone {

template<typename... Ts> class CallAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  TEMPLATABLE_VALUE(std::string, destination)
  void play(const Ts &...x) override { this->parent_->call(this->destination_.value(x...)); }
};

template<typename... Ts> class AnswerAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  void play(const Ts &...x) override { this->parent_->answer(); }
};

template<typename... Ts> class HangupAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  void play(const Ts &...x) override { this->parent_->hangup(); }
};

template<typename... Ts> class DeclineAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  void play(const Ts &...x) override { this->parent_->decline(); }
};

template<typename... Ts> class SendDtmfAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  TEMPLATABLE_VALUE(std::string, digits)
  void play(const Ts &...x) override { this->parent_->send_dtmf(this->digits_.value(x...)); }
};

template<typename... Ts> class SendMessageAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  TEMPLATABLE_VALUE(std::string, destination)
  TEMPLATABLE_VALUE(std::string, text)
  void play(const Ts &...x) override {
    this->parent_->send_message(this->destination_.value(x...), this->text_.value(x...));
  }
};

template<typename... Ts> class SetMuteAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  TEMPLATABLE_VALUE(bool, value)
  void play(const Ts &...x) override { this->parent_->set_mute(this->value_.value(x...)); }
};

template<typename... Ts> class SetDndAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  TEMPLATABLE_VALUE(bool, value)
  void play(const Ts &...x) override { this->parent_->set_dnd(this->value_.value(x...)); }
};

template<typename... Ts> class SetAutoAnswerAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  TEMPLATABLE_VALUE(bool, value)
  void play(const Ts &...x) override { this->parent_->set_auto_answer(this->value_.value(x...)); }
};

template<typename... Ts> class SetOpusAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  TEMPLATABLE_VALUE(bool, value)
  void play(const Ts &...x) override { this->parent_->set_opus_enabled(this->value_.value(x...)); }
};

template<typename... Ts> class StatusReadAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  Trigger<std::string, bool, std::string, std::string, std::string, bool, bool, int, int> *get_read_trigger() {
    return &this->read_trigger_;
  }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const SipPhone &phone = *this->parent_;
    const Account &account = phone.get_account();
    this->read_trigger_.trigger(std::string(phone.get_registrar()), phone.is_registered(),
                                std::string(phone.get_last_error()), std::string(account.username),
                                std::string(account.display_name), phone.get_dnd(), phone.get_auto_answer(),
                                static_cast<int>(phone.contact_count()), static_cast<int>(phone.recent_count()));
  }

 protected:
  Trigger<std::string, bool, std::string, std::string, std::string, bool, bool, int, int> read_trigger_;
};

template<typename... Ts> class ToggleMuteAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  void play(const Ts &...x) override { this->parent_->toggle_mute(); }
};

template<typename... Ts> class CallReadAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  using ReadTrigger = Trigger<bool, bool, bool, std::string, std::string, std::string, bool, std::string, bool>;
  ReadTrigger *get_read_trigger() { return &this->read_trigger_; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const SipPhone &phone = *this->parent_;
    const CallInfo info = phone.get_call_info();
    this->read_trigger_.trigger(phone.is_call_active(), phone.is_ringing(), phone.is_in_call(), info.name, info.number,
                                info.initials, info.latin, info.time, phone.get_mute());
  }

 protected:
  ReadTrigger read_trigger_;
};

template<typename... Ts> class ContactReadAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  TEMPLATABLE_VALUE(int, index)
  Trigger<int, std::string, std::string> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<int> *get_missing_trigger() { return &this->missing_trigger_; }
  void play(const Ts &...x) override {
    const int index = this->index_.value(x...);
    if (this->parent_ == nullptr || index < 0 || static_cast<size_t>(index) >= this->parent_->contact_count()) {
      this->missing_trigger_.trigger(index);
      return;
    }
    const size_t i = static_cast<size_t>(index);
    this->read_trigger_.trigger(index, std::string(this->parent_->contact_name(i)),
                                std::string(this->parent_->contact_uri(i)));
  }

 protected:
  Trigger<int, std::string, std::string> read_trigger_;
  Trigger<int> missing_trigger_;
};

template<typename... Ts> class RecentReadAction final : public Action<Ts...>, public Parented<SipPhone> {
 public:
  TEMPLATABLE_VALUE(int, index)
  Trigger<int, std::string, std::string, bool, bool, int, std::string> *get_read_trigger() {
    return &this->read_trigger_;
  }
  Trigger<int> *get_missing_trigger() { return &this->missing_trigger_; }
  void play(const Ts &...x) override {
    const int index = this->index_.value(x...);
    const CallRecord *call =
        this->parent_ == nullptr || index < 0 ? nullptr : this->parent_->recent(static_cast<size_t>(index));
    if (call == nullptr) {
      this->missing_trigger_.trigger(index);
      return;
    }
    this->read_trigger_.trigger(index, std::string(call->peer_name), std::string(call->peer_uri), call->outgoing,
                                call->answered, static_cast<int>(call->duration_s), std::string(call->reason));
  }

 protected:
  Trigger<int, std::string, std::string, bool, bool, int, std::string> read_trigger_;
  Trigger<int> missing_trigger_;
};

}

#endif
