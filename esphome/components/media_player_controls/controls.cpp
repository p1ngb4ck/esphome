#include "controls.h"

#ifdef USE_MEDIA_PLAYER_CONTROLS

#include "esphome/core/log.h"
#ifdef USE_MEDIA_PLAYER_PICTURES
#include "esphome/components/media_player_pictures/pictures.h"
#endif
#ifdef USE_MEDIA_PLAYER_QUEUE
#include "esphome/components/media_player_queue/queue.h"
#endif

#if defined(USE_ESP32_VARIANT_ESP32P4) && defined(USE_LVGL_HID)
#include "esphome/components/lvgl/key_bindings.h"
#endif
#ifdef USE_ESP32_VARIANT_ESP32P4
#include "esphome/core/hal.h"

#include "esp_cache.h"
#include "esp_heap_caps.h"
#endif

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <new>

namespace esphome::media_player {

static const char *const TAG = "media_player_controls";

static constexpr float SEEK_STEP_S = 10.0f;
static constexpr int32_t SEEK_RANGE = 1000;
static constexpr int32_t SEEK_HEIGHT = 24;
static constexpr int32_t KNOB_SIZE = 28;
static const char *const REPEAT_TEXT[3] = {LV_SYMBOL_LOOP " off", LV_SYMBOL_LOOP " 1", LV_SYMBOL_LOOP " all"};

MediaControls *MediaControls::create() {
  void *mem = RAMAllocator<MediaControls>(RAMAllocator<MediaControls>::ALLOC_EXTERNAL).allocate(1);
  if (mem != nullptr)
    return new (mem) MediaControls();
  return new MediaControls();
}

static const char *button_text(uint8_t button) {
  switch (button) {
    case MediaControls::PREVIOUS:
      return LV_SYMBOL_PREV;
    case MediaControls::REWIND:
      return "-10";
    case MediaControls::PLAY_PAUSE:
      return LV_SYMBOL_PLAY;
    case MediaControls::FORWARD:
      return "+10";
    case MediaControls::NEXT:
      return LV_SYMBOL_NEXT;
    case MediaControls::REPEAT:
      return REPEAT_TEXT[0];
    case MediaControls::VOLUME_DOWN:
      return LV_SYMBOL_VOLUME_MID;
    case MediaControls::VOLUME_UP:
      return LV_SYMBOL_VOLUME_MAX;
    case MediaControls::STOP:
      return LV_SYMBOL_STOP;
    case MediaControls::FULLSCREEN:
      return "\xEF\x81\xA5";
    default:
      return LV_SYMBOL_CLOSE;
  }
}

static size_t format_time(char *out, size_t size, uint32_t seconds, bool hours) {
  const int n = hours ? snprintf(out, size, "%" PRIu32 ":%02" PRIu32 ":%02" PRIu32, seconds / 3600,
                                 seconds / 60 % 60, seconds % 60)
                      : snprintf(out, size, "%" PRIu32 ":%02" PRIu32, seconds / 60, seconds % 60);
  return n > 0 ? std::min<size_t>(static_cast<size_t>(n), size - 1) : 0;
}

#ifdef USE_ESP32_VARIANT_ESP32P4
static const char *const GLYPHS = "0123456789:";

static int32_t area_w(const lv_area_t &area) { return area.x2 - area.x1 + 1; }
static int32_t area_h(const lv_area_t &area) { return area.y2 - area.y1 + 1; }

static bool inside(const lv_area_t &area, int32_t x, int32_t y) {
  return x >= area.x1 && x <= area.x2 && y >= area.y1 && y <= area.y2;
}

static bool clip(lv_area_t &area, const lv_area_t &to) {
  area.x1 = std::max(area.x1, to.x1);
  area.y1 = std::max(area.y1, to.y1);
  area.x2 = std::min(area.x2, to.x2);
  area.y2 = std::min(area.y2, to.y2);
  return area.x1 <= area.x2 && area.y1 <= area.y2;
}

static lv_area_t coords_of(lv_obj_t *obj) {
  lv_area_t area;
  lv_obj_get_coords(obj, &area);
  return area;
}
#endif

static lv_obj_t *plain_row(lv_obj_t *parent, lv_style_t *style) {
  lv_obj_t *row = lv_obj_create(parent);
  lv_obj_remove_style_all(row);
  lv_obj_add_style(row, style, LV_PART_MAIN);
  lv_obj_set_scrollable(row, false);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  return row;
}

void MediaControls::setup() {
  lv_style_init(&this->bar_style_);
  lv_style_set_width(&this->bar_style_, lv_pct(100));
  lv_style_set_height(&this->bar_style_, LV_SIZE_CONTENT);
  lv_style_set_align(&this->bar_style_, LV_ALIGN_BOTTOM_MID);
  lv_style_set_bg_color(&this->bar_style_, lv_color_hex(0x101418));
  lv_style_set_bg_opa(&this->bar_style_, LV_OPA_COVER);
  lv_style_set_pad_hor(&this->bar_style_, 24);
  lv_style_set_pad_ver(&this->bar_style_, 16);
  lv_style_set_pad_row(&this->bar_style_, 14);
  lv_style_set_text_color(&this->bar_style_, lv_color_hex(0xE6EAF0));

  lv_style_init(&this->row_style_);
  lv_style_set_width(&this->row_style_, lv_pct(100));
  lv_style_set_height(&this->row_style_, LV_SIZE_CONTENT);
  lv_style_set_pad_column(&this->row_style_, 12);
  lv_style_set_pad_row(&this->row_style_, 12);

  lv_style_init(&this->button_style_);
  lv_style_set_bg_color(&this->button_style_, lv_color_hex(0x232C36));
  lv_style_set_bg_opa(&this->button_style_, LV_OPA_COVER);
  lv_style_set_radius(&this->button_style_, 12);
  lv_style_set_pad_hor(&this->button_style_, 26);
  lv_style_set_pad_ver(&this->button_style_, 14);
  lv_style_set_min_width(&this->button_style_, 88);
  lv_style_set_text_color(&this->button_style_, lv_color_hex(0xFFFFFF));

  lv_style_init(&this->accent_style_);
  lv_style_set_bg_color(&this->accent_style_, lv_color_hex(0x2F81F7));
  lv_style_set_min_width(&this->accent_style_, 120);

  lv_style_init(&this->focus_style_);
  lv_style_set_recolor(&this->focus_style_, lv_color_hex(0xFFFFFF));
  lv_style_set_recolor_opa(&this->focus_style_, LV_OPA_30);

  lv_style_init(&this->seek_style_);
  lv_style_set_height(&this->seek_style_, SEEK_HEIGHT);
  lv_style_set_radius(&this->seek_style_, SEEK_HEIGHT / 2);
  lv_style_set_bg_color(&this->seek_style_, lv_color_hex(0x3B4261));
  lv_style_set_bg_opa(&this->seek_style_, LV_OPA_COVER);

  lv_style_init(&this->indicator_style_);
  lv_style_set_radius(&this->indicator_style_, SEEK_HEIGHT / 2);
  lv_style_set_bg_color(&this->indicator_style_, lv_color_hex(0x2F81F7));
  lv_style_set_bg_opa(&this->indicator_style_, LV_OPA_COVER);

  lv_style_init(&this->knob_style_);
  lv_style_set_radius(&this->knob_style_, LV_RADIUS_CIRCLE);
  lv_style_set_bg_color(&this->knob_style_, lv_color_hex(0x2F81F7));
  lv_style_set_bg_opa(&this->knob_style_, LV_OPA_COVER);
  lv_style_set_pad_all(&this->knob_style_, (KNOB_SIZE - SEEK_HEIGHT) / 2);

  lv_obj_t *root = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(root);
  lv_obj_add_style(root, &this->bar_style_, LV_PART_MAIN);
  if (this->user_bar_ != nullptr)
    lv_obj_add_style(root, this->user_bar_, LV_PART_MAIN);
  lv_obj_set_scrollable(root, false);
  lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_hidden(root, true);
  lv_obj_add_event_cb(
      root, [](lv_event_t *event) { static_cast<MediaControls *>(lv_event_get_user_data(event))->show(); },
      LV_EVENT_PRESSED, this);
  this->bar_ = root;
  if (this->show_title_) {
    lv_obj_t *row = plain_row(root, &this->row_style_);
    this->title_ = lv_label_create(row);
    lv_obj_set_flex_grow(this->title_, 1);
    lv_label_set_long_mode(this->title_, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text_static(this->title_, this->title_text_);
  }
  this->middle_ = plain_row(root, &this->row_style_);
  lv_obj_set_flex_align(this->middle_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  this->time_ = lv_label_create(this->middle_);
  lv_label_set_long_mode(this->time_, LV_LABEL_LONG_MODE_CLIP);
  lv_label_set_text_static(this->time_, this->time_text_);
  lv_obj_set_hidden(this->time_, true);
  if (this->seek_enabled_) {
    this->seek_ = lv_slider_create(this->middle_);
    lv_obj_remove_style_all(this->seek_);
    lv_obj_add_style(this->seek_, &this->seek_style_, LV_PART_MAIN);
    lv_obj_add_style(this->seek_, &this->indicator_style_, LV_PART_INDICATOR);
    lv_obj_add_style(this->seek_, &this->knob_style_, LV_PART_KNOB);
    if (this->user_seek_ != nullptr)
      lv_obj_add_style(this->seek_, this->user_seek_, LV_PART_MAIN);
    if (this->user_indicator_ != nullptr)
      lv_obj_add_style(this->seek_, this->user_indicator_, LV_PART_INDICATOR);
    lv_obj_set_flex_grow(this->seek_, 1);
    lv_slider_set_range(this->seek_, 0, SEEK_RANGE);
    lv_slider_set_value(this->seek_, 0, LV_ANIM_OFF);
    lv_group_remove_obj(this->seek_);
    lv_obj_set_hidden(this->seek_, true);
    lv_obj_add_event_cb(this->seek_, &MediaControls::seek_event_, LV_EVENT_ALL, this);
  }
  this->length_ = lv_label_create(this->middle_);
  lv_label_set_long_mode(this->length_, LV_LABEL_LONG_MODE_CLIP);
  lv_label_set_text_static(this->length_, this->length_text_);
  lv_obj_set_width(this->length_, this->time_width_());
  lv_obj_set_hidden(this->length_, true);
  if (this->hide_after_ms_ != 0) {
    this->hide_timer_ = lv_timer_create(&MediaControls::hide_timer_cb_, this->hide_after_ms_, this);
    lv_timer_pause(this->hide_timer_);
  }
  this->tick_timer_ = lv_timer_create(
      [](lv_timer_t *timer) { static_cast<MediaControls *>(lv_timer_get_user_data(timer))->update_(); }, 1000, this);
  lv_timer_pause(this->tick_timer_);
  if (this->button_count_ != 0) {
    lv_obj_t *row = plain_row(root, &this->row_style_);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (uint8_t i = 0; i != this->button_count_; i++) {
      const uint8_t id = this->order_[i];
      if (id >= BUTTON_COUNT || this->button_[id] != nullptr)
        continue;
      lv_obj_t *button = lv_button_create(row);
      lv_obj_remove_style_all(button);
      lv_obj_add_style(button, &this->button_style_, LV_PART_MAIN);
      if (this->user_button_ != nullptr)
        lv_obj_add_style(button, this->user_button_, LV_PART_MAIN);
      if (id == PLAY_PAUSE) {
        lv_obj_add_style(button, &this->accent_style_, LV_PART_MAIN);
        if (this->user_accent_ != nullptr)
          lv_obj_add_style(button, this->user_accent_, LV_PART_MAIN);
      }
      lv_obj_add_style(button, &this->focus_style_, LV_STATE_FOCUS_KEY);
      if (this->user_focus_ != nullptr)
        lv_obj_add_style(button, this->user_focus_, LV_STATE_FOCUS_KEY);
      lv_obj_t *label = lv_label_create(button);
      lv_label_set_text_static(label, button_text(id));
      lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
      lv_obj_center(label);
      this->button_[id] = button;
      this->label_[id] = label;
      this->target_[id] = Target{this, id};
      lv_obj_add_event_cb(button, &MediaControls::button_event_, LV_EVENT_CLICKED, &this->target_[id]);
      lv_obj_add_event_cb(
          button, [](lv_event_t *event) { static_cast<MediaControls *>(lv_event_get_user_data(event))->show(); },
          LV_EVENT_FOCUSED, this);
    }
  }
  if (this->player_ != nullptr) {
    this->player_->add_on_state_callback([this](MediaPlayerState state) {
      this->update_();
#ifdef USE_ESP32_VARIANT_ESP32P4
      if (this->direct_shown_.load())
        this->request_repaint_();
#endif
      if (state == MEDIA_PLAYER_STATE_PLAYING && this->is_shown())
        this->restart_hide_();
    });
#ifdef USE_ESP32_VARIANT_ESP32P4
    this->player_->set_video_overlay(this);
#endif
  }
#if defined(USE_ESP32_VARIANT_ESP32P4) && defined(USE_LVGL_HID)
  for (hid::HIDInput *input : hid::registered_inputs())
    this->touch_input_(input);
  hid::add_on_inputs_callback([this](hid::HIDInput *input, bool added) {
    if (added)
      this->touch_input_(input);
  });
#endif
#ifdef USE_MEDIA_PLAYER_PICTURES
  if (this->pictures_ != nullptr)
    this->pictures_->add_on_picture_callback([this]() { this->update_(); });
#endif
#ifdef USE_MEDIA_PLAYER_QUEUE
  if (this->queue_ != nullptr) {
    this->queue_->add_on_change_callback([this]() {
      const int index = this->queue_->index();
      if (index >= 0)
        this->set_title(this->queue_->title(static_cast<size_t>(index)));
      this->update_();
#ifdef USE_ESP32_VARIANT_ESP32P4
      if (this->direct_shown_.load())
        this->request_repaint_();
#endif
    });
  }
#endif
}

int32_t MediaControls::time_width_() const {
  const lv_font_t *font = lv_obj_get_style_text_font(this->time_, LV_PART_MAIN);
  const int32_t space = lv_obj_get_style_text_letter_space(this->time_, LV_PART_MAIN);
  int32_t cell = 0;
  for (char c = '0'; c <= '9'; c++)
    cell = std::max<int32_t>(cell, lv_font_get_glyph_width(font, c, 0));
  return 6 * (cell + space) + 2 * (lv_font_get_glyph_width(font, ':', '0') + space) +
         lv_obj_get_style_pad_left(this->time_, LV_PART_MAIN) + lv_obj_get_style_pad_right(this->time_, LV_PART_MAIN);
}

bool MediaControls::teardown() {
#ifdef USE_ESP32_VARIANT_ESP32P4
  if (this->mem_ != nullptr)
    return false;
  if (this->player_ != nullptr)
    this->player_->set_video_overlay(nullptr);
#endif
  if (this->hide_timer_ != nullptr) {
    lv_timer_delete(this->hide_timer_);
    this->hide_timer_ = nullptr;
  }
  if (this->tick_timer_ != nullptr) {
    lv_timer_delete(this->tick_timer_);
    this->tick_timer_ = nullptr;
  }
  this->ticking_ = false;
  if (this->bar_ == nullptr)
    return true;
  if (this->shown_) {
    for (lv_obj_t *button : this->button_) {
      if (button != nullptr)
        lv_group_remove_obj(button);
    }
  }
  lv_obj_delete(this->bar_);
  this->bar_ = nullptr;
  this->title_ = nullptr;
  this->middle_ = nullptr;
  this->time_ = nullptr;
  this->seek_ = nullptr;
  this->length_ = nullptr;
  for (size_t i = 0; i != BUTTON_COUNT; i++) {
    this->button_[i] = nullptr;
    this->label_[i] = nullptr;
  }
  this->shown_ = false;
  this->row_ = ROW_NONE;
  lv_style_reset(&this->bar_style_);
  lv_style_reset(&this->row_style_);
  lv_style_reset(&this->button_style_);
  lv_style_reset(&this->accent_style_);
  lv_style_reset(&this->focus_style_);
  lv_style_reset(&this->seek_style_);
  lv_style_reset(&this->indicator_style_);
  lv_style_reset(&this->knob_style_);
  return true;
}

bool MediaControls::pictures_active_() const {
#ifdef USE_MEDIA_PLAYER_PICTURES
  return this->pictures_ != nullptr && this->pictures_->current_index() >= 0 &&
         (this->player_ == nullptr || this->player_->state != MEDIA_PLAYER_STATE_PLAYING);
#else
  return false;
#endif
}

bool MediaControls::playing_() const {
  return this->player_ != nullptr && this->player_->state == MEDIA_PLAYER_STATE_PLAYING;
}

uint8_t MediaControls::repeat_mode_() const {
#ifdef USE_MEDIA_PLAYER_QUEUE
  if (this->queue_ != nullptr)
    return this->queue_->repeat() % 3;
#endif
  return 0;
}

uint8_t MediaControls::first_focus_() const {
  if (this->button_[PLAY_PAUSE] != nullptr)
    return PLAY_PAUSE;
  for (uint8_t i = 0; i != this->button_count_; i++) {
    if (this->order_[i] < BUTTON_COUNT && this->button_[this->order_[i]] != nullptr)
      return this->order_[i];
  }
  return PLAY_PAUSE;
}

void MediaControls::tick_(bool on) {
  if (on == this->ticking_ || this->tick_timer_ == nullptr)
    return;
  this->ticking_ = on;
  if (on) {
    lv_timer_reset(this->tick_timer_);
    lv_timer_resume(this->tick_timer_);
  } else {
    lv_timer_pause(this->tick_timer_);
  }
}

void MediaControls::update_() {
  if (this->bar_ == nullptr || !this->lvgl_runs_())
    return;
  if (!this->shown_) {
    this->tick_(false);
    return;
  }
  const bool pictures = this->pictures_active_();
  if (this->label_[PLAY_PAUSE] != nullptr) {
    bool running = this->playing_();
#ifdef USE_MEDIA_PLAYER_PICTURES
    if (pictures)
      running = this->pictures_->slideshow_running();
#endif
    lv_label_set_text_static(this->label_[PLAY_PAUSE], running ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
  }
  if (this->label_[REPEAT] != nullptr)
    lv_label_set_text_static(this->label_[REPEAT], REPEAT_TEXT[this->repeat_mode_()]);
#ifdef USE_MEDIA_PLAYER_PICTURES
  if (this->title_ != nullptr && pictures) {
    const std::string path = this->pictures_->current_path();
    const size_t slash = path.rfind('/');
    snprintf(this->title_text_, sizeof(this->title_text_), "%s", path.c_str() + (slash == std::string::npos ? 0 : slash + 1));
    lv_label_set_text_static(this->title_, this->title_text_);
  }
#endif
  const float length = this->player_ != nullptr ? this->player_->duration() : 0.0f;
  uint8_t row = ROW_NONE;
  if (pictures) {
    row = ROW_COUNTER;
  } else if (length > 0.0f) {
    row = ROW_TIME;
  } else if (this->player_ != nullptr && (this->player_->state == MEDIA_PLAYER_STATE_PLAYING ||
                                          this->player_->state == MEDIA_PLAYER_STATE_PAUSED)) {
    row = ROW_LIVE;
  }
  if (row != this->row_) {
    this->row_ = row;
    const bool time_row = row == ROW_TIME;
    if (this->seek_ != nullptr)
      lv_obj_set_hidden(this->seek_, !time_row);
    lv_obj_set_hidden(this->length_, !time_row);
    lv_obj_set_hidden(this->time_, row == ROW_NONE);
    lv_obj_set_width(this->time_, time_row ? this->time_width_() : LV_SIZE_CONTENT);
    lv_obj_set_style_text_align(this->time_, time_row ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    for (uint8_t id : {PLAY_PAUSE, REWIND, FORWARD, REPEAT}) {
      if (this->button_[id] != nullptr)
        lv_obj_set_hidden(this->button_[id], row == ROW_LIVE);
    }
  }
  if (row == ROW_COUNTER) {
#ifdef USE_MEDIA_PLAYER_PICTURES
    snprintf(this->time_text_, sizeof(this->time_text_), "%d / %u", this->pictures_->current_index() + 1,
             static_cast<unsigned>(this->pictures_->image_count()));
#endif
    lv_label_set_text_static(this->time_, this->time_text_);
  } else if (row == ROW_LIVE) {
    lv_label_set_text_static(this->time_, "LIVE");
  } else if (row == ROW_TIME) {
    const bool hours = length >= 3600.0f;
    float fraction = this->lv_dragging_ && this->seek_ != nullptr
                         ? static_cast<float>(lv_slider_get_value(this->seek_)) / static_cast<float>(SEEK_RANGE)
                         : this->player_->position() / length;
    fraction = std::min(std::max(fraction, 0.0f), 1.0f);
    format_time(this->time_text_, sizeof(this->time_text_), static_cast<uint32_t>(fraction * length), hours);
    lv_label_set_text_static(this->time_, this->time_text_);
    format_time(this->length_text_, sizeof(this->length_text_), static_cast<uint32_t>(length), hours);
    lv_label_set_text_static(this->length_, this->length_text_);
    if (this->seek_ != nullptr && !this->lv_dragging_)
      lv_slider_set_value(this->seek_, static_cast<int32_t>(fraction * SEEK_RANGE), LV_ANIM_OFF);
  }
  this->tick_(row == ROW_TIME && this->playing_());
}

void MediaControls::set_title(const std::string &title) {
  snprintf(this->title_text_, sizeof(this->title_text_), "%s", title.c_str());
  if (this->title_ != nullptr && this->lvgl_runs_())
    lv_label_set_text_static(this->title_, this->title_text_);
#ifdef USE_ESP32_VARIANT_ESP32P4
  this->texts_dirty_.store(true);
#endif
}

bool MediaControls::is_shown() const {
#ifdef USE_ESP32_VARIANT_ESP32P4
  if (this->direct_shown_.load())
    return true;
#endif
  return this->shown_;
}

void MediaControls::restart_hide_() {
#ifdef USE_ESP32_VARIANT_ESP32P4
  this->last_input_ms_.store(millis());
#endif
  if (this->hide_after_ms_ == 0 || this->hide_timer_ == nullptr || !this->shown_ || !this->lvgl_runs_())
    return;
  lv_timer_reset(this->hide_timer_);
  lv_timer_resume(this->hide_timer_);
}

void MediaControls::hide_timer_cb_(lv_timer_t *timer) {
  auto *self = static_cast<MediaControls *>(lv_timer_get_user_data(timer));
  if (self->lv_dragging_)
    return;
  lv_timer_pause(timer);
  if (!self->pictures_active_() && self->player_ != nullptr && self->player_->state == MEDIA_PLAYER_STATE_PAUSED)
    return;
  self->hide();
}

void MediaControls::show() {
  if (this->bar_ == nullptr)
    return;
#ifdef USE_ESP32_VARIANT_ESP32P4
  if (this->direct_active_()) {
    if (!this->direct_shown_.exchange(true))
      this->focus_.store(this->first_focus_());
    this->restart_hide_();
    this->request_repaint_();
    return;
  }
#endif
  if (!this->lvgl_runs_())
    return;
  if (!this->shown_) {
    this->shown_ = true;
    lv_obj_set_hidden(this->bar_, false);
    lv_group_t *group = lv_group_get_default();
    for (lv_obj_t *button : this->button_) {
      if (button != nullptr && group != nullptr)
        lv_group_add_obj(group, button);
    }
    lv_obj_t *focus = this->button_[this->first_focus_()];
    if (focus != nullptr && group != nullptr)
      lv_group_focus_obj(focus);
    this->update_();
  }
  this->restart_hide_();
}

void MediaControls::hide() {
#ifdef USE_ESP32_VARIANT_ESP32P4
  if (this->direct_ready_.load()) {
    this->dragging_.store(false);
    if (this->direct_shown_.exchange(false))
      this->request_repaint_();
  }
#endif
  if (this->bar_ == nullptr || !this->shown_ || !this->lvgl_runs_())
    return;
  this->shown_ = false;
  this->lv_dragging_ = false;
  if (this->hide_timer_ != nullptr)
    lv_timer_pause(this->hide_timer_);
  this->tick_(false);
  for (lv_obj_t *button : this->button_) {
    if (button != nullptr)
      lv_group_remove_obj(button);
  }
  lv_obj_set_hidden(this->bar_, true);
}

void MediaControls::toggle() {
  if (this->is_shown()) {
    this->hide();
  } else {
    this->show();
  }
}

void MediaControls::button_event_(lv_event_t *event) {
  auto *target = static_cast<Target *>(lv_event_get_user_data(event));
  MediaControls *self = target->self;
  const uint8_t button = target->button;
  self->show();
  self->defer([self, button]() { self->press_(button); });
}

void MediaControls::seek_event_(lv_event_t *event) {
  auto *self = static_cast<MediaControls *>(lv_event_get_user_data(event));
  const lv_event_code_t code = lv_event_get_code(event);
  if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
    self->lv_dragging_ = true;
    self->restart_hide_();
    self->update_();
    return;
  }
  if (code == LV_EVENT_PRESS_LOST) {
    self->lv_dragging_ = false;
    self->update_();
    return;
  }
  if (code != LV_EVENT_RELEASED)
    return;
  self->lv_dragging_ = false;
  self->restart_hide_();
  self->defer([self]() {
    if (self->player_ == nullptr || !self->player_->can_seek() || self->seek_ == nullptr || !self->lvgl_runs_())
      return;
    self->player_->seek(static_cast<float>(lv_slider_get_value(self->seek_)) / static_cast<float>(SEEK_RANGE) *
                        self->player_->duration());
  });
}

void MediaControls::press_(uint8_t button) {
  this->act_(button);
  if (button == STOP) {
    this->hide();
    this->exit_trigger_.trigger();
  }
}

void MediaControls::act_(uint8_t button) {
#ifdef USE_MEDIA_PLAYER_PICTURES
  if (this->pictures_active_()) {
    switch (button) {
      case PREVIOUS:
        this->pictures_->previous();
        return;
      case NEXT:
        this->pictures_->next();
        return;
      case PLAY_PAUSE:
        this->pictures_->slideshow_toggle();
        return;
      case STOP:
        this->pictures_->close();
        return;
      default:
        break;
    }
  }
#endif
  if (this->row_ == ROW_LIVE && (button == PREVIOUS || button == NEXT)) {
    (button == NEXT ? this->channel_up_trigger_ : this->channel_down_trigger_).trigger();
    return;
  }
#ifdef USE_MEDIA_PLAYER_QUEUE
  if (this->queue_ != nullptr && button == REPEAT) {
    this->queue_->set_repeat((this->queue_->repeat() + 1) % 3);
    this->update_();
    return;
  }
  if (this->queue_ != nullptr && this->queue_->active()) {
    switch (button) {
      case PREVIOUS:
        this->queue_->previous();
        return;
      case NEXT:
        this->queue_->next();
        return;
      case STOP:
        this->queue_->stop();
        return;
      default:
        break;
    }
  }
#endif
  if (button == EXIT) {
    this->hide();
    this->exit_trigger_.trigger();
    return;
  }
  if (button == FULLSCREEN) {
    this->hide();
    this->fullscreen_trigger_.trigger();
    return;
  }
  if (this->player_ == nullptr)
    return;
  MediaPlayerCommand command;
  switch (button) {
    case REWIND:
    case FORWARD:
      if (this->player_->can_seek())
        this->player_->seek(std::max(0.0f, this->player_->position() + (button == FORWARD ? SEEK_STEP_S : -SEEK_STEP_S)));
      return;
    case PREVIOUS:
      command = MEDIA_PLAYER_COMMAND_PREVIOUS;
      break;
    case PLAY_PAUSE:
      command = MEDIA_PLAYER_COMMAND_TOGGLE;
      break;
    case NEXT:
      command = MEDIA_PLAYER_COMMAND_NEXT;
      break;
    case STOP:
      command = MEDIA_PLAYER_COMMAND_STOP;
      break;
    case VOLUME_DOWN:
      command = MEDIA_PLAYER_COMMAND_VOLUME_DOWN;
      break;
    case VOLUME_UP:
      command = MEDIA_PLAYER_COMMAND_VOLUME_UP;
      break;
    default:
      return;
  }
  this->player_->make_call().set_command(command).perform();
}

#ifdef USE_ESP32_VARIANT_ESP32P4
bool MediaControls::direct_active_() const {
  return this->direct_ready_.load() && this->lvgl_ != nullptr && this->lvgl_->is_paused();
}

bool MediaControls::overlay_open(display::Display *display, bool live) {
  void *fbs[2]{};
  display::ColorBitness bitness{};
  if (this->bar_ == nullptr || this->player_ == nullptr || display == nullptr ||
      display->get_scanout_buffers(fbs, 2, &bitness) != 2) {
    this->overlay_close();
    return false;
  }
  const int32_t width = display->get_native_width();
  const int32_t height = display->get_native_height();
  const uint8_t bpp = bitness == display::COLOR_BITNESS_888 ? 3 : 2;
  if (this->mem_ != nullptr && this->live_ == live && width == this->panel_w_ && height == this->panel_h_ &&
      bpp == this->bpp_) {
    this->drawn_length_ = UINT32_MAX;
    this->texts_dirty_.store(true);
    return true;
  }
  this->overlay_close();
  if (!this->lvgl_runs_())
    return false;
  if (this->shown_)
    this->hide();
  this->panel_w_ = width;
  this->panel_h_ = height;
  this->bpp_ = bpp;
  this->live_ = live;
  this->rotation_ = this->lvgl_->get_rotation();
  if (!this->prerender_()) {
    this->release_direct_();
    return false;
  }
  this->drawn_length_ = UINT32_MAX;
  this->texts_dirty_.store(true);
  this->focus_.store(this->first_focus_());
#ifdef USE_LVGL_HID
  this->previous_input_ = this->lvgl_->get_paused_input();
  this->lvgl_->set_paused_input(this);
  this->input_taken_ = true;
#endif
  this->direct_ready_.store(true);
  return true;
}

void MediaControls::overlay_close() {
  this->direct_ready_.store(false);
  this->direct_shown_.store(false);
  this->dragging_.store(false);
  this->pressed_ = false;
#ifdef USE_LVGL_HID
  if (this->input_taken_) {
    if (this->lvgl_->get_paused_input() == this)
      this->lvgl_->set_paused_input(this->previous_input_);
    this->previous_input_ = nullptr;
    this->input_taken_ = false;
  }
#endif
  this->release_direct_();
}

void MediaControls::release_direct_() {
  heap_caps_free(this->mem_);
  this->mem_ = nullptr;
  this->mem_size_ = 0;
  this->mem_used_ = 0;
  this->static_ = Sprite{};
  this->progress_ = Sprite{};
  this->knob_ = Sprite{};
  for (auto &sprite : this->focused_)
    sprite = Sprite{};
  for (auto &sprite : this->pause_)
    sprite = Sprite{};
  for (auto &pair : this->repeat_on_) {
    for (auto &sprite : pair)
      sprite = Sprite{};
  }
  for (auto &sprite : this->glyph_)
    sprite = Sprite{};
  this->title_field_ = Text{};
  this->length_field_ = Text{};
  this->glyph_buf_ = lv_draw_buf_t{};
}

uint8_t *MediaControls::take_mem_(size_t bytes) {
  bytes = (bytes + 15) & ~static_cast<size_t>(15);
  if (this->mem_ == nullptr || this->mem_used_ + bytes > this->mem_size_)
    return nullptr;
  uint8_t *piece = this->mem_ + this->mem_used_;
  this->mem_used_ += bytes;
  return piece;
}

size_t MediaControls::piece_bytes_(lv_area_t part) const {
  lv_display_t *disp = lv_obj_get_display(this->bar_);
  const lv_area_t screen{0, 0, lv_display_get_horizontal_resolution(disp) - 1,
                         lv_display_get_vertical_resolution(disp) - 1};
  if (!clip(part, screen))
    return 0;
  return (static_cast<size_t>(area_w(part)) * area_h(part) * this->bpp_ + 15) & ~static_cast<size_t>(15);
}

void MediaControls::panel_rect_(const lv_area_t &area, int32_t *x, int32_t *y, int32_t *w, int32_t *h) const {
  const int32_t pw = this->panel_w_;
  const int32_t ph = this->panel_h_;
  const int32_t cw = area_w(area);
  const int32_t ch = area_h(area);
  switch (this->rotation_) {
    case display::DISPLAY_ROTATION_90_DEGREES:
      *x = pw - area.y1 - ch;
      *y = area.x1;
      *w = ch;
      *h = cw;
      break;
    case display::DISPLAY_ROTATION_180_DEGREES:
      *x = pw - area.x1 - cw;
      *y = ph - area.y1 - ch;
      *w = cw;
      *h = ch;
      break;
    case display::DISPLAY_ROTATION_270_DEGREES:
      *x = area.y1;
      *y = ph - area.x1 - cw;
      *w = ch;
      *h = cw;
      break;
    default:
      *x = area.x1;
      *y = area.y1;
      *w = cw;
      *h = ch;
      break;
  }
}

bool MediaControls::take_(Sprite &sprite, const lv_draw_buf_t *snapshot, const lv_area_t &snap_area, lv_area_t part) {
  lv_display_t *disp = lv_obj_get_display(this->bar_);
  const lv_area_t screen{0, 0, lv_display_get_horizontal_resolution(disp) - 1,
                         lv_display_get_vertical_resolution(disp) - 1};
  if (!clip(part, snap_area) || !clip(part, screen))
    return false;
  int32_t px, py, pw, ph;
  this->panel_rect_(part, &px, &py, &pw, &ph);
  const size_t bpp = this->bpp_;
  uint8_t *data = this->take_mem_(static_cast<size_t>(pw) * ph * bpp);
  if (data == nullptr)
    return false;
  const int32_t panel_w = this->panel_w_;
  const int32_t panel_h = this->panel_h_;
  const uint32_t stride = snapshot->header.stride;
  for (int32_t y = part.y1; y <= part.y2; y++) {
    const uint8_t *src = snapshot->data + static_cast<size_t>(y - snap_area.y1) * stride +
                         static_cast<size_t>(part.x1 - snap_area.x1) * bpp;
    int32_t px0, py0, step;
    switch (this->rotation_) {
      case display::DISPLAY_ROTATION_90_DEGREES:
        px0 = panel_w - 1 - y;
        py0 = part.x1;
        step = pw;
        break;
      case display::DISPLAY_ROTATION_180_DEGREES:
        px0 = panel_w - 1 - part.x1;
        py0 = panel_h - 1 - y;
        step = -1;
        break;
      case display::DISPLAY_ROTATION_270_DEGREES:
        px0 = y;
        py0 = panel_h - 1 - part.x1;
        step = -pw;
        break;
      default:
        px0 = part.x1;
        py0 = y;
        step = 1;
        break;
    }
    int32_t index = (py0 - py) * pw + (px0 - px);
    const int32_t count = area_w(part);
    if (bpp == 2) {
      const auto *s16 = reinterpret_cast<const uint16_t *>(src);
      auto *d16 = reinterpret_cast<uint16_t *>(data);
      for (int32_t i = 0; i < count; i++, index += step)
        d16[index] = s16[i];
    } else {
      for (int32_t i = 0; i < count; i++, index += step) {
        uint8_t *d = data + static_cast<size_t>(index) * 3;
        d[0] = src[i * 3];
        d[1] = src[i * 3 + 1];
        d[2] = src[i * 3 + 2];
      }
    }
  }
  sprite.area = part;
  sprite.pw = pw;
  sprite.ph = ph;
  sprite.data = data;
  return true;
}

bool MediaControls::prerender_() {
  const lv_color_format_t cf = this->bpp_ == 3 ? LV_COLOR_FORMAT_RGB888 : LV_COLOR_FORMAT_RGB565;
  const bool times = !this->live_;
  const bool seek_row = times && this->seek_ != nullptr;
  lv_obj_t *play = this->label_[PLAY_PAUSE];
  lv_obj_t *repeat = this->label_[REPEAT];
  static const char *const FIRST = "01234:";
  static const char *const SECOND = "56789";
  auto set_play = [&](bool pause) {
    if (play != nullptr)
      lv_label_set_text_static(play, pause ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
  };
  auto set_repeat = [&](int mode) {
    if (repeat != nullptr)
      lv_label_set_text_static(repeat, REPEAT_TEXT[mode]);
  };
  auto set_focus = [&](bool focused) {
    for (lv_obj_t *button : this->button_) {
      if (button == nullptr)
        continue;
      if (focused) {
        lv_obj_add_state(button, LV_STATE_FOCUS_KEY);
      } else {
        lv_obj_remove_state(button, LV_STATE_FOCUS_KEY);
      }
    }
  };

  lv_obj_set_hidden(this->bar_, false);
  this->row_ = ROW_NONE;
  lv_obj_set_hidden(this->time_, false);
  lv_obj_set_width(this->time_, times ? this->time_width_() : LV_SIZE_CONTENT);
  lv_obj_set_style_text_align(this->time_, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
  lv_obj_set_hidden(this->length_, !times);
  lv_label_set_text_static(this->length_, "");
  if (this->seek_ != nullptr) {
    lv_obj_set_hidden(this->seek_, !seek_row);
    lv_obj_set_style_bg_opa(this->seek_, LV_OPA_TRANSP, LV_PART_KNOB);
  }
  if (this->title_ != nullptr)
    lv_label_set_text_static(this->title_, " ");
  set_focus(false);
  for (lv_obj_t *label : {play, repeat}) {
    if (label == nullptr)
      continue;
    lv_obj_set_width(label, LV_SIZE_CONTENT);
    int32_t widest = 0;
    for (int i = 0; i < (label == repeat ? 3 : 2); i++) {
      lv_label_set_text_static(label, label == repeat ? REPEAT_TEXT[i] : (i == 0 ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE));
      lv_obj_update_layout(label);
      widest = std::max(widest, lv_obj_get_width(label));
    }
    lv_obj_set_width(label, widest);
  }
  set_play(false);
  set_repeat(0);
  lv_label_set_text_static(this->time_, times ? FIRST : "LIVE");
  if (seek_row)
    lv_slider_set_value(this->seek_, SEEK_RANGE, LV_ANIM_OFF);
  lv_obj_update_layout(this->bar_);

  this->bar_area_ = coords_of(this->bar_);
  lv_obj_get_content_coords(this->time_, &this->time_area_);
  for (uint8_t id = 0; id != BUTTON_COUNT; id++) {
    if (this->button_[id] != nullptr)
      this->button_area_[id] = coords_of(this->button_[id]);
  }
  lv_area_t knob{};
  if (seek_row) {
    this->seek_area_ = coords_of(this->seek_);
    const int32_t pad = lv_obj_get_style_pad_top(this->seek_, LV_PART_KNOB);
    const int32_t size = area_h(this->seek_area_) + 2 * pad;
    const int32_t centre = this->seek_area_.x1 + area_w(this->seek_area_) / 2;
    knob = lv_area_t{centre - size / 2 - 1, this->seek_area_.y1 - pad, centre + size / 2, this->seek_area_.y2 + pad};
    this->knob_offset_ = knob.x1 - centre;
  }
  const lv_font_t *font = lv_obj_get_style_text_font(this->time_, LV_PART_MAIN);
  const int32_t space = lv_obj_get_style_text_letter_space(this->time_, LV_PART_MAIN);
  auto glyph_w = [&](const char *text, size_t i) -> int32_t {
    return lv_font_get_glyph_width(font, text[i], text[i + 1]) + space;
  };
  lv_area_t title_area{};
  lv_area_t length_area{};
  if (this->title_ != nullptr)
    lv_obj_get_content_coords(this->title_, &title_area);
  if (times)
    lv_obj_get_content_coords(this->length_, &length_area);

  bool ok = true;
  lv_draw_buf_t *probe = lv_snapshot_create_draw_buf(this->bar_, cf);
  if (probe == nullptr) {
    ok = false;
  } else {
    this->snap_bytes_ = (probe->data_size + 127) & ~static_cast<size_t>(127);
    lv_draw_buf_destroy(probe);
  }
  size_t total = this->snap_bytes_ + this->piece_bytes_(this->bar_area_);
  for (uint8_t id = 0; id != BUTTON_COUNT; id++) {
    if (this->button_[id] != nullptr)
      total += this->piece_bytes_(this->button_area_[id]);
  }
  if (play != nullptr)
    total += 2 * this->piece_bytes_(this->button_area_[PLAY_PAUSE]);
  if (repeat != nullptr)
    total += 4 * this->piece_bytes_(this->button_area_[REPEAT]);
  if (seek_row)
    total += this->piece_bytes_(this->seek_area_) + this->piece_bytes_(knob);
  if (times) {
    const int32_t h = area_h(this->time_area_);
    for (const char *text : {FIRST, SECOND}) {
      for (size_t i = 0; text[i] != '\0'; i++)
        total += this->piece_bytes_(lv_area_t{0, 0, glyph_w(text, i) - 1, h - 1});
    }
    total += this->piece_bytes_(length_area);
  }
  if (this->title_ != nullptr)
    total += this->piece_bytes_(title_area);
  if (ok) {
    this->mem_ = static_cast<uint8_t *>(heap_caps_aligned_calloc(128, 1, total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    this->mem_size_ = this->mem_ != nullptr ? total : 0;
    this->mem_used_ = 0;
    if (this->mem_ == nullptr) {
      ESP_LOGE(TAG, "No PSRAM for the full-screen controls (%zu bytes): none over this video", total);
      ok = false;
    }
  }

  for (Text *field : {&this->title_field_, &this->length_field_}) {
    lv_obj_t *label = field == &this->title_field_ ? this->title_ : (times ? this->length_ : nullptr);
    *field = Text{};
    if (label == nullptr)
      continue;
    field->font = lv_obj_get_style_text_font(label, LV_PART_MAIN);
    field->color = lv_obj_get_style_text_color(label, LV_PART_MAIN);
    field->letter_space = lv_obj_get_style_text_letter_space(label, LV_PART_MAIN);
  }

  uint8_t *snap_mem = ok ? this->take_mem_(this->snap_bytes_) : nullptr;
  lv_draw_buf_t snapshot{};
  ok = ok && snap_mem != nullptr &&
       lv_draw_buf_init(&snapshot, 1, 1, cf, 0, snap_mem, static_cast<uint32_t>(this->snap_bytes_)) == LV_RESULT_OK;
  lv_area_t snap_area{};
  auto render = [&]() -> bool {
    lv_obj_update_layout(this->bar_);
    if (lv_snapshot_take_to_draw_buf(this->bar_, cf, &snapshot) != LV_RESULT_OK)
      return false;
    snap_area = coords_of(this->bar_);
    const int32_t ext = (static_cast<int32_t>(snapshot.header.w) - lv_obj_get_width(this->bar_)) / 2;
    lv_area_increase(&snap_area, ext, ext);
    return true;
  };
  auto take_glyphs = [&](const char *text) -> bool {
    int32_t x = this->time_area_.x1;
    for (size_t i = 0; text[i] != '\0'; i++) {
      const int32_t w = glyph_w(text, i);
      const size_t g = text[i] == ':' ? 10 : static_cast<size_t>(text[i] - '0');
      if (w <= 0 || !this->take_(this->glyph_[g], &snapshot, snap_area,
                                 lv_area_t{x, this->time_area_.y1, x + w - 1, this->time_area_.y2}))
        return false;
      if (text[i] != ':')
        this->cell_w_ = std::max(this->cell_w_, w);
      x += w;
    }
    return true;
  };

  this->cell_w_ = 0;
  ok = ok && render();
  if (ok && seek_row)
    ok = this->take_(this->progress_, &snapshot, snap_area, this->seek_area_);
  if (ok && times)
    ok = take_glyphs(FIRST);
  if (ok) {
    set_play(true);
    set_repeat(1);
    if (times)
      lv_label_set_text_static(this->time_, SECOND);
    ok = render();
    if (ok && times)
      ok = take_glyphs(SECOND);
    if (ok && play != nullptr)
      ok = this->take_(this->pause_[0], &snapshot, snap_area, this->button_area_[PLAY_PAUSE]);
    if (ok && repeat != nullptr)
      ok = this->take_(this->repeat_on_[0][0], &snapshot, snap_area, this->button_area_[REPEAT]);
  }
  if (ok && repeat != nullptr) {
    set_repeat(2);
    ok = render() && this->take_(this->repeat_on_[1][0], &snapshot, snap_area, this->button_area_[REPEAT]);
  }
  if (ok) {
    set_focus(true);
    set_play(false);
    set_repeat(0);
    ok = render();
    for (uint8_t id = 0; ok && id != BUTTON_COUNT; id++) {
      if (this->button_[id] != nullptr)
        ok = this->take_(this->focused_[id], &snapshot, snap_area, this->button_area_[id]);
    }
  }
  if (ok && (play != nullptr || repeat != nullptr)) {
    set_play(true);
    set_repeat(1);
    ok = render();
    if (ok && play != nullptr)
      ok = this->take_(this->pause_[1], &snapshot, snap_area, this->button_area_[PLAY_PAUSE]);
    if (ok && repeat != nullptr)
      ok = this->take_(this->repeat_on_[0][1], &snapshot, snap_area, this->button_area_[REPEAT]);
  }
  if (ok && repeat != nullptr) {
    set_repeat(2);
    ok = render() && this->take_(this->repeat_on_[1][1], &snapshot, snap_area, this->button_area_[REPEAT]);
  }
  set_focus(false);
  set_play(false);
  set_repeat(0);
  if (times)
    lv_label_set_text_static(this->time_, "");
  if (ok && seek_row) {
    lv_slider_set_value(this->seek_, SEEK_RANGE / 2, LV_ANIM_OFF);
    lv_obj_set_style_bg_opa(this->seek_, LV_OPA_COVER, LV_PART_KNOB);
    ok = render() && this->take_(this->knob_, &snapshot, snap_area, knob);
    lv_obj_set_style_bg_opa(this->seek_, LV_OPA_TRANSP, LV_PART_KNOB);
  }
  if (ok) {
    if (seek_row)
      lv_slider_set_value(this->seek_, 0, LV_ANIM_OFF);
    ok = render() && this->take_(this->static_, &snapshot, snap_area, this->bar_area_);
    if (ok && this->title_ != nullptr) {
      ok = this->take_(this->title_field_.background, &snapshot, snap_area, title_area);
      this->title_field_.area = this->title_field_.background.area;
    }
    if (ok && times) {
      ok = this->take_(this->length_field_.background, &snapshot, snap_area, length_area);
      this->length_field_.area = this->length_field_.background.area;
    }
  }
  ok = ok && lv_draw_buf_init(&this->glyph_buf_, 1, 1, LV_COLOR_FORMAT_A8, 0, snap_mem,
                              static_cast<uint32_t>(this->snap_bytes_)) == LV_RESULT_OK;

  if (this->seek_ != nullptr) {
    lv_obj_remove_local_style_prop(this->seek_, LV_STYLE_BG_OPA, LV_PART_KNOB);
    lv_slider_set_value(this->seek_, 0, LV_ANIM_OFF);
    lv_obj_set_hidden(this->seek_, true);
  }
  set_repeat(this->repeat_mode_());
  lv_label_set_text_static(this->time_, this->time_text_);
  lv_obj_set_hidden(this->time_, true);
  lv_label_set_text_static(this->length_, this->length_text_);
  lv_obj_set_hidden(this->length_, true);
  if (this->title_ != nullptr)
    lv_label_set_text_static(this->title_, this->title_text_);
  lv_obj_set_hidden(this->bar_, true);
  this->row_ = ROW_NONE;
  if (!ok && this->mem_ != nullptr)
    ESP_LOGE(TAG, "The full-screen controls could not be drawn: none over this video");
  return ok;
}

uint8_t *MediaControls::static_px_(int32_t x, int32_t y) const {
  const Sprite &bar = this->static_;
  if (bar.data == nullptr || !inside(bar.area, x, y))
    return nullptr;
  int32_t px, py, pw, ph;
  this->panel_rect_(bar.area, &px, &py, &pw, &ph);
  int32_t panel_x, panel_y;
  switch (this->rotation_) {
    case display::DISPLAY_ROTATION_90_DEGREES:
      panel_x = this->panel_w_ - 1 - y;
      panel_y = x;
      break;
    case display::DISPLAY_ROTATION_180_DEGREES:
      panel_x = this->panel_w_ - 1 - x;
      panel_y = this->panel_h_ - 1 - y;
      break;
    case display::DISPLAY_ROTATION_270_DEGREES:
      panel_x = y;
      panel_y = this->panel_h_ - 1 - x;
      break;
    default:
      panel_x = x;
      panel_y = y;
      break;
  }
  return bar.data + (static_cast<size_t>(panel_y - py) * bar.pw + (panel_x - px)) * this->bpp_;
}

void MediaControls::draw_texts_() {
  for (Text *field : {&this->title_field_, &this->length_field_}) {
    const Sprite &bg = field->background;
    if (bg.data == nullptr || this->static_.data == nullptr)
      continue;
    int32_t bx, by, bw, bh, sx, sy, sw, sh;
    this->panel_rect_(bg.area, &bx, &by, &bw, &bh);
    this->panel_rect_(this->static_.area, &sx, &sy, &sw, &sh);
    const size_t bpp = this->bpp_;
    for (int32_t r = 0; r < bh; r++)
      std::memcpy(this->static_.data + (static_cast<size_t>(by - sy + r) * this->static_.pw + (bx - sx)) * bpp,
                  bg.data + static_cast<size_t>(r) * bg.pw * bpp, static_cast<size_t>(bw) * bpp);
  }
  this->draw_text_(this->title_field_, this->title_text_, true);
  if (!this->live_ && this->length_field_.font != nullptr) {
    const float length = this->player_->duration();
    char text[16];
    format_time(text, sizeof(text), static_cast<uint32_t>(length), length >= 3600.0f);
    this->draw_text_(this->length_field_, text, false);
  }
}

static uint32_t next_letter(const char *&text) {
  const auto *s = reinterpret_cast<const uint8_t *>(text);
  uint32_t letter = s[0];
  int more = 0;
  if (letter == 0)
    return 0;
  if (letter >= 0xF0) {
    letter &= 0x07;
    more = 3;
  } else if (letter >= 0xE0) {
    letter &= 0x0F;
    more = 2;
  } else if (letter >= 0xC0) {
    letter &= 0x1F;
    more = 1;
  } else if (letter >= 0x80) {
    return 0;
  }
  for (int i = 1; i <= more; i++) {
    if ((s[i] & 0xC0) != 0x80)
      return 0;
    letter = (letter << 6) | (s[i] & 0x3F);
  }
  text += more + 1;
  return letter;
}

void MediaControls::draw_text_(Text &field, const char *text, bool dots) {
  const lv_font_t *font = field.font;
  if (font == nullptr || field.background.data == nullptr || text == nullptr)
    return;
  auto advance = [&](uint32_t letter, uint32_t next) -> int32_t {
    lv_font_glyph_dsc_t g;
    return lv_font_get_glyph_dsc(font, &g, letter, next) ? g.adv_w + field.letter_space : 0;
  };
  const int32_t room = area_w(field.area);
  int32_t width = 0;
  for (const char *p = text; *p != '\0';) {
    const uint32_t letter = next_letter(p);
    if (letter == 0)
      break;
    const char *q = p;
    width += advance(letter, next_letter(q));
  }
  const char *stop = nullptr;
  if (dots && width > room) {
    const int32_t dots_w = 3 * advance('.', '.');
    int32_t used = 0;
    stop = text;
    for (const char *p = text; *p != '\0';) {
      const uint32_t letter = next_letter(p);
      if (letter == 0)
        break;
      const char *q = p;
      const int32_t w = advance(letter, next_letter(q));
      if (used + w + dots_w > room)
        break;
      used += w;
      stop = p;
    }
  }
  const lv_color_t c = field.color;
  const bool rgb888 = this->bpp_ == 3;
  const int32_t top = field.area.y1 + (font->line_height - font->base_line);
  int32_t x = field.area.x1;
  auto draw = [&](uint32_t letter, uint32_t next) {
    lv_font_glyph_dsc_t g;
    if (!lv_font_get_glyph_dsc(font, &g, letter, next))
      return;
    const int32_t x1 = x + g.ofs_x;
    const int32_t y1 = top - g.box_h - g.ofs_y;
    x += g.adv_w + field.letter_space;
    if (g.box_w == 0 || g.box_h == 0)
      return;
    if (lv_font_get_glyph_bitmap(&g, &this->glyph_buf_) == nullptr)
      return;
    const uint8_t *cover = this->glyph_buf_.data;
    const uint32_t stride = lv_draw_buf_width_to_stride(g.box_w, LV_COLOR_FORMAT_A8);
    for (int32_t gy = 0; gy < g.box_h; gy++) {
      for (int32_t gx = 0; gx < g.box_w; gx++) {
        const uint32_t a = cover[gy * stride + gx];
        if (a == 0 || !inside(field.area, x1 + gx, y1 + gy))
          continue;
        uint8_t *px = this->static_px_(x1 + gx, y1 + gy);
        if (px == nullptr)
          continue;
        const uint32_t na = 255 - a;
        if (rgb888) {
          px[0] = static_cast<uint8_t>((c.blue * a + px[0] * na + 127) / 255);
          px[1] = static_cast<uint8_t>((c.green * a + px[1] * na + 127) / 255);
          px[2] = static_cast<uint8_t>((c.red * a + px[2] * na + 127) / 255);
        } else {
          uint16_t v;
          std::memcpy(&v, px, 2);
          const uint32_t r = ((c.red >> 3) * a + ((v >> 11) & 0x1F) * na + 127) / 255;
          const uint32_t gr = ((c.green >> 2) * a + ((v >> 5) & 0x3F) * na + 127) / 255;
          const uint32_t b = ((c.blue >> 3) * a + (v & 0x1F) * na + 127) / 255;
          v = static_cast<uint16_t>((r << 11) | (gr << 5) | b);
          std::memcpy(px, &v, 2);
        }
      }
    }
  };
  for (const char *p = text; *p != '\0' && p != stop;) {
    const uint32_t letter = next_letter(p);
    if (letter == 0)
      break;
    const char *q = p;
    draw(letter, stop != nullptr && p == stop ? '.' : next_letter(q));
  }
  if (stop != nullptr) {
    for (int i = 0; i < 3; i++)
      draw('.', i < 2 ? '.' : 0);
  }
}

void MediaControls::blit_(uint8_t *frame, const Sprite &sprite, int32_t x, int32_t y, int32_t width) {
  if (sprite.data == nullptr)
    return;
  const int32_t sw = area_w(sprite.area);
  const int32_t sh = area_h(sprite.area);
  const lv_area_t whole{x, y, x + sw - 1, y + sh - 1};
  const lv_area_t part{x, y, x + (width < 0 ? sw : std::min(width, sw)) - 1, y + sh - 1};
  if (part.x2 < part.x1)
    return;
  int32_t wx, wy, ww, wh, px, py, pw, ph;
  this->panel_rect_(whole, &wx, &wy, &ww, &wh);
  this->panel_rect_(part, &px, &py, &pw, &ph);
  const size_t bpp = this->bpp_;
  const size_t row = static_cast<size_t>(pw) * bpp;
  const size_t dst_stride = static_cast<size_t>(this->panel_w_) * bpp;
  const size_t src_stride = static_cast<size_t>(sprite.pw) * bpp;
  const uint8_t *src = sprite.data + (static_cast<size_t>(py - wy) * sprite.pw + (px - wx)) * bpp;
  uint8_t *dst = frame + (static_cast<size_t>(py) * this->panel_w_ + px) * bpp;
  for (int32_t r = 0; r < ph; r++, src += src_stride, dst += dst_stride)
    std::memcpy(dst, src, row);
}

void MediaControls::overlay(uint8_t *frame, uint32_t width, uint32_t height, uint8_t bpp) {
  if (!this->direct_ready_.load(std::memory_order_acquire) || frame == nullptr ||
      static_cast<int32_t>(width) != this->panel_w_ || static_cast<int32_t>(height) != this->panel_h_ ||
      bpp != this->bpp_)
    return;
  const float length = this->player_->duration();
  const auto whole = static_cast<uint32_t>(length);
  if (this->texts_dirty_.exchange(false) || whole != this->drawn_length_) {
    this->drawn_length_ = whole;
    this->draw_texts_();
  }
  if (!this->direct_shown_.load())
    return;
  const bool playing = this->playing_();
  const bool dragging = this->dragging_.load();
  if (playing && !dragging && this->hide_after_ms_ != 0 &&
      millis() - this->last_input_ms_.load() >= this->hide_after_ms_) {
    this->direct_shown_.store(false);
    return;
  }
  this->blit_(frame, this->static_, this->static_.area.x1, this->static_.area.y1, -1);
  const uint8_t focus = this->focus_.load();
  const uint8_t repeat = this->repeat_mode_();
  for (uint8_t id = 0; id != BUTTON_COUNT; id++) {
    if (this->button_[id] == nullptr)
      continue;
    const int focused = id == focus ? 1 : 0;
    const Sprite *sprite = nullptr;
    if (id == PLAY_PAUSE && playing) {
      sprite = &this->pause_[focused];
    } else if (id == REPEAT && repeat != 0) {
      sprite = &this->repeat_on_[repeat - 1][focused];
    } else if (focused != 0) {
      sprite = &this->focused_[id];
    }
    if (sprite != nullptr)
      this->blit_(frame, *sprite, sprite->area.x1, sprite->area.y1, -1);
  }
  if (!this->live_ && length > 0.0f) {
    float fraction = dragging ? this->drag_permille_.load() / static_cast<float>(SEEK_RANGE)
                              : this->player_->position() / length;
    fraction = std::min(std::max(fraction, 0.0f), 1.0f);
    if (this->progress_.data != nullptr) {
      const auto fill = static_cast<int32_t>(fraction * area_w(this->progress_.area) + 0.5f);
      this->blit_(frame, this->progress_, this->progress_.area.x1, this->progress_.area.y1, fill);
      if (this->knob_.data != nullptr) {
        const int32_t knob_w = area_w(this->knob_.area);
        const int32_t x = std::max(this->progress_.area.x1,
                                   std::min(this->progress_.area.x1 + fill + this->knob_offset_,
                                            this->progress_.area.x2 - knob_w + 1));
        this->blit_(frame, this->knob_, x, this->knob_.area.y1, -1);
      }
    }
    if (this->glyph_[0].data != nullptr) {
      char text[16];
      const float seconds = dragging ? fraction * length : this->player_->position();
      const size_t len = format_time(text, sizeof(text), static_cast<uint32_t>(seconds), length >= 3600.0f);
      int32_t x = this->time_area_.x2 + 1;
      for (size_t i = len; i-- > 0;) {
        const size_t g = text[i] == ':' ? 10 : static_cast<size_t>(text[i] - '0');
        if (g >= GLYPH_COUNT)
          continue;
        const Sprite &glyph = this->glyph_[g];
        const int32_t gw = area_w(glyph.area);
        const int32_t cell = text[i] == ':' ? gw : this->cell_w_;
        x -= cell;
        if (x < this->time_area_.x1)
          break;
        this->blit_(frame, glyph, x + (cell - gw) / 2, glyph.area.y1, -1);
      }
    }
  }
  int32_t px, py, pw, ph;
  this->panel_rect_(this->static_.area, &px, &py, &pw, &ph);
  const size_t stride = static_cast<size_t>(this->panel_w_) * this->bpp_;
  esp_cache_msync(frame + static_cast<size_t>(py) * stride, static_cast<size_t>(ph) * stride,
                  ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

float MediaControls::seek_fraction_(int32_t x) const {
  const int32_t width = area_w(this->seek_area_);
  if (width <= 1)
    return 0.0f;
  const float fraction = static_cast<float>(x - this->seek_area_.x1) / static_cast<float>(width - 1);
  return std::min(std::max(fraction, 0.0f), 1.0f);
}

void MediaControls::step_focus_(int direction) {
  if (this->button_count_ == 0)
    return;
  const uint8_t focus = this->focus_.load();
  int at = -1;
  for (uint8_t i = 0; i != this->button_count_; i++) {
    if (this->order_[i] == focus) {
      at = i;
      break;
    }
  }
  const int count = this->button_count_;
  for (int n = 0; n != count; n++) {
    at = ((at + direction) % count + count) % count;
    const uint8_t id = this->order_[at];
    if (id < BUTTON_COUNT && this->button_[id] != nullptr && id != focus) {
      this->focus_.store(id);
      return;
    }
  }
}

void MediaControls::direct_press_(uint8_t button) {
  this->focus_.store(button);
  this->restart_hide_();
  this->press_(button);
  this->request_repaint_();
}

void MediaControls::touch_(bool pressed, int32_t x, int32_t y) {
  if (!this->direct_active_()) {
    this->pressed_ = false;
    this->dragging_.store(false);
    return;
  }
  const bool shown = this->direct_shown_.load();
  if (pressed) {
    this->lvgl_->rotate_coordinates(x, y);
    if (!this->pressed_) {
      this->pressed_ = true;
      lv_area_t hit = this->seek_area_;
      lv_area_increase(&hit, KNOB_SIZE / 2, KNOB_SIZE / 4);
      this->dragging_.store(shown && this->progress_.data != nullptr && this->player_->can_seek() &&
                            inside(hit, x, y));
    }
    this->touch_x_ = x;
    this->touch_y_ = y;
    if (this->dragging_.load()) {
      this->drag_permille_.store(static_cast<uint16_t>(this->seek_fraction_(x) * SEEK_RANGE));
      this->restart_hide_();
      this->request_repaint_();
    }
    return;
  }
  if (!this->pressed_)
    return;
  this->pressed_ = false;
  this->restart_hide_();
  if (this->dragging_.load()) {
    this->player_->seek(this->drag_permille_.load() / static_cast<float>(SEEK_RANGE) * this->player_->duration());
    this->dragging_.store(false);
    this->request_repaint_();
    return;
  }
  if (!shown) {
    this->show();
    return;
  }
  if (!inside(this->bar_area_, this->touch_x_, this->touch_y_)) {
    if (this->playing_())
      this->hide();
    return;
  }
  for (uint8_t id = 0; id != BUTTON_COUNT; id++) {
    if (this->button_[id] != nullptr && inside(this->button_area_[id], this->touch_x_, this->touch_y_)) {
      this->direct_press_(id);
      return;
    }
  }
}

#ifdef USE_LVGL_HID
void MediaControls::touch_input_(hid::HIDInput *input) {
  if ((input->get_device_kinds() & hid::HID_DEVICE_TOUCHSCREEN) == 0)
    return;
  input->add_on_touch_callback([this](const hid::TouchContact *contacts, uint8_t count) {
    if (count != 0) {
      this->touch_(true, contacts[0].x, contacts[0].y);
    } else {
      this->touch_(false, 0, 0);
    }
  });
}

bool MediaControls::paused_key(uint16_t page, uint16_t usage, uint8_t mods, bool pressed, int action,
                               uint32_t codepoint, bool level3, uint32_t source) {
  if (!this->direct_active_())
    return false;
  const bool shown = this->direct_shown_.load();
  switch (action) {
    case lvgl::KeyBindings::ACT_LEFT:
    case lvgl::KeyBindings::ACT_RIGHT:
      if (!shown)
        return false;
      if (pressed) {
        this->step_focus_(action == lvgl::KeyBindings::ACT_RIGHT ? 1 : -1);
        this->restart_hide_();
        this->request_repaint_();
      }
      return true;
    case lvgl::KeyBindings::ACT_ENTER:
      if (pressed) {
        if (shown) {
          this->direct_press_(this->focus_.load());
        } else {
          this->show();
        }
      }
      return true;
    case lvgl::KeyBindings::ACT_BACK:
      if (pressed) {
        if (shown) {
          this->hide();
        } else {
          this->press_(EXIT);
        }
      }
      return true;
    default:
      return false;
  }
}
#endif
#endif

}

#endif
