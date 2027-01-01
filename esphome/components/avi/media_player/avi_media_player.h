#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32_VARIANT_ESP32P4

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/components/avi/avi_parser.h"
#include "esphome/components/avi/buffered_file_reader.h"
#include "esphome/components/display/display.h"
#include "esphome/components/lvgl/video_output.h"
#include "esphome/components/media_player/media_player.h"
#ifdef USE_SPEAKER
#include "esphome/components/audio/audio_decoder.h"
#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/components/speaker/speaker.h"
#endif

#include "esp_timer.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace esphome::avi {

class AviMediaPlayer : public Component, public media_player::MediaPlayer {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }
  void on_shutdown() override { this->teardown(); }
  bool teardown() override;

  void set_display(display::Display *display) { this->display_ = display; }
#ifdef USE_SPEAKER
  void set_speaker(speaker::Speaker *speaker);
#endif
  void set_buffer_size(size_t size) { this->ring_size_ = size; }
  void set_frame_size(size_t size) { this->frame_size_ = size; }
  void set_audio_latency(int32_t ms) { this->audio_latency_us_ = ms * 1000; }
  void set_audio_latency_lambda(int32_t (*latency)());
  enum Error : uint8_t { ERROR_NONE, ERROR_NOT_FOUND, ERROR_FORMAT, ERROR_MEMORY, ERROR_DECODE };
  Error last_error() const { return this->error_.load(); }
  const std::string &current_file() const { return this->path_; }
  void set_video_output(display::VideoOutput *output) { this->output_ = output; }
  bool play_stream(void (*room)(void *), void (*seek)(void *, uint32_t), void *arg,
                   display::VideoCanvas *canvas = nullptr);
  bool last_play_was_stream() const { return this->stream_source_.load(); }
  void set_canvas(display::VideoCanvas *canvas, uint16_t width, uint16_t height);
  void set_fullscreen(bool fullscreen);
  bool is_fullscreen() const { return this->fullscreen_; }
  bool shows_in_canvas() const { return this->in_canvas_.load(); }
  bool holds_stream_hook(const void *arg) const { return this->room_arg_ == arg; }
  BufferedFileReader *stream_sink() const { return this->sink_.load(); }
  size_t stream_room();
  size_t want_stream_room();
  void push_stream(const uint8_t *data, size_t len);
  void end_stream();
  bool is_idle() const { return this->run_.load() == RUN_IDLE; }
  bool played_to_end() const { return this->played_to_end_.load(); }

  float position() const override;
  float duration() const override;
  bool can_seek() const override;
  void seek(float seconds) override;
  void set_video_overlay(display::VideoOverlay *overlay) override;

  media_player::MediaPlayerTraits get_traits() override;

 protected:
  enum Run : uint8_t { RUN_IDLE, RUN_STARTING, RUN_PLAYING, RUN_PAUSED, RUN_STOPPING };

  void control(const media_player::MediaPlayerCall &call) override;
  bool start_(const std::string &path);
  void stop_();
  void end_();
  void play_index_(size_t index);
  static void task_entry_(void *arg);
  void task_();
  bool open_();
  void play_();
  bool show_picture_(const uint8_t *data, size_t len);
  void sound_(const uint8_t *data, size_t len);
  void wait_until_(int64_t when_us);
#ifdef USE_SPEAKER
  bool sound_start_(const AVIStreamInfo *info);
  bool pcm_hold_start_(const AVIStreamInfo *info);
  bool sound_task_start_();
  void pcm_loop_();
  void sound_stop_();
  void sound_chunk_(const uint8_t *data, size_t len);
  static void sound_entry_(void *arg);
  void sound_loop_();
  static void undo_speaker_(void *target, void *speaker, void *unused);
#endif
  static void undo_latency_(void *target, void *latency, void *unused);
  static void undo_canvas_(void *target, void *canvas, void *unused);
  static void pace_cb_(void *arg);
  static void repaint_cb_(void *arg);
  void seek_now_();
  display::VideoCanvas *open_canvas_(uint32_t width, uint32_t height, uint32_t fps);
  void switch_canvas_();
  void overlay_end_();
  void release_();
  BufferedFileReader *take_sink_();

  display::Display *display_{nullptr};
