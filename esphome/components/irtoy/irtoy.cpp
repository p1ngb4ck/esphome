#include "irtoy.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cinttypes>
#include <cstdlib>

namespace esphome::irtoy {

static const char *const TAG = "irtoy";

static constexpr uint32_t UNIT_US = 21;
static constexpr uint16_t IDLE_MARK = 0xFFFF;
static constexpr uint16_t MAX_UNITS = 0xFFFE;
static constexpr uint32_t MIN_FIRMWARE = 20;
static constexpr uint32_t MIN_CARRIER = 11800;
static constexpr uint32_t CONNECT_DELAY_MS = 100;
static constexpr uint32_t RESET_DELAY_MS = 10;
static constexpr uint32_t REPLY_TIMEOUT_MS = 500;
static constexpr uint8_t START_ATTEMPTS = 5;
static constexpr uint32_t FRAME_END_MS = 40;
static constexpr uint8_t MAX_BLOCK = 64;
static constexpr uint8_t VERSION_LENGTH = 4;
static constexpr uint8_t SAMPLE_LENGTH = 3;

static const uint8_t COMMAND_RESET[] = {0xFF, 0xFF, 0, 0, 0, 0, 0};
static const uint8_t COMMAND_VERSION[] = {'v'};
static const uint8_t COMMAND_SAMPLE[] = {'s'};
static const uint8_t COMMAND_SAMPLE_EXIT[] = {0};
static const uint8_t COMMAND_TX_START[] = {0x26, 0x24, 0x25, 0x03};
static constexpr uint8_t COMMAND_CARRIER = 0x06;

static constexpr const char *TIMER_START = "start";
static constexpr const char *TIMER_REPLY = "reply";
static constexpr const char *TIMER_FRAME = "frame";
static constexpr const char *TIMER_GAP = "gap";

void IRToy::setup() {
  this->channel_->set_rx_callback([this]() { this->on_rx_(); });
  this->channel_->set_connection_callback([this](bool connected) { this->on_connection_(connected); });
  if (this->channel_->is_connected())
    this->on_connection_(true);
}

void IRToy::dump_config() {
  ESP_LOGCONFIG(TAG,
                "IR Toy:\n"
                "  Idle: %" PRIu32 " us\n"
                "  Connected: %s",
                this->idle_us_, YESNO(this->state_ != State::OFFLINE));
}

void IRToy::on_connection_(bool connected) {
  this->cancel_timeout(TIMER_START);
  this->cancel_timeout(TIMER_REPLY);
  this->cancel_timeout(TIMER_FRAME);
  this->cancel_timeout(TIMER_GAP);
  const bool transmitting = this->frame_ != nullptr;
  this->free_frame_();
  this->state_ = State::OFFLINE;
  this->start_attempts_ = 0;
  if (transmitting)
    this->notify_complete_(false);
  if (connected)
    this->set_timeout(TIMER_START, CONNECT_DELAY_MS, [this]() { this->start_(); });
}

void IRToy::start_() {
  this->state_ = State::RESET;
  this->sample_half_ = false;
  this->pulse_ = true;
  this->reply_length_ = 0;
  this->RemoteReceiverBase::temp_.clear();
  this->channel_->write_array(COMMAND_RESET, sizeof(COMMAND_RESET));
  this->set_timeout(TIMER_START, RESET_DELAY_MS, [this]() {
    this->state_ = State::VERSION;
    this->channel_->write_array(COMMAND_VERSION, sizeof(COMMAND_VERSION));
    this->arm_timeout_();
  });
}

void IRToy::fail_start_() {
  this->state_ = State::OFFLINE;
  this->cancel_timeout(TIMER_REPLY);
  ESP_LOGE(TAG, "No sample mode");
}

void IRToy::arm_timeout_() {
  this->set_timeout(TIMER_REPLY, REPLY_TIMEOUT_MS, [this]() {
    switch (this->state_) {
      case State::VERSION:
      case State::SAMPLE:
        if (++this->start_attempts_ < START_ATTEMPTS) {
          this->start_();
        } else {
          this->fail_start_();
        }
        break;
      case State::TX_SAMPLE:
      case State::TX_DATA:
      case State::TX_RESULT:
        ESP_LOGW(TAG, "No reply while transmitting");
        this->finish_frame_(false);
        break;
      default:
        break;
    }
  });
}

void IRToy::on_rx_() {
  uint8_t byte;
  while (this->channel_->available() > 0 && this->channel_->read_array(&byte, 1))
    this->on_byte_(byte);
  if (this->state_ == State::RECEIVING && !this->RemoteReceiverBase::temp_.empty())
    this->set_timeout(TIMER_FRAME, FRAME_END_MS, [this]() { this->end_frame_(); });
}

void IRToy::on_byte_(uint8_t byte) {
  switch (this->state_) {
    case State::VERSION:
      this->on_version_byte_(byte);
      break;
    case State::SAMPLE:
      this->on_sample_byte_(byte, false);
      break;
    case State::RECEIVING:
      if (this->sample_half_) {
        this->sample_half_ = false;
        this->on_sample_value_(static_cast<uint16_t>((this->sample_high_ << 8) | byte));
      } else {
        this->sample_high_ = byte;
        this->sample_half_ = true;
      }
      break;
    case State::TX_SAMPLE:
      this->on_sample_byte_(byte, true);
      break;
    case State::TX_DATA:
      this->send_block_(byte);
      break;
    case State::TX_RESULT:
      this->on_result_byte_(byte);
      break;
    default:
      break;
  }
}

bool IRToy::collect_reply_(uint8_t byte, uint8_t first, uint8_t length) {
  if (this->reply_length_ == 0) {
    if (byte == first)
      this->reply_[this->reply_length_++] = byte;
    return false;
  }
  if (byte < '0' || byte > '9') {
    this->reply_length_ = 0;
    if (byte == first)
      this->reply_[this->reply_length_++] = byte;
    return false;
  }
  this->reply_[this->reply_length_++] = byte;
  return this->reply_length_ == length;
}

uint16_t IRToy::reply_number_(uint8_t length) const {
  uint16_t value = 0;
  for (uint8_t i = 1; i < length; i++)
    value = static_cast<uint16_t>(value * 10 + (this->reply_[i] - '0'));
  return value;
}

void IRToy::on_version_byte_(uint8_t byte) {
  if (!this->collect_reply_(byte, 'V', VERSION_LENGTH))
    return;
  const uint16_t version = this->reply_number_(VERSION_LENGTH);
  this->reply_length_ = 0;
  if (version % 100 < MIN_FIRMWARE) {
    ESP_LOGE(TAG, "Firmware %u is too old, needs %" PRIu32 " or higher", version % 100, MIN_FIRMWARE);
    this->fail_start_();
    return;
  }
  ESP_LOGI(TAG, "Hardware %u, firmware %u", version / 100, version % 100);
  this->state_ = State::SAMPLE;
  this->channel_->write_array(COMMAND_SAMPLE, sizeof(COMMAND_SAMPLE));
  this->arm_timeout_();
}

void IRToy::on_sample_byte_(uint8_t byte, bool transmitting) {
  if (!this->collect_reply_(byte, 'S', SAMPLE_LENGTH))
    return;
  this->reply_length_ = 0;
  if (!transmitting) {
    this->cancel_timeout(TIMER_REPLY);
    this->start_attempts_ = 0;
    this->state_ = State::RECEIVING;
    return;
  }
  if (this->carrier_ >= MIN_CARRIER) {
    const uint32_t divider = 16 * this->carrier_;
    const uint8_t command[] = {COMMAND_CARRIER, static_cast<uint8_t>((48000000 + divider / 2) / divider - 1), 0};
    this->channel_->write_array(command, sizeof(command));
  }
  this->state_ = State::TX_DATA;
  this->channel_->write_array(COMMAND_TX_START, sizeof(COMMAND_TX_START));
  this->arm_timeout_();
}

void IRToy::on_sample_value_(uint16_t value) {
  if (value == IDLE_MARK) {
    this->end_frame_();
    this->pulse_ = true;
    return;
  }
  const uint32_t length = value * UNIT_US;
  if (this->pulse_) {
    this->RemoteReceiverBase::temp_.push_back(static_cast<int32_t>(length));
  } else if (length >= this->idle_us_) {
    this->end_frame_();
  } else {
    this->RemoteReceiverBase::temp_.push_back(-static_cast<int32_t>(length));
  }
  this->pulse_ = !this->pulse_;
}

void IRToy::end_frame_() {
  this->cancel_timeout(TIMER_FRAME);
  if (this->RemoteReceiverBase::temp_.empty())
    return;
  this->call_listeners_dumpers_();
  this->RemoteReceiverBase::temp_.clear();
}

bool IRToy::build_frame_() {
  const auto &timings = this->RemoteTransmitterBase::temp_.get_data();
  const size_t capacity = (timings.size() + 1) * 2;
  if (capacity > UINT16_MAX)
    return false;
  RAMAllocator<uint8_t> allocator(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  uint8_t *frame = allocator.allocate(capacity);
  if (frame == nullptr)
    return false;
  size_t words = 0;
  uint32_t length = 0;
  bool mark = true;
  auto store = [frame, &words, &length]() {
    const uint32_t units = std::clamp<uint32_t>((length + UNIT_US / 2) / UNIT_US, 1, MAX_UNITS);
    frame[words * 2] = static_cast<uint8_t>(units >> 8);
    frame[words * 2 + 1] = static_cast<uint8_t>(units);
    words++;
    length = 0;
  };
  for (const int32_t timing : timings) {
    if (timing == 0 || (words == 0 && length == 0 && timing < 0))
      continue;
    if ((timing > 0) != mark) {
      store();
      mark = timing > 0;
    }
    length += static_cast<uint32_t>(std::abs(timing));
  }
  if (mark && length > 0)
    store();
  if (words == 0) {
    allocator.deallocate(frame, capacity);
    return false;
  }
  frame[words * 2] = 0xFF;
  frame[words * 2 + 1] = 0xFF;
  this->frame_ = frame;
  this->frame_capacity_ = capacity;
  this->frame_size_ = static_cast<uint16_t>((words + 1) * 2);
  return true;
}

void IRToy::free_frame_() {
  if (this->frame_ == nullptr)
    return;
  RAMAllocator<uint8_t> allocator(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  allocator.deallocate(this->frame_, this->frame_capacity_);
  this->frame_ = nullptr;
}

void IRToy::send_internal(uint32_t send_times, uint32_t send_wait) {
  if (this->state_ != State::RECEIVING || !this->build_frame_()) {
    ESP_LOGW(TAG, "Not transmitting");
    this->notify_complete_(false);
    return;
  }
  this->end_frame_();
  this->carrier_ = this->RemoteTransmitterBase::temp_.get_carrier_frequency();
  this->repeats_left_ = send_times;
  this->repeat_wait_us_ = send_wait;
  this->begin_frame_();
}

void IRToy::flush_pending_completion() {
  if (this->frame_ != nullptr)
    this->finish_frame_(false);
}

void IRToy::begin_frame_() {
  this->frame_sent_ = 0;
  this->emitted_ = 0;
  this->result_step_ = 0;
  this->reply_length_ = 0;
  this->sample_half_ = false;
  this->state_ = State::TX_SAMPLE;
  this->channel_->write_array(COMMAND_SAMPLE_EXIT, sizeof(COMMAND_SAMPLE_EXIT));
  this->channel_->write_array(COMMAND_SAMPLE, sizeof(COMMAND_SAMPLE));
  this->arm_timeout_();
}

void IRToy::send_block_(uint8_t space) {
  if (space == 0 || space > MAX_BLOCK) {
    ESP_LOGW(TAG, "Bad block size %u", space);
    this->finish_frame_(false);
    return;
  }
  const uint16_t length = std::min<uint16_t>(space, this->frame_size_ - this->frame_sent_);
  this->channel_->write_array(this->frame_ + this->frame_sent_, length);
  this->frame_sent_ += length;
  if (this->frame_sent_ == this->frame_size_)
    this->state_ = State::TX_RESULT;
  this->arm_timeout_();
}

void IRToy::on_result_byte_(uint8_t byte) {
  switch (this->result_step_) {
    case 0:
      if (byte == 't')
        this->result_step_ = 1;
      break;
    case 1:
      this->emitted_ = static_cast<uint16_t>(byte << 8);
      this->result_step_ = 2;
      break;
    case 2:
      this->emitted_ |= byte;
      this->result_step_ = 3;
      break;
    default:
      if (byte == 'C' && this->emitted_ == this->frame_size_) {
        this->finish_frame_(true);
      } else if (byte == 'C' || byte == 'F') {
        ESP_LOGW(TAG, "Sent %u of %u bytes (%c)", this->emitted_, this->frame_size_, byte);
        this->finish_frame_(false);
      }
      break;
  }
}

void IRToy::finish_frame_(bool sent) {
  this->cancel_timeout(TIMER_REPLY);
  this->cancel_timeout(TIMER_GAP);
  if (sent && this->repeats_left_ > 1) {
    this->repeats_left_--;
    this->state_ = State::TX_GAP;
    this->set_timeout(TIMER_GAP, (this->repeat_wait_us_ + 999) / 1000, [this]() { this->begin_frame_(); });
    return;
  }
  this->free_frame_();
  this->state_ = State::RECEIVING;
  this->pulse_ = true;
  this->sample_half_ = false;
  this->notify_complete_(sent);
  if (!sent)
    this->start_();
}

}

#endif
