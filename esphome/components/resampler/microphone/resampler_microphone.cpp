#include "resampler_microphone.h"

#ifdef USE_ESP32

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <new>

namespace esphome::resampler {

ESPHOME_LOG_TAG(TAG, "resampler.microphone");

// Duration of audio the resampler converts per step; longer source chunks are processed in several steps
static constexpr uint32_t BUFFER_DURATION_MS = 16;
static constexpr size_t MONO_STEP_FRAMES = 128;

void ResamplerMicrophone::setup() {
  if (!this->sources_.empty()) {
    const audio::AudioStreamInfo input_stream_info = this->sources_[0].source->get_audio_stream_info();
    this->audio_stream_info_ = audio::AudioStreamInfo(input_stream_info.get_bits_per_sample(),
                                                      this->output_channels_(input_stream_info.get_channels()),
                                                      this->target_sample_rate_);

    // Allocate now for the expected source format; process_audio_ only sets up again if that format changes
    if (!this->init_resampler_(input_stream_info)) {
      this->mark_failed();
      return;
    }
  } else if (!this->groups_.empty()) {
    this->audio_stream_info_ =
        audio::AudioStreamInfo(this->groups_[0].bits_per_sample,
                               this->output_channels_(__builtin_popcount(this->groups_[0].channels)),
                               this->target_sample_rate_);
#ifdef USE_AUDIO_DEVICES
  } else if (this->use_devices_) {
    this->audio_stream_info_ = audio::AudioStreamInfo(16, this->output_channels_(1), this->target_sample_rate_);
#endif
  }

  if (this->preference_key_ != 0) {
    this->pref_ = global_preferences->make_preference<uint32_t>(this->preference_key_);
    uint32_t stored = 0;
    if (this->pref_.load(&stored))
      this->wanted_key_ = stored;
  }
  microphone::MicrophoneSource *initial = nullptr;
  if (!this->sources_.empty())
    initial = this->sources_[this->default_source_ < this->sources_.size() ? this->default_source_ : 0].source;
  for (const Source &source : this->sources_) {
    this->hook_(source.source);
    if (this->wanted_key_ != 0 && source.key == this->wanted_key_)
      initial = source.source;
  }
  this->activate_(initial);

  this->disable_loop();
#ifdef USE_AUDIO_DEVICES
  if (this->use_devices_ && this->audio_devices_ != nullptr) {
    this->joining_ = true;
    this->audio_devices_->add_input_user(this);
    this->joining_ = false;
    if (!this->audio_devices_->boot_phase())
      this->devices_settled();
  }
#endif
}

void ResamplerMicrophone::hook_(microphone::MicrophoneSource *source) {
  void *const scope = registration_scope;
  registration_scope = source;
  note_registration(&ResamplerMicrophone::unhooked_, this, reinterpret_cast<void *>(&ResamplerMicrophone::unhooked_),
                    source);
  source->add_data_callback([this, source](const microphone::AudioCapture &capture) {
    if (this->active_.load() == source)
      this->process_audio_(source, capture.data, capture.capture_time_us);
  });
  registration_scope = scope;
}

void ResamplerMicrophone::unhooked_(void *target, void *first, void *second) {
  auto *self = static_cast<ResamplerMicrophone *>(target);
  for (Source &made : self->made_) {
    if (made.source == second)
      made.unhooked = true;
  }
}

size_t ResamplerMicrophone::index_of_(const microphone::MicrophoneSource *source) const {
  for (size_t i = 0; i < this->sources_.size(); i++) {
    if (this->sources_[i].source == source)
      return i;
  }
  return this->sources_.size();
}

int ResamplerMicrophone::get_source() const {
  const size_t index = this->index_of_(this->active_.load());
  return index < this->sources_.size() ? static_cast<int>(index) : -1;
}

void ResamplerMicrophone::add_group_source(size_t group, microphone::Microphone *mic, const char *name, uint32_t key) {
  if (group >= this->groups_.size())
    return;
  const Group &g = this->groups_[group];
  this->add_made_source_(mic, name, key, g.bits_per_sample, g.gain_factor, g.channels, g.order);
}

void ResamplerMicrophone::add_runtime_source(microphone::Microphone *mic, const char *name, uint32_t key,
                                             uint8_t bits_per_sample, int32_t gain_factor, uint8_t channels,
                                             int16_t position) {
  this->add_made_source_(mic, name, key, bits_per_sample, gain_factor, channels,
                         position < 0 ? this->next_order_ : static_cast<uint8_t>(position * 2));
}

void ResamplerMicrophone::add_made_source_(microphone::Microphone *mic, const char *name, uint32_t key,
                                           uint8_t bits_per_sample, int32_t gain_factor, uint8_t channels,
                                           uint8_t order) {
  microphone::MicrophoneSource *source = nullptr;
  for (const Source &made : this->made_) {
    if (made.mic == mic && made.order == order)
      source = made.source;
  }
  if (source == nullptr) {
    RAMAllocator<microphone::MicrophoneSource> allocator(RAMAllocator<microphone::MicrophoneSource>::ALLOC_EXTERNAL);
    microphone::MicrophoneSource *mem = allocator.allocate(1);
    if (mem == nullptr) {
      ESP_LOGE(TAG, "No PSRAM for source %s", name);
      return;
    }
    source = new (mem) microphone::MicrophoneSource(mic, bits_per_sample, gain_factor, false);
    for (uint8_t channel = 0; channel < 8; channel++) {
      if (channels & (1u << channel))
        source->add_channel(channel);
    }
    this->hook_(source);
    this->made_.push_back({source, mic, name, key, order});
  }
  if (this->index_of_(source) != this->sources_.size())
    return;
  size_t position = 0;
  while (position < this->sources_.size() && this->sources_[position].order <= order)
    position++;
  this->sources_.insert(this->sources_.begin() + position, {source, mic, name, key, order});
  ESP_LOGI(TAG, "Source added: %s", name);
#ifdef USE_AUDIO_DEVICES
  if (this->use_devices_)
    return;
#endif
  if (!this->wanted_none_ &&
      (key == this->wanted_key_ || (this->active_.load() == nullptr && this->sources_.size() == 1)))
    this->switch_source_(source);
  this->sources_changed_callback_.call();
}

#ifdef USE_AUDIO_DEVICES
size_t ResamplerMicrophone::index_of_mic_(const microphone::Microphone *mic) const {
  for (size_t i = 0; i < this->sources_.size(); i++) {
    if (this->sources_[i].mic == mic)
      return i;
  }
  return this->sources_.size();
}

void ResamplerMicrophone::input_added(audio_devices::InputDevice *device) {
  microphone::Microphone *mic = device->device_microphone();
  if (mic == nullptr || this->index_of_mic_(mic) != this->sources_.size())
    return;
  const char *name = device->device_name();
  const uint8_t bits = device->device_bits();
  if (bits != this->audio_stream_info_.get_bits_per_sample()) {
    ESP_LOGE(TAG, "Source %s gives %u bits, %u needed", name, static_cast<unsigned>(bits),
             static_cast<unsigned>(this->audio_stream_info_.get_bits_per_sample()));
    return;
  }
  uint8_t mask = device->device_channel_mask();
  const int8_t reference = device->device_reference_channel();
  const bool cancels = this->devices_aec_mode_ >= 0 && reference >= 0 && reference < 8;
  if (cancels)
    mask |= static_cast<uint8_t>(1u << reference);
  this->add_made_source_(mic, name, device->device_key(), bits, device->device_gain(), mask, this->next_order_);
  const size_t index = this->index_of_mic_(mic);
  if (index == this->sources_.size())
    return;
  Source &entry = this->sources_[index];
  entry.source->set_gain_factor(device->device_gain());
  entry.type = static_cast<uint8_t>(device->device_type());
  entry.available = device->device_available();
  if (cancels) {
    entry.aec_mode = this->devices_aec_mode_;
    entry.aec_filter = this->devices_aec_filter_;
    entry.aec_reference = static_cast<uint8_t>(__builtin_popcount(mask & ((1u << reference) - 1u)));
  }
  this->sources_changed_callback_.call();
  this->consider_source_(this->index_of_mic_(mic));
}

void ResamplerMicrophone::unlist_source_(microphone::Microphone *mic) {
  const size_t index = this->index_of_mic_(mic);
  if (index == this->sources_.size() || mic == nullptr)
    return;
  microphone::MicrophoneSource *source = this->sources_[index].source;
  ESP_LOGI(TAG, "Source gone: %s", this->sources_[index].name);
  this->sources_.erase(this->sources_.begin() + index);
  this->sources_changed_callback_.call();
  if (this->active_.load() == source)
    this->switch_source_(this->fallback_source_());
}

void ResamplerMicrophone::input_removed(audio_devices::InputDevice *device) {
  this->unlist_source_(device->device_microphone());
}

void ResamplerMicrophone::input_forgotten(microphone::Microphone *mic) {
  this->unlist_source_(mic);
  this->forget_source(mic);
}

void ResamplerMicrophone::input_available(audio_devices::InputDevice *device, bool available) {
  const size_t index = this->index_of_mic_(device->device_microphone());
  if (index == this->sources_.size() || this->sources_[index].available == available)
    return;
  this->sources_[index].available = available;
  if (available) {
    this->consider_source_(index);
  } else if (this->active_.load() == this->sources_[index].source) {
    this->switch_source_(this->fallback_source_());
  }
}

void ResamplerMicrophone::input_gain(audio_devices::InputDevice *device, int32_t gain) {
  microphone::Microphone *mic = device->device_microphone();
  if (mic == nullptr)
    return;
  for (const Source &made : this->made_) {
    if (made.mic == mic)
      made.source->set_gain_factor(gain);
  }
}

void ResamplerMicrophone::devices_settled() {
  if (!this->wanted_none_ && this->active_.load() == nullptr)
    this->switch_source_(this->fallback_source_());
  const bool arrived = this->bluetooth_arrived_;
  this->bluetooth_arrived_ = false;
  if (!arrived || this->wanted_none_ || this->audio_devices_ == nullptr ||
      !this->audio_devices_->bluetooth_autoswitch())
    return;
  for (const Source &entry : this->sources_) {
    if (entry.type != audio_devices::DEVICE_BLUETOOTH || !entry.available)
      continue;
    if (this->active_.load() != entry.source)
      this->switch_source_(entry.source);
    return;
  }
}

microphone::MicrophoneSource *ResamplerMicrophone::fallback_source_() const {
  if (this->audio_devices_ == nullptr || this->audio_devices_->boot_phase() || this->wanted_none_)
    return nullptr;
  microphone::MicrophoneSource *best = nullptr;
  uint8_t best_rank = UINT8_MAX;
  for (const Source &entry : this->sources_) {
    if (!entry.available)
      continue;
    if (this->wanted_key_ != 0 && entry.key == this->wanted_key_)
      return entry.source;
    const uint8_t rank = this->audio_devices_->rank(static_cast<audio_devices::DeviceType>(entry.type));
    if (best == nullptr || rank < best_rank) {
      best = entry.source;
      best_rank = rank;
    }
  }
  return best;
}

void ResamplerMicrophone::consider_source_(size_t index) {
  if (index >= this->sources_.size() || this->audio_devices_ == nullptr)
    return;
  const Source &entry = this->sources_[index];
  microphone::MicrophoneSource *active = this->active_.load();
  if (!entry.available || this->wanted_none_ || active == entry.source)
    return;
  bool take = this->wanted_key_ != 0 && entry.key == this->wanted_key_;
  if (!take && (this->joining_ || this->audio_devices_->boot_phase())) {
    if (entry.type == audio_devices::DEVICE_BLUETOOTH)
      this->bluetooth_arrived_ = true;
    return;
  }
  if (!take && active == nullptr)
    take = true;
  if (!take) {
    const size_t at = this->index_of_(active);
    const bool listed = at < this->sources_.size();
    take = this->audio_devices_->takes_appeared(
        static_cast<audio_devices::DeviceType>(entry.type),
        listed ? static_cast<audio_devices::DeviceType>(this->sources_[at].type) : audio_devices::DEVICE_OTHER,
        listed && this->wanted_key_ != 0 && this->sources_[at].key == this->wanted_key_);
  }
  if (take)
    this->switch_source_(entry.source);
}
#else
void ResamplerMicrophone::input_added(audio_devices::InputDevice *device) {}
void ResamplerMicrophone::input_removed(audio_devices::InputDevice *device) {}
void ResamplerMicrophone::input_forgotten(microphone::Microphone *mic) {}
void ResamplerMicrophone::input_available(audio_devices::InputDevice *device, bool available) {}
void ResamplerMicrophone::input_gain(audio_devices::InputDevice *device, int32_t gain) {}
void ResamplerMicrophone::devices_settled() {}
#endif

void ResamplerMicrophone::remove_source(microphone::Microphone *mic) {
  size_t index = 0;
  while (index < this->sources_.size() && this->sources_[index].mic != mic)
    index++;
  if (index == this->sources_.size() || mic == nullptr)
    return;
  microphone::MicrophoneSource *source = this->sources_[index].source;
  ESP_LOGI(TAG, "Source gone: %s", this->sources_[index].name);
  this->sources_.erase(this->sources_.begin() + index);
  if (this->active_.load() == source)
    this->switch_source_(this->sources_.empty() ? nullptr : this->sources_[0].source);
  this->sources_changed_callback_.call();
}

void ResamplerMicrophone::forget_source(microphone::Microphone *mic) {
  this->remove_source(mic);
  RAMAllocator<microphone::MicrophoneSource> allocator(RAMAllocator<microphone::MicrophoneSource>::ALLOC_EXTERNAL);
  for (size_t i = 0; i < this->made_.size();) {
    if (this->made_[i].mic != mic) {
      i++;
      continue;
    }
    microphone::MicrophoneSource *source = this->made_[i].source;
    undo_registration_scope(source);
    if (!this->made_[i].unhooked && mic != nullptr && !mic->is_stopped()) {
      i++;
      continue;
    }
    source->~MicrophoneSource();
    allocator.deallocate(source, 1);
    this->made_.erase(this->made_.begin() + i);
  }
}

void ResamplerMicrophone::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Resampler Microphone:\n"
                "  Target Sample Rate: %" PRIu32 " Hz\n"
                "  Taps: %u\n"
                "  Filters: %u\n"
                "  Sources: %u, active %d",
                this->target_sample_rate_, this->taps_, this->filters_, static_cast<unsigned>(this->sources_.size()),
                this->get_source());
}

