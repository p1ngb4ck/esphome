#pragma once

#include "esphome/core/defines.h"
#ifdef USE_MEDIA_PLAYER_CONTROLS

#include "esphome/components/lvgl/lvgl_esphome.h"
#include "esphome/components/media_player/media_player.h"
#ifdef USE_ESP32_VARIANT_ESP32P4
#include "esphome/components/lvgl/video_output.h"
#endif
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include <atomic>
#include <string>

namespace esphome::media_player {

class MediaPictures;
class MediaQueue;

class MediaControls : public Component
#ifdef USE_ESP32_VARIANT_ESP32P4
    ,
                      public display::VideoOverlay
#ifdef USE_LVGL_HID
    ,
                      public lvgl::LvglComponent::PausedInput
#endif
#endif
{
 public:
  enum Button : uint8_t {
    PREVIOUS,
    REWIND,
    PLAY_PAUSE,
    FORWARD,
    NEXT,
    REPEAT,
    VOLUME_DOWN,
    VOLUME_UP,
    STOP,
    EXIT,
    FULLSCREEN,
    BUTTON_COUNT
  };

  static MediaControls *create();

  void setup() override;
  void on_shutdown() override { this->teardown(); }
  bool teardown() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void set_player(MediaPlayer *player) { this->player_ = player; }
  void set_lvgl(lvgl::LvglComponent *lvgl) { this->lvgl_ = lvgl; }
  void set_pictures(MediaPictures *pictures) { this->pictures_ = pictures; }
  void set_queue(MediaQueue *queue) { this->queue_ = queue; }
  void set_hide_after(uint32_t ms) { this->hide_after_ms_ = ms; }
  void add_button(uint8_t button) {
    if (this->button_count_ < BUTTON_COUNT)
      this->order_[this->button_count_++] = button;
  }
  void set_show_title(bool title) { this->show_title_ = title; }
  void set_seek(bool seek) { this->seek_enabled_ = seek; }
  void set_bar_style(lv_style_t *style) { this->user_bar_ = style; }
  void set_button_style(lv_style_t *style) { this->user_button_ = style; }
  void set_accent_style(lv_style_t *style) { this->user_accent_ = style; }
  void set_focus_style(lv_style_t *style) { this->user_focus_ = style; }
  void set_seek_style(lv_style_t *style) { this->user_seek_ = style; }
  void set_seek_indicator_style(lv_style_t *style) { this->user_indicator_ = style; }
  Trigger<> *get_exit_trigger() { return &this->exit_trigger_; }
  Trigger<> *get_fullscreen_trigger() { return &this->fullscreen_trigger_; }
  Trigger<> *get_channel_up_trigger() { return &this->channel_up_trigger_; }
  Trigger<> *get_channel_down_trigger() { return &this->channel_down_trigger_; }

  void show();
  void hide();
  void toggle();
  bool is_shown() const;
  void set_title(const std::string &title);

#ifdef USE_ESP32_VARIANT_ESP32P4
  bool overlay_open(display::Display *display, bool live) override;
  void overlay(uint8_t *frame, uint32_t width, uint32_t height, uint8_t bpp) override;
  void overlay_close() override;
#ifdef USE_LVGL_HID
  bool paused_key(uint16_t page, uint16_t usage, uint8_t mods, bool pressed, int action, uint32_t codepoint,
                  bool level3, uint32_t source) override;
  bool paused_text(uint32_t codepoint) override { return false; }
  bool paused_pointer(int16_t dx, int16_t dy, int16_t wheel, uint8_t buttons) override { return false; }
#endif
#endif

 protected:
  enum Row : uint8_t { ROW_NONE, ROW_TIME, ROW_COUNTER, ROW_LIVE };

  static void button_event_(lv_event_t *event);
  static void seek_event_(lv_event_t *event);
  static void hide_timer_cb_(lv_timer_t *timer);
  void press_(uint8_t button);
  void act_(uint8_t button);
  void update_();
  void restart_hide_();
  void tick_(bool on);
  bool lvgl_runs_() const { return this->lvgl_ != nullptr && !this->lvgl_->is_paused(); }
  bool pictures_active_() const;
  bool playing_() const;
  uint8_t repeat_mode_() const;
  uint8_t first_focus_() const;
  int32_t time_width_() const;

  MediaPlayer *player_{nullptr};
  lvgl::LvglComponent *lvgl_{nullptr};
  MediaPictures *pictures_{nullptr};
  MediaQueue *queue_{nullptr};
  uint32_t hide_after_ms_{5000};
  uint8_t order_[BUTTON_COUNT]{};
  uint8_t button_count_{0};
  bool show_title_{true};
  bool seek_enabled_{true};
  lv_style_t *user_bar_{nullptr};
  lv_style_t *user_button_{nullptr};
  lv_style_t *user_accent_{nullptr};
  lv_style_t *user_focus_{nullptr};
  lv_style_t *user_seek_{nullptr};
  lv_style_t *user_indicator_{nullptr};
  lv_style_t bar_style_{};
  lv_style_t row_style_{};
  lv_style_t button_style_{};
  lv_style_t accent_style_{};
  lv_style_t focus_style_{};
  lv_style_t seek_style_{};
  lv_style_t indicator_style_{};
  lv_style_t knob_style_{};
  lv_timer_t *hide_timer_{nullptr};
  lv_timer_t *tick_timer_{nullptr};
  lv_obj_t *bar_{nullptr};
  lv_obj_t *title_{nullptr};
  lv_obj_t *middle_{nullptr};
  lv_obj_t *time_{nullptr};
  lv_obj_t *seek_{nullptr};
  lv_obj_t *length_{nullptr};
  lv_obj_t *button_[BUTTON_COUNT]{};
  lv_obj_t *label_[BUTTON_COUNT]{};
  struct Target {
    MediaControls *self;
    uint8_t button;
  };
  Target target_[BUTTON_COUNT]{};
  char title_text_[96]{};
  char time_text_[24]{};
  char length_text_[16]{};
  uint8_t row_{ROW_NONE};
  bool shown_{false};
  bool ticking_{false};
  bool lv_dragging_{false};
  Trigger<> exit_trigger_;
  Trigger<> fullscreen_trigger_;
  Trigger<> channel_up_trigger_;
  Trigger<> channel_down_trigger_;

#ifdef USE_ESP32_VARIANT_ESP32P4
  struct Sprite {
    lv_area_t area;
    int32_t pw;
    int32_t ph;
    uint8_t *data;
  };
  struct Text {
    Sprite background;
    lv_area_t area;
    const lv_font_t *font;
    lv_color_t color;
    int32_t letter_space;
  };
  static constexpr size_t GLYPH_COUNT = 11;

  bool direct_active_() const;
  bool prerender_();
  void release_direct_();
  uint8_t *take_mem_(size_t bytes);
  size_t piece_bytes_(lv_area_t part) const;
  void panel_rect_(const lv_area_t &area, int32_t *x, int32_t *y, int32_t *w, int32_t *h) const;
  bool take_(Sprite &sprite, const lv_draw_buf_t *snapshot, const lv_area_t &snap_area, lv_area_t part);
  uint8_t *static_px_(int32_t x, int32_t y) const;
  void draw_texts_();
  void draw_text_(Text &field, const char *text, bool dots);
  void blit_(uint8_t *frame, const Sprite &sprite, int32_t x, int32_t y, int32_t width);
  void step_focus_(int direction);
  void direct_press_(uint8_t button);
  void touch_(bool pressed, int32_t x, int32_t y);
  float seek_fraction_(int32_t x) const;

#ifdef USE_LVGL_HID
  void touch_input_(hid::HIDInput *input);
  lvgl::LvglComponent::PausedInput *previous_input_{nullptr};
  bool input_taken_{false};
#endif
  uint8_t *mem_{nullptr};
  size_t mem_size_{0};
  size_t mem_used_{0};
  size_t snap_bytes_{0};
  display::DisplayRotation rotation_{display::DISPLAY_ROTATION_0_DEGREES};
  int32_t panel_w_{0};
  int32_t panel_h_{0};
  uint8_t bpp_{2};
  bool live_{false};
  Sprite static_{};
  Sprite focused_[BUTTON_COUNT]{};
  Sprite pause_[2]{};
  Sprite repeat_on_[2][2]{};
  Sprite progress_{};
  Sprite knob_{};
  Sprite glyph_[GLYPH_COUNT]{};
  Text title_field_{};
  Text length_field_{};
  lv_draw_buf_t glyph_buf_{};
  lv_area_t bar_area_{};
  lv_area_t seek_area_{};
  lv_area_t time_area_{};
  lv_area_t button_area_[BUTTON_COUNT]{};
  int32_t cell_w_{0};
  int32_t knob_offset_{0};
  uint32_t drawn_length_{UINT32_MAX};
  std::atomic<bool> direct_ready_{false};
  std::atomic<bool> direct_shown_{false};
  std::atomic<bool> texts_dirty_{false};
  std::atomic<bool> dragging_{false};
  std::atomic<uint8_t> focus_{PLAY_PAUSE};
  std::atomic<uint16_t> drag_permille_{0};
  std::atomic<uint32_t> last_input_ms_{0};
  bool pressed_{false};
  int32_t touch_x_{0};
  int32_t touch_y_{0};
#endif
};

template<typename... Ts> class ControlsAction : public Action<Ts...>, public Parented<MediaControls> {
 public:
  void set_mode(uint8_t mode) { this->mode_ = mode; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    if (this->mode_ == 0) {
      this->parent_->show();
    } else if (this->mode_ == 1) {
      this->parent_->hide();
    } else {
      this->parent_->toggle();
    }
  }

 protected:
  uint8_t mode_{0};
};

template<typename... Ts> class ControlsTitleAction : public Action<Ts...>, public Parented<MediaControls> {
 public:
  TEMPLATABLE_VALUE(std::string, title)
  void play(const Ts &...x) override { this->parent_->set_title(this->title_.value(x...)); }
};

}

#endif
