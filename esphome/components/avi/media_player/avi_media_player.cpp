#include "avi_media_player.h"

#ifdef USE_ESP32_VARIANT_ESP32P4

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include "esp_cache.h"
#include "esp_heap_caps.h"

#include <algorithm>
#include <cinttypes>

namespace esphome::avi {

static const char *const TAG = "avi.media_player";

static constexpr size_t ALIGN = 128;
static constexpr uint32_t FLIP_WAIT_MS = 100;

static constexpr size_t SOUND_RING = 64 * 1024;
static constexpr size_t SOUND_DECODER_IN = 64 * 1024;
static constexpr size_t SOUND_DECODER_OUT = 32 * 1024;
static constexpr size_t PCM_CHUNK = 4096;
static constexpr size_t INDEX_BYTES = 256 * 1024;

#ifdef USE_SPEAKER
class PsramRing : public ring_buffer::RingBuffer {
 public:
  ~PsramRing() {
    if (this->created_)
      vRingbufferDelete(this->handle_());
  }
  static std::shared_ptr<ring_buffer::RingBuffer> make(uint8_t *storage, size_t len) {
    auto ring = std::make_shared<PsramRing>();
    if (xRingbufferCreateStatic(len, RINGBUF_TYPE_BYTEBUF, storage, &ring->structure_) != ring->handle_())
      return nullptr;
    ring->size_ = len;
    ring->created_ = true;
    return ring;
  }

