#pragma once

#include "esphome/core/defines.h"

#ifdef USE_MESSENGER_CALL

#include "esphome/components/audio/opus_voice.h"
#include "esphome/components/microphone/microphone_source.h"
#include "esphome/components/mtproto/mtproto.h"
#include "esphome/components/speaker/speaker.h"
#ifdef USE_CAMERA
#include "esphome/components/camera/camera.h"
#endif
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/static_task.h"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <span>
#include <string>

namespace esphome::messenger {

enum class CallState : uint8_t { IDLE = 0, OUTGOING, RINGING, INCOMING, CONNECTING, ACTIVE, ENDED };

struct CallSession;

#ifdef USE_CAMERA
class TelegramCall : public camera::CameraListener {
#else
class TelegramCall {
#endif
 public:
  static constexpr uint32_t TASK_STACK = 16384;
  static constexpr UBaseType_t TASK_PRIORITY = 18;

  void attach(mtproto::Mtproto *mtproto, Component *owner);
  void attach_camera();
  void set_camera_source(uint8_t source) { this->camera_source_ = source; }
  void set_microphone(microphone::MicrophoneSource *microphone);
  void set_speaker(speaker::Speaker *speaker) { this->speaker_ = speaker; }
  void set_video_relay(const char *host, uint16_t port) {
    this->set_video_host(host);
    this->video_port_ = port;
  }
  void set_video_host(const char *host) {
    const size_t length = host != nullptr ? std::strlen(host) : 0;
    if (length == 0 || length >= sizeof(this->video_host_text_)) {
      this->video_host_ = nullptr;
      return;
    }
    std::memcpy(this->video_host_text_, host, length + 1);
    this->video_host_ = this->video_host_text_;
  }
  void set_video_port(uint16_t port) { this->video_port_ = port; }

  bool start(int64_t user_id, int64_t access_hash, const std::string &name, bool video);
  void accept();
  void hangup();
  void set_mute(bool mute);
  bool muted() const { return this->mute_.load(); }
  CallState state() const { return this->state_.load(); }
  std::string peer_name() const;
  std::string error() const;
  uint32_t seconds() const;
  bool take_change() { return this->changed_.exchange(false); }
#ifdef USE_CAMERA
  void on_camera_image(const std::shared_ptr<camera::CameraImage> &image) override;
#endif

 protected:
  void on_updates_(mtproto::TlReader updates);
  void on_update_(mtproto::TlReader update);
  void on_phone_call_(mtproto::TlReader call);
  void post_(uint8_t type, const uint8_t *data, size_t length);
  void set_state_(CallState state);
  void fail_(const char *text);
  bool begin_(bool outgoing, int64_t call_id, int64_t call_hash, const uint8_t *g_a_hash);
  void finish_();
  bool start_audio_();
  void stop_audio_();
  void on_mic_data_(std::span<const uint8_t> data);
  void play_payload_(const uint8_t *payload, size_t len);

  static void task_entry_(void *param);
  void run_();
  bool rpc_(const uint8_t *body, size_t length, std::function<bool(mtproto::TlReader)> &&handler);
  void send_(const uint8_t *body, size_t length);
  bool handle_call_object_(CallSession *s, const uint8_t *data, size_t length, bool *hangup);
  bool start_media_(CallSession *s, mtproto::TlReader call);
  void stop_media_(CallSession *s);
  bool decrypt_signaling_(CallSession *s, const uint8_t *data, size_t length, std::string *json);
  void send_signaling_(CallSession *s, const std::string &json);
  void handle_signaling_(CallSession *s, const std::string &json);
  void on_local_sdp_(CallSession *s, const char *sdp);
  void on_local_candidate_(CallSession *s, const char *candidate);
  void send_initial_setup_(CallSession *s);
  void send_offer_(CallSession *s);
  void answer_offer_(CallSession *s);
  void send_candidate_(CallSession *s, const char *candidate);
  void set_remote_sdp_(CallSession *s);
  bool write_remote_sdp_(CallSession *s);
  void send_frames_(CallSession *s);
  void open_video_relay_(CallSession *s);
  void close_video_relay_(CallSession *s);
  void on_video_frame_(CallSession *s, const uint8_t *data, size_t size);
  void pump_video_relay_(CallSession *s);
  void send_video_(CallSession *s);
  void send_media_state_(CallSession *s);
  void camera_stream_(bool on);
  void camera_key_frame_();

  mtproto::Mtproto *mtproto_{nullptr};
  Component *owner_{nullptr};
  microphone::MicrophoneSource *microphone_{nullptr};
  speaker::Speaker *speaker_{nullptr};
  audio::OpusVoiceEncoder encoder_;
  audio::OpusVoiceDecoder decoder_;
  int16_t *pcm_{nullptr};
  int16_t *decoded_{nullptr};
  size_t decoded_samples_{0};
  uint32_t audio_rate_{0};
  char video_host_text_[64]{};
  const char *video_host_{nullptr};
  uint16_t video_port_{0};

  std::atomic<CallState> state_{CallState::IDLE};
  std::atomic<bool> changed_{false};
  std::atomic<bool> mute_{false};
  std::atomic<bool> media_on_{false};
  std::atomic<int64_t> call_id_{0};
  mutable Mutex lock_;
  char name_[64]{};
  char error_[64]{};
  uint32_t active_since_{0};

  StaticTask task_;
#ifdef USE_CAMERA
  Mutex video_lock_;
  std::shared_ptr<camera::CameraImage> video_out_;
  std::atomic<bool> camera_on_{false};
  std::atomic<camera::Camera *> stream_camera_{nullptr};
#endif
  uint8_t camera_source_{0};
  CallSession *session_{nullptr};
  Mutex wait_lock_;
  uint32_t wait_serial_{0};
  bool wait_ok_{false};

  friend struct CallSession;
};

}

#endif
