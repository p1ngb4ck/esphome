#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/queue.h>

#include <driver/i2s_common.h>

#include <atomic>
#include <cstdint>

namespace esphome::i2s_audio_isr {

struct RxState {
  portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
  uint32_t bytes_received{0};
  int64_t receive_time_us{0};
  std::atomic<uint32_t> buffers_dropped{0};
};

struct TxState {
  QueueHandle_t event_queue{nullptr};
  QueueHandle_t records_queue{nullptr};
  // Lockstep errors the ISR raises for the speaker task: a completion event dropped from a full queue, and a buffer
  // the DMA started before it was written
  std::atomic<uint8_t> dropped_event{0};
  std::atomic<uint8_t> late_buffer{0};
};

bool rx_on_recv(i2s_chan_handle_t handle, i2s_event_data_t *event, void *user_ctx);
bool rx_on_recv_q_ovf(i2s_chan_handle_t handle, i2s_event_data_t *event, void *user_ctx);
bool tx_on_sent(i2s_chan_handle_t handle, i2s_event_data_t *event, void *user_ctx);

}

#endif