void ResamplerMicrophone::set_source(int index) {
  microphone::MicrophoneSource *next = nullptr;
  if (index >= 0 && static_cast<size_t>(index) < this->sources_.size()) {
    next = this->sources_[index].source;
    this->wanted_key_ = this->sources_[index].key;
    this->wanted_none_ = false;
  } else {
    this->wanted_key_ = 0;
    this->wanted_none_ = true;
  }
  if (this->preference_key_ != 0)
    this->pref_.save(&this->wanted_key_);
#ifdef USE_AUDIO_DEVICES
  if (this->use_devices_ && next != nullptr && !this->sources_[index].available)
    return;
#endif
  this->switch_source_(next);
}

void ResamplerMicrophone::switch_source_(microphone::MicrophoneSource *next) {
  microphone::MicrophoneSource *old = this->active_.load();
  if (next == old)
    return;
  // Nothing of the old one passed on from here; the new one's first chunk sets the resampler up for its rate
  this->active_.store(nullptr);
  if (this->state_ != microphone::STATE_STOPPED) {
    if (old != nullptr)
      old->stop();
    if (next != nullptr)
      next->start();
    this->state_ = microphone::STATE_STARTING;
  }
  this->activate_(next);
  ESP_LOGD(TAG, "Source %d", this->get_source());
  this->source_callback_.call(this->get_source());
  this->enable_loop();
}

