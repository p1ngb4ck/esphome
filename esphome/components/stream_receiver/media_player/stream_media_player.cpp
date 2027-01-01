#include "stream_media_player.h"

#ifdef USE_ESP32_VARIANT_ESP32P4

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#ifdef USE_LVGL_HID
#include "esphome/components/lvgl/key_bindings.h"
#endif
#ifdef USE_STREAM_RESAMPLER
#include "esphome/components/resampler/speaker/resampler_speaker.h"
#endif
#ifdef USE_STREAM_AVI
#include "esphome/components/avi/media_player/avi_media_player.h"
#endif

#if defined(USE_WIFI) && defined(USE_WIFI_RUNTIME_ROAMING_SUPPRESSION)
#define STREAM_HOLDS_ROAMING 1
#endif
#if defined(USE_WIFI) && defined(USE_WIFI_RUNTIME_POWER_SAVE)
#define STREAM_HOLDS_POWER_SAVE 1
#endif
#if defined(STREAM_HOLDS_ROAMING) || defined(STREAM_HOLDS_POWER_SAVE)
#include "esphome/components/wifi/wifi_component.h"
#endif

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vfs_eventfd.h"

#include <lwip/sockets.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <cstring>
#include <iterator>

namespace esphome::stream_receiver {

static const char *const TAG = "stream_receiver";

static constexpr uint8_t UDISP_TYPE_JPG = 3;
static constexpr uint8_t UDISP_TYPE_PCM = 0x10;
static constexpr uint8_t UDISP_TYPE_STATS = 0x20;
static constexpr uint8_t UDISP_TYPE_INPUT = 0x21;
static constexpr uint8_t UDISP_TYPE_ECHO = 0x22;
static constexpr uint32_t STATS_MS = 1000;
static constexpr uint32_t DIRECT_WAIT_MS = 250;
static constexpr uint8_t DIRECT_TRIES = 3;
static constexpr uint32_t ECHO_PENDING = 1u << 16;
static constexpr uint32_t SOUND_DEFAULT_RATE = 48000;
static constexpr uint32_t SOUND_BLOCK_MS = 10;
static constexpr size_t HEADER_BYTES = 16;
static constexpr size_t RECV_BYTES = 32768;
static constexpr size_t ALIGN = 128;
static constexpr uint32_t ROAM_QUIET_MS = 15000;
static constexpr int HEARTBEAT_BYTES = 16;
static constexpr uint32_t RECV_TIMEOUT_MS = 30000;
static constexpr uint32_t FRAME_WAIT_MS = 250;
static constexpr uint32_t DRAIN_WAIT_MS = 100;
static constexpr uint32_t JPEG_BLOCK_ROWS = 16;

static inline uint16_t rd16(const uint8_t *p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
static inline uint32_t rd32(const uint8_t *p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

static uint8_t *psram_piece(size_t size) {
  return static_cast<uint8_t *>(heap_caps_aligned_calloc(ALIGN, 1, (size + ALIGN - 1) & ~(ALIGN - 1),
                                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

void StreamMediaPlayer::setup() {
  this->state = media_player::MEDIA_PLAYER_STATE_IDLE;
  if (this->output_ != nullptr)
    this->turns_ = this->output_->turns();
  const esp_vfs_eventfd_config_t eventfd_config = ESP_VFS_EVENTD_CONFIG_DEFAULT();
  const esp_err_t err = esp_vfs_eventfd_register(&eventfd_config);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(TAG, "eventfd: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  this->wake_fd_ = eventfd(0, 0);
  this->empty_q_ = xQueueCreateStatic(FRAME_COUNT, sizeof(Frame *), reinterpret_cast<uint8_t *>(this->empty_slots_),
                                      &this->empty_store_);
  this->filled_q_ = xQueueCreateStatic(FRAME_COUNT, sizeof(Frame *), reinterpret_cast<uint8_t *>(this->filled_slots_),
                                       &this->filled_store_);
  if (this->wake_fd_ < 0 || this->empty_q_ == nullptr || this->filled_q_ == nullptr) {
    ESP_LOGE(TAG, "No room for the receiver's queues");
    this->mark_failed();
    return;
  }
#ifdef USE_STREAM_TOUCH
  this->touch_q_ =
      xQueueCreateStatic(8, sizeof(Touch), reinterpret_cast<uint8_t *>(this->touch_slots_), &this->touch_store_);
  if (this->touch_q_ != nullptr) {
    for (hid::HIDInput *input : hid::registered_inputs())
      this->touch_input(input);
    hid::add_on_inputs_callback([this](hid::HIDInput *input, bool added) {
      if (added)
        this->touch_input(input);
    });
  }
#endif
  this->input_slots_ = psram_piece(INPUT_QUEUE * sizeof(Input));
  if (this->input_slots_ != nullptr)
    this->input_q_ = xQueueCreateStatic(INPUT_QUEUE, sizeof(Input), this->input_slots_, &this->input_store_);
  if (xTaskCreatePinnedToCoreWithCaps(&StreamMediaPlayer::draw_entry_, "stream_draw", 4096, this, 2, &this->draw_task_,
                                      0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS ||
      xTaskCreatePinnedToCoreWithCaps(&StreamMediaPlayer::net_entry_, "stream_net", 4096, this, 4, &this->net_task_,
                                      0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
    ESP_LOGE(TAG, "No room for the receiver's tasks");
    this->mark_failed();
    return;
  }
  this->disable_loop();
}

void StreamMediaPlayer::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Stream receiver:\n"
                "  Port: %u\n"
                "  Frame: up to %zu bytes",
                this->port_, this->max_frame_bytes_);
}

media_player::MediaPlayerTraits StreamMediaPlayer::get_traits() {
  media_player::MediaPlayerTraits traits;
  traits.set_supports_pause(false);
  return traits;
}

void StreamMediaPlayer::control(const media_player::MediaPlayerCall &call) {
  if (!call.get_command().has_value() || call.get_command().value() != media_player::MEDIA_PLAYER_COMMAND_STOP)
    return;
  this->drop_.store(true);
  this->wake_();
#ifdef USE_STREAM_AVI
  if (this->avi_streaming_.load())
    this->avi_stop_.store(true);
  this->enable_loop();
#endif
}

void StreamMediaPlayer::loop() {
  if (this->output_ != nullptr)
    this->output_->loop();
#ifdef USE_STREAM_AVI
  avi::AviMediaPlayer *avi = this->avi_.load();
  if (this->avi_wanted_.exchange(false)) {
    if (avi == nullptr || !avi->play_stream(&StreamMediaPlayer::room_cb_, &StreamMediaPlayer::seek_cb_, this,
                                            this->in_canvas() ? this->page_canvas_.load() : nullptr))
      this->avi_refused_.store(true);
    this->wake_();
  }
  if (this->avi_stop_.exchange(false) && avi != nullptr) {
    auto call = avi->make_call();
    call.set_command(media_player::MEDIA_PLAYER_COMMAND_STOP);
    call.perform();
  }
#endif
  const bool closing = this->close_page_.load() || this->reopen_.load();
  if (closing && !this->draw_busy_.load() && uxQueueMessagesWaiting(this->filled_q_) == 0) {
    this->close_page_.store(false);
    this->direct_end_();
    if (this->holds_())
      this->canvas_->close();
    this->reopen_.store(false);
  }
  if (this->direct_.load() == DIRECT_ASKED && this->connected_.load() && !this->reopen_.load())
    this->direct_start_();
  if (this->state_changed_.exchange(false)) {
    bool playing = this->connected_.load();
#ifdef USE_STREAM_AVI
    playing = playing || this->avi_streaming_.load();
#endif
    this->state = playing ? media_player::MEDIA_PLAYER_STATE_PLAYING : media_player::MEDIA_PLAYER_STATE_IDLE;
    this->publish_state();
  }
  const bool held = this->shown_();
  if (!this->connected_.load() && !this->close_page_.load() && !held)
    this->disable_loop();
}

bool StreamMediaPlayer::teardown() {
  this->stop_.store(true);
  this->drop_.store(true);
  this->wake_();
  if (this->filled_q_ != nullptr) {
#ifdef USE_STREAM_AVI
    avi::AviMediaPlayer *avi = this->avi_.load();
    this->avi_wanted_.store(false);
    if (avi != nullptr && avi->holds_stream_hook(this))
      this->avi_stop_.store(true);
#endif
    this->loop();
#ifdef USE_STREAM_AVI
    if (avi != nullptr && avi->holds_stream_hook(this))
      return false;
#endif
  }
  if (this->net_task_ != nullptr) {
    if (!this->net_parked_.load())
      return false;
    vTaskDeleteWithCaps(this->net_task_);
    this->net_task_ = nullptr;
  }
  if (this->draw_task_ != nullptr) {
    if (!this->draw_parked_.load()) {
      Frame *none = nullptr;
      xQueueSend(this->filled_q_, &none, 0);
      return false;
    }
    vTaskDeleteWithCaps(this->draw_task_);
    this->draw_task_ = nullptr;
  }
  this->direct_end_();
  if (this->holds_()) {
    this->canvas_->close();
    if (this->holds_())
      return false;
  }
#ifdef USE_STREAM_TOUCH
  if (this->touch_q_ != nullptr) {
    vQueueDelete(this->touch_q_);
    this->touch_q_ = nullptr;
  }
#endif
  if (this->input_q_ != nullptr) {
    vQueueDelete(this->input_q_);
    this->input_q_ = nullptr;
  }
  heap_caps_free(this->input_slots_);
  this->input_slots_ = nullptr;
  if (this->empty_q_ != nullptr) {
    vQueueDelete(this->empty_q_);
    this->empty_q_ = nullptr;
  }
  if (this->filled_q_ != nullptr) {
    vQueueDelete(this->filled_q_);
    this->filled_q_ = nullptr;
  }
  if (this->wake_fd_ >= 0) {
    ::close(this->wake_fd_);
    this->wake_fd_ = -1;
  }
  note_registration_target_gone(this);
  return true;
}

void StreamMediaPlayer::undo_sound_(void *target, void *given, void *unused) {
  auto *self = static_cast<StreamMediaPlayer *>(target);
#ifdef USE_SPEAKER
  if (self->speaker_.load() == given)
    self->set_speaker(nullptr);
#endif
  if (self->resampler_.load() == given)
    self->set_resampler(nullptr);
  if (!self->connected_.load() && !self->avi_streaming_.load())
    return;
  if (!retry_registration_undo())
    return;
  self->drop_.store(true);
  self->wake_();
}

void StreamMediaPlayer::undo_avi_(void *target, void *given, void *unused) {
  auto *self = static_cast<StreamMediaPlayer *>(target);
  if (self->avi_.load() == given)
    self->set_avi_player(nullptr);
  if (!self->avi_streaming_.load() || !retry_registration_undo())
    return;
  self->drop_.store(true);
  self->wake_();
}

void StreamMediaPlayer::undo_canvas_(void *target, void *given, void *unused) {
  auto *self = static_cast<StreamMediaPlayer *>(target);
  if (self->page_canvas_.load() == given)
    self->set_canvas(nullptr, 0, 0);
  if (self->canvas_ != given || !self->holds_() || !retry_registration_undo())
    return;
  if (self->fullscreen_.load()) {
    self->drop_.store(true);
    self->wake_();
  }
}

#ifdef USE_SPEAKER
void StreamMediaPlayer::set_speaker(speaker::Speaker *speaker) {
  this->speaker_.store(speaker);
  if (speaker != nullptr)
    note_registration(&StreamMediaPlayer::undo_sound_, this, speaker, nullptr);
}
#endif

void StreamMediaPlayer::set_resampler(resampler::ResamplerSpeaker *resampler) {
  this->resampler_.store(resampler);
  if (resampler != nullptr)
    note_registration(&StreamMediaPlayer::undo_sound_, this, resampler, nullptr);
}

void StreamMediaPlayer::set_avi_player(avi::AviMediaPlayer *player) {
  avi::AviMediaPlayer *old = this->avi_.exchange(player);
  if (player != nullptr)
    note_registration(&StreamMediaPlayer::undo_avi_, this, player, nullptr);
  if (old == nullptr || old == player)
    return;
  this->avi_wanted_.store(false);
#ifdef USE_STREAM_AVI
  if (old->holds_stream_hook(this)) {
    auto call = old->make_call();
    call.set_command(media_player::MEDIA_PLAYER_COMMAND_STOP);
    call.perform();
  }
#endif
  if (this->avi_streaming_.load()) {
    this->drop_.store(true);
    this->wake_();
  }
}

void StreamMediaPlayer::set_canvas(display::VideoCanvas *canvas, uint16_t width, uint16_t height) {
  const uint32_t size = canvas != nullptr ? (static_cast<uint32_t>(width) | (static_cast<uint32_t>(height) << 16)) : 0;
  if (this->page_canvas_.load() == canvas && this->canvas_size_.load() == size)
    return;
  this->page_canvas_.store(nullptr);
  this->canvas_size_.store(size);
  this->page_canvas_.store(canvas);
  if (canvas != nullptr)
    note_registration(&StreamMediaPlayer::undo_canvas_, this, canvas, nullptr);
  if (!this->fullscreen_.load())
    this->retarget_();
}

bool StreamMediaPlayer::in_canvas() const {
  return !this->fullscreen_.load() && this->page_canvas_.load() != nullptr;
}

bool StreamMediaPlayer::page_target_(uint32_t *width, uint32_t *height) const {
  if (this->in_canvas()) {
    const uint32_t size = this->canvas_size_.load();
    *width = size & 0xFFFF;
    *height = size >> 16;
    return size != 0;
  }
  if (this->output_ == nullptr || !this->output_->native_size(width, height))
    return false;
  if (this->direct_possible_())
    *height &= ~(JPEG_BLOCK_ROWS - 1);
  return true;
}

bool StreamMediaPlayer::direct_possible_() const {
  display::Display *display = this->output_ != nullptr ? this->output_->display() : nullptr;
  void *fbs[2]{};
  display::ColorBitness bitness{};
  return display != nullptr && this->lvgl_ != nullptr && !this->in_canvas() && !this->rects_.load() &&
         display->get_scanout_buffers(fbs, 2, &bitness) == 2;
}

void StreamMediaPlayer::direct_start_() {
  if (this->lvgl_->is_paused() || !this->output_->page_allowed())
    return;
  jpeg_decode_engine_cfg_t eng{};
  eng.timeout_ms = 200;
  if (this->decoder_ == nullptr && jpeg_new_decoder_engine(&eng, &this->decoder_) != ESP_OK) {
    this->decoder_ = nullptr;
    ESP_LOGE(TAG, "No JPEG decoder");
    this->direct_.store(DIRECT_OFF);
    this->rects_.store(true);
    this->resend_.store(true);
    this->wake_();
    return;
  }
  this->scanout_.reset();
  this->lvgl_->set_paused(true, false);
#ifdef USE_LVGL_HID
  this->previous_input_ = this->lvgl_->get_paused_input();
  this->lvgl_->set_paused_input(&this->input_taker_);
#endif
  this->direct_.store(DIRECT_ON);
  (this->missed_.exchange(false) ? this->resend_ : this->status_pending_).store(true);
  this->wake_();
  xTaskNotifyGive(this->draw_task_);
}

void StreamMediaPlayer::direct_end_() {
  const bool on = this->direct_.exchange(DIRECT_OFF) == DIRECT_ON;
  if (this->decoder_ != nullptr && !this->draw_busy_.load()) {
    jpeg_del_decoder_engine(this->decoder_);
    this->decoder_ = nullptr;
  }
  if (!on)
    return;
#ifdef USE_LVGL_HID
  if (this->lvgl_->get_paused_input() == &this->input_taker_)
    this->lvgl_->set_paused_input(this->previous_input_);
  this->previous_input_ = nullptr;
#endif
  (this->connected_.load() ? this->resend_ : this->status_pending_).store(true);
  this->wake_();
  this->lvgl_->set_paused(false, false);
}

bool StreamMediaPlayer::direct_picture_(const Frame &frame) {
  if (this->direct_.load() != DIRECT_ON) {
    ulTaskNotifyTake(pdTRUE, 0);
    this->direct_.store(DIRECT_ASKED);
    this->enable_loop_soon_any_context();
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(DIRECT_WAIT_MS));
    if (this->direct_.load() != DIRECT_ON) {
      this->missed_.store(true);
      return false;
    }
  }
  for (uint8_t i = 0; i != DIRECT_TRIES; i++) {
    if (this->scanout_.present(this->output_->display(), this->decoder_, frame.data, frame.received, DIRECT_WAIT_MS))
      return true;
  }
  return false;
}

bool StreamMediaPlayer::stream_format(uint32_t *width, uint32_t *height, uint8_t *turns) const {
  if (!this->page_target_(width, height))
    return false;
  if (!this->in_canvas())
    *height &= ~(JPEG_BLOCK_ROWS - 1);
  if (*width == 0 || *height == 0)
    return false;
  *turns = this->turns_;
  return true;
}

display::VideoCanvas *StreamMediaPlayer::open_target_() {
  if (!this->in_canvas())
    return this->output_->open_page(this);
  display::VideoCanvas *canvas = this->page_canvas_.load();
  const uint32_t size = this->canvas_size_.load();
  if (canvas == nullptr || size == 0)
    return nullptr;
  return this->output_->open_page_on(canvas, size & 0xFFFF, size >> 16, this);
}

void StreamMediaPlayer::retarget_() {
  uint32_t width = 0;
  uint32_t height = 0;
  if (!this->page_target_(&width, &height))
    return;
  this->page_w_ = static_cast<uint16_t>(width);
  this->page_h_ = static_cast<uint16_t>(height);
  this->reopen_.store(true);
  this->view_pending_.store(true);
  this->wake_();
  this->enable_loop();
}

void StreamMediaPlayer::set_fullscreen(bool fullscreen) {
  if (this->fullscreen_.exchange(fullscreen) == fullscreen)
    return;
  ESP_LOGI(TAG, "Streams are made for the %s", fullscreen ? "screen" : "canvas");
  this->retarget_();
}

void StreamMediaPlayer::wake_() {
  if (this->wake_fd_ < 0)
    return;
  const uint64_t one = 1;
  ::write(this->wake_fd_, &one, sizeof(one));
}

void StreamMediaPlayer::room_cb_(void *arg) { static_cast<StreamMediaPlayer *>(arg)->wake_(); }

void StreamMediaPlayer::seek_cb_(void *arg, uint32_t mark_ms) {
  auto *self = static_cast<StreamMediaPlayer *>(arg);
  self->seek_ms_.store(mark_ms);
  self->seek_pending_.store(true);
  self->wake_();
}

void StreamMediaPlayer::hold_wifi_(bool &held, bool want) {
#if defined(STREAM_HOLDS_ROAMING) || defined(STREAM_HOLDS_POWER_SAVE)
  if (held == want || wifi::global_wifi_component == nullptr)
    return;
  if (want) {
#ifdef STREAM_HOLDS_ROAMING
    wifi::global_wifi_component->request_roaming_suppression();
#endif
#ifdef STREAM_HOLDS_POWER_SAVE
    wifi::global_wifi_component->request_high_performance();
#endif
  } else {
#ifdef STREAM_HOLDS_ROAMING
    wifi::global_wifi_component->release_roaming_suppression();
#endif
#ifdef STREAM_HOLDS_POWER_SAVE
    wifi::global_wifi_component->release_high_performance();
#endif
  }
  held = want;
#else
  (void) held;
  (void) want;
#endif
}

bool StreamMediaPlayer::take_buffers_() {
  this->recv_buf_ = psram_piece(RECV_BYTES);
  if (this->recv_buf_ == nullptr)
    return false;
#ifdef USE_SPEAKER
  if (this->speaker_.load() != nullptr) {
    this->sound_block_size_ = static_cast<size_t>(this->sound_rate_) * SOUND_BLOCK_MS / 1000 *
                              this->sound_channels_ * sizeof(int16_t);
    this->sound_block_ = psram_piece(this->sound_block_size_);
    if (this->sound_block_ == nullptr)
      ESP_LOGW(TAG, "No memory for the %zu-byte sound block: the stream plays without sound",
               this->sound_block_size_);
  }
#endif
  return true;
}

void StreamMediaPlayer::give_buffers_() {
  xQueueReset(this->empty_q_);
  xQueueReset(this->filled_q_);
  for (auto &frame : this->frames_) {
    heap_caps_free(frame.data);
    frame = Frame{};
  }
  heap_caps_free(this->recv_buf_);
  this->recv_buf_ = nullptr;
#ifdef USE_SPEAKER
  heap_caps_free(this->sound_block_);
  this->sound_block_ = nullptr;
  this->sound_block_used_ = 0;
#endif
}

void StreamMediaPlayer::net_entry_(void *arg) { static_cast<StreamMediaPlayer *>(arg)->net_loop_(); }

void StreamMediaPlayer::net_loop_() {
  while (!this->stop_.load()) {
    int listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener < 0) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    int one = 1;
    ::setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(this->port_);
    if (::bind(listener, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0 || ::listen(listener, 1) < 0) {
      ESP_LOGE(TAG, "Could not listen on port %u: %s", this->port_, strerror(errno));
      ::close(listener);
      vTaskDelay(pdMS_TO_TICKS(5000));
      continue;
    }
    this->listen_fd_ = listener;
    while (!this->stop_.load()) {
      fd_set readable;
      FD_ZERO(&readable);
      FD_SET(listener, &readable);
      FD_SET(this->wake_fd_, &readable);
      if (::select(std::max(listener, this->wake_fd_) + 1, &readable, nullptr, nullptr, nullptr) < 0)
        break;
      if (FD_ISSET(this->wake_fd_, &readable)) {
        uint64_t count;
        ::read(this->wake_fd_, &count, sizeof(count));
      }
      if (!FD_ISSET(listener, &readable) || this->stop_.load())
        continue;
      struct sockaddr_in peer = {};
      socklen_t peer_len = sizeof(peer);
      int client = ::accept(listener, reinterpret_cast<struct sockaddr *>(&peer), &peer_len);
      if (client < 0) {
        if (errno == ECONNABORTED || errno == EAGAIN || errno == EWOULDBLOCK)
          continue;
        break;
      }
      ::setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
      ::setsockopt(client, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
      char peer_text[16] = {};
      ::inet_ntoa_r(peer.sin_addr, peer_text, sizeof(peer_text));
      if (!this->take_buffers_()) {
        ESP_LOGW(TAG, "Sender from %s refused: no memory for the receive buffer", peer_text);
        this->give_buffers_();
        ::close(client);
        continue;
      }
      ESP_LOGI(TAG, "Sender connected from %s", peer_text);
      this->serve_(client);
      ::close(client);
    }
    this->listen_fd_ = -1;
    ::close(listener);
  }
  this->net_parked_.store(true);
  while (true)
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

void StreamMediaPlayer::serve_(int client) {
  this->header_len_ = 0;
  this->skip_ = 0;
  this->current_ = nullptr;
  this->logged_bad_header_ = false;
  this->drop_.store(false);
  this->echo_.store(0);
  this->seek_pending_.store(false);
  this->replay_asked_ = false;
  this->rects_.store(false);
  this->resend_.store(false);
  this->missed_.store(false);
  this->input_wanted_.store(false);
  if (this->input_q_ != nullptr)
    xQueueReset(this->input_q_);
  this->stats_wanted_ = false;
  this->stats_running_ = false;
  uint32_t width = 0;
  uint32_t height = 0;
  const bool target = this->page_target_(&width, &height);
  this->page_w_ = static_cast<uint16_t>(width);
  this->page_h_ = static_cast<uint16_t>(height);
#ifdef USE_SPEAKER
  this->sound_left_ = 0;
  this->sound_carry_len_ = 0;
  this->sound_pending_.store(this->speaker_.load() != nullptr);
#endif
#ifdef USE_STREAM_TOUCH
  if (this->touch_q_ != nullptr)
    xQueueReset(this->touch_q_);
  this->last_touch_valid_ = false;
#endif
  this->view_pending_.store(target);
  this->status_pending_.store(true);
  this->connected_.store(true);
  this->state_changed_.store(true);
  this->enable_loop_soon_any_context();
  this->send_pending_(client);

  uint32_t last_recv = millis();
  uint32_t last_stream = last_recv;
  bool wifi_held = false;
  bool kind_known = false;
  [[maybe_unused]] bool sink_seen = false;
  [[maybe_unused]] bool sender_done = false;
  bool superseded = false;
  const int listener = this->listen_fd_;
  auto wait = [&](bool socket, uint32_t timeout_ms) -> int {
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(this->wake_fd_, &readable);
    if (socket)
      FD_SET(client, &readable);
    const bool watch_listener = listener >= 0 && !superseded;
    if (watch_listener)
      FD_SET(listener, &readable);
    struct timeval tv = {.tv_sec = static_cast<time_t>(timeout_ms / 1000),
                         .tv_usec = static_cast<suseconds_t>((timeout_ms % 1000) * 1000)};
    const int ready =
        ::select(std::max({client, this->wake_fd_, listener}) + 1, &readable, nullptr, nullptr, &tv);
    if (ready < 0)
      return -1;
    if (ready > 0 && FD_ISSET(this->wake_fd_, &readable)) {
      uint64_t count;
      ::read(this->wake_fd_, &count, sizeof(count));
    }
    if (ready > 0 && watch_listener && FD_ISSET(listener, &readable)) {
      superseded = true;
      return -1;
    }
    return socket && ready > 0 && FD_ISSET(client, &readable) ? 1 : 0;
  };
  auto next_due_ms = [&]() -> uint32_t {
    const uint32_t now = millis();
    uint32_t due = RECV_TIMEOUT_MS - std::min<uint32_t>(now - last_recv, RECV_TIMEOUT_MS);
    if (wifi_held)
      due = std::min<uint32_t>(due, ROAM_QUIET_MS - std::min<uint32_t>(now - last_stream, ROAM_QUIET_MS));
    return std::min(due, this->stats_due_ms_()) + 1;
  };
  while (!this->drop_.load() && !superseded) {
#ifdef USE_STREAM_AVI
    avi::BufferedFileReader *sink = nullptr;
    avi::AviMediaPlayer *avi = nullptr;
    if (this->avi_streaming_.load()) {
      avi = this->avi_.load();
      if (avi == nullptr)
        break;
      sink = avi->stream_sink();
      if (sink != nullptr) {
        sink_seen = true;
      } else if (sink_seen || this->avi_refused_.load() || (!this->avi_wanted_.load() && avi->is_idle())) {
        const uint8_t message[2] = {'E', static_cast<uint8_t>(avi->played_to_end() ? 1 : 0)};
        ::send(client, message, sizeof(message), MSG_DONTWAIT);
        break;
      }
      if (sender_done) {
        this->send_pending_(client);
        wait(false, RECV_TIMEOUT_MS);
        continue;
      }
      if (sink == nullptr || avi->stream_room() < RECV_BYTES) {
        this->send_pending_(client);
        if (sink != nullptr) {
          if (avi->want_stream_room() < RECV_BYTES)
            wait(false, RECV_TIMEOUT_MS);
        } else {
          wait(false, RECV_TIMEOUT_MS);
        }
        last_recv = millis();
        continue;
      }
    }
#endif
    const int ready = wait(true, next_due_ms());
    this->send_pending_(client);
    if (wifi_held && millis() - last_stream > ROAM_QUIET_MS)
      this->hold_wifi_(wifi_held, false);
    if (ready == 0) {
      if (millis() - last_recv > RECV_TIMEOUT_MS) {
        ESP_LOGW(TAG, "Sender silent for %u s, disconnecting", static_cast<unsigned>(RECV_TIMEOUT_MS / 1000));
        break;
      }
      continue;
    }
    if (ready < 0)
      break;
    if (!kind_known) {
      uint8_t magic[4];
      const int peeked = ::recv(client, magic, sizeof(magic), MSG_PEEK);
      if (peeked <= 0)
        break;
      if (peeked < static_cast<int>(sizeof(magic))) {
        vTaskDelay(1);
        continue;
      }
      kind_known = true;
      if (std::memcmp(magic, "RIFF", sizeof(magic)) == 0) {
#ifdef USE_STREAM_AVI
        if (this->avi_.load() != nullptr) {
          this->avi_refused_.store(false);
          this->avi_wanted_.store(true);
          this->avi_streaming_.store(true);
          this->connected_.store(false);
          this->state_changed_.store(true);
          this->enable_loop_soon_any_context();
          continue;
        }
#endif
        ESP_LOGW(TAG, "An AVI arrived, but no AVI player takes it");
        break;
      }
    }
    const int received = ::recv(client, this->recv_buf_, RECV_BYTES, 0);
#ifdef USE_STREAM_AVI
    if (received == 0 && sink != nullptr) {
      if (this->replay_asked_) {
        this->avi_stop_.store(true);
        this->enable_loop_soon_any_context();
      } else {
        avi->end_stream();
      }
      sender_done = true;
      this->hold_wifi_(wifi_held, false);
      continue;
    }
#endif
    if (received <= 0) {
      ESP_LOGI(TAG, "Sender disconnected");
      break;
    }
    last_recv = millis();
    this->stats_.bytes.fetch_add(static_cast<uint32_t>(received));
    if (received > HEARTBEAT_BYTES) {
      last_stream = last_recv;
      this->hold_wifi_(wifi_held, true);
    }
#ifdef USE_STREAM_AVI
    if (sink != nullptr) {
      avi->push_stream(this->recv_buf_, static_cast<size_t>(received));
      continue;
    }
#endif
    this->feed_(this->recv_buf_, static_cast<size_t>(received));
  }

#ifdef USE_STREAM_AVI
  if (this->avi_streaming_.exchange(false)) {
    avi::AviMediaPlayer *avi = this->avi_.load();
    if (avi != nullptr)
      avi->end_stream();
  }
#endif
  this->hold_wifi_(wifi_held, false);
  if (this->current_ != nullptr) {
    xQueueSend(this->empty_q_, &this->current_, 0);
    this->current_ = nullptr;
  }
  this->connected_.store(false);
  while (this->draw_busy_.load() || uxQueueMessagesWaiting(this->filled_q_) != 0)
    wait(false, DRAIN_WAIT_MS);
  this->give_buffers_();
  this->close_page_.store(true);
  this->state_changed_.store(true);
  this->enable_loop_soon_any_context();
}

void StreamMediaPlayer::feed_(const uint8_t *data, size_t len) {
  while (len > 0) {
    if (this->skip_ > 0) {
      const size_t take = std::min<size_t>(this->skip_, len);
      this->skip_ -= take;
      data += take;
      len -= take;
      continue;
    }
#ifdef USE_SPEAKER
    if (this->sound_left_ > 0) {
      const size_t take = std::min<size_t>(this->sound_left_, len);
      this->play_sound_(data, take);
      this->stats_.sound_bytes.fetch_add(static_cast<uint32_t>(take));
      this->sound_left_ -= take;
      data += take;
      len -= take;
      continue;
    }
#endif
    if (this->current_ != nullptr) {
      Frame *frame = this->current_;
      const size_t take = std::min<size_t>(frame->total - frame->received, len);
      std::memcpy(frame->data + frame->received, data, take);
      frame->received += take;
      data += take;
      len -= take;
      if (frame->received == frame->total) {
        xQueueSend(this->filled_q_, &frame, portMAX_DELAY);
        this->stats_.rects.fetch_add(1);
        this->current_ = nullptr;
      }
      continue;
    }
    const size_t take = std::min(HEADER_BYTES - this->header_len_, len);
    std::memcpy(this->header_ + this->header_len_, data, take);
    this->header_len_ += take;
    data += take;
    len -= take;
    if (this->header_len_ < HEADER_BYTES)
      return;
    this->header_len_ = 0;
    const uint8_t type = this->header_[2];
    const uint16_t x = rd16(this->header_ + 4);
    const uint16_t y = rd16(this->header_ + 6);
    const uint16_t w = rd16(this->header_ + 8);
    const uint16_t h = rd16(this->header_ + 10);
    const uint32_t total = rd32(this->header_ + 12) >> 10;
#ifdef USE_SPEAKER
    if (type == UDISP_TYPE_PCM && this->sound_block_ != nullptr) {
      this->sound_in_ch_ = w == 0 ? 1 : static_cast<uint8_t>(w);
      this->sound_in_rate_ = h == 0 ? SOUND_DEFAULT_RATE : h;
      this->sound_left_ = total;
      continue;
    }
#endif
    if (type == UDISP_TYPE_ECHO) {
      this->echo_.store(ECHO_PENDING | x);
      this->wake_();
    }
    if (type == UDISP_TYPE_STATS)
      this->stats_wanted_ = x != 0;
    if (type == UDISP_TYPE_INPUT)
      this->input_wanted_.store(x != 0);
    if (type != UDISP_TYPE_JPG) {
      this->skip_ = total;
      continue;
    }
    const bool usable = w > 0 && h > 0 && static_cast<uint32_t>(x) + w <= this->page_w_ &&
                        static_cast<uint32_t>(y) + h <= this->page_h_ && total > 0 && total <= this->max_frame_bytes_;
    if (!usable) {
      if (!this->logged_bad_header_) {
        this->logged_bad_header_ = true;
        ESP_LOGW(TAG,
                 "Ignoring frames: %ux%u at %u,%u of %" PRIu32 " bytes is not a JPEG rectangle inside %ux%u of at most "
                 "%zu bytes",
                 w, h, x, y, total, this->page_w_, this->page_h_, this->max_frame_bytes_);
      }
      this->stats_.skipped.fetch_add(1);
      this->skip_ = total;
      continue;
    }
    Frame *frame = nullptr;
    bool got = xQueueReceive(this->empty_q_, &frame, 0) == pdTRUE;
    if (!got) {
      for (auto &slot : this->frames_) {
        if (slot.data == nullptr) {
          slot.data = psram_piece(this->max_frame_bytes_);
          if (slot.data != nullptr) {
            slot.capacity = this->max_frame_bytes_;
            frame = &slot;
            got = true;
          }
          break;
        }
      }
    }
    if (!got) {
      const int64_t waits = esp_timer_get_time();
      got = xQueueReceive(this->empty_q_, &frame, pdMS_TO_TICKS(FRAME_WAIT_MS)) == pdTRUE;
      this->stats_.wait_us.fetch_add(static_cast<uint32_t>(esp_timer_get_time() - waits));
    }
    if (!got) {
      this->stats_.skipped.fetch_add(1);
      this->skip_ = total;
      continue;
    }
    frame->x = x;
    frame->y = y;
    frame->w = w;
    frame->h = h;
    frame->total = total;
    frame->received = 0;
    this->current_ = frame;
  }
}

void StreamMediaPlayer::send_pending_(int client) {
  this->stats_step_(client);
  if (this->input_q_ != nullptr) {
    Input input;
    while (xQueuePeek(this->input_q_, &input, 0) == pdTRUE &&
           ::send(client, input.data, input.length, MSG_DONTWAIT) == static_cast<int>(input.length))
      xQueueReceive(this->input_q_, &input, 0);
  }
  const uint32_t echo = this->echo_.exchange(0);
  if ((echo & ECHO_PENDING) != 0) {
    const uint8_t message[3] = {'R', static_cast<uint8_t>(echo & 0xFF), static_cast<uint8_t>((echo >> 8) & 0xFF)};
    ::send(client, message, sizeof(message), MSG_DONTWAIT);
  }
  if (this->seek_pending_.exchange(false)) {
    const uint32_t mark = this->seek_ms_.load();
    const uint8_t message[5] = {'J', static_cast<uint8_t>(mark & 0xFF), static_cast<uint8_t>((mark >> 8) & 0xFF),
                                static_cast<uint8_t>((mark >> 16) & 0xFF), static_cast<uint8_t>(mark >> 24)};
    if (::send(client, message, sizeof(message), MSG_DONTWAIT) != static_cast<int>(sizeof(message))) {
      this->seek_pending_.store(true);
    } else {
      this->replay_asked_ = true;
    }
  }
  if (this->view_pending_.exchange(false)) {
    uint8_t report[32];
    const size_t report_len = this->output_ != nullptr ? this->output_->report(report, sizeof(report)) : 0;
    uint8_t message[12 + sizeof(report)];
    size_t at = 0;
    message[at++] = 'C';
    message[at++] = report_len > 7 ? report[7] : 16;
    message[at++] = 'V';
    message[at++] = static_cast<uint8_t>(this->page_w_ & 0xFF);
    message[at++] = static_cast<uint8_t>(this->page_w_ >> 8);
    message[at++] = static_cast<uint8_t>(this->page_h_ & 0xFF);
    message[at++] = static_cast<uint8_t>(this->page_h_ >> 8);
    message[at++] = this->turns_;
    const uint32_t still = static_cast<uint32_t>(this->max_frame_bytes_);
    for (int shift = 0; shift < 32; shift += 8)
      message[at++] = static_cast<uint8_t>(still >> shift);
    std::memcpy(message + at, report, report_len);
    at += report_len;
    if (::send(client, message, at, MSG_DONTWAIT) != static_cast<int>(at)) {
      this->view_pending_.store(true);
    } else if (this->avi_streaming_.load()) {
      this->replay_asked_ = true;
    }
  }
#ifdef USE_SPEAKER
  if (this->sound_pending_.exchange(false)) {
    uint32_t rate = this->sound_rate_;
    uint32_t min_rate = this->sound_rate_;
    uint32_t max_rate = this->sound_rate_;
    uint8_t channels = this->sound_channels_;
#ifdef USE_STREAM_RESAMPLER
    resampler::ResamplerSpeaker *resampler = this->resampler_.load();
    if (resampler != nullptr) {
      const audio::AudioStreamInfo format = resampler->active_format();
      rate = format.get_sample_rate();
      min_rate = resampler->active_min_sample_rate();
      max_rate = resampler->active_max_sample_rate();
      channels = std::min<uint8_t>(format.get_channels(), this->sound_channels_);
    }
#endif
    const uint8_t message[12] = {'A',
                                 static_cast<uint8_t>(rate / 1000),
                                 static_cast<uint8_t>((rate % 1000) / 50),
                                 'L',
                                 static_cast<uint8_t>(min_rate / 1000),
                                 static_cast<uint8_t>((min_rate % 1000) / 50),
                                 static_cast<uint8_t>(max_rate / 1000),
                                 static_cast<uint8_t>((max_rate % 1000) / 50),
                                 'N',
                                 channels,
                                 'F',
                                 this->codecs_};
    if (::send(client, message, sizeof(message), MSG_DONTWAIT) != static_cast<int>(sizeof(message)))
      this->sound_pending_.store(true);
  }
#endif
  // Hidden and shown again: the sender starts with a whole picture.
  if (this->resend_.exchange(false)) {
    const uint8_t message[] = {'S', 0, 'S', 1};
    if (::send(client, message, sizeof(message), MSG_DONTWAIT) != static_cast<int>(sizeof(message)))
      this->resend_.store(true);
  }
  if (this->status_pending_.exchange(false)) {
    const bool shown = this->shown_();
    const uint8_t message[2] = {'S', static_cast<uint8_t>(shown ? 1 : 0)};
    if (::send(client, message, sizeof(message), MSG_DONTWAIT) != static_cast<int>(sizeof(message)))
      this->status_pending_.store(true);
  }
#ifdef USE_STREAM_TOUCH
  if (this->touch_q_ == nullptr)
    return;
  Touch event;
  while (xQueuePeek(this->touch_q_, &event, 0) == pdTRUE) {
    uint8_t message[2 + TOUCH_MAX * 5];
    message[0] = 'T';
    message[1] = event.count;
    size_t at = 2;
    for (uint8_t i = 0; i < event.count; i++) {
      message[at++] = event.id[i];
      message[at++] = static_cast<uint8_t>(event.x[i] & 0xFF);
      message[at++] = static_cast<uint8_t>(event.x[i] >> 8);
      message[at++] = static_cast<uint8_t>(event.y[i] & 0xFF);
      message[at++] = static_cast<uint8_t>(event.y[i] >> 8);
    }
    if (::send(client, message, at, MSG_DONTWAIT) != static_cast<int>(at))
      return;
    xQueueReceive(this->touch_q_, &event, 0);
  }
#endif
}

uint32_t StreamMediaPlayer::stats_due_ms_() const {
  if (!this->stats_running_)
    return UINT32_MAX - 1;
  const uint32_t elapsed = millis() - this->stats_at_;
  return elapsed >= STATS_MS ? 0 : STATS_MS - elapsed;
}

void StreamMediaPlayer::stats_step_(int client) {
  std::atomic<uint32_t> *const counters[] = {&this->stats_.bytes,   &this->stats_.rects, &this->stats_.skipped,
                                             &this->stats_.wait_us, &this->stats_.drawn, &this->stats_.draw_us,
                                             &this->stats_.sound_bytes};
  const uint32_t now = millis();
  if (this->stats_wanted_ != this->stats_running_) {
    this->stats_running_ = this->stats_wanted_;
    this->stats_at_ = now;
    for (auto *counter : counters)
      counter->store(0);
    return;
  }
  if (!this->stats_running_ || now - this->stats_at_ < STATS_MS)
    return;
  constexpr size_t count = 1 + std::size(counters);
  uint8_t message[2 + count * 4];
  size_t at = 0;
  auto put = [&](uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8)
      message[at++] = static_cast<uint8_t>(value >> shift);
  };
  message[at++] = 'M';
  message[at++] = static_cast<uint8_t>(count);
  put(now - this->stats_at_);
  for (auto *counter : counters) {
    const uint32_t value = counter->exchange(0);
    put(counter == &this->stats_.wait_us || counter == &this->stats_.draw_us ? value / 1000 : value);
  }
  this->stats_at_ = now;
  ::send(client, message, at, MSG_DONTWAIT);
}

bool StreamMediaPlayer::post_input_(const uint8_t *message, uint8_t length) {
  if (this->input_q_ == nullptr || !this->input_wanted_.load() || this->direct_.load() != DIRECT_ON)
    return false;
  Input input{};
  input.length = length;
  std::memcpy(input.data, message, length);
  if (xQueueSend(this->input_q_, &input, 0) != pdTRUE) {
    Input oldest;
    xQueueReceive(this->input_q_, &oldest, 0);
    xQueueSend(this->input_q_, &input, 0);
  }
  this->wake_();
  return true;
}

#ifdef USE_LVGL_HID
bool StreamMediaPlayer::InputTaker::paused_key(uint16_t page, uint16_t usage, uint8_t mods, bool pressed, int action,
                                               uint32_t codepoint, bool level3, uint32_t source) {
  const auto kind = static_cast<uint8_t>(action < 0 ? 0xFF : action < lvgl::KeyBindings::BUILTIN_COUNT ? action : 0xFE);
  const uint8_t message[INPUT_MAX] = {'K',
                                      kind,
                                      static_cast<uint8_t>(page),
                                      static_cast<uint8_t>(page >> 8),
                                      static_cast<uint8_t>(usage),
                                      static_cast<uint8_t>(usage >> 8),
                                      mods,
                                      static_cast<uint8_t>(pressed ? 1 : 0),
                                      static_cast<uint8_t>(codepoint),
                                      static_cast<uint8_t>(codepoint >> 8),
                                      static_cast<uint8_t>(codepoint >> 16),
                                      static_cast<uint8_t>(codepoint >> 24),
                                      static_cast<uint8_t>(level3 ? 1 : 0)};
  return this->parent_->post_input_(message, sizeof(message));
}

bool StreamMediaPlayer::InputTaker::paused_text(uint32_t codepoint) {
  const uint8_t message[] = {'X', static_cast<uint8_t>(codepoint), static_cast<uint8_t>(codepoint >> 8),
                             static_cast<uint8_t>(codepoint >> 16), static_cast<uint8_t>(codepoint >> 24)};
  return this->parent_->post_input_(message, sizeof(message));
}

bool StreamMediaPlayer::InputTaker::paused_pointer(int16_t dx, int16_t dy, int16_t wheel, uint8_t buttons) {
  const uint8_t message[] = {'P',
                             static_cast<uint8_t>(dx),
                             static_cast<uint8_t>(dx >> 8),
                             static_cast<uint8_t>(dy),
                             static_cast<uint8_t>(dy >> 8),
                             static_cast<uint8_t>(std::clamp<int16_t>(wheel, -127, 127)),
                             buttons};
  return this->parent_->post_input_(message, sizeof(message));
}
#endif

void StreamMediaPlayer::draw_entry_(void *arg) { static_cast<StreamMediaPlayer *>(arg)->draw_loop_(); }

void StreamMediaPlayer::draw_loop_() {
  while (true) {
    Frame *frame = nullptr;
    if (xQueueReceive(this->filled_q_, &frame, portMAX_DELAY) != pdTRUE || frame == nullptr) {
      if (this->stop_.load())
        break;
      continue;
    }
    this->draw_busy_.store(true);
    if (this->reopen_.load()) {
      xQueueSend(this->empty_q_, &frame, 0);
      this->draw_busy_.store(false);
      this->wake_();
      this->enable_loop_soon_any_context();
      continue;
    }
    const int64_t started = esp_timer_get_time();
    const bool whole = frame->x == 0 && frame->y == 0 && frame->w == this->page_w_ && frame->h == this->page_h_;
    bool drawn = false;
    if (whole && this->connected_.load() && !this->holds_() && this->direct_possible_()) {
      drawn = this->direct_picture_(*frame);
    } else if (this->direct_.load() != DIRECT_OFF) {
      if (!whole)
        this->rects_.store(true);
      this->reopen_.store(true);
      this->enable_loop_soon_any_context();
    } else if (this->connected_.load() && this->output_ != nullptr && !this->holds_()) {
      display::VideoCanvas *canvas = this->open_target_();
      if (canvas != nullptr) {
        this->canvas_ = canvas;
        if (canvas->width() != this->page_w_ || canvas->height() != this->page_h_) {
          this->page_w_ = static_cast<uint16_t>(canvas->width());
          this->page_h_ = static_cast<uint16_t>(canvas->height());
          this->view_pending_.store(true);
        }
        this->status_pending_.store(true);
        this->enable_loop_soon_any_context();
      }
    }
    if (this->holds_())
      drawn = this->canvas_->page_rect(frame->data, frame->received, frame->x, frame->y, frame->w, frame->h);
    if (drawn) {
      this->stats_.drawn.fetch_add(1);
      this->stats_.draw_us.fetch_add(static_cast<uint32_t>(esp_timer_get_time() - started));
    }
    xQueueSend(this->empty_q_, &frame, 0);
    this->draw_busy_.store(false);
    this->wake_();
  }
  this->draw_parked_.store(true);
  while (true)
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

#ifdef USE_SPEAKER
void StreamMediaPlayer::play_sound_(const uint8_t *data, size_t len) {
  speaker::Speaker *speaker = this->speaker_.load();
  if (speaker == nullptr) {
    this->sound_carry_len_ = 0;
    return;
  }
  uint32_t min_rate = this->sound_rate_;
  uint32_t max_rate = this->sound_rate_;
#ifdef USE_STREAM_RESAMPLER
  resampler::ResamplerSpeaker *resampler = this->resampler_.load();
  if (resampler != nullptr) {
    min_rate = resampler->active_min_sample_rate();
    max_rate = resampler->active_max_sample_rate();
  }
#endif
  const uint32_t rate = this->sound_in_rate_;
  if (rate < min_rate || rate > max_rate || this->sound_in_ch_ > 2) {
    if (!this->logged_sound_format_) {
      this->logged_sound_format_ = true;
      ESP_LOGW(TAG, "Sound of %u Hz, %u channel(s) does not fit the speaker (%u-%u Hz): not played",
               static_cast<unsigned>(rate), this->sound_in_ch_, static_cast<unsigned>(min_rate),
               static_cast<unsigned>(max_rate));
    }
    this->sound_carry_len_ = 0;
    return;
  }
  this->logged_sound_format_ = false;
  speaker->set_audio_stream_info(audio::AudioStreamInfo(16, this->sound_channels_, rate));
  const size_t in_frame = static_cast<size_t>(this->sound_in_ch_) * sizeof(int16_t);
  if (this->sound_carry_len_ >= in_frame)
    this->sound_carry_len_ = 0;
  while (len > 0) {
    if (this->sound_carry_len_ > 0 || len < in_frame) {
      const size_t take = std::min(in_frame - this->sound_carry_len_, len);
      std::memcpy(this->sound_carry_ + this->sound_carry_len_, data, take);
      this->sound_carry_len_ += take;
      data += take;
      len -= take;
      if (this->sound_carry_len_ < in_frame)
        return;
      this->emit_sound_(this->sound_carry_, 1);
      this->sound_carry_len_ = 0;
      continue;
    }
    const size_t frames = len / in_frame;
    this->emit_sound_(data, frames);
    data += frames * in_frame;
    len -= frames * in_frame;
  }
}

void StreamMediaPlayer::emit_sound_(const uint8_t *src, size_t frames) {
  const uint8_t in_ch = this->sound_in_ch_;
  const uint8_t out_ch = this->sound_channels_;
  const size_t out_frame = static_cast<size_t>(out_ch) * sizeof(int16_t);
  for (size_t i = 0; i < frames; i++) {
    int16_t in[2] = {0, 0};
    std::memcpy(in, src + i * in_ch * sizeof(int16_t), in_ch * sizeof(int16_t));
    int16_t out[2] = {0, 0};
    if (in_ch == out_ch) {
      out[0] = in[0];
      out[1] = in_ch == 2 ? in[1] : 0;
    } else if (in_ch == 1) {
      out[0] = out[1] = in[0];
    } else {
      out[0] = static_cast<int16_t>((static_cast<int32_t>(in[0]) + in[1]) / 2);
    }
    std::memcpy(this->sound_block_ + this->sound_block_used_, out, out_frame);
    this->sound_block_used_ += out_frame;
    if (this->sound_block_used_ + out_frame > this->sound_block_size_)
      this->flush_sound_();
  }
}

void StreamMediaPlayer::flush_sound_() {
  const size_t length = this->sound_block_used_;
  speaker::Speaker *speaker = this->speaker_.load();
  const size_t written = speaker != nullptr ? speaker->play(this->sound_block_, length) : 0;
  if (written >= length || written == 0) {
    this->sound_block_used_ = 0;
    return;
  }
  std::memmove(this->sound_block_, this->sound_block_ + written, length - written);
  this->sound_block_used_ = length - written;
}
#endif

#ifdef USE_STREAM_TOUCH
void StreamMediaPlayer::touch_input(hid::HIDInput *input) {
  if ((input->get_device_kinds() & hid::HID_DEVICE_TOUCHSCREEN) == 0)
    return;
  input->add_on_touch_callback(
      [this](const hid::TouchContact *contacts, uint8_t count) { this->on_touch(contacts, count); });
}

void StreamMediaPlayer::on_touch(const hid::TouchContact *contacts, uint8_t count) {
  if (this->touch_q_ == nullptr || !this->connected_.load() || !this->shown_())
    return;
  const bool direct = this->direct_.load() == DIRECT_ON;
  const int32_t top = direct ? (this->output_->display()->get_native_height() - this->page_h_) / 2 : 0;
  Touch event{};
  for (uint8_t i = 0; i < count; i++) {
    const hid::TouchContact &point = contacts[i];
    if (event.count >= TOUCH_MAX)
      break;
    int32_t x = point.x;
    int32_t y = static_cast<int32_t>(point.y) - top;
    if (direct ? y < 0 || x >= this->page_w_ || y >= this->page_h_ : !this->canvas_->canvas_point(&x, &y))
      continue;
    event.id[event.count] = point.id;
    event.x[event.count] = static_cast<uint16_t>(x);
    event.y[event.count] = static_cast<uint16_t>(y);
    event.count++;
  }
  if (this->last_touch_valid_ && std::memcmp(&event, &this->last_touch_, sizeof(event)) == 0)
    return;
  this->last_touch_ = event;
  this->last_touch_valid_ = true;
  if (xQueueSend(this->touch_q_, &event, 0) != pdTRUE) {
    Touch discarded;
    xQueueReceive(this->touch_q_, &discarded, 0);
    xQueueSend(this->touch_q_, &event, 0);
  }
  this->wake_();
}
#endif

}

#endif
