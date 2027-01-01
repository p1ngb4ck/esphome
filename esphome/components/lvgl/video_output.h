#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32_VARIANT_ESP32P4

#include "esphome/components/display/display.h"
#include "esphome/core/component.h"
#include "scanout_jpeg.h"
#ifdef USE_LVGL
#include "esphome/components/lvgl/lvgl_esphome.h"
#endif

#include "driver/jpeg_decode.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace esphome::display {

class VideoOverlay {
 public:
  virtual bool overlay_open(Display *display, bool live) = 0;
  virtual void overlay(uint8_t *frame, uint32_t width, uint32_t height, uint8_t bpp) = 0;
  virtual void overlay_close() = 0;
  void set_repaint(void (*repaint)(void *), void *arg) {
    this->repaint_fn_ = repaint;
    this->repaint_arg_ = arg;
  }

 protected:
  void request_repaint_() {
    if (this->repaint_fn_ != nullptr)
      this->repaint_fn_(this->repaint_arg_);
  }

  void (*repaint_fn_)(void *){nullptr};
  void *repaint_arg_{nullptr};
};

class VideoCanvas {
 public:
  void set_display(Display *display) { this->display_ = display; }
  void set_overlay(VideoOverlay *overlay) { this->overlay_.store(overlay); }
  bool repaint(const uint8_t *jpeg, size_t len, uint32_t wait_ms);
  void set_min_fps(uint8_t fps) { this->min_fps_ = fps; }
  void set_combined(bool combined) { this->combined_ = combined; }
  void set_embedded(bool embedded) { this->embedded_ = embedded; }
  bool embedded() const { return this->embedded_; }
#ifdef USE_LVGL
  void set_lvgl(lvgl::LvglComponent *lvgl) { this->lvgl_ = lvgl; }
  void set_canvas(lv_obj_t *canvas) { this->canvas_ = canvas; }
  bool show_frame(const uint8_t *pixels, uint32_t width, uint32_t height, uint32_t fps, uint8_t bpp,
                  Component *owner);
  bool show_raw(const uint8_t *pixels, uint32_t width, uint32_t height, uint32_t fps, ppa_srm_color_mode_t cm,
                Component *owner, std::function<void()> &&done, bool turned = true);
  bool shows_raw() const { return this->mode_.load() == MODE_RAW; }
  void drop_frames();
  bool open_page(uint32_t width, uint32_t height, Component *owner);
  bool page_rect(const uint8_t *jpeg, size_t len, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
  static uint8_t page_bpp();
  bool page_fill(uint32_t x, uint32_t y, uint32_t width, uint32_t height, const uint8_t *pixel);
  bool page_pixels(const uint8_t *pixels, size_t stride, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
  bool page_copy(uint32_t from_x, uint32_t from_y, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
  bool page_read(uint8_t *pixels, size_t stride, uint32_t x, uint32_t y, uint32_t width, uint32_t height) const;
  void page_show();
  bool page_size(uint32_t *width, uint32_t *height, bool combined) const;
  bool native_size(uint32_t *width, uint32_t *height) const;
  uint8_t turns() const;
  bool canvas_point(int32_t *x, int32_t *y) const;
  bool open_rows(Component *owner);
  bool rows_begin(lvgl::LvglComponent::VideoCanvasTarget *target, uint32_t wait_ms);
  void rows_end(bool ok);
  DisplayRotation rotation() const;
#endif
  Display *display() const { return this->display_; }
  bool turns_in_software() const;
  bool scale_fits(uint32_t width, uint32_t height, uint32_t fps, bool turned = true) const;
  bool open_layer(uint32_t width, uint32_t height, uint32_t fps, bool worker, Component *owner, bool turned = true);
  bool fits(uint32_t width, uint32_t height, uint32_t fps, bool rows, bool combined) const;
  bool within_half() const;
  bool open(uint32_t width, uint32_t height, uint32_t fps, bool worker, Component *owner);
  bool frame(const uint8_t *jpeg, size_t len, uint32_t wait_ms);
  bool submit(const uint8_t *jpeg, size_t len, std::function<void()> &&done);
  void stop_feed();
  void close();
  void loop();
  size_t report(uint8_t *out, size_t room) const;
  bool is_open() const { return this->open_; }
  bool claim() {
    bool expected = false;
    return this->claimed_.compare_exchange_strong(expected, true);
  }
  bool held_by(const Component *owner) const { return this->owner_ == owner && this->claimed_.load(); }
  bool busy() const { return this->job_busy_; }
  bool idle() const { return !this->claimed_.load(); }
  uint32_t width() const { return this->width_; }
  uint32_t height() const { return this->height_; }

 protected:
  friend class VideoOutput;

  enum Mode : uint8_t { MODE_SCREEN, MODE_ROWS, MODE_PICTURE, MODE_FRAMES, MODE_PAGE, MODE_LAYER, MODE_RAW };

  bool screen_fits_(uint32_t width, uint32_t height) const;
  bool buffer_frame_(const uint8_t *jpeg, size_t len, uint32_t wait_ms);
  static void worker_entry_(void *arg);
  void wake_();
  void release_();

  Display *display_{nullptr};
  Component *owner_{nullptr};
  jpeg_decoder_handle_t decoder_{nullptr};
  ScanoutJpeg scanout_;
  std::atomic<VideoOverlay *> overlay_{nullptr};
  std::atomic<uint8_t> mode_{MODE_SCREEN};
  uint32_t width_{0};
  uint32_t height_{0};
  uint32_t fps_{0};
  uint8_t min_fps_{25};
  bool combined_{false};
  bool embedded_{false};
  bool open_{false};
  bool closing_{false};
  std::atomic<bool> claimed_{false};
  std::atomic<bool> sized_{false};
  TaskHandle_t worker_{nullptr};
  const uint8_t *job_data_{nullptr};
  size_t job_len_{0};
  std::function<void()> job_done_{};
  bool job_busy_{false};
  std::atomic<bool> job_pending_{false};
  std::atomic<bool> job_finished_{false};
#ifdef USE_LVGL
  void screen_size_(uint32_t *width, uint32_t *height, bool combined) const;
  bool rows_fit_(uint32_t width, uint32_t height, bool combined) const;
  bool picture_fit_(uint32_t width, uint32_t height, uint32_t fps, bool combined) const;
  bool turned_() const;
  uint64_t turned_rate_() const;
  bool allocate_buffers_();
  void attach_(uint8_t *pixels);
  bool lvgl_runs_() const { return this->lvgl_ != nullptr && !this->lvgl_->is_paused(); }

  lvgl::LvglComponent *lvgl_{nullptr};
  lv_obj_t *canvas_{nullptr};
  uint32_t canvas_w_{0};
  uint32_t canvas_h_{0};
  std::atomic<bool> resize_pending_{false};
  uint8_t *buffers_[2]{};
  size_t buffer_size_{0};
  uint32_t stride_{0};
  uint8_t next_{0};
  std::atomic<int8_t> ready_{-1};
  lv_obj_t *attached_{nullptr};
  lv_draw_buf_t draw_buf_{};
  TaskHandle_t waiter_{nullptr};
  std::atomic<bool> waiting_{false};
  bool rows_started_{false};
  uint32_t refused_{0};
  bool page_wanted_{false};
  bool rows_wanted_{false};
  bool layer_wanted_{false};
  bool layer_started_{false};
  bool layer_turned_{true};
  std::atomic<uint8_t> layer_reading_{0};
  std::atomic<bool> page_dirty_{false};
#endif
};

class VideoOutput {
 public:
  static constexpr uint8_t MAX_CANVASES = 4;

  bool add_canvas(VideoCanvas *canvas);
  bool remove_canvas(VideoCanvas *canvas);
  VideoCanvas *open(uint32_t width, uint32_t height, uint32_t fps, bool worker, Component *owner);
  VideoCanvas *open_on(VideoCanvas *canvas, uint32_t width, uint32_t height, uint32_t fps, bool worker,
                       Component *owner, bool scaled = false, bool turned = true);
#ifdef USE_LVGL
  VideoCanvas *show_frame(const uint8_t *pixels, uint32_t width, uint32_t height, uint32_t fps, uint8_t bpp,
                          Component *owner);
  bool show_raw_on(VideoCanvas *canvas, const uint8_t *pixels, uint32_t width, uint32_t height, uint32_t fps,
                   ppa_srm_color_mode_t cm, Component *owner, std::function<void()> &&done, bool turned = true);
  VideoCanvas *open_page(Component *owner);
  VideoCanvas *open_page_on(VideoCanvas *canvas, uint32_t width, uint32_t height, Component *owner);
  VideoCanvas *open_rows(Component *owner);
  bool page_size(uint32_t *width, uint32_t *height, const Component *owner, const Component *also = nullptr) const;
  bool screen_size(uint32_t *width, uint32_t *height) const;
  bool native_size(uint32_t *width, uint32_t *height) const;
  uint8_t turns() const;
#endif
  VideoCanvas *held(const Component *owner) const;
  Display *display() const { return this->count_ != 0 ? this->canvases_[0]->display() : nullptr; }
  bool page_allowed() const;
  bool fits(uint32_t width, uint32_t height, uint32_t fps, bool rows, const Component *owner) const;
  bool fits_screen(uint32_t width, uint32_t height, uint32_t fps, bool rows) const;
  void loop();
  size_t report(uint8_t *out, size_t room) const;

 protected:
  VideoCanvas *acquire_(bool *combined);
  bool claim_on_(VideoCanvas *canvas, const Component *owner);
  bool others_claimed_(const VideoCanvas *self) const;
  bool unlist_(VideoCanvas *canvas, bool held);
  static void undo_canvas_(void *target, void *canvas, void *unused);

  VideoCanvas *canvases_[MAX_CANVASES]{};
  uint8_t count_{0};
  mutable portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
};

class VideoCanvasEntry : public Component {
 public:
  void set_output(VideoOutput *output) { this->output_ = output; }
  void set_canvas(VideoCanvas *canvas) { this->canvas_ = canvas; }
  void setup() override;
  bool teardown() override;

 protected:
  VideoOutput *output_{nullptr};
  VideoCanvas *canvas_{nullptr};
};

}

#endif