void ResamplerMicrophone::activate_(microphone::MicrophoneSource *source) {
  const size_t index = this->index_of_(source);
  const bool cancels = index < this->sources_.size() && this->sources_[index].aec_mode >= 0;
  this->active_reference_.store(cancels ? static_cast<int8_t>(this->sources_[index].aec_reference & 1) : -1);
  this->active_.store(source);
}

void ResamplerMicrophone::set_target_format(uint32_t sample_rate, uint8_t num_channels) {
  this->pending_sample_rate_ = sample_rate;
  this->pending_num_channels_ = num_channels;
  this->audio_stream_info_ =
      audio::AudioStreamInfo(this->audio_stream_info_.get_bits_per_sample(),
                             num_channels != 0 ? num_channels : this->audio_stream_info_.get_channels(), sample_rate);
  this->format_pending_.store(true);
}

void ResamplerMicrophone::start() {
  if (this->is_failed() || this->active_listeners_ == UINT8_MAX)
    return;
  ++this->active_listeners_;
  this->enable_loop();
}

void ResamplerMicrophone::stop() {
  if (this->active_listeners_ == 0)
    return;
  --this->active_listeners_;
  this->enable_loop();
}

ResamplerMicrophone::~ResamplerMicrophone() {
  RAMAllocator<microphone::MicrophoneSource> allocator(RAMAllocator<microphone::MicrophoneSource>::ALLOC_EXTERNAL);
  for (const Source &made : this->made_) {
    made.source->~MicrophoneSource();
    allocator.deallocate(made.source, 1);
  }
}

