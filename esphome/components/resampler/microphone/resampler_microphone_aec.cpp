#include "resampler_microphone_aec.h"

#if defined(USE_ESP32) && defined(USE_RESAMPLER_MICROPHONE_AEC)

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <esp_aec.h>
#include <esp_heap_caps.h>

namespace esphome::resampler {

ESPHOME_LOG_TAG(TAG, "resampler.microphone");

static constexpr uint32_t AEC_TASK_STACK_SIZE = 8192;
static constexpr UBaseType_t AEC_TASK_PRIORITY = 18;

bool ResamplerEchoCanceller::wanted_() const {
  const ResamplerMicrophone *router = this->router_;
  if (router->active_listeners_ == 0 || router->state_ == microphone::STATE_STOPPED || this->aec_failed_)
    return false;
  const size_t index = router->index_of_(router->active_.load());
  return index < router->sources_.size() && router->sources_[index].aec_mode >= 0;
}

void ResamplerEchoCanceller::release_() {
  aec_destroy(static_cast<aec_handle_t *>(this->aec_));
  this->aec_ = nullptr;
  this->aec_ring_.reset();
  heap_caps_free(this->aec_in_);
  heap_caps_free(this->aec_mic_);
  heap_caps_free(this->aec_ref_);
  heap_caps_free(this->aec_out_);
  this->aec_in_ = this->aec_mic_ = this->aec_ref_ = this->aec_out_ = nullptr;
  this->aec_stopping_ = false;
  this->aec_stop_.store(false);
  this->aec_parked_.store(false);
}

bool ResamplerEchoCanceller::update() {
  ResamplerMicrophone *router = this->router_;
  microphone::MicrophoneSource *active = router->active_.load();
  if (router->active_listeners_ == 0)
    this->aec_failed_ = false;
  const bool wanted = this->wanted_();
  if (this->aec_ != nullptr && (this->aec_stopping_ || !wanted || this->aec_source_.load() != active)) {
    if (!this->aec_stopping_) {
      if (router->processing_.exchange(true))
        return false;
      this->aec_source_.store(nullptr);
      router->processing_.store(false);
      this->aec_stopping_ = true;
      this->aec_stop_.store(true);
      xTaskNotifyGive(this->aec_task_.get_handle());
    }
    if (!this->aec_parked_.load() || !this->aec_task_.deallocate())
      return false;
    this->release_();
    ESP_LOGD(TAG, "Echo cancellation unloaded");
  }
  if (!wanted || this->aec_ != nullptr)
    return true;
  const auto &source = router->sources_[router->index_of_(active)];
  aec_handle_t *handle = aec_create(16000, source.aec_filter, 1, static_cast<aec_mode_t>(source.aec_mode));
  if (handle == nullptr) {
    ESP_LOGE(TAG, "No memory for echo cancellation");
    this->aec_failed_ = true;
    return true;
  }
  this->aec_ = handle;
  this->aec_frame_ = static_cast<size_t>(aec_get_chunksize(handle));
  const size_t bytes = this->aec_frame_ * sizeof(int16_t);
  const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  this->aec_in_ = static_cast<int16_t *>(heap_caps_aligned_alloc(16, 2 * bytes, caps));
  this->aec_mic_ = static_cast<int16_t *>(heap_caps_aligned_alloc(16, bytes, caps));
  this->aec_ref_ = static_cast<int16_t *>(heap_caps_aligned_alloc(16, bytes, caps));
  this->aec_out_ = static_cast<int16_t *>(heap_caps_aligned_alloc(16, bytes, caps));
  this->aec_ring_ = ring_buffer::RingBuffer::create(16000 * 2 * sizeof(int16_t) / 10);
  this->aec_reference_ = source.aec_reference;
  this->aec_stop_.store(false);
  this->aec_parked_.store(false);
  if (this->aec_in_ == nullptr || this->aec_mic_ == nullptr || this->aec_ref_ == nullptr ||
      this->aec_out_ == nullptr || this->aec_ring_ == nullptr ||
      !this->aec_task_.create(task_entry_, "mic_aec", AEC_TASK_STACK_SIZE, this, AEC_TASK_PRIORITY, false,
                              LOOP_TASK_CORE)) {
    ESP_LOGE(TAG, "No memory for echo cancellation");
    this->release_();
    this->aec_failed_ = true;
    return true;
  }
  this->aec_source_.store(active);
  ESP_LOGD(TAG, "Echo cancellation loaded (%u samples per frame)", static_cast<unsigned>(this->aec_frame_));
  return true;
}

bool ResamplerEchoCanceller::input(microphone::MicrophoneSource *source,
                                   const audio::AudioStreamInfo &input_stream_info, std::span<const uint8_t> data,
                                   int64_t capture_time_us) {
  if (source != this->aec_source_.load())
    return false;
  if (input_stream_info.get_sample_rate() != 16000 || input_stream_info.get_bits_per_sample() != 16 ||
      input_stream_info.get_channels() != 2)
    return false;
  this->aec_ring_->write(data.data(), data.size());
  xTaskNotifyGive(this->aec_task_.get_handle());
  return true;
}

void ResamplerEchoCanceller::task_entry_(void *param) { static_cast<ResamplerEchoCanceller *>(param)->run_(); }

void ResamplerEchoCanceller::run_() {
  ResamplerMicrophone *router = this->router_;
  const audio::AudioStreamInfo mono_stream_info(16, 1, 16000);
  const size_t frame_bytes = this->aec_frame_ * 2 * sizeof(int16_t);
  const uint8_t ref = this->aec_reference_ & 1;
  while (!this->aec_stop_.load()) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    while (!this->aec_stop_.load() && this->aec_ring_->available() >= frame_bytes) {
      this->aec_ring_->read(this->aec_in_, frame_bytes, 0);
      for (size_t i = 0; i < this->aec_frame_; i++) {
        this->aec_mic_[i] = this->aec_in_[2 * i + (1 - ref)];
        this->aec_ref_[i] = this->aec_in_[2 * i + ref];
      }
      aec_process(static_cast<const aec_handle_t *>(this->aec_), this->aec_mic_, this->aec_ref_, this->aec_out_);
      if (router->emitting_.exchange(true))
        continue;
      router->emit_(mono_stream_info, reinterpret_cast<const uint8_t *>(this->aec_out_),
                    this->aec_frame_ * sizeof(int16_t), false, 0);
      router->emitting_.store(false);
    }
  }
  this->aec_parked_.store(true);
  router->enable_loop_soon_any_context();
  vTaskSuspend(nullptr);
}

}

#endif