#ifdef USE_SPEAKER
  speaker::Speaker *speaker_{nullptr};
  speaker::Speaker *sound_out_{nullptr};
#endif
  size_t ring_size_{2 * 1024 * 1024};
  size_t frame_size_{512 * 1024};

  std::string path_;
  std::vector<std::string> list_;
  size_t index_{0};
  bool advance_{true};
  int pending_{-1};
  std::atomic<uint8_t> run_{RUN_IDLE};
  volatile bool abort_{false};
  TaskHandle_t task_handle_{nullptr};
  esp_timer_handle_t pace_timer_{nullptr};
  uint8_t *ring_{nullptr};
  uint8_t *frame_{nullptr};
  std::unique_ptr<BufferedFileReader> reader_;
  std::unique_ptr<AVIParser> parser_;
  uint32_t frame_us_{40000};
  int32_t audio_latency_us_{0};
  int32_t (*latency_fn_)(){nullptr};
  uint32_t sound_hold_ms_{0};
  bool pcm_held_{false};
  uint8_t *pcm_chunk_{nullptr};
  std::atomic<Error> error_{ERROR_NONE};
  bool pcm_{false};
#ifdef USE_SPEAKER
  std::unique_ptr<audio::AudioDecoder> sound_decoder_;
  std::shared_ptr<ring_buffer::RingBuffer> sound_ring_;
  uint8_t *sound_mem_{nullptr};
  TaskHandle_t sound_task_{nullptr};
  TaskHandle_t sound_waiter_{nullptr};
  std::atomic<bool> sound_end_{false};
  std::atomic<bool> sound_eof_{false};
  std::atomic<bool> sound_done_{false};
#endif
  std::atomic<bool> ended_{false};
  std::atomic<BufferedFileReader *> sink_{nullptr};
  std::atomic<bool> played_to_end_{false};
  std::atomic<bool> stream_source_{false};
  display::VideoCanvas *stream_canvas_{nullptr};
  display::VideoCanvas *file_canvas_{nullptr};
  uint16_t file_canvas_w_{0};
  uint16_t file_canvas_h_{0};
  bool fullscreen_{false};
  std::atomic<bool> in_canvas_{false};
  std::atomic<bool> target_changed_{false};
  std::atomic<bool> switch_pending_{false};
  uint32_t resume_frame_{0};
  uint32_t video_w_{0};
  uint32_t video_h_{0};
  uint32_t video_fps_{0};
  std::atomic<uint8_t> sink_users_{0};
  void (*room_cb_)(void *){nullptr};
  void (*stream_seek_cb_)(void *, uint32_t){nullptr};
  void *room_arg_{nullptr};
  std::atomic<bool> stream_seekable_{false};
  std::atomic<uint32_t> stream_start_ms_{0};
  std::atomic<uint32_t> stream_length_ms_{0};
  bool frame_failed_{false};
  display::VideoOverlay *overlay_{nullptr};
  bool overlay_on_{false};
  std::atomic<bool> repaint_{false};
  std::atomic<bool> seek_pending_{false};
  std::atomic<uint32_t> seek_frame_{0};
  std::atomic<uint32_t> position_frame_{0};
  std::atomic<uint32_t> total_frames_{0};
  uint8_t *index_mem_{nullptr};
  std::atomic<bool> seek_failed_{false};
  size_t shown_len_{0};
  bool holds_() const { return this->canvas_ != nullptr && this->output_->held(this) == this->canvas_; }
  display::VideoCanvas own_canvas_;
  display::VideoOutput own_output_;
  display::VideoOutput *output_{&this->own_output_};
  display::VideoCanvas *canvas_{nullptr};
};

template<typename... Ts> class OutputAction : public Action<Ts...>, public Parented<AviMediaPlayer> {
 public:
  TEMPLATABLE_VALUE(bool, fullscreen)
  void play(const Ts &...x) override {
    if (this->parent_ != nullptr)
      this->parent_->set_fullscreen(this->fullscreen_.value(x...));
  }
};

}

#endif