bool ResamplerMicrophone::teardown() {
  this->active_listeners_ = 0;
  this->loop();
  if (this->state_ != microphone::STATE_STOPPED)
    return false;
  if (this->echo_canceller_ != nullptr && this->echo_canceller_->loaded())
    return false;
  if (this->processing_.exchange(true))
    return false;
#ifdef USE_AUDIO_DEVICES
  if (this->use_devices_ && this->audio_devices_ != nullptr)
    this->audio_devices_->remove_input_user(this);
#endif
  for (const Source &source : this->sources_)
    undo_registration_scope(source.source);
  for (const Source &made : this->made_)
    undo_registration_scope(made.source);
  this->active_.store(nullptr);
  this->resampler_.reset();
  this->resampler_ready_ = false;
  std::vector<uint8_t>().swap(this->output_buffer_);
  this->processing_.store(false);
  return true;
}

void ResamplerMicrophone::loop() {
  microphone::MicrophoneSource *source = this->active_source_();
  if (this->active_listeners_ == 0) {
    if (this->state_ != microphone::STATE_STOPPED) {
      if (source != nullptr)
        source->stop();
      this->state_ = microphone::STATE_STOPPED;
    }
    if (this->echo_canceller_ != nullptr && !this->echo_canceller_->update())
      return;
    this->disable_loop();
    return;
  }
  if (this->echo_canceller_ != nullptr)
    this->echo_canceller_->update();

  switch (this->state_) {
    case microphone::STATE_STOPPED:
      if (source != nullptr)
        source->start();
      this->state_ = microphone::STATE_STARTING;
      break;
    case microphone::STATE_STARTING:
      // No source: running without audio (the users wait for no microphone)
      if (source == nullptr || source->is_running()) {
        this->state_ = microphone::STATE_RUNNING;
      }
      break;
    case microphone::STATE_RUNNING:
      // Follow the source if it restarts, e.g. after a driver error
      if (source != nullptr && !source->is_running()) {
        this->state_ = microphone::STATE_STARTING;
      }
      break;
    case microphone::STATE_STOPPING:
      break;
  }
}

