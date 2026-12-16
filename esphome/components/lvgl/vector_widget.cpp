#include "vector_widget.h"

#if defined(USE_LVGL_VECTOR) && defined(USE_ESP32)

#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstring>
#include <new>

#include "libs/thorvg/thorvg_capi.h"

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/wake.h"

namespace esphome::lvgl {

static const char *const VECTOR_TAG = "lvgl.vector";
static constexpr uint32_t RENDER_STACK_SIZE = 64 * 1024;
static constexpr uint32_t MIN_FRAME_MS = 16;

VectorRenderer *VectorRenderer::get() {
  static VectorRenderer *instance = nullptr;
  if (instance == nullptr) {
    void *mem = RAMAllocator<VectorRenderer>(RAMAllocator<VectorRenderer>::ALLOC_EXTERNAL).allocate(1);
    if (mem == nullptr)
      return nullptr;
    instance = new (mem) VectorRenderer();
  }
  return instance;
}

void VectorRenderer::task_fn_(void *arg) {
  auto *self = static_cast<VectorRenderer *>(arg);
  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    VectorWidget *widget = self->current_;
    self->ok_ = widget != nullptr && widget->run_job_(self->job_);
    self->done_.store(true, std::memory_order_release);
    wake_loop_threadsafe();
  }
}

bool VectorRenderer::submit(VectorWidget *widget, VectorWidget::Job job) {
  if (this->current_ != nullptr)
    return false;
  if (!this->task_.is_created() &&
      !this->task_.create(task_fn_, "lv_vector", RENDER_STACK_SIZE, this, tskIDLE_PRIORITY, true, LOOP_TASK_CORE)) {
    ESP_LOGE(VECTOR_TAG, "Render task: no PSRAM for its stack");
    return false;
  }
  this->ok_ = false;
  this->job_ = job;
  this->done_.store(false, std::memory_order_relaxed);
  this->current_ = widget;
  xTaskNotifyGive(this->task_.get_handle());
  return true;
}

bool VectorRenderer::collect() {
  if (this->current_ == nullptr)
    return false;
  if (!this->done_.load(std::memory_order_acquire))
    return true;
  VectorWidget *widget = this->current_;
  VectorWidget::Job job = this->job_;
  this->current_ = nullptr;
  this->job_ = VectorWidget::JOB_NONE;
  widget->finish_job_(job, this->ok_);
  return false;
}

void VectorRenderer::release_task_if_idle(bool idle) {
  if (idle && this->current_ == nullptr && this->task_.is_created())
    this->task_.deallocate();
}

VectorWidget *VectorWidget::create(lv_obj_t *obj, const uint8_t *data, size_t data_len, const char *path,
                                   uint16_t width, uint16_t height, bool animated, bool loop, bool auto_start) {
  VectorRenderer *renderer = VectorRenderer::get();
  void *mem = RAMAllocator<VectorWidget>(RAMAllocator<VectorWidget>::ALLOC_EXTERNAL).allocate(1);
  if (renderer == nullptr || mem == nullptr || obj == nullptr) {
    ESP_LOGE(VECTOR_TAG, "No PSRAM for a vector widget");
    return nullptr;
  }
  auto *widget = new (mem) VectorWidget();
  widget->obj_ = obj;
  widget->data_ = data;
  widget->data_len_ = data_len;
  widget->path_ = path;
  widget->width_ = width;
  widget->height_ = height;
  widget->animated_ = animated;
  widget->loop_ = loop;
  widget->playing_ = animated && auto_start;
  lv_obj_t *screen = lv_obj_get_screen(obj);
  widget->wanted_ = screen == lv_screen_active();
  lv_obj_add_event_cb(screen, screen_event_cb_, LV_EVENT_SCREEN_LOADED, widget);
  lv_obj_add_event_cb(screen, screen_event_cb_, LV_EVENT_SCREEN_UNLOADED, widget);
  lv_obj_add_event_cb(obj, screen_event_cb_, LV_EVENT_DELETE, widget);
  widget->next_ = renderer->widgets;
  renderer->widgets = widget;
  return widget;
}

VectorWidget *VectorWidget::find(lv_obj_t *obj) {
  VectorRenderer *renderer = VectorRenderer::get();
  if (renderer == nullptr)
    return nullptr;
  for (VectorWidget *widget = renderer->widgets; widget != nullptr; widget = widget->next_) {
    if (widget->obj_ == obj)
      return widget;
  }
  return nullptr;
}

