#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_RESAMPLER_MICROPHONE_AEC)

#include "resampler_microphone.h"

#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/core/static_task.h"

#include <atomic>
#include <memory>
#include <span>

namespace esphome::resampler {

class ResamplerEchoCanceller final : public MicrophoneEchoCanceller {
 public:
  explicit ResamplerEchoCanceller(ResamplerMicrophone *router) : router_(router) {}
  bool update() override;
  bool loaded() const override { return this->aec_ != nullptr; }
  bool input(microphone::MicrophoneSource *source, const audio::AudioStreamInfo &input_stream_info,
             std::span<const uint8_t> data, int64_t capture_time_us) override;

 protected:
  bool wanted_() const;
  void release_();
  static void task_entry_(void *param);
  void run_();

  ResamplerMicrophone *router_;
  void *aec_{nullptr};
  std::atomic<microphone::MicrophoneSource *> aec_source_{nullptr};
  StaticTask aec_task_;
  std::unique_ptr<ring_buffer::RingBuffer> aec_ring_;
  int16_t *aec_in_{nullptr};
  int16_t *aec_mic_{nullptr};
  int16_t *aec_ref_{nullptr};
  int16_t *aec_out_{nullptr};
  size_t aec_frame_{0};
  uint8_t aec_reference_{1};
  bool aec_failed_{false};
  bool aec_stopping_{false};
  std::atomic<bool> aec_stop_{false};
  std::atomic<bool> aec_parked_{false};
};

}

#endif
