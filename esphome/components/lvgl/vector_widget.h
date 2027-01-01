#pragma once

#include "esphome/core/defines.h"

#if defined(USE_LVGL_VECTOR) && defined(USE_ESP32)

#include <lvgl.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "esphome/core/static_task.h"

#ifdef USE_STORAGE_WORKER
#include "esphome/components/storage/storage_worker.h"
#endif

namespace esphome::lvgl {

class VectorWidget {
 public:
  static VectorWidget *create(lv_obj_t *obj, const uint8_t *data, size_t data_len, const char *path, uint16_t width,
                              uint16_t height, bool animated, bool loop, bool auto_start);
  static VectorWidget *find(lv_obj_t *obj);

  void play();
  void pause();
  void stop();
  void restart();

  static bool service();

 protected:
  friend class VectorRenderer;
  enum Job : uint8_t { JOB_NONE, JOB_LOAD, JOB_FRAME, JOB_RELEASE };
  enum State : uint8_t {
    STATE_IDLE,
    STATE_READING,
    STATE_READY,
    STATE_LOADING,
    STATE_SHOWN,
    STATE_RELEASING,
    STATE_FAILED
  };

  static void screen_event_cb_(lv_event_t *e);
  bool step_(uint32_t now);
  bool begin_load_();
  void finish_job_(Job job, bool ok);
  void free_buffers_();
  bool run_job_(Job job);
#ifdef USE_STORAGE_WORKER
  void file_read_next_();
  void file_read_end_(bool ok);
#endif

  lv_obj_t *obj_{nullptr};
  const uint8_t *data_{nullptr};
  size_t data_len_{0};
  const char *path_{nullptr};
  uint16_t width_{0};
  uint16_t height_{0};
  bool animated_{false};
  bool loop_{true};
  bool playing_{false};
  bool redraw_{false};
  bool wanted_{false};
  State state_{STATE_IDLE};

  uint8_t *source_{nullptr};
  size_t source_len_{0};
  uint8_t *pixels_{nullptr};
  size_t pixels_len_{0};
  lv_draw_buf_t draw_buf_{};

  void *tvg_canvas_{nullptr};
  void *tvg_anim_{nullptr};
  void *tvg_picture_{nullptr};
  float total_frames_{0};
  uint32_t frame_ms_{0};
  uint32_t frame_{0};
  uint32_t next_frame_at_{0};

#ifdef USE_STORAGE_WORKER
  storage::StreamHandle file_stream_{};
  storage::FileStat file_stat_{};
  size_t file_got_{0};
  size_t file_step_{0};
#endif

  VectorWidget *next_{nullptr};
};

class VectorRenderer {
 public:
  static VectorRenderer *get();
  bool submit(VectorWidget *widget, VectorWidget::Job job);
  bool busy() const { return this->current_ != nullptr; }
  bool collect();
  void release_task_if_idle(bool idle);

  VectorWidget *widgets{nullptr};

 protected:
  friend class VectorWidget;
  static void task_fn_(void *arg);
  StaticTask task_;
  VectorWidget *current_{nullptr};
  VectorWidget::Job job_{VectorWidget::JOB_NONE};
  std::atomic<bool> done_{false};
  bool ok_{false};
};

}

#endif