void VectorWidget::screen_event_cb_(lv_event_t *e) {
  auto *widget = static_cast<VectorWidget *>(lv_event_get_user_data(e));
  switch (lv_event_get_code(e)) {
    case LV_EVENT_SCREEN_LOADED:
      widget->wanted_ = true;
      break;
    case LV_EVENT_SCREEN_UNLOADED:
      widget->wanted_ = false;
      break;
    case LV_EVENT_DELETE:
      if (widget->obj_ != nullptr) {
        lv_obj_t *screen = lv_obj_get_screen(widget->obj_);
        if (screen != widget->obj_)
          lv_obj_remove_event_cb_with_user_data(screen, screen_event_cb_, widget);
        lv_image_cache_drop(&widget->draw_buf_);
      }
      widget->obj_ = nullptr;
      widget->wanted_ = false;
      break;
    default:
      break;
  }
}

void VectorWidget::play() {
  if (!this->animated_)
    return;
  this->playing_ = true;
  this->next_frame_at_ = millis();
}

void VectorWidget::pause() { this->playing_ = false; }

void VectorWidget::stop() {
  this->playing_ = false;
  this->frame_ = 0;
  this->redraw_ = true;
}

void VectorWidget::restart() {
  if (!this->animated_)
    return;
  this->frame_ = 0;
  this->redraw_ = true;
  this->playing_ = true;
  this->next_frame_at_ = millis();
}

void VectorWidget::free_buffers_() {
  if (this->pixels_ != nullptr)
    heap_caps_free(this->pixels_);
  this->pixels_ = nullptr;
  this->pixels_len_ = 0;
  if (this->source_ != nullptr)
    RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(this->source_, this->source_len_ + 1);
  this->source_ = nullptr;
  this->source_len_ = 0;
}

