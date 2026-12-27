#pragma once

#include "screen_capture.h"

#ifdef USE_SCREEN_CAPTURE_COMPONENT

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#ifdef USE_SCREEN_CAPTURE_RELAY
#include "esphome/components/relay_link/relay_link.h"
#endif

namespace esphome::screen_capture {

class StorageRingBuffer : public ring_buffer::RingBuffer {
 public:
  ~StorageRingBuffer() {
    if (this->created_)
      vRingbufferDelete(this->handle_());
  }
  static std::shared_ptr<ring_buffer::RingBuffer> create(uint8_t *storage, size_t len);

 protected:
  bool created_{false};
};

class ScreenCaptureComponent : public Component, public CaptureHost {
 public:
  static ScreenCaptureComponent *create();

  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_safe_shutdown() override { this->rebooting_ = true; }
  bool teardown() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void set_lvgl(lvgl::LvglComponent *lvgl) { this->capture_.set_lvgl(lvgl); }
  ScreenCapture &capture() { return this->capture_; }

  void set_screenshot_directory(const std::string &dir) { this->capture_.set_screenshot_directory(dir); }
  void set_screencast_directory(const std::string &dir) { this->capture_.set_screencast_directory(dir); }
  void set_capture_quality(uint8_t quality) { this->capture_.set_capture_quality(quality); }
  void set_screencast_fps(uint8_t fps) { this->capture_.set_screencast_fps(fps); }
  void set_screencast_target(uint8_t target) { this->capture_.set_screencast_target(target); }
  void set_screencast_sound(bool on) { this->capture_.set_screencast_sound(on); }
#ifdef USE_SCREEN_CAPTURE_MIC
  void set_capture_microphone(microphone::MicrophoneSource *mic) { this->capture_.set_capture_microphone(mic); }
#endif
  Trigger<std::string> *get_screenshot_trigger() { return this->capture_.get_screenshot_trigger(); }
  Trigger<> *get_screencast_started_trigger() { return this->capture_.get_screencast_started_trigger(); }
  Trigger<std::string> *get_screencast_stopped_trigger() { return this->capture_.get_screencast_stopped_trigger(); }

  uint8_t *capture_alloc(size_t size) override;
  void capture_free(uint8_t *piece) override;
  uint8_t capture_blocked() override { return 0; }
  void capture_defer(std::function<void()> &&f) override { this->defer(std::move(f)); }
  std::shared_ptr<ring_buffer::RingBuffer> capture_ring(uint8_t *storage, size_t len) override {
    return StorageRingBuffer::create(storage, len);
  }
  const char *capture_relay_url() override;
  bool capture_relay_ask(bool start) override;
  uint16_t capture_stream_port() override;
  bool capture_http(const char *path, const char *payload, char **body, size_t *len) override;
  void capture_wake() override { this->enable_loop_soon_any_context(); }

