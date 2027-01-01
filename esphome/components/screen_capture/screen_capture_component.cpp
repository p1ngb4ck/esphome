#include "screen_capture_component.h"

#ifdef USE_SCREEN_CAPTURE_COMPONENT

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <esp_heap_caps.h>

#include <algorithm>
#include <bit>
#include <new>

namespace esphome::screen_capture {

static const char *const TAG = "screen_capture";
static constexpr size_t PIECE_ALIGN = 128;
static constexpr size_t HEAP_CLASS_STEPS = 32;

std::shared_ptr<ring_buffer::RingBuffer> StorageRingBuffer::create(uint8_t *storage, size_t len) {
  if (storage == nullptr)
    return nullptr;
  auto rb = std::allocate_shared<StorageRingBuffer>(
      RAMAllocator<StorageRingBuffer>(RAMAllocator<StorageRingBuffer>::ALLOC_EXTERNAL));
  if (xRingbufferCreateStatic(len, RINGBUF_TYPE_BYTEBUF, storage, &rb->structure_) != rb->handle_())
    return nullptr;
  rb->size_ = len;
  rb->created_ = true;
  return rb;
}

ScreenCaptureComponent *ScreenCaptureComponent::create() {
  void *mem = RAMAllocator<ScreenCaptureComponent>(RAMAllocator<ScreenCaptureComponent>::ALLOC_EXTERNAL).allocate(1);
  if (mem != nullptr)
    return new (mem) ScreenCaptureComponent();
  return new ScreenCaptureComponent();
}

void ScreenCaptureComponent::setup() {
  this->capture_.setup();
  this->disable_loop();
}

void ScreenCaptureComponent::loop() {
  this->capture_.loop();
  if (this->capture_.idle())
    this->disable_loop();
}

void ScreenCaptureComponent::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Screen capture:\n"
                "  Screenshots: %s\n"
                "  Screencasts: %s",
                this->capture_.get_screenshot_directory().c_str(), this->capture_.get_screencast_directory().c_str());
}

// Whole TLSF size classes: a freed piece is found again by the next request.
uint8_t *ScreenCaptureComponent::capture_alloc(size_t size) {
  const size_t need = size + PIECE_ALIGN;
  const size_t step = std::max<size_t>(std::bit_floor(need) / HEAP_CLASS_STEPS, 1);
  auto *block = static_cast<uint8_t *>(
      heap_caps_calloc(1, (need + step - 1) / step * step, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (block == nullptr)
    return nullptr;
  auto *piece = reinterpret_cast<uint8_t *>((reinterpret_cast<uintptr_t>(block) + PIECE_ALIGN) & ~(PIECE_ALIGN - 1));
  reinterpret_cast<uint8_t **>(piece)[-1] = block;
  return piece;
}

void ScreenCaptureComponent::capture_free(uint8_t *piece) {
  if (piece != nullptr)
    heap_caps_free(reinterpret_cast<uint8_t **>(piece)[-1]);
}

const char *ScreenCaptureComponent::capture_relay_url() {
#ifdef USE_SCREEN_CAPTURE_RELAY
  const relay_link::RelayLink *relay = relay_link::global_relay_link;
  if (relay != nullptr)
    return relay->get_url();
#endif
  return "";
}

bool ScreenCaptureComponent::capture_relay_ask(bool start) {
#ifdef USE_SCREEN_CAPTURE_RELAY
  relay_link::RelayLink *relay = relay_link::global_relay_link;
  if (relay != nullptr) {
    this->relay_jobs_.fetch_add(1, std::memory_order_acq_rel);
    if (relay->submit(&ScreenCaptureComponent::cast_job_, this, start ? 1 : 0))
      return true;
    this->relay_jobs_.fetch_sub(1, std::memory_order_acq_rel);
  }
#endif
  return false;
}

bool ScreenCaptureComponent::teardown() {
  if (this->rebooting_)
    return true;
  if (!this->capture_.stop_work())
    return false;
#ifdef USE_SCREEN_CAPTURE_RELAY
  relay_link::RelayLink *relay = relay_link::global_relay_link;
  if (relay != nullptr && (this->relay_jobs_.load(std::memory_order_acquire) != 0 || relay->runs_job_of(this)))
    return false;
#endif
  return this->capture_.stop_tasks();
}

uint16_t ScreenCaptureComponent::capture_stream_port() {
#ifdef USE_SCREEN_CAPTURE_RELAY
  const relay_link::RelayLink *relay = relay_link::global_relay_link;
  if (relay != nullptr)
    return relay->get_stream_port();
#endif
  return 0;
}

bool ScreenCaptureComponent::capture_http(const char *path, const char *payload, char **body, size_t *len) {
#ifdef USE_SCREEN_CAPTURE_RELAY
  relay_link::RelayLink *relay = relay_link::global_relay_link;
  if (relay != nullptr)
    return relay->http(path, payload, body, len);
#endif
  return false;
}

#ifdef USE_SCREEN_CAPTURE_RELAY
void ScreenCaptureComponent::cast_job_(void *ctx, uint16_t index) {
  auto *self = static_cast<ScreenCaptureComponent *>(ctx);
  self->capture_.relay_exchange(index != 0);
  self->relay_jobs_.fetch_sub(1, std::memory_order_acq_rel);
}
#endif

}

#endif