bool VectorWidget::begin_load_() {
  const uint32_t stride = lv_draw_buf_width_to_stride(this->width_, LV_COLOR_FORMAT_ARGB8888_PREMULTIPLIED);
  this->pixels_len_ = static_cast<size_t>(stride) * this->height_;
  this->pixels_ = static_cast<uint8_t *>(heap_caps_aligned_alloc(
      LV_DRAW_BUF_ALIGN, LV_ROUND_UP(this->pixels_len_, LV_DRAW_BUF_ALIGN), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (this->pixels_ == nullptr) {
    ESP_LOGE(VECTOR_TAG, "No PSRAM for %ux%u pixels", this->width_, this->height_);
    this->pixels_len_ = 0;
    return false;
  }
  lv_draw_buf_init(&this->draw_buf_, this->width_, this->height_, LV_COLOR_FORMAT_ARGB8888_PREMULTIPLIED, stride,
                   this->pixels_, this->pixels_len_);
  lv_draw_buf_set_flag(&this->draw_buf_, LV_IMAGE_FLAGS_PREMULTIPLIED);
  if (this->data_ != nullptr) {
    this->source_len_ = this->data_len_;
    this->source_ = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(this->source_len_ + 1);
    if (this->source_ == nullptr) {
      ESP_LOGE(VECTOR_TAG, "No PSRAM for %u bytes of vector data", static_cast<unsigned>(this->source_len_));
      this->source_len_ = 0;
      this->free_buffers_();
      return false;
    }
    std::memcpy(this->source_, this->data_, this->source_len_);
    this->source_[this->source_len_] = 0;
    this->state_ = STATE_READY;
    return true;
  }
#ifdef USE_STORAGE_WORKER
  if (this->path_ != nullptr && storage::global_storage_registry != nullptr &&
      storage::global_storage_worker != nullptr) {
    const char *rel = nullptr;
    storage::PathStorage *ps = storage::global_storage_registry->resolve_path(this->path_, &rel);
    if (ps != nullptr) {
      this->state_ = STATE_READING;
      this->file_stat_ = storage::FileStat{};
      const storage::StorageError err =
          storage::global_storage_worker->async_stat(ps, rel, &this->file_stat_, [this, ps, rel](storage::StorageError e) {
            if (e != storage::StorageError::STORAGE_ERROR_OK || this->file_stat_.is_dir || this->file_stat_.size == 0) {
              this->file_read_end_(false);
              return;
            }
            this->source_len_ = static_cast<size_t>(this->file_stat_.size);
            this->source_ =
                RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(this->source_len_ + 1);
            if (this->source_ == nullptr) {
              this->source_len_ = 0;
              this->file_read_end_(false);
              return;
            }
            this->file_got_ = 0;
            const storage::StorageError r = storage::global_storage_worker->begin_read(
                ps, rel, &this->file_stream_, [this](storage::StorageError b) {
                  if (b != storage::StorageError::STORAGE_ERROR_OK) {
                    this->file_read_end_(false);
                    return;
                  }
                  this->file_read_next_();
                });
            if (r != storage::StorageError::STORAGE_ERROR_OK)
              this->file_read_end_(false);
          });
      if (err == storage::StorageError::STORAGE_ERROR_OK)
        return true;
      this->state_ = STATE_IDLE;
    }
  }
#endif
  ESP_LOGW(VECTOR_TAG, "Cannot read %s", this->path_ != nullptr ? this->path_ : "");
  this->free_buffers_();
  return false;
}

#ifdef USE_STORAGE_WORKER
void VectorWidget::file_read_next_() {
  if (this->file_got_ >= this->source_len_) {
    storage::global_storage_worker->end_read(this->file_stream_,
                                             [this](storage::StorageError) { this->file_read_end_(true); });
    return;
  }
  this->file_step_ = 0;
  const storage::StorageError err = storage::global_storage_worker->read_chunk(
      this->file_stream_, this->source_ + this->file_got_, this->source_len_ - this->file_got_, &this->file_step_,
      [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK || this->file_step_ == 0) {
          const bool complete = e == storage::StorageError::STORAGE_ERROR_OK && this->file_got_ == this->source_len_;
          storage::global_storage_worker->end_read(
              this->file_stream_, [this, complete](storage::StorageError) { this->file_read_end_(complete); });
          return;
        }
        this->file_got_ += this->file_step_;
        this->file_read_next_();
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    storage::global_storage_worker->end_read(this->file_stream_,
                                             [this](storage::StorageError) { this->file_read_end_(false); });
}

void VectorWidget::file_read_end_(bool ok) {
  if (ok && this->wanted_ && this->obj_ != nullptr) {
    this->source_[this->source_len_] = 0;
    this->state_ = STATE_READY;
    return;
  }
  if (!ok)
    ESP_LOGW(VECTOR_TAG, "Cannot read %s", this->path_);
  this->free_buffers_();
  this->state_ = ok ? STATE_IDLE : STATE_FAILED;
}
#endif

bool VectorWidget::run_job_(Job job) {
  auto *canvas = static_cast<Tvg_Canvas *>(this->tvg_canvas_);
  auto *anim = static_cast<Tvg_Animation *>(this->tvg_anim_);
  auto *picture = static_cast<Tvg_Paint *>(this->tvg_picture_);
  bool ok = true;
  if (job == JOB_LOAD) {
    canvas = tvg_swcanvas_create();
    if (this->animated_) {
      anim = tvg_animation_new();
      picture = anim != nullptr ? tvg_animation_get_picture(anim) : nullptr;
    } else {
      picture = tvg_picture_new();
    }
    ok = canvas != nullptr && picture != nullptr &&
         tvg_picture_load_data(picture, reinterpret_cast<const char *>(this->source_),
                               static_cast<uint32_t>(this->source_len_), this->animated_ ? "lottie" : "svg",
                               false) == TVG_RESULT_SUCCESS;
    if (ok) {
      tvg_picture_set_size(picture, this->width_, this->height_);
      ok = tvg_swcanvas_set_target(canvas, reinterpret_cast<uint32_t *>(this->pixels_), this->draw_buf_.header.stride / 4,
                                   this->width_, this->height_, TVG_COLORSPACE_ARGB8888) == TVG_RESULT_SUCCESS &&
           tvg_canvas_push(canvas, picture) == TVG_RESULT_SUCCESS;
    }
    if (ok && this->animated_) {
      float total = 0;
      float duration = 0;
      tvg_animation_get_total_frame(anim, &total);
      tvg_animation_get_duration(anim, &duration);
      this->total_frames_ = total;
      const uint32_t frames = total >= 1.0f ? static_cast<uint32_t>(total) : 1;
      const uint32_t ms = static_cast<uint32_t>(duration * 1000.0f + 0.5f) / frames;
      this->frame_ms_ = ms < MIN_FRAME_MS ? MIN_FRAME_MS : ms;
      if (this->frame_ >= frames)
        this->frame_ = 0;
    }
    if (!ok) {
      if (anim != nullptr) {
        tvg_animation_del(anim);
      } else if (picture != nullptr) {
        tvg_paint_del(picture);
      }
      if (canvas != nullptr)
        tvg_canvas_destroy(canvas);
      canvas = nullptr;
      anim = nullptr;
      picture = nullptr;
    }
  }
  if ((job == JOB_LOAD || job == JOB_FRAME) && ok && canvas != nullptr) {
    std::memset(this->pixels_, 0, this->pixels_len_);
    if (anim != nullptr)
      tvg_animation_set_frame(anim, static_cast<float>(this->frame_));
    tvg_canvas_update(canvas);
    tvg_canvas_draw(canvas);
    tvg_canvas_sync(canvas);
  }
  if (job == JOB_RELEASE) {
    if (anim != nullptr)
      tvg_animation_del(anim);
    if (canvas != nullptr)
      tvg_canvas_destroy(canvas);
    canvas = nullptr;
    anim = nullptr;
    picture = nullptr;
  }
  this->tvg_canvas_ = canvas;
  this->tvg_anim_ = anim;
  this->tvg_picture_ = picture;
  return ok;
}

void VectorWidget::finish_job_(Job job, bool ok) {
  switch (job) {
    case JOB_LOAD:
      if (!ok) {
        ESP_LOGW(VECTOR_TAG, "Cannot parse %s", this->path_ != nullptr ? this->path_ : "embedded data");
        this->free_buffers_();
        this->state_ = STATE_FAILED;
        return;
      }
      this->state_ = STATE_SHOWN;
      this->next_frame_at_ = millis() + this->frame_ms_;
      if (this->obj_ != nullptr) {
        lv_canvas_set_draw_buf(this->obj_, &this->draw_buf_);
        lv_image_cache_drop(&this->draw_buf_);
        lv_obj_invalidate(this->obj_);
      }
      break;
    case JOB_FRAME:
      if (this->obj_ != nullptr) {
        lv_image_cache_drop(&this->draw_buf_);
        lv_obj_invalidate(this->obj_);
      }
      break;
    case JOB_RELEASE:
      this->free_buffers_();
      this->state_ = STATE_IDLE;
      break;
    default:
      break;
  }
}

bool VectorWidget::step_(uint32_t now) {
  VectorRenderer *renderer = VectorRenderer::get();
  if (!this->wanted_) {
    if (this->state_ == STATE_SHOWN) {
      if (this->obj_ != nullptr) {
        lv_image_cache_drop(&this->draw_buf_);
        lv_image_set_src(this->obj_, nullptr);
      }
      this->state_ = STATE_RELEASING;
      if (renderer->submit(this, JOB_RELEASE))
        return true;
      this->state_ = STATE_SHOWN;
      return false;
    }
    if (this->state_ == STATE_READY) {
      this->free_buffers_();
      this->state_ = STATE_IDLE;
    } else if (this->state_ == STATE_FAILED) {
      this->state_ = STATE_IDLE;
    }
    return false;
  }
  switch (this->state_) {
    case STATE_IDLE:
      if (!this->begin_load_()) {
        this->state_ = STATE_FAILED;
        return false;
      }
      if (this->state_ != STATE_READY)
        return false;
      [[fallthrough]];
    case STATE_READY:
      this->state_ = STATE_LOADING;
      if (renderer->submit(this, JOB_LOAD))
        return true;
      this->free_buffers_();
      this->state_ = STATE_FAILED;
      return false;
    case STATE_SHOWN:
      break;
    default:
      return false;
  }
  if (!this->animated_ || this->obj_ == nullptr || !lv_obj_is_visible(this->obj_))
    return false;
  if (!this->redraw_) {
    if (!this->playing_ || static_cast<int32_t>(now - this->next_frame_at_) < 0)
      return false;
    const uint32_t frames = this->total_frames_ >= 1.0f ? static_cast<uint32_t>(this->total_frames_) : 1;
    if (this->frame_ + 1 >= frames) {
      if (!this->loop_) {
        this->playing_ = false;
        return false;
      }
      this->frame_ = 0;
    } else {
      this->frame_++;
    }
  }
  this->redraw_ = false;
  this->next_frame_at_ = now + this->frame_ms_;
  return renderer->submit(this, JOB_FRAME);
}

bool VectorWidget::service() {
  VectorRenderer *renderer = VectorRenderer::get();
  if (renderer == nullptr)
    return false;
  if (renderer->collect())
    return true;
  const uint32_t now = millis();
  bool in_use = false;
  VectorWidget **link = &renderer->widgets;
  while (*link != nullptr) {
    VectorWidget *widget = *link;
    if (widget->step_(now))
      return true;
    if (widget->obj_ == nullptr && widget->state_ == STATE_IDLE) {
      *link = widget->next_;
      widget->~VectorWidget();
      RAMAllocator<VectorWidget>(RAMAllocator<VectorWidget>::ALLOC_EXTERNAL).deallocate(widget, 1);
      continue;
    }
    in_use = in_use || widget->state_ != STATE_IDLE;
    link = &widget->next_;
  }
  renderer->release_task_if_idle(!in_use);
  return false;
}

}

#endif