bool ResamplerMicrophone::init_resampler_(const audio::AudioStreamInfo &input_stream_info) {
  this->resampler_.reset();
  this->resampler_ready_ = false;

  if (input_stream_info.get_sample_rate() == this->target_sample_rate_) {
    // The source already delivers the target sample rate, so its audio is passed through unchanged
    this->input_stream_info_ = input_stream_info;
    this->resampler_ready_ = true;
    return true;
  }

  const audio::AudioStreamInfo output_stream_info(input_stream_info.get_bits_per_sample(),
                                                  input_stream_info.get_channels(), this->target_sample_rate_);

  auto resampler = make_unique<PositionResampler>(input_stream_info.ms_to_samples(BUFFER_DURATION_MS),
                                                  output_stream_info.ms_to_samples(BUFFER_DURATION_MS));

  esp_audio_libs::resampler::ResamplerConfiguration resample_config = {
      .source_sample_rate = static_cast<float>(input_stream_info.get_sample_rate()),
      .target_sample_rate = static_cast<float>(this->target_sample_rate_),
      .source_bits_per_sample = input_stream_info.get_bits_per_sample(),
      .target_bits_per_sample = input_stream_info.get_bits_per_sample(),
      .channels = input_stream_info.get_channels(),
      // Filters out frequencies above the new Nyquist limit when downsampling, to avoid aliasing
      .use_pre_or_post_filter = this->target_sample_rate_ < input_stream_info.get_sample_rate(),
      .subsample_interpolate = false,  // Doubles the CPU load; more filters is a better alternative
      .number_of_taps = this->taps_,
      .number_of_filters = this->filters_,
  };

  if (!resampler->initialize(resample_config)) {
    ESP_LOGE(TAG, "Not enough memory to resample");
    return false;
  }

  const audio::AudioStreamInfo widest_stream_info(
      input_stream_info.get_bits_per_sample(),
      std::max(input_stream_info.get_channels(), this->output_channels_(input_stream_info.get_channels())),
      this->target_sample_rate_);
  this->output_buffer_.reserve(widest_stream_info.ms_to_bytes(BUFFER_DURATION_MS));
  this->resampler_ = std::move(resampler);
  // Only set on success, so a failed set up is retried with the next chunk
  this->input_stream_info_ = input_stream_info;
  this->resampler_ready_ = true;
  return true;
}

