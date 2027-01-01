#include "i2s_audio_isr.h"

#ifdef USE_ESP32

#include "esphome/core/hal.h"

#include "esp_timer.h"

namespace esphome::i2s_audio_isr {

bool IRAM_ATTR rx_on_recv(i2s_chan_handle_t handle, i2s_event_data_t *event, void *user_ctx) {
  const int64_t now = esp_timer_get_time();
  auto *state = static_cast<RxState *>(user_ctx);
  portENTER_CRITICAL_ISR(&state->lock);
  state->bytes_received += event->size;
  state->receive_time_us = now;
  portEXIT_CRITICAL_ISR(&state->lock);
  return false;
}

bool IRAM_ATTR rx_on_recv_q_ovf(i2s_chan_handle_t handle, i2s_event_data_t *event, void *user_ctx) {
  auto *state = static_cast<RxState *>(user_ctx);
  state->buffers_dropped.store(state->buffers_dropped.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  return false;
}

bool IRAM_ATTR tx_on_sent(i2s_chan_handle_t handle, i2s_event_data_t *event, void *user_ctx) {
  int64_t now = esp_timer_get_time();

  BaseType_t need_yield1 = pdFALSE;
  BaseType_t need_yield2 = pdFALSE;

  auto *state = static_cast<TxState *>(user_ctx);

  if (xQueueIsQueueFullFromISR(state->event_queue)) {
    int64_t dummy;
    xQueueReceiveFromISR(state->event_queue, &dummy, &need_yield1);
    state->dropped_event.store(1, std::memory_order_relaxed);
  }

  xQueueSendToBackFromISR(state->event_queue, &now, &need_yield2);

  // The buffer the DMA starts now must already have a write record waiting. If it does not, the DMA plays it unwritten,
  // so this event takes the next buffer's record and every later timestamp is one buffer early.
  // Events are read before records on purpose: if the task pops a pair between the reads on the other core, the check
  // can only raise a false alarm instead of missing an underrun.
  const UBaseType_t events_waiting = uxQueueMessagesWaitingFromISR(state->event_queue);
  const UBaseType_t records_waiting = uxQueueMessagesWaitingFromISR(state->records_queue);
  if (records_waiting <= events_waiting) {
    state->late_buffer.store(1, std::memory_order_relaxed);
  }

  return need_yield1 | need_yield2;
}

}

#endif
