#include "audio_port.h"

#include "esphome/components/speaker/speaker.h"

namespace esphome::audio_port {

void AudioPort::setup() {
  if (this->audio_devices_ != nullptr)
    this->audio_devices_->add_type(this->type_);
  this->ready_ = true;
  this->update_();
  if (!this->hardware_waited_())
    this->disable_loop();
}

bool AudioPort::hardware_waited_() const {
  if (!this->ready_)
    return false;
  for (size_t i = 0; i < this->hardware_count_; i++) {
    if (!this->hardware_[i]->is_ready() && !this->hardware_[i]->is_failed())
      return true;
  }
  return false;
}

void AudioPort::loop() {
  if (this->hardware_waited_())
    return;
  this->update_();
  this->disable_loop();
}

bool AudioPort::teardown() {
  this->ready_ = false;
  this->update_();
  this->forget_();
  return !this->busy_();
}

void AudioPort::set_listed(bool listed) {
  if (this->listed_ == listed)
    return;
  this->listed_ = listed;
  this->update_();
}

void AudioPort::set_available(bool available) {
  if (this->available_ == available)
    return;
  this->available_ = available;
  if (this->entered_ && this->audio_devices_ != nullptr)
    this->report_available_();
}

void AudioPort::update_() {
  const bool wanted = this->ready_ && this->listed_ && this->present_() && !this->hardware_waited_();
  if (wanted == this->entered_ || this->audio_devices_ == nullptr)
    return;
  this->entered_ = wanted;
  if (wanted) {
    this->enter_();
  } else {
    this->leave_();
  }
}

void AudioOutputPort::setup() {
  if (this->audio_devices_ != nullptr && this->speaker_ != nullptr) {
    const float start = this->audio_devices_->start_volume(this->key_, this->default_volume_);
    if (start >= 0.0f)
      this->speaker_->set_volume(start);
  }
  AudioPort::setup();
}

void AudioInputPort::set_gain(int32_t gain) {
  this->gain_ = gain;
  if (this->entered_ && this->audio_devices_ != nullptr)
    this->audio_devices_->set_input_gain(this, gain);
}

}