 protected:
  bool created_{false};
};
#endif

static uint8_t *psram_piece(size_t size) {
  return static_cast<uint8_t *>(heap_caps_aligned_calloc(ALIGN, 1, (size + ALIGN - 1) & ~(ALIGN - 1),
                                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

void AviMediaPlayer::setup() {
  this->own_canvas_.set_display(this->display_);
  this->own_output_.add_canvas(&this->own_canvas_);
  this->state = media_player::MEDIA_PLAYER_STATE_IDLE;
  this->disable_loop();
}

void AviMediaPlayer::dump_config() {
  ESP_LOGCONFIG(TAG,
                "AVI media player:\n"
                "  Read-ahead: %zu bytes\n"
                "  Frame: %zu bytes",
                this->ring_size_, this->frame_size_);
}

media_player::MediaPlayerTraits AviMediaPlayer::get_traits() {
  media_player::MediaPlayerTraits traits;
  traits.set_supports_pause(true);
  traits.add_feature_flags(media_player::MediaPlayerEntityFeature::SEEK);
  return traits;
}

float AviMediaPlayer::position() const {
  const float played =
      static_cast<float>(static_cast<uint64_t>(this->position_frame_.load()) * this->frame_us_) / 1000000.0f;
  if (this->stream_source_)
    return static_cast<float>(this->stream_start_ms_.load()) / 1000.0f + played;
  return played;
}

float AviMediaPlayer::duration() const {
  if (this->stream_source_)
    return static_cast<float>(this->stream_length_ms_.load()) / 1000.0f;
  return static_cast<float>(static_cast<uint64_t>(this->total_frames_.load()) * this->frame_us_) / 1000000.0f;
}

bool AviMediaPlayer::can_seek() const {
  const uint8_t run = this->run_.load();
  if (run != RUN_PLAYING && run != RUN_PAUSED)
    return false;
  if (this->stream_source_)
    return this->stream_seekable_.load() && this->stream_length_ms_.load() != 0 && this->stream_seek_cb_ != nullptr;
  return !this->seek_failed_ && this->total_frames_.load() != 0;
}

void AviMediaPlayer::seek(float seconds) {
  if (!this->can_seek())
    return;
  if (this->stream_source_) {
    const uint32_t length = this->stream_length_ms_.load();
    const float wanted = seconds * 1000.0f;
    const uint32_t mark = wanted <= 0.0f ? 0 : std::min<uint32_t>(static_cast<uint32_t>(wanted), length);
    this->stream_seek_cb_(this->room_arg_, mark);
    return;
  }
  if (this->task_handle_ == nullptr || this->frame_us_ == 0)
    return;
  const uint32_t last = this->total_frames_.load() - 1;
  const float wanted = seconds * 1000000.0f / static_cast<float>(this->frame_us_);
  const uint32_t frame = wanted <= 0.0f ? 0 : std::min<uint32_t>(static_cast<uint32_t>(wanted), last);
  this->seek_frame_.store(frame);
  this->position_frame_.store(frame);
  this->seek_pending_.store(true);
  xTaskNotifyGive(this->task_handle_);
}

void AviMediaPlayer::set_video_overlay(display::VideoOverlay *overlay) {
  if (overlay == this->overlay_)
    return;
  if (this->overlay_ != nullptr)
    this->overlay_->set_repaint(nullptr, nullptr);
  this->overlay_ = overlay;
  if (overlay != nullptr)
    overlay->set_repaint(&AviMediaPlayer::repaint_cb_, this);
}

void AviMediaPlayer::repaint_cb_(void *arg) {
  auto *player = static_cast<AviMediaPlayer *>(arg);
  player->repaint_.store(true);
  if (player->task_handle_ != nullptr)
    xTaskNotifyGive(player->task_handle_);
}

void AviMediaPlayer::overlay_end_() {
  if (!this->overlay_on_)
    return;
  this->overlay_on_ = false;
  if (this->overlay_ != nullptr)
    this->overlay_->overlay_close();
}

void AviMediaPlayer::play_index_(size_t index) {
  if (index >= this->list_.size())
    return;
  this->index_ = index;
  if (this->run_.load() != RUN_IDLE) {
    this->pending_ = static_cast<int>(index);
    this->advance_ = false;
    this->stop_();
    return;
  }
  this->advance_ = true;
  this->stream_source_ = false;
  const bool canvas = !this->fullscreen_ && this->file_canvas_ != nullptr && !this->file_canvas_->turns_in_software();
  if (this->in_canvas_.exchange(canvas) != canvas)
    this->target_changed_.store(true);
  this->start_(this->list_[index]);
}

void AviMediaPlayer::set_canvas(display::VideoCanvas *canvas, uint16_t width, uint16_t height) {
  this->file_canvas_ = canvas;
  this->file_canvas_w_ = canvas != nullptr ? width : 0;
  this->file_canvas_h_ = canvas != nullptr ? height : 0;
  if (canvas != nullptr)
    note_registration(&AviMediaPlayer::undo_canvas_, this, canvas, nullptr);
}

void AviMediaPlayer::undo_canvas_(void *target, void *canvas, void *unused) {
  auto *player = static_cast<AviMediaPlayer *>(target);
  if (player->file_canvas_ == canvas)
    player->set_canvas(nullptr, 0, 0);
  if (player->canvas_ != canvas || !player->holds_() || !retry_registration_undo())
    return;
  player->advance_ = false;
  player->pending_ = -1;
  player->stop_();
}

void AviMediaPlayer::set_fullscreen(bool fullscreen) {
  if (this->fullscreen_ == fullscreen)
    return;
  this->fullscreen_ = fullscreen;
  const uint8_t run = this->run_.load();
  if (this->stream_source_ || (run != RUN_PLAYING && run != RUN_PAUSED) || this->file_canvas_ == nullptr)
    return;
  const bool canvas = !fullscreen && !this->file_canvas_->turns_in_software() &&
                      ((this->video_w_ <= this->file_canvas_w_ && this->video_h_ <= this->file_canvas_h_) ||
                       this->file_canvas_->scale_fits(this->video_w_, this->video_h_, this->video_fps_));
  if (canvas == this->in_canvas_.load())
    return;
  this->switch_pending_.store(true);
  if (this->task_handle_ != nullptr)
    xTaskNotifyGive(this->task_handle_);
}

display::VideoCanvas *AviMediaPlayer::open_canvas_(uint32_t width, uint32_t height, uint32_t fps) {
  display::VideoCanvas *canvas = nullptr;
  if (this->stream_source_) {
    if (this->stream_canvas_ != nullptr)
      canvas = this->output_->open_on(this->stream_canvas_, width, height, fps, false, this);
  } else if (this->in_canvas_.load()) {
    if (width <= this->file_canvas_w_ && height <= this->file_canvas_h_) {
      canvas = this->output_->open_on(this->file_canvas_, width, height, fps, false, this);
    } else if (this->file_canvas_->scale_fits(width, height, fps)) {
      canvas = this->output_->open_on(this->file_canvas_, width, height, fps, false, this, true);
    }
  }
  if (canvas == nullptr && this->in_canvas_.exchange(false))
    this->target_changed_.store(true);
  if (canvas == nullptr && !(this->stream_source_ && this->stream_canvas_ != nullptr))
    canvas = this->output_->open(width, height, fps, false, this);
  return canvas;
}

void AviMediaPlayer::switch_canvas_() {
  const bool canvas = !this->fullscreen_ && this->file_canvas_ != nullptr && !this->file_canvas_->turns_in_software();
  if (this->in_canvas_.exchange(canvas) != canvas)
    this->target_changed_.store(true);
  if (this->canvas_ != nullptr) {
    this->canvas_->stop_feed();
    this->canvas_->set_overlay(nullptr);
    this->canvas_->close();
  }
  this->canvas_ = this->open_canvas_(this->video_w_, this->video_h_, this->video_fps_);
  if (this->canvas_ == nullptr) {
    ESP_LOGE(TAG, "%s is %" PRIu32 "x%" PRIu32 " at %" PRIu32 " fps: no canvas or screen output takes it",
             this->path_.c_str(), this->video_w_, this->video_h_, this->video_fps_);
    this->error_.store(ERROR_FORMAT);
    return;
  }
  if (this->overlay_on_)
    this->canvas_->set_overlay(this->overlay_);
  if (this->shown_len_ != 0)
    this->canvas_->repaint(this->frame_, this->shown_len_, FLIP_WAIT_MS);
}

void AviMediaPlayer::control(const media_player::MediaPlayerCall &call) {
  const bool enqueue =
      call.get_command().has_value() && call.get_command().value() == media_player::MEDIA_PLAYER_COMMAND_ENQUEUE;
  if (call.get_media_url().has_value()) {
    std::string url = call.get_media_url().value();
    if (url.rfind("file://", 0) == 0)
      url.erase(0, 7);
    this->resume_frame_ = 0;
    if (enqueue) {
      this->list_.push_back(url);
      if (this->run_.load() == RUN_IDLE && this->pending_ < 0)
        this->play_index_(this->list_.size() - 1);
      return;
    }
    this->list_.clear();
    this->list_.push_back(url);
    this->play_index_(0);
    return;
  }
  if (!call.get_command().has_value())
    return;
  switch (call.get_command().value()) {
    case media_player::MEDIA_PLAYER_COMMAND_NEXT:
      this->play_index_(this->index_ + 1);
      break;
    case media_player::MEDIA_PLAYER_COMMAND_PREVIOUS:
      this->play_index_(this->index_ > 0 ? this->index_ - 1 : 0);
      break;
    case media_player::MEDIA_PLAYER_COMMAND_CLEAR_PLAYLIST:
      this->list_.clear();
      this->index_ = 0;
      break;
    case media_player::MEDIA_PLAYER_COMMAND_PLAY:
      if (this->run_.load() == RUN_PAUSED) {
        this->run_.store(RUN_PLAYING);
        xTaskNotifyGive(this->task_handle_);
#ifdef USE_SPEAKER
        if (this->sound_task_ != nullptr)
          xTaskNotifyGive(this->sound_task_);
#endif
        this->state = media_player::MEDIA_PLAYER_STATE_PLAYING;
        this->publish_state();
      }
      break;
    case media_player::MEDIA_PLAYER_COMMAND_PAUSE:
      if (this->run_.load() == RUN_PLAYING) {
        this->run_.store(RUN_PAUSED);
        this->state = media_player::MEDIA_PLAYER_STATE_PAUSED;
        this->publish_state();
      }
      break;
    case media_player::MEDIA_PLAYER_COMMAND_TOGGLE: {
      const uint8_t run = this->run_.load();
      if (run == RUN_PLAYING || run == RUN_PAUSED) {
        auto next = this->make_call();
        next.set_command(run == RUN_PLAYING ? media_player::MEDIA_PLAYER_COMMAND_PAUSE
                                            : media_player::MEDIA_PLAYER_COMMAND_PLAY);
        next.perform();
      }
      break;
    }
    case media_player::MEDIA_PLAYER_COMMAND_STOP:
      this->advance_ = false;
      this->pending_ = -1;
      this->stop_();
      break;
    default:
      break;
  }
}

bool AviMediaPlayer::start_(const std::string &path) {
  if (this->run_.load() != RUN_IDLE) {
    ESP_LOGW(TAG, "Not starting %s: playback still ends", path.c_str());
    return false;
  }
  if (this->display_ == nullptr) {
    ESP_LOGE(TAG, "No display");
    return false;
  }
  if (this->holds_()) {
    ESP_LOGW(TAG, "Not starting %s: the last canvas picture is still shown", path.c_str());
    return false;
  }
  this->path_ = path;
  this->error_.store(ERROR_NONE);
#ifdef USE_SPEAKER
  this->sound_out_ = this->speaker_;
#endif
  if (this->latency_fn_ != nullptr)
    this->set_audio_latency(this->latency_fn_());
  this->sound_hold_ms_ = this->audio_latency_us_ < 0 ? static_cast<uint32_t>(-this->audio_latency_us_ / 1000) : 0;
  this->ring_ = psram_piece(this->ring_size_);
  this->frame_ = psram_piece(this->frame_size_);
  if (this->ring_ == nullptr || this->frame_ == nullptr) {
    ESP_LOGE(TAG, "No memory for %s (largest PSRAM block %zu)", path.c_str(),
             heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    this->error_.store(ERROR_MEMORY);
    this->release_();
    return false;
  }
  esp_timer_create_args_t pace{};
  pace.callback = &AviMediaPlayer::pace_cb_;
  pace.arg = this;
  pace.dispatch_method = ESP_TIMER_TASK;
  pace.name = "avi_pace";
  if (esp_timer_create(&pace, &this->pace_timer_) != ESP_OK) {
    this->pace_timer_ = nullptr;
    this->release_();
    return false;
  }
  this->abort_ = false;
  this->ended_.store(false);
  this->frame_failed_ = false;
  this->seek_failed_.store(false);
  this->seek_pending_.store(false);
  this->repaint_.store(false);
  this->position_frame_.store(0);
  this->shown_len_ = 0;
  this->run_.store(RUN_STARTING);
  this->overlay_on_ = this->overlay_ != nullptr && this->output_ == &this->own_output_ &&
                      this->overlay_->overlay_open(this->display_, this->stream_source_);
  if (xTaskCreatePinnedToCoreWithCaps(&AviMediaPlayer::task_entry_, "avi_play", 8192, this, 1, &this->task_handle_, 0,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
    this->task_handle_ = nullptr;
    this->run_.store(RUN_IDLE);
    this->release_();
    this->overlay_end_();
    return false;
  }
  this->state = media_player::MEDIA_PLAYER_STATE_PLAYING;
  this->publish_state();
  this->enable_loop();
  return true;
}

bool AviMediaPlayer::play_stream(void (*room)(void *), void (*seek)(void *, uint32_t), void *arg,
                                 display::VideoCanvas *canvas) {
  if (this->run_.load() != RUN_IDLE)
    return false;
  this->stream_seekable_.store(false);
  this->stream_start_ms_.store(0);
  this->stream_length_ms_.store(0);
  this->stream_seek_cb_ = seek;
  this->list_.clear();
  this->index_ = 0;
  this->advance_ = false;
  this->pending_ = -1;
  this->stream_source_ = true;
  this->stream_canvas_ = canvas;
  this->in_canvas_.store(canvas != nullptr);
  this->room_cb_ = room;
  this->room_arg_ = arg;
  if (this->start_("network stream"))
    return true;
  this->room_cb_ = nullptr;
  this->stream_seek_cb_ = nullptr;
  this->room_arg_ = nullptr;
  this->stream_canvas_ = nullptr;
  return false;
}

void AviMediaPlayer::stop_() {
  const uint8_t run = this->run_.load();
  if (run == RUN_IDLE || run == RUN_STOPPING)
    return;
  this->run_.store(RUN_STOPPING);
  this->abort_ = true;
  xTaskNotifyGive(this->task_handle_);
#ifdef USE_SPEAKER
  if (this->sound_task_ != nullptr)
    xTaskNotifyGive(this->sound_task_);
#endif
}

void AviMediaPlayer::loop() {
  this->output_->loop();
  if (this->reader_ != nullptr)
    this->reader_->service();
  if (this->ended_.exchange(false))
    this->end_();
  if (this->target_changed_.exchange(false))
    this->publish_state();
  if (this->run_.load() == RUN_IDLE && !this->holds_())
    this->disable_loop();
}

bool AviMediaPlayer::teardown() {
  std::vector<std::string>().swap(this->list_);
  this->index_ = 0;
  this->advance_ = false;
  this->pending_ = -1;
  this->stop_();
  this->loop();
  if (this->run_.load() != RUN_IDLE || this->holds_())
    return false;
  this->room_cb_ = nullptr;
  this->room_arg_ = nullptr;
  if (this->overlay_ != nullptr) {
    this->overlay_->set_repaint(nullptr, nullptr);
    this->overlay_ = nullptr;
  }
  note_registration_target_gone(this);
  return true;
}

#ifdef USE_SPEAKER
void AviMediaPlayer::set_speaker(speaker::Speaker *speaker) {
  this->speaker_ = speaker;
  if (speaker != nullptr)
    note_registration(&AviMediaPlayer::undo_speaker_, this, speaker, nullptr);
  if (this->sound_out_ == nullptr || this->sound_out_ == speaker)
    return;
  this->advance_ = false;
  this->pending_ = -1;
  this->stop_();
}

void AviMediaPlayer::undo_speaker_(void *target, void *speaker, void *unused) {
  auto *player = static_cast<AviMediaPlayer *>(target);
  if (player->speaker_ == speaker)
    player->set_speaker(nullptr);
  if (player->sound_out_ != speaker || !retry_registration_undo())
    return;
  player->advance_ = false;
  player->pending_ = -1;
  player->stop_();
}
#endif

void AviMediaPlayer::set_audio_latency_lambda(int32_t (*latency)()) {
  this->latency_fn_ = latency;
  if (latency != nullptr)
    note_registration(&AviMediaPlayer::undo_latency_, this, reinterpret_cast<void *>(latency), nullptr);
}

void AviMediaPlayer::undo_latency_(void *target, void *latency, void *unused) {
  auto *player = static_cast<AviMediaPlayer *>(target);
  if (reinterpret_cast<void *>(player->latency_fn_) == latency)
    player->latency_fn_ = nullptr;
}

void AviMediaPlayer::end_() {
  this->sink_.store(nullptr);
  if (this->sink_users_.load() != 0 || (package_stopping && this->reader_ != nullptr && this->reader_->busy())) {
    this->run_.store(RUN_STOPPING);
    this->ended_.store(true);
    return;
  }
  this->release_();
  if (this->task_handle_ != nullptr) {
    vTaskDeleteWithCaps(this->task_handle_);
    this->task_handle_ = nullptr;
  }
  this->run_.store(RUN_IDLE);
  const int pending = this->pending_;
  this->pending_ = -1;
  if (pending >= 0) {
    this->play_index_(static_cast<size_t>(pending));
  } else if (this->advance_ && this->index_ + 1 < this->list_.size()) {
    this->play_index_(this->index_ + 1);
  }
  if (this->run_.load() != RUN_IDLE)
    return;
  this->overlay_end_();
  this->state = media_player::MEDIA_PLAYER_STATE_IDLE;
  this->publish_state();
  if (!this->holds_())
    this->disable_loop();
}

void AviMediaPlayer::release_() {
#ifdef USE_SPEAKER
  if (this->sound_task_ != nullptr) {
    vTaskDeleteWithCaps(this->sound_task_);
    this->sound_task_ = nullptr;
  }
  this->sound_decoder_.reset();
  this->sound_ring_.reset();
  heap_caps_free(this->sound_mem_);
  this->sound_mem_ = nullptr;
  this->pcm_chunk_ = nullptr;
  this->pcm_held_ = false;
  this->sound_out_ = nullptr;
#endif
  this->sink_.store(nullptr);
  this->parser_.reset();
  this->reader_.reset();
  this->room_cb_ = nullptr;
  this->stream_seek_cb_ = nullptr;
  this->room_arg_ = nullptr;
  this->stream_canvas_ = nullptr;
  if (this->pace_timer_ != nullptr) {
    esp_timer_stop(this->pace_timer_);
    esp_timer_delete(this->pace_timer_);
    this->pace_timer_ = nullptr;
  }
  if (this->canvas_ != nullptr)
    this->canvas_->set_overlay(nullptr);
  if (this->holds_())
    this->canvas_->close();
  heap_caps_free(this->ring_);
  this->ring_ = nullptr;
  heap_caps_free(this->frame_);
  this->frame_ = nullptr;
  heap_caps_free(this->index_mem_);
  this->index_mem_ = nullptr;
  this->total_frames_.store(0);
  this->shown_len_ = 0;
}

BufferedFileReader *AviMediaPlayer::take_sink_() {
  this->sink_users_.fetch_add(1);
  BufferedFileReader *sink = this->sink_.load();
  if (sink == nullptr)
    this->sink_users_.fetch_sub(1);
  return sink;
}

size_t AviMediaPlayer::stream_room() {
  BufferedFileReader *sink = this->take_sink_();
  if (sink == nullptr)
    return 0;
  const size_t room = sink->stream_room();
  this->sink_users_.fetch_sub(1);
  return room;
}

size_t AviMediaPlayer::want_stream_room() {
  BufferedFileReader *sink = this->take_sink_();
  if (sink == nullptr)
    return 0;
  sink->want_room();
  const size_t room = sink->stream_room();
  this->sink_users_.fetch_sub(1);
  return room;
}

void AviMediaPlayer::push_stream(const uint8_t *data, size_t len) {
  BufferedFileReader *sink = this->take_sink_();
  if (sink == nullptr)
    return;
  sink->push(data, len);
  this->sink_users_.fetch_sub(1);
}

void AviMediaPlayer::end_stream() {
  BufferedFileReader *sink = this->take_sink_();
  if (sink == nullptr)
    return;
  sink->end_stream();
  this->sink_users_.fetch_sub(1);
}

void AviMediaPlayer::task_entry_(void *arg) {
  auto *player = static_cast<AviMediaPlayer *>(arg);
  player->task_();
  player->ended_.store(true);
  App.wake_loop_threadsafe();
  while (true)
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

void AviMediaPlayer::pace_cb_(void *arg) { xTaskNotifyGive(static_cast<AviMediaPlayer *>(arg)->task_handle_); }

void AviMediaPlayer::wait_until_(int64_t when_us) {
  const int64_t now = esp_timer_get_time();
  if (when_us <= now)
    return;
  ulTaskNotifyTake(pdTRUE, 0);
  esp_timer_stop(this->pace_timer_);
  esp_timer_start_once(this->pace_timer_, static_cast<uint64_t>(when_us - now));
  while (esp_timer_get_time() < when_us && this->run_.load() == RUN_PLAYING)
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

bool AviMediaPlayer::open_() {
  this->reader_ = std::make_unique<BufferedFileReader>();
  this->reader_->set_abort_flag(&this->abort_);
  this->reader_->set_ring(this->ring_, this->ring_size_);
  if (this->stream_source_) {
    if (this->room_cb_ != nullptr)
      this->reader_->set_room_callback(this->room_cb_, this->room_arg_);
    if (!this->reader_->open_stream()) {
      ESP_LOGE(TAG, "The network stream not opened");
      return false;
    }
    this->sink_.store(this->reader_.get());
    if (this->room_cb_ != nullptr)
      this->room_cb_(this->room_arg_);
  } else if (!this->reader_->open(this->path_.c_str())) {
    ESP_LOGE(TAG, "%s not opened", this->path_.c_str());
    this->error_.store(ERROR_NOT_FOUND);
    return false;
  }
  this->parser_ = std::make_unique<AVIParser>();
  if (!this->parser_->open(this->reader_.get())) {
    ESP_LOGE(TAG, "%s is no AVI", this->path_.c_str());
    this->error_.store(ERROR_FORMAT);
    return false;
  }
  const AVIStreamInfo *video = this->parser_->get_video_info();
  if (video == nullptr || video->fps_num == 0) {
    ESP_LOGE(TAG, "%s has no video stream", this->path_.c_str());
    this->error_.store(ERROR_FORMAT);
    return false;
  }
  this->frame_us_ = static_cast<uint32_t>(1000000ull * video->fps_den / video->fps_num);
  const uint32_t fps = (video->fps_num + video->fps_den - 1) / video->fps_den;
  this->video_w_ = video->width;
  this->video_h_ = video->height;
  this->video_fps_ = fps;
  this->canvas_ = nullptr;
  this->switch_pending_.store(false);
  this->canvas_ = this->open_canvas_(video->width, video->height, fps);
  if (this->canvas_ == nullptr) {
    ESP_LOGE(TAG, "%s is %" PRIu32 "x%" PRIu32 " at %" PRIu32 " fps: no canvas or screen output takes it",
             this->path_.c_str(), video->width, video->height, fps);
    this->error_.store(ERROR_FORMAT);
    return false;
  }
  this->total_frames_.store(video->total_frames);
  if (this->overlay_on_)
    this->canvas_->set_overlay(this->overlay_);
  this->pcm_ = false;
#ifdef USE_SPEAKER
  const AVIStreamInfo *audio = this->parser_->get_audio_info();
  if (this->sound_out_ != nullptr && audio != nullptr) {
    if (static_cast<AVIAudioCodec>(audio->codec) == AVIAudioCodec::PCM && audio->bits_per_sample == 16) {
      this->sound_out_->set_audio_stream_info(
          audio::AudioStreamInfo(16, static_cast<uint8_t>(audio->channels), audio->sample_rate));
      this->pcm_ = true;
      if (this->sound_hold_ms_ > 0 && !this->pcm_hold_start_(audio))
        ESP_LOGW(TAG, "%s: no PSRAM to hold its sound %" PRIu32 " ms", this->path_.c_str(), this->sound_hold_ms_);
    } else if (!this->sound_start_(audio)) {
      ESP_LOGW(TAG, "%s: its sound (codec 0x%04" PRIX32 ") is not played", this->path_.c_str(), audio->codec);
    }
  }
#endif
  return true;
}

void AviMediaPlayer::task_() {
  if (this->open_()) {
    if (this->resume_frame_ != 0) {
      this->seek_frame_.store(this->resume_frame_);
      this->position_frame_.store(this->resume_frame_);
      this->seek_pending_.store(true);
      this->resume_frame_ = 0;
    }
    this->run_.store(RUN_PLAYING);
    this->played_to_end_.store(false);
    this->play_();
    this->played_to_end_.store(this->run_.load() == RUN_PLAYING);
    if (this->canvas_ != nullptr)
      this->canvas_->stop_feed();
#ifdef USE_SPEAKER
    this->sound_stop_();
#endif
  }
  if (this->reader_ != nullptr)
    this->reader_->close();
}

void AviMediaPlayer::play_() {
  const bool sound = this->pcm_
#ifdef USE_SPEAKER
                     || this->sound_ring_ != nullptr
#endif
      ;
  const int64_t lead = sound && this->audio_latency_us_ > 0 ? this->audio_latency_us_ : 0;
  int64_t due = esp_timer_get_time() + lead;
  bool step = false;
  while (true) {
    uint8_t run = this->run_.load();
    if (this->switch_pending_.exchange(false))
      this->switch_canvas_();
    if (run == RUN_PAUSED && !step && this->canvas_ != nullptr)
      this->canvas_->stop_feed();
    if (run == RUN_PAUSED && !step)
      this->reader_->set_paused(true);
    while (run == RUN_PAUSED && !step && !this->seek_pending_.load() && !this->switch_pending_.load()) {
      if (this->repaint_.exchange(false) && this->shown_len_ != 0 && this->canvas_ != nullptr)
        this->canvas_->repaint(this->frame_, this->shown_len_, FLIP_WAIT_MS);
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      run = this->run_.load();
      due = esp_timer_get_time();
    }
    if (run != RUN_PLAYING && run != RUN_PAUSED)
      return;
    if (this->switch_pending_.load())
      continue;
    this->reader_->set_paused(false);
    if (this->seek_pending_.exchange(false)) {
      this->seek_now_();
      step = run == RUN_PAUSED;
      due = esp_timer_get_time() + lead;
    }
    AVIFrame frame{};
    int n = this->parser_->read_next_frame(frame, this->frame_, this->frame_size_);
    while (n > 0 && frame.stream_type != AVIStreamType::VIDEO) {
      if (frame.stream_type == AVIStreamType::AUDIO && this->pcm_ && !this->pcm_held_)
        this->sound_(this->frame_, static_cast<size_t>(n));
#ifdef USE_SPEAKER
      if (frame.stream_type == AVIStreamType::AUDIO && this->sound_ring_ != nullptr)
        this->sound_chunk_(this->frame_, static_cast<size_t>(n));
#endif
      n = this->parser_->read_next_frame(frame, this->frame_, this->frame_size_);
    }
    bool range_seekable = false;
    uint32_t range_start = 0;
    uint32_t range_length = 0;
    if (this->stream_source_ && this->parser_->take_range(range_seekable, range_start, range_length)) {
      this->stream_start_ms_.store(range_start);
      this->stream_length_ms_.store(range_length);
      this->stream_seekable_.store(range_seekable);
    }
    if (n == AVIParser::REPEAT_FRAME) {
      due += this->frame_us_;
      this->wait_until_(due);
      continue;
    }
    if (n <= 0)
      return;
    this->position_frame_.store(this->parser_->current_frame());
    this->wait_until_(due);
    due += this->frame_us_;
    this->repaint_.store(false);
    const bool shown = this->show_picture_(this->frame_, static_cast<size_t>(n));
    this->shown_len_ = shown ? static_cast<size_t>(n) : 0;
    step = false;
    if (!shown && !this->frame_failed_) {
      ESP_LOGW(TAG, "Frames of %s not decoded", this->path_.c_str());
      this->error_.store(ERROR_DECODE);
    }
    this->frame_failed_ = !shown;
  }
}

void AviMediaPlayer::seek_now_() {
  this->shown_len_ = 0;
  if (this->index_mem_ == nullptr) {
    this->index_mem_ = psram_piece(INDEX_BYTES);
    if (this->index_mem_ == nullptr) {
      ESP_LOGE(TAG, "No PSRAM for the seek index of %s (%zu bytes)", this->path_.c_str(), INDEX_BYTES);
      this->seek_failed_.store(true);
      this->position_frame_.store(this->parser_->current_frame());
      return;
    }
    this->parser_->set_index_memory(reinterpret_cast<uint32_t *>(this->index_mem_), INDEX_BYTES);
  }
  if (!this->parser_->load_index(this->frame_, this->frame_size_) ||
      !this->parser_->seek_to_frame(this->seek_frame_.load())) {
    this->seek_failed_.store(true);
    this->position_frame_.store(this->parser_->current_frame());
    return;
  }
#ifdef USE_SPEAKER
  if (this->sound_ring_ != nullptr)
    this->sound_ring_->reset();
#endif
  this->position_frame_.store(this->parser_->current_frame());
}

bool AviMediaPlayer::show_picture_(const uint8_t *data, size_t len) {
  return this->canvas_ != nullptr && this->canvas_->frame(data, len, FLIP_WAIT_MS);
}

void AviMediaPlayer::sound_(const uint8_t *data, size_t len) {
#ifdef USE_SPEAKER
  while (len > 0 && this->run_.load() == RUN_PLAYING) {
    const size_t written = this->sound_out_->play(data, len, pdMS_TO_TICKS(20));
    data += written;
    len -= written;
  }
#endif
}


#ifdef USE_SPEAKER
bool AviMediaPlayer::sound_start_(const AVIStreamInfo *info) {
  audio::AudioFileType type = audio::AudioFileType::NONE;
  switch (static_cast<AVIAudioCodec>(info->codec)) {
#ifdef USE_AUDIO_MP3_SUPPORT
    case AVIAudioCodec::MP3:
      type = audio::AudioFileType::MP3;
      break;
#endif
#ifdef USE_AUDIO_FLAC_SUPPORT
    case AVIAudioCodec::FLAC:
      if (info->stream_header_len == 0)
        return false;
      type = audio::AudioFileType::FLAC;
      break;
#endif
    default:
      return false;
  }
  this->sound_mem_ = psram_piece(SOUND_RING);
  if (this->sound_mem_ == nullptr)
    return false;
  this->sound_ring_ = PsramRing::make(this->sound_mem_, SOUND_RING);
  this->sound_decoder_ = std::make_unique<audio::AudioDecoder>(SOUND_DECODER_IN, SOUND_DECODER_OUT);
  if (this->sound_ring_ == nullptr)
    return false;
  std::weak_ptr<ring_buffer::RingBuffer> source = this->sound_ring_;
  if (this->sound_decoder_->add_source(source) != ESP_OK || this->sound_decoder_->add_sink(this->sound_out_) != ESP_OK)
    return false;
  this->sound_out_->set_audio_stream_info(
      audio::AudioStreamInfo(16, static_cast<uint8_t>(info->channels), info->sample_rate));
  if (this->sound_decoder_->start(type) != ESP_OK)
    return false;
  if (info->stream_header_len != 0 && static_cast<AVIAudioCodec>(info->codec) == AVIAudioCodec::FLAC)
    this->sound_ring_->write(info->stream_header, info->stream_header_len);
  return this->sound_task_start_();
}

bool AviMediaPlayer::pcm_hold_start_(const AVIStreamInfo *info) {
  const size_t frame_bytes = 2u * info->channels;
  const size_t hold = static_cast<size_t>(static_cast<uint64_t>(info->sample_rate) * this->sound_hold_ms_ / 1000u) *
                      frame_bytes;
  const size_t ring = hold + SOUND_RING;
  this->sound_mem_ = psram_piece(ring + PCM_CHUNK);
  if (this->sound_mem_ == nullptr)
    return false;
  this->sound_ring_ = PsramRing::make(this->sound_mem_, ring);
  if (this->sound_ring_ == nullptr)
    return false;
  this->pcm_chunk_ = this->sound_mem_ + ring;
  this->pcm_held_ = true;
  return this->sound_task_start_();
}

bool AviMediaPlayer::sound_task_start_() {
  this->sound_end_.store(false);
  this->sound_eof_.store(false);
  this->sound_done_.store(false);
  this->sound_waiter_ = nullptr;
  if (xTaskCreatePinnedToCoreWithCaps(&AviMediaPlayer::sound_entry_, "avi_sound", 4096, this, 1, &this->sound_task_, 0,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
    this->sound_task_ = nullptr;
    return false;
  }
  return true;
}

void AviMediaPlayer::pcm_loop_() {
  while (!this->sound_end_.load()) {
    if (this->run_.load() == RUN_PAUSED) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      continue;
    }
    const size_t got = this->sound_ring_->read(this->pcm_chunk_, PCM_CHUNK, pdMS_TO_TICKS(20));
    if (got == 0) {
      if (this->sound_eof_.load() && this->sound_ring_->available() == 0)
        return;
      continue;
    }
    const uint8_t *data = this->pcm_chunk_;
    size_t left = got;
    while (left > 0 && !this->sound_end_.load()) {
      const size_t written = this->sound_out_->play(data, left, pdMS_TO_TICKS(20));
      data += written;
      left -= written;
    }
  }
}

void AviMediaPlayer::sound_chunk_(const uint8_t *data, size_t len) {
  while (len > 0 && this->run_.load() == RUN_PLAYING) {
    const size_t written = this->sound_ring_->write_without_replacement(data, len, pdMS_TO_TICKS(20));
    data += written;
    len -= written;
  }
}

void AviMediaPlayer::sound_stop_() {
  if (this->sound_task_ == nullptr)
    return;
  if (this->run_.load() == RUN_PLAYING) {
    this->sound_eof_.store(true);
  } else {
    this->sound_end_.store(true);
  }
  this->sound_waiter_ = xTaskGetCurrentTaskHandle();
  xTaskNotifyGive(this->sound_task_);
  while (!this->sound_done_.load())
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

void AviMediaPlayer::sound_entry_(void *arg) {
  auto *player = static_cast<AviMediaPlayer *>(arg);
  player->sound_loop_();
  player->sound_done_.store(true);
  if (player->sound_waiter_ != nullptr)
    xTaskNotifyGive(player->sound_waiter_);
  while (true)
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

void AviMediaPlayer::sound_loop_() {
  if (this->sound_hold_ms_ > 0)
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(this->sound_hold_ms_));
  if (this->pcm_held_) {
    this->pcm_loop_();
    return;
  }
  while (!this->sound_end_.load()) {
    if (this->run_.load() == RUN_PAUSED) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      continue;
    }
    const audio::AudioDecoderState state = this->sound_decoder_->decode(this->sound_eof_.load());
    if (state != audio::AudioDecoderState::DECODING)
      return;
  }
}
#endif

}

#endif