void ResamplerMicrophone::process_audio_(microphone::MicrophoneSource *source, std::span<const uint8_t> data,
                                         int64_t capture_time_us) {
  if (this->processing_.exchange(true))
    return;
  this->process_chunk_(source, data, capture_time_us);
  this->processing_.store(false);
}

void ResamplerMicrophone::process_chunk_(microphone::MicrophoneSource *source, std::span<const uint8_t> data,
                                         int64_t capture_time_us) {
  const audio::AudioStreamInfo input_stream_info = source->get_audio_stream_info();
  if (this->echo_canceller_ != nullptr &&
      this->echo_canceller_->input(source, input_stream_info, data, capture_time_us))
    return;
  if (this->emitting_.exchange(true))
    return;
  const int8_t reference = this->active_reference_.load();
  if (reference >= 0 && input_stream_info.get_channels() == 2 && input_stream_info.get_bits_per_sample() == 16) {
    this->emit_microphone_only_(input_stream_info, data, static_cast<uint8_t>(reference));
  } else {
    this->emit_(input_stream_info, data.data(), data.size(), true, capture_time_us);
  }
  this->emitting_.store(false);
}

void ResamplerMicrophone::emit_microphone_only_(const audio::AudioStreamInfo &input_stream_info,
                                                std::span<const uint8_t> data, uint8_t reference) {
  const audio::AudioStreamInfo mono_stream_info(16, 1, input_stream_info.get_sample_rate());
  const auto *samples = reinterpret_cast<const int16_t *>(data.data());
  const size_t frames = data.size() / (2 * sizeof(int16_t));
  int16_t mono[MONO_STEP_FRAMES];
  for (size_t done = 0; done < frames;) {
    const size_t step = std::min(frames - done, MONO_STEP_FRAMES);
    for (size_t i = 0; i < step; i++)
      mono[i] = samples[2 * (done + i) + (1 - reference)];
    this->emit_(mono_stream_info, reinterpret_cast<const uint8_t *>(mono), step * sizeof(int16_t), false, 0);
    done += step;
  }
}

void ResamplerMicrophone::publish_source_(const uint8_t *data, size_t len, int64_t capture_time_us) {
  if (this->mute_state_) {
    this->output_buffer_.assign(len, 0);
    this->publish_audio_(this->output_buffer_, this->audio_stream_info_, capture_time_us);
    return;
  }
  this->data_callbacks_.call(
      microphone::AudioCapture{std::span<const uint8_t>(data, len), this->audio_stream_info_, capture_time_us});
}