 protected:
#ifdef USE_SCREEN_CAPTURE_RELAY
  static void cast_job_(void *ctx, uint16_t index);
#endif
  std::atomic<uint8_t> relay_jobs_{0};
  bool rebooting_{false};
  ScreenCapture capture_{this};
};

template<typename... Ts> class ScreenshotAction : public Action<Ts...>, public Parented<ScreenCaptureComponent> {
 public:
  void play(const Ts &...x) override { this->parent_->capture().screenshot(); }
};

template<typename... Ts> class ScreencastAction : public Action<Ts...>, public Parented<ScreenCaptureComponent> {
 public:
  void set_command(uint8_t command) { this->command_ = command; }
  void play(const Ts &...x) override {
    if (this->command_ == 0) {
      this->parent_->capture().screencast_start();
    } else if (this->command_ == 1) {
      this->parent_->capture().screencast_stop();
    } else {
      this->parent_->capture().screencast_toggle();
    }
  }

 protected:
  uint8_t command_{2};
};

template<typename... Ts> class StateReadAction : public Action<Ts...>, public Parented<ScreenCaptureComponent> {
 public:
  Trigger<std::string, std::string, bool, int, bool, int, int, std::string> *get_read_trigger() {
    return &this->read_trigger_;
  }
  void play(const Ts &...x) override {
    ScreenCapture &cap = this->parent_->capture();
    const bool running = cap.screencast_running();
    const uint8_t target = cap.get_screencast_target();
    std::string file;
    if (running && (target & ScreenCapture::CAST_LOCAL) != 0) {
      const std::string &path = cap.get_screencast_path();
      if (!path.empty())
        file = path.substr(path.rfind('/') + 1);
    }
#ifdef USE_SCREEN_CAPTURE_MIC
    const bool sound = cap.get_screencast_sound();
#else
    const bool sound = false;
#endif
    this->read_trigger_.trigger(cap.get_screenshot_directory(), cap.get_screencast_directory(), running,
                                target == 3 ? 2 : target == 2 ? 1 : 0, sound,
                                static_cast<int>(cap.get_capture_quality()), static_cast<int>(cap.get_screencast_fps()),
                                file);
  }

 protected:
  Trigger<std::string, std::string, bool, int, bool, int, int, std::string> read_trigger_;
};

template<typename... Ts> class WatchAction : public Action<Ts...>, public Parented<ScreenCaptureComponent> {
 public:
  Trigger<> *get_change_trigger() { return &this->change_trigger_; }
  Trigger<> *get_cast_started_trigger() { return &this->cast_started_trigger_; }
  Trigger<> *get_cast_stopped_trigger() { return &this->cast_stopped_trigger_; }
  void play(const Ts &...x) override {
    if (this->hooked_)
      return;
    this->hooked_ = true;
    this->parent_->capture().add_on_capture_callback([this]() { this->changed_(); });
  }

 protected:
  void changed_() {
    ScreenCapture &cap = this->parent_->capture();
    const bool casting = cap.screencast_running() && !cap.camera_recording();
    if (casting != this->casting_) {
      this->casting_ = casting;
      if (casting) {
        this->cast_started_trigger_.trigger();
      } else {
        this->cast_stopped_trigger_.trigger();
      }
    }
    this->change_trigger_.trigger();
  }
  bool hooked_{false};
  bool casting_{false};
  Trigger<> change_trigger_;
  Trigger<> cast_started_trigger_;
  Trigger<> cast_stopped_trigger_;
};

template<typename... Ts> class IsRunningCondition : public Condition<Ts...>, public Parented<ScreenCaptureComponent> {
 public:
  bool check(const Ts &...x) override { return this->parent_->capture().screencast_running(); }
};

template<typename... Ts> class IsCastingCondition : public Condition<Ts...>, public Parented<ScreenCaptureComponent> {
 public:
  bool check(const Ts &...x) override {
    return this->parent_->capture().screencast_running() && !this->parent_->capture().camera_recording();
  }
};

template<typename... Ts> class CastsToRelayCondition : public Condition<Ts...>, public Parented<ScreenCaptureComponent> {
 public:
  bool check(const Ts &...x) override {
    return (this->parent_->capture().get_screencast_target() & ScreenCapture::CAST_RELAY) != 0;
  }
};

template<typename... Ts> class HasMicrophoneCondition : public Condition<Ts...>, public Parented<ScreenCaptureComponent> {
 public:
  bool check(const Ts &...x) override {
#ifdef USE_SCREEN_CAPTURE_MIC
    return true;
#else
    return false;
#endif
  }
};

template<typename... Ts> class SoundOnCondition : public Condition<Ts...>, public Parented<ScreenCaptureComponent> {
 public:
  bool check(const Ts &...x) override {
#ifdef USE_SCREEN_CAPTURE_MIC
    return this->parent_->capture().get_screencast_sound();
#else
    return false;
#endif
  }
};

}

#endif