void ResamplerMicrophone::emit_(const audio::AudioStreamInfo &input_stream_info, const uint8_t *data, size_t len,
                                bool from_source, int64_t capture_time_us) {
  bool reinit = false;
  if (this->format_pending_.exchange(false)) {
    this->target_sample_rate_ = this->pending_sample_rate_;
    this->num_channels_ = this->pending_num_channels_;
    reinit = true;
  }
  if (reinit || !this->resampler_ready_ || input_stream_info != this->input_stream_info_) {
    this->init_resampler_(input_stream_info);
  }
  if (!this->resampler_ready_) {
    return;
  }

  const uint8_t in_channels = input_stream_info.get_channels();
  const uint8_t out_channels = this->output_channels_(in_channels);
  const audio::AudioStreamInfo resampled_stream_info(input_stream_info.get_bits_per_sample(), in_channels,
                                                     this->target_sample_rate_);
  const audio::AudioStreamInfo output_stream_info(input_stream_info.get_bits_per_sample(), out_channels,
                                                  this->target_sample_rate_);
  const size_t sample_bytes = input_stream_info.samples_to_bytes(1);

  if (this->resampler_ == nullptr) {
    if (in_channels == out_channels && from_source) {
      this->publish_source_(data, len, capture_time_us);
      return;
    }
    const uint32_t frames = input_stream_info.bytes_to_frames(len);
    this->output_buffer_.resize(output_stream_info.frames_to_bytes(frames));
    audio::convert_channels(data, this->output_buffer_.data(), frames, in_channels, out_channels, sample_bytes);
    this->publish_audio_(this->output_buffer_, this->audio_stream_info_, capture_time_us);
    return;
  }

  const size_t input_bytes_per_frame = input_stream_info.frames_to_bytes(1);
  const uint32_t max_input_frames = input_stream_info.ms_to_frames(BUFFER_DURATION_MS);
  // Both limits match the sizes the resampler's internal buffers were allocated with in init_resampler_
  const uint32_t max_output_frames = resampled_stream_info.ms_to_frames(BUFFER_DURATION_MS);
  const size_t widest_frame_bytes = sample_bytes * std::max(in_channels, out_channels);

  const uint8_t *input = data;
  uint32_t input_frames = input_stream_info.bytes_to_frames(len);
  int64_t frames_consumed = 0;
  while (input_frames > 0) {
    // Stays within the reserved capacity, so this never reallocates
    this->output_buffer_.resize(max_output_frames * widest_frame_bytes);

    // The resampler's internal buffers hold at most BUFFER_DURATION_MS of audio, so feed it in steps of that size.
    // 0 dB keeps the microphone level that downstream detectors are tuned for; overshoot saturates instead of wrapping.
    esp_audio_libs::resampler::ResamplerResults results = this->resampler_->resample(
        input, this->output_buffer_.data(), std::min(input_frames, max_input_frames), max_output_frames, 0.0f);

    input += results.frames_used * input_bytes_per_frame;
    input_frames -= results.frames_used;
    frames_consumed += results.frames_used;

    if (results.frames_generated > 0) {
      int64_t output_time_us = 0;
      if (capture_time_us != 0) {
        const uint32_t input_rate = input_stream_info.get_sample_rate();
        output_time_us = capture_time_us + (frames_consumed - this->taps_ / 2) * 1000000 / input_rate +
                         static_cast<int64_t>(this->resampler_->get_position() * 1000000.0f / input_rate) -
                         static_cast<int64_t>(results.frames_generated) * 1000000 / this->target_sample_rate_;
      }
      if (in_channels != out_channels) {
        audio::convert_channels(this->output_buffer_.data(), this->output_buffer_.data(), results.frames_generated,
                                in_channels, out_channels, sample_bytes);
      }
      this->output_buffer_.resize(output_stream_info.frames_to_bytes(results.frames_generated));
      this->publish_audio_(this->output_buffer_, this->audio_stream_info_, output_time_us);
    } else if (results.frames_used == 0) {
      break;  // No progress; drop the rest of the chunk instead of spinning
    }
  }
}

}  // namespace esphome::resampler

#endif  // USE_ESP32
