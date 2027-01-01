#pragma once
#include "esphome/core/defines.h"

#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif  // USE_BINARY_SENSOR
#ifdef USE_IMAGE
#include "esphome/components/image/image.h"
#endif  // USE_IMAGE
#ifdef USE_LVGL_ROTARY_ENCODER
#include "esphome/components/rotary_encoder/rotary_encoder.h"
#endif  // USE_LVGL_ROTARY_ENCODER

// required for clang-tidy
#ifndef LV_CONF_H
#define LV_CONF_SKIP 1  // NOLINT
#endif                  // LV_CONF_H

#include "esphome/components/display/display.h"
#include "esphome/components/display/display_color_utils.h"
#include "esphome/components/lvgl/lvgl_layout.h"
#include "esphome/core/component.h"
#ifdef USE_LVGL_SETTINGS_PAGE
#include "esphome/core/automation.h"
#include "esphome/core/helpers.h"
#ifdef USE_TEXT
#include "esphome/components/text/text.h"
#endif
#ifdef USE_LVGL_SCRIPT_ACTIONS
#include "esphome/components/script/script.h"
#endif
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif
#endif

#include <atomic>
#include <list>
#include <lvgl.h>
#include <map>
#include <utility>
#include <string>
#include <vector>

#ifdef USE_ESP32_VARIANT_ESP32P4
#include "driver/ppa.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

#ifdef USE_FONT
#include "esphome/components/font/font.h"
#endif  // USE_FONT
#ifdef USE_TOUCHSCREEN
#include "esphome/components/touchscreen/touchscreen.h"
#endif  // USE_TOUCHSCREEN

#if defined(USE_LVGL_BUTTONMATRIX) || defined(USE_LVGL_KEYBOARD)
#include "esphome/components/key_provider/key_provider.h"
#endif  // USE_LVGL_BUTTONMATRIX
#ifdef USE_LVGL_HID
#include "esphome/components/hid/hid_input.h"
#include "key_bindings.h"
#endif  // USE_LVGL_HID

namespace esphome::lvgl {

#if LV_COLOR_DEPTH == 16
using lv_color_data = uint16_t;
#endif
#if LV_COLOR_DEPTH == 32
using lv_color_data = uint32_t;
#endif

extern lv_event_code_t lv_update_event;  // NOLINT
extern std::string lv_event_code_name_for(lv_event_t *event);

void set_rtl_text(bool on);

lv_obj_t *lv_container_create(lv_obj_t *parent);
#ifdef USE_LVGL_SCALE
void lv_scale_draw_event_cb(lv_event_t *e, int16_t range_start, int16_t range_end, lv_color_t color_start,
                            lv_color_t color_end, int width, bool local);
#endif
#ifdef USE_LVGL_TABLE
uint32_t lv_table_get_selected_row(lv_obj_t *obj);
uint32_t lv_table_get_selected_column(lv_obj_t *obj);
#endif
#if LV_COLOR_DEPTH == 16
static const display::ColorBitness LV_BITNESS = display::ColorBitness::COLOR_BITNESS_565;
#elif LV_COLOR_DEPTH == 32
static const display::ColorBitness LV_BITNESS = display::ColorBitness::COLOR_BITNESS_888;
#else   // LV_COLOR_DEPTH
static const display::ColorBitness LV_BITNESS = display::ColorBitness::COLOR_BITNESS_332;
#endif  // LV_COLOR_DEPTH
static constexpr uint8_t LV_BUILD_PIXEL_BYTES = LV_COLOR_DEPTH == 32 ? 3 : LV_COLOR_DEPTH / 8;

#if defined(USE_FONT) && defined(USE_LVGL_FONT)
inline void lv_obj_set_style_text_font(lv_obj_t *obj, const font::Font *font, lv_style_selector_t part) {
  lv_obj_set_style_text_font(obj, font->get_lv_font(), part);
}
inline void lv_style_set_text_font(lv_style_t *style, const font::Font *font) {
  lv_style_set_text_font(style, font->get_lv_font());
}
#endif

#ifdef USE_IMAGE
lv_image_dsc_t *image_dsc(image::Image *image);
void image_add_widget(image::Image *image, lv_obj_t *obj);
void image_track_changes();

#ifdef USE_LVGL_IMAGE
// Shortcut / overload, so that the source of an image widget can easily be updated from within a lambda.
inline void lv_image_set_src(lv_obj_t *obj, image::Image *image) {
  ::lv_image_set_src(obj, image_dsc(image));
  image_add_widget(image, obj);
}

inline void lv_obj_set_style_bitmap_mask_src(lv_obj_t *obj, image::Image *image, lv_style_selector_t selector) {
  ::lv_obj_set_style_bitmap_mask_src(obj, image_dsc(image), selector);
}

inline void lv_obj_set_style_bg_image_src(lv_obj_t *obj, image::Image *image, lv_style_selector_t selector) {
  ::lv_obj_set_style_bg_image_src(obj, image_dsc(image), selector);
}
inline void lv_style_set_bg_image_src(lv_style_t *style, image::Image *image) {
  ::lv_style_set_bg_image_src(style, image_dsc(image));
}
inline void lv_style_set_bitmap_mask_src(lv_style_t *style, image::Image *image) {
  ::lv_style_set_bitmap_mask_src(style, image_dsc(image));
}
#endif

#ifdef USE_LVGL_ANIMIMG
inline void lv_animimg_set_src(lv_obj_t *img, std::vector<image::Image *> images) {
  auto *dsc = static_cast<std::vector<lv_image_dsc_t *> *>(lv_obj_get_user_data(img));
  if (dsc == nullptr) {
    // object will be lazily allocated but never freed.
    dsc = new std::vector<lv_image_dsc_t *>(images.size());  // NOLINT
    lv_obj_set_user_data(img, dsc);
  }
  dsc->clear();
  for (auto &image : images) {
    dsc->push_back(image_dsc(image));
  }
  lv_animimg_set_src(img, (const void **) dsc->data(), dsc->size());
}
#endif  // USE_LVGL_ANIMIMG
#endif  // USE_IMAGE

#ifdef USE_LVGL_METER
int16_t lv_get_needle_angle_for_value(lv_obj_t *obj, int32_t value);
#endif

#ifdef USE_LVGL_LIST
// Returns the index, within `list`, of the entry that contains `child`: `child` itself if it's a
// direct child of `list`, or the ancestor of `child` that is, when `child` is nested inside a
// widget hierarchy added via `lvgl.list.add`. Returns -1 if `child` isn't inside `list` at all.
int lv_list_get_row_index(lv_obj_t *list, lv_obj_t *child);

// Returns the entry at `index` within `list`, or nullptr (logging why) if `index` is out of
// range -- shared by every `lvgl.list.remove` call site, since a templatable index can go out of
// range at runtime in ways config validation can't catch (e.g. driven by a sensor value).
lv_obj_t *lv_list_get_row_for_remove(lv_obj_t *list, int index);
#endif

#ifdef USE_LVGL_GRADIENT
/**
 *
 * @param dsc The gradient descriptor containing the color stops
 * @param pos The current position to calculate the color for
 * @return The color for the given position
 */

lv_color_t lv_grad_calculate_color(const lv_grad_dsc_t *dsc, int32_t pos);
#endif  // USE_LVGL_GRADIENT

#ifdef USE_LVGL_MENU
// True if `e` is a click on `menu`'s back button while already at the root page -- the one
// case LVGL's own docs say the app must handle itself (there is no default behavior).
bool lv_menu_back_button_is_root_click(lv_obj_t *menu, lv_event_t *e);
#endif  // USE_LVGL_MENU

// Parent class for things that wrap an LVGL object
class LvCompound {
 public:
  virtual ~LvCompound() = default;
  virtual void set_obj(lv_obj_t *lv_obj) { this->obj = lv_obj; }
  lv_obj_t *obj{};
};

// Frees a heap-allocated LvCompound wrapper on LV_EVENT_DELETE, since lv_obj_del() only knows how to destroy LVGL's own
// object tree, not a separate C++ object paired with one of its nodes.
template<typename T> void delete_lv_compound_on_delete(lv_event_t *e) {
  delete static_cast<T *>(lv_event_get_user_data(e));
}

class LvglComponent;
#ifdef USE_LVGL_HID
class LVHIDKeypadListener;
class LVHIDPointerListener;
class LVHIDTouchListener;
#endif

class LvPageType : public Parented<LvglComponent> {
 public:
  LvPageType(bool skip) : skip(skip) {}

  void setup(size_t index) {
    this->index = index;
    this->obj = lv_obj_create(nullptr);
  }

  bool is_showing() const;

  lv_obj_t *obj{};
  size_t index{};
  bool skip;
};

using event_callback_t = void(lv_event_t *);

class LvLambdaComponent final : public Component {
 public:
  LvLambdaComponent(void (*callback)()) : callback_(callback) {}

  void setup() override { this->callback_(); }
  // execute after the LvglComponent is setup
  float get_setup_priority() const override { return setup_priority::PROCESSOR - 5; }

 protected:
  void (*callback_)();
};

#ifdef USE_LVGL_ANIMIMG
void lv_animimg_stop(lv_obj_t *obj);
#endif  // USE_LVGL_ANIMIMG
enum RotationType : uint8_t {
  ROTATION_UNUSED,
  ROTATION_SOFTWARE,
  ROTATION_HARDWARE,
};

enum class Orientation : uint8_t {
  UNKNOWN,
  LANDSCAPE,
  PORTRAIT,
};

class LvglComponent final : public PollingComponent {
  constexpr static const char *const TAG = "lvgl";  // NOLINT: lvgl does not build for ESP8266

 public:
  LvglComponent(std::vector<display::Display *> displays, float buffer_frac, bool full_refresh, int draw_rounding,
                bool resume_on_input, bool update_when_display_idle, RotationType rotation_type);
  static void static_flush_cb(lv_display_t *disp_drv, const lv_area_t *area, uint8_t *color_p);
  /**
   *
   * @param obj A widget
   * @return The position of the last indev point relative to the widget's origin.
   */
  static lv_point_t get_touch_relative_to_obj(lv_obj_t *obj);

  float get_setup_priority() const override { return setup_priority::PROCESSOR; }
  void setup() override;
  void update() override;
  void loop() override;
  template<typename F> void add_on_idle_callback(F &&callback) { this->idle_callbacks_.add(std::forward<F>(callback)); }
  /// Inactive time sampled once per update, so an on_idle action cannot hide it from the others
  uint32_t get_idle_time() const { return this->idle_time_; }
  void add_on_draw_end_callback(std::function<void()> &&callback) {
    this->draw_end_callbacks_.add(std::move(callback));
    // setup() only wires up the LV_EVENT_REFR_READY listener if draw_end_callback_ (YAML
    // on_draw_end:) or update_when_display_idle_ was already set at that point -- a lower-
    // priority consumer calling this after setup() has already run needs to register it itself.
    // Guarded so it's wired exactly once regardless of which path gets there first.
    if (!this->draw_end_event_registered_) {
      lv_display_add_event_cb(this->disp_, render_end_cb, LV_EVENT_REFR_READY, this);
      this->draw_end_event_registered_ = true;
    }
  }

  static void render_end_cb(lv_event_t *event);
  static void render_start_cb(lv_event_t *event);
  void dump_config() override;
  lv_display_t *get_disp() { return this->disp_; }
  void for_each_group_object(lv_group_t *group, void (*callback)(lv_obj_t *));
#ifdef USE_LVGL_CONFIG_CACHE
  static uint32_t config_fingerprint(uint32_t seed, const void *data, size_t len);
  size_t config_state_size();
  void config_state_save(uint8_t *out, size_t size, uint32_t fingerprint);
  bool config_state_load(const uint8_t *data, size_t size, uint32_t fingerprint);
  void config_state_generate();
  void set_config_fingerprint(std::function<uint32_t()> &&fingerprint);
  uint32_t config_fingerprint_now() const { return this->config_fingerprint_fn_ ? this->config_fingerprint_fn_() : 0; }
  void config_restore(const uint8_t *data, size_t size);
  bool config_generated() const { return this->config_generated_; }
  bool config_held_{true};
  bool config_generated_{false};
  std::function<uint32_t()> config_fingerprint_fn_;
#endif
  void set_invalidation(bool enabled) {
    if (this->disp_ != nullptr)
      lv_display_enable_invalidation(this->disp_, enabled);
  }
  lv_obj_t *get_screen_active() { return lv_display_get_screen_active(this->disp_); }
  // Pause or resume the display.
  // @param paused If true, pause the display. If false, resume the display.
  // @param show_snow If true, show the snow effect when paused.
  void set_paused(bool paused, bool show_snow);
  void set_refresh_interval(uint32_t period) {
    this->refr_timer_period_ = period;
    if (this->refr_timer_ != nullptr)
      lv_timer_set_period(this->refr_timer_, period);
  }

  // Returns true if the display has been explicitly paused via set_paused().
  bool is_paused() const { return this->paused_; }
#ifdef USE_LVGL_HID
  // Keypads whose keys still run their actions while the display is paused.
  void add_hid_keypad(LVHIDKeypadListener *keypad) { this->hid_keypads_.push_back(keypad); }
  void remove_hid_keypad(LVHIDKeypadListener *keypad) { std::erase(this->hid_keypads_, keypad); }
  void follow_hid_inputs(KeyBindings *bindings, LVHIDPointerListener *pointer, lv_group_t *group,
                         uint16_t long_press_time, uint16_t long_press_repeat_time);
  /// Takes keys, typed characters and pointer motion while the display is paused, for what shows on
  /// it instead. Keys and characters come from the main loop, pointer motion from wherever its source
  /// reports it. Each returns whether it was taken: navigation keys taken run no action here.
  class PausedInput {
   public:
    /// action: the key's KeyBindings action, -1 for none. codepoint: what the keyboard's layout puts on
    /// the key at its level now (hid::HIDInput::layout_char(): bit 31 a dead key), 0 for none; level3:
    /// Right Alt is the layout's AltGr.
    virtual bool paused_key(uint16_t page, uint16_t usage, uint8_t mods, bool pressed, int action,
                            uint32_t codepoint, bool level3, uint32_t source) = 0;
    virtual bool paused_text(uint32_t codepoint) = 0;
    virtual bool paused_pointer(int16_t dx, int16_t dy, int16_t wheel, uint8_t buttons) = 0;
  };
  void set_paused_input(PausedInput *input) { this->paused_input_ = input; }
  PausedInput *get_paused_input() const { return this->paused_input_; }
  class KeyTap {
   public:
    virtual bool key_tap(uint32_t source, const char *label, uint16_t page, uint16_t usage, bool pressed) = 0;
  };
  void set_key_tap(KeyTap *tap) { this->key_tap_.store(tap, std::memory_order_release); }
  KeyTap *get_key_tap() const { return this->key_tap_.load(std::memory_order_acquire); }
  /// The pointer the keypads' direction keys and Enter move and click in its key mode (the first
  /// hid_pointers entry).
  void set_key_pointer(LVHIDPointerListener *pointer) { this->key_pointer_ = pointer; }
  LVHIDPointerListener *get_key_pointer() const { return this->key_pointer_; }
  void fire_paused_enter();
#endif
  // True when there has been no input for longer than timeout ms.
  bool is_idle(uint32_t timeout) const { return lv_display_get_inactive_time(this->disp_) > timeout; }
  // If the display is paused and we have resume_on_input_ set to true, resume the display.
  void maybe_wakeup() {
    if (this->paused_ && this->resume_on_input_) {
      this->set_paused(false, false);
    }
  }

  /**
   * Initialize the LVGL library and register custom events.
   */
  static void esphome_lvgl_init();

  //  Convenience overloads for adding a callback for one or more events
  static void add_event_cb(lv_obj_t *obj, event_callback_t callback, lv_event_code_t event, void *user_data = nullptr);
  static void add_event_cb(lv_obj_t *obj, event_callback_t callback, lv_event_code_t event1, lv_event_code_t event2,
                           void *user_data = nullptr);
  static void add_event_cb(lv_obj_t *obj, event_callback_t callback, lv_event_code_t event1, lv_event_code_t event2,
                           lv_event_code_t event3, void *user_data = nullptr);

  // Set or clear LV_OBJ_FLAG_LAYOUT_2, LV_OBJ_FLAG_WIDGET_1 or LV_OBJ_FLAG_WIDGET_2, which have no setter in LVGL 9.6
  static void lv_obj_set_custom_flag(lv_obj_t *obj, lv_obj_flag_t flag, bool value);

  // change the state of a widget and fire an event if changed (only needed for CHECKED)

  static void lv_obj_set_state_value(lv_obj_t *obj, lv_state_t state, bool value) {
    if (value != lv_obj_has_state(obj, state)) {
      if (value) {
        lv_obj_add_state(obj, state);
      } else {
        lv_obj_remove_state(obj, state);
      }
      if (state == LV_STATE_CHECKED)
        lv_obj_send_event(obj, lv_update_event, nullptr);
    }
  }

  // change the state of a buttonmatrix button and fire an event if changed (only needed for CHECKED)
#ifdef USE_LVGL_BUTTONMATRIX
  static void lv_buttonmatrix_set_button_ctrl_value(lv_obj_t *obj, uint32_t index, lv_buttonmatrix_ctrl_t ctrl,
                                                    bool value) {
    if (value != lv_buttonmatrix_has_button_ctrl(obj, index, ctrl)) {
      if (value) {
        lv_buttonmatrix_set_button_ctrl(obj, index, ctrl);
      } else {
        lv_buttonmatrix_clear_button_ctrl(obj, index, ctrl);
      }
      if (ctrl == LV_BUTTONMATRIX_CTRL_CHECKED)
        lv_obj_send_event(obj, lv_update_event, nullptr);
    }
  }
#endif

  void add_page(LvPageType *page);
  void remove_page(LvPageType *page);
  void show_page(size_t index, lv_screen_load_anim_t anim, uint32_t time);
  void show_next_page(lv_screen_load_anim_t anim, uint32_t time);
  void show_prev_page(lv_screen_load_anim_t anim, uint32_t time);
  void set_page_wrap(bool wrap) { this->page_wrap_ = wrap; }
  void set_big_endian(bool big_endian) { this->big_endian_ = big_endian; }
  size_t get_current_page() const;
  void set_focus_mark(lv_group_t *group) { this->focus_marks_[group] = lv_group_get_focused(group); }
  void restore_focus_mark(lv_group_t *group) {
    auto *mark = this->focus_marks_[group];
    if (mark != nullptr) {
      lv_group_focus_obj(mark);
    }
  }
  // rounding factor to align bounds of update area when drawing
  size_t draw_rounding{2};

  void set_on_pause(void (*callback)()) { this->pause_callback_ = callback; }
  void set_on_resume(void (*callback)()) { this->resume_callback_ = callback; }
  template<typename F> void add_on_resume_callback(F &&callback) {
    this->resume_callbacks_.add(std::forward<F>(callback));
  }
  void set_on_draw_start(void (*callback)()) {
    if (this->disp_ != nullptr && this->draw_start_callback_ == nullptr && callback != nullptr)
      lv_display_add_event_cb(this->disp_, render_start_cb, LV_EVENT_RENDER_START, this);
    this->draw_start_callback_ = callback;
  }
  void set_on_draw_end(void (*callback)()) {
    this->draw_end_callback_ = callback;
    if (this->disp_ != nullptr && callback != nullptr && !this->draw_end_event_registered_) {
      lv_display_add_event_cb(this->disp_, render_end_cb, LV_EVENT_REFR_READY, this);
      this->draw_end_event_registered_ = true;
    }
  }
  void set_on_landscape(void (*callback)()) { this->landscape_callback_ = callback; }
  void set_on_portrait(void (*callback)()) { this->portrait_callback_ = callback; }
  void set_rotation(display::DisplayRotation rotation);
  /// Set the rotation from an angle in degrees. Must be a multiple of 90.
  void set_rotation(int angle);
  display::DisplayRotation get_rotation() const { return this->rotation_; }
  bool rotates_in_software() const {
    return this->rotation_type_ == ROTATION_SOFTWARE && this->rotation_ != display::DISPLAY_ROTATION_0_DEGREES;
  }
#ifdef USE_ESP32
  bool has_scanout() const { return this->scanout_[0] != nullptr; }
#endif
  void rotate_coordinates(int32_t &x, int32_t &y) const;

  uint16_t get_width() const { return lv_display_get_horizontal_resolution(this->disp_); }
  uint16_t get_height() const { return lv_display_get_vertical_resolution(this->disp_); }

#ifdef USE_ESP32
  /// Gets what LVGL draws as the LVGL screen shows it (its size, orientation and colour format): every
  /// area rendered while it is set goes into the buffer capture_target() gives, and capture_done()
  /// follows once a refresh is complete. All three on the LVGL thread (the main loop).
  class FrameCapture {
   public:
    /// The buffer this area goes into: capture_bytes() long, cache-line aligned, packed rows of the
    /// LVGL screen's width. nullptr: this area is not wanted.
    virtual uint8_t *capture_target() = 0;
    /// The area (clipped to the screen) is in the buffer now.
    virtual void capture_area(const lv_area_t &area) = 0;
    virtual void capture_done() = 0;
  };
  void set_frame_capture(FrameCapture *capture) { this->frame_capture_ = capture; }
  /// Bytes per pixel of the LVGL screen (2 RGB565, 3 RGB888) and the size of a buffer for its picture
  /// (whole cache lines).
  static size_t capture_bpp();
  static uint8_t pixel_bytes() { return pixel_bytes_; }
  static display::ColorBitness pixel_bitness() {
    return pixel_bytes_ == 3   ? display::ColorBitness::COLOR_BITNESS_888
           : pixel_bytes_ == 2 ? display::ColorBitness::COLOR_BITNESS_565
                               : LV_BITNESS;
  }
  size_t capture_bytes() const;
  /// LVGL thread, not paused: the picture shown (the display's frame buffer flipped in last) into dst
  /// (capture_bytes(), cache-line aligned), turned back into the LVGL screen's orientation. False when
  /// LVGL does not draw into the display's frame buffers itself.
  bool copy_shown(uint8_t *dst);
#endif
#if defined(USE_ESP32_VARIANT_ESP32P4)
  /// A camera's picture straight into the display's frame buffers (scanout with the PPA only), not drawn by LVGL:
  /// each frame copied 1:1 in the panel's own orientation (the camera mounted to match; never scaled or turned:
  /// only a YUV frame is converted) into the marker object's rectangle, centred and cut to it, then presented. Only while LVGL runs, the marker shows and nothing of the top layer lies over it. Main loop.
  /// False: no scanout or no PPA.
  bool scanout_layer_start(lv_obj_t *marker);
  /// The layer ends: a pending frame is dropped (its done() called), the marker drawn by LVGL again.
  void scanout_layer_stop();
  lv_obj_t *scanout_layer_marker() const { return this->cam_marker_; }
  /// A frame: a pic_w x pic_h picture (colour mode cm, a ppa_srm_color_mode_t), its top-left w x h block shown.
  /// done() once the frame is not read any more (drawn, dropped, or replaced by a newer one). False: not taken (no
  /// layer, LVGL paused, the marker not shown or covered), done() is not called.
  bool scanout_layer_frame(const void *data, uint16_t pic_w, uint16_t pic_h, uint16_t w, uint16_t h,
                          ppa_srm_color_mode_t cm, std::function<void()> &&done, bool turned = true);
  /// The pending frame dropped now (its done() called): its buffer goes away.
  void scanout_layer_drop();
  bool scanout_layer_running() const { return this->cam_marker_ != nullptr; }
  bool scanout_layer_possible() const {
    return this->scanout_[0] != nullptr && this->scanout_ppa_ && this->ppa_client_ != nullptr;
  }
  struct VideoCanvasTarget {
    uint8_t *rows;
    uint16_t width;
    uint16_t height;
    uint8_t bpp;
    uint8_t index;
    uint32_t layout;
  };
  bool video_canvas_start(lv_obj_t *marker);
  void video_canvas_stop();
  bool video_canvas_running() const { return this->vc_marker_ != nullptr; }
  bool video_canvas_begin(VideoCanvasTarget *target, uint32_t wait_ms);
  void video_canvas_end(bool ok);
  void video_canvas_close();
#endif

 protected:
  void set_resolution_() const;
  // Determine the current orientation from the effective resolution and fire the
  // landscape/portrait trigger if it has changed since the last check.
  void update_orientation_();
  void draw_end_();
  // Not checking for non-null callback since the
  // LVGL callback that calls it is not set in that case
  void draw_start_() const { this->draw_start_callback_(); }
  // Returns true if update_when_display_idle is enabled and at least one underlying display
  // component is currently busy (e.g. mid-refresh).
  bool displays_busy_() const;

  void write_random_();
  void draw_buffer_(const lv_area_t *area, lv_color_data *ptr);
#ifdef USE_ESP32_VARIANT_ESP32P4
  bool ppa_rotate_(const lv_color_data *src, lv_color_data *dst, uint16_t width, uint16_t height,
                   uint32_t height_rounded);
#endif
#ifdef USE_ESP32
  // A display scanning out of two frame buffers: LVGL draws into the one not shown and flips it in
  // once a refresh is complete, so a frame is never seen half drawn.
  bool setup_scanout_();
  bool scanout_clip_(const lv_area_t *area, lv_area_t *clipped) const;
  void scanout_rect_(const lv_area_t *area, int32_t &x, int32_t &y, int32_t &w, int32_t &h) const;
  void draw_scanout_(const lv_area_t *area, const uint8_t *src, uint8_t *fb, const lv_area_t *part = nullptr);
  void sync_scanout_(const lv_area_t *area);
  void copy_front_(const lv_area_t *clip);
  void present_scanout_();
  void wait_scanout_flip_();
  static void scanout_sync_cb(lv_display_t *disp, const lv_area_t *area);
#ifdef USE_ESP32_VARIANT_ESP32P4
  bool ppa_blit_(const uint8_t *src, uint16_t src_w, uint16_t src_h, uint16_t sx, uint16_t sy, uint16_t w, uint16_t h,
                 uint8_t *dst, uint16_t dx, uint16_t dy, ppa_srm_rotation_angle_t angle);
  /// The same into a picture of dst_w x dst_h (dst_size bytes).
  bool ppa_blit_to_(const uint8_t *src, uint16_t src_w, uint16_t src_h, uint16_t sx, uint16_t sy, uint16_t w,
                    uint16_t h, uint8_t *dst, uint16_t dst_w, uint16_t dst_h, size_t dst_size, uint16_t dx, uint16_t dy,
                    ppa_srm_rotation_angle_t angle);
#endif
#endif
  void flush_cb_(lv_display_t *disp_drv, const lv_area_t *area, uint8_t *color_p);

  std::vector<display::Display *> displays_{};
  size_t buffer_frac_{1};
  bool full_refresh_{};
  bool resume_on_input_{};
  bool update_when_display_idle_{};

  uint8_t *draw_buf_{};
  lv_display_t *disp_{};
  // The display's own periodic refresh timer, effectively paused while the display is busy (see
  // displays_busy_()) so LVGL neither renders nor flushes to it, without losing track of
  // invalidated areas. Other timers (indev reading, animations, ...) keep running as normal.
  lv_timer_t *refr_timer_{};
  // Tracks whether refr_timer_ is currently paused, so loop() can detect the busy -> idle edge
  // and kick off an immediate refresh instead of waiting for the timer's next natural period.
  bool refr_timer_paused_{};
  uint32_t refr_timer_period_{16};
  uint16_t width_{};
  uint16_t height_{};
  bool paused_{};
#ifdef USE_LVGL_HID
  std::vector<LVHIDKeypadListener *> hid_keypads_{};
  std::vector<std::pair<hid::HIDInput *, LVHIDKeypadListener *>> followed_inputs_{};
  std::vector<std::pair<hid::HIDInput *, LVHIDTouchListener *>> followed_touches_{};
  PausedInput *paused_input_{nullptr};
  std::atomic<KeyTap *> key_tap_{nullptr};
  LVHIDPointerListener *key_pointer_{nullptr};
  KeyBindings *key_bindings_{nullptr};
#endif
  std::vector<LvPageType *> pages_{};
  size_t current_page_{0};
  bool show_snow_{};
  bool page_wrap_{true};
  bool big_endian_{};
  std::map<lv_group_t *, lv_obj_t *> focus_marks_{};

  LazyCallbackManager<void()> idle_callbacks_{};
  uint32_t idle_time_{};
  CallbackManager<void()> draw_end_callbacks_{};
  bool draw_end_event_registered_{false};
  void (*pause_callback_)(){};
  void (*resume_callback_)(){};
  CallbackManager<void()> resume_callbacks_{};
  void (*draw_start_callback_)(){};
  void (*draw_end_callback_)(){};
  void (*landscape_callback_)(){};
  void (*portrait_callback_)(){};
  Orientation orientation_{Orientation::UNKNOWN};
  void *rotate_buf_{};
  static uint8_t pixel_bytes_;
  display::DisplayRotation rotation_{display::DISPLAY_ROTATION_0_DEGREES};
  RotationType rotation_type_;
#ifdef USE_ESP32_VARIANT_ESP32P4
  ppa_client_handle_t ppa_client_{};
  bool scanout_ppa_{};
#endif
#ifdef USE_ESP32
  uint8_t *scanout_[2]{};
  size_t scanout_stride_{};
  uint8_t scanout_back_{1};
  bool scanout_wait_{};
  uint32_t scanout_presented_{};
  FrameCapture *frame_capture_{nullptr};
  void capture_area_(const lv_area_t *area, const uint8_t *src);
#endif
#if defined(USE_ESP32_VARIANT_ESP32P4)
  bool top_layer_over_(const lv_area_t *box) const;
  bool cam_layer_shown_() const;
  void cam_layer_service_();
  void cam_layer_draw_();
  void cam_layer_reset_();
  void cam_layer_restore_();
  void panel_to_area_(int32_t x, int32_t y, int32_t w, int32_t h, lv_area_t *area) const;
  struct CamFrame {
    const void *data;
    uint16_t pic_w, pic_h, w, h;
    ppa_srm_color_mode_t cm;
    bool turned;
  };
  void cam_pending_drop_();
  bool cam_draw_finish_(bool wait, bool present);
  static bool cam_drawn_cb_(ppa_client_handle_t client, ppa_event_data_t *event, void *arg);
  ppa_client_handle_t cam_ppa_{};
  std::function<void()> cam_draw_done_{};
  lv_area_t cam_draw_pic_{0, 0, -1, -1};
  std::atomic<bool> cam_drawn_{false};
  bool cam_drawing_{false};
  bool cam_ui_turn_{false};
  lv_obj_t *cam_marker_{nullptr};
  CamFrame cam_frame_{};
  std::function<void()> cam_done_{};
  bool cam_pending_{false};
  bool cam_shown_{false};
  uint32_t cam_seq_[2]{};  // the picture each frame buffer holds, 0: none
  uint32_t cam_latest_{0};
  lv_area_t cam_box_{};  // the marker's area at the last frame (LVGL coordinates)
  lv_area_t cam_pic_{0, 0, -1, -1};  // the newest picture's area, empty: none
  uint32_t cam_frames_{0};      // pictures presented since cam_rate_since_ (the log's rate line)
  uint32_t cam_rate_since_{0};
  enum VideoCanvasState : uint8_t { VC_IDLE, VC_WANT, VC_GRANTED, VC_REFUSED, VC_DONE, VC_DONE_NEXT };
  bool vc_shown_now_(lv_area_t *rows, lv_area_t *over) const;
  void vc_overlay_set_(const lv_area_t *over);
  void vc_overlay_draw_(const lv_area_t *area, const uint8_t *src);
  void vc_overlay_apply_();
  void vc_service_();
  void vc_drop_();
  uint8_t vc_outside_(const lv_area_t *area, lv_area_t *parts) const;
  lv_obj_t *vc_marker_{nullptr};
  lv_area_t vc_rows_{0, 0, -1, -1};
  lv_area_t vc_over_{0, 0, -1, -1};
  uint8_t *vc_over_buf_{nullptr};
  int32_t vc_over_y_{0};
  int32_t vc_over_h_{0};
  bool vc_over_ready_{false};
  VideoCanvasTarget vc_target_{};
  TaskHandle_t vc_waiter_{nullptr};
  uint32_t vc_layout_{0};
  std::atomic<uint8_t> vc_state_{VC_IDLE};
  std::atomic<bool> vc_shown_{false};
  std::atomic<bool> vc_fed_{false};
  std::atomic<bool> vc_close_{false};
  std::atomic<bool> vc_ok_{false};
  bool vc_ui_back_{false};
  bool vc_resync_{false};
#endif
};

/// Tracks the idle state of one on_idle automation.
class IdleDetector {
 public:
  /// Whether the display of `parent` has just become idle for longer than `timeout` ms.
  bool check(LvglComponent *parent, uint32_t timeout);

 protected:
  bool is_idle_{};
};

#ifdef USE_LVGL_TOUCHSCREEN
class LVTouchListener final : public touchscreen::TouchListener, public Parented<LvglComponent> {
 public:
  LVTouchListener(uint16_t long_press_time, uint16_t long_press_repeat_time, LvglComponent *parent);
  void update(const touchscreen::TouchPoints_t &tpoints) override;
  void release() override;
  lv_indev_t *get_drv() { return this->drv_; }

 protected:
  lv_indev_t *drv_{};
  touchscreen::TouchPoint touch_point_{};
  bool touch_pressed_{};
  bool began_paused_{false};
};
#endif  // USE_LVGL_TOUCHSCREEN

#ifdef USE_LVGL_METER

class IndicatorLine : public LvCompound {
 public:
  IndicatorLine() = default;

  void set_obj(lv_obj_t *lv_obj) override;

  void set_value(int value);

 private:
  void update_length_();

  int16_t angle_{};
  lv_point_precise_t points_[2]{};
};
#endif

#ifdef USE_LVGL_KEY_LISTENER
class LVEncoderListener final : public Parented<LvglComponent> {
 public:
  LVEncoderListener(lv_indev_type_t type, uint16_t long_press_time, uint16_t long_press_repeat_time);

#ifdef USE_BINARY_SENSOR
  void add_button(binary_sensor::BinarySensor *button, lv_key_t key) {
    button->add_on_state_callback([this, key](bool state) { this->event(key, state); });
  }
#endif

#ifdef USE_LVGL_ROTARY_ENCODER
  void set_sensor(rotary_encoder::RotaryEncoderSensor *sensor) {
    sensor->register_listener([this](int32_t count) { this->set_count(count); });
  }
#endif  // USE_LVGL_ROTARY_ENCODER

  void event(int key, bool pressed) {
    if (!this->parent_->is_paused()) {
      this->pressed_ = pressed;
      this->key_ = key;
    } else if (!pressed) {
      // maybe wakeup on release if paused
      this->parent_->maybe_wakeup();
    }
  }

  void set_count(int32_t count) {
    if (!this->parent_->is_paused()) {
      this->count_ = count;
    } else {
      this->parent_->maybe_wakeup();
    }
  }

  lv_indev_t *get_drv() { return this->drv_; }

 protected:
  lv_indev_t *drv_{};
  bool pressed_{};
  int32_t count_{};
  int32_t last_count_{};
  int key_{};
};
#endif  //  USE_LVGL_KEY_LISTENER

#ifdef USE_LVGL_HID
// A HID keyboard or remote as an LVGL keypad. Its keys do what the key bindings say: the arrows
// move the focus to the nearest widget that way (or work the focused widget that uses them), Enter
// presses, Back is Escape, and an action of the configuration runs its automation. Typed text goes
// to a focused text area. Key changes are queued, so a press and release between two reads are kept.
class LVHIDKeypadListener final : public Parented<LvglComponent> {
 public:
  /// input nullptr: keys and text come only by push_action() / push_text() (remote input).
  LVHIDKeypadListener(hid::HIDInput *input, KeyBindings *bindings, uint16_t long_press_time,
                      uint16_t long_press_repeat_time);
  lv_indev_t *get_drv() { return this->drv_; }
  /// A key_bindings action (its index) as if one of its keys was pressed and let go; false when the queue is full.
  bool push_action(int action);
  /// Characters for a focused text area (UTF-8); Enter and Tab are left out, as typed.
  void push_text(const std::string &text);
  /// While the display is paused (main loop): keys and characters go to the paused input, if any; the
  /// keys run their actions' own automations (navigation only when not taken), and keys let go are let go.
  void run_paused();

 protected:
  enum EventKind : uint8_t { KEY_PRESS, KEY_RELEASE, TEXT, ACTION };
  struct Event {
    uint32_t code;         // page << 16 | usage, or a character
    uint32_t layout_char;  // a key's: hid::HIDInput::layout_char()
    uint8_t mods;
    EventKind kind;
    bool level3;
    uint32_t source;
  };
  struct Held {
    uint32_t code;
    uint32_t lv_key;
  };
  static constexpr uint8_t QUEUE_SIZE = 32;
  static constexpr uint8_t HELD_SIZE = 4;

  /// False when the queue is full (or the text has no place while paused).
  bool push_(uint32_t code, uint8_t mods, EventKind kind, uint32_t layout_char = 0, bool level3 = false,
             uint32_t source = 0);
  void read_(lv_indev_data_t *data);
  /// The LVGL key a key press becomes, 0 when it is done here (or nothing).
  uint32_t press_(uint16_t page, uint16_t usage, uint8_t mods);
  /// The keys held, for combos (KeyBindings::resolve_combo()).
  void track_(uint32_t code, bool pressed);
  uint32_t builtin_(int action, lv_obj_t *focused);
  lv_obj_t *focused_() const;
  /// A full-screen widget shown on the top layer (a popup's backdrop): only its widgets are reached.
  lv_obj_t *modal_() const;
  bool reachable_(lv_obj_t *obj, lv_obj_t *modal) const;
  /// To the nearest reachable widget that way (LV_KEY_UP..LEFT), or the first one when from is null.
  void move_focus_(uint32_t direction, lv_obj_t *from, lv_obj_t *modal);
  /// To the next or previous reachable widget in the group's order.
  void step_focus_(bool forward, lv_obj_t *from, lv_obj_t *modal);
  /// Scrolls the list around the focused widget by a page and focuses what is then in its place.
  void scroll_page_(bool down, lv_obj_t *from, lv_obj_t *modal);
  enum PadRole : uint8_t {
    PAD_ROLE_NONE,
    PAD_ROLE_ENTER,
    PAD_ROLE_BACK,
    PAD_ROLE_HOME,
    PAD_ROLE_PREV,
    PAD_ROLE_NEXT,
    PAD_ROLE_VOLUME_DOWN,
    PAD_ROLE_VOLUME_UP,
    PAD_ROLE_SWITCH,
  };
  static constexpr int PAD_SWITCH_ACTION = -2;
  void pad_place_(uint32_t mask);
  int pad_action_(uint16_t usage);
  void repeat_start_(uint32_t code, int action);
  void repeat_run_();

  KeyBindings *bindings_;
  uint16_t long_press_time_{0};
  uint16_t repeat_time_{0};
  uint32_t repeat_code_{0};
  int repeat_action_{-1};
  uint32_t repeat_at_{0};
  hid::HIDInput *input_{nullptr};
  uint32_t pad_mask_{0};
  uint8_t pad_roles_[hid::PAD_BUTTON_COUNT]{};
  bool pad_volume_{false};
  Event queue_[QUEUE_SIZE]{};
  std::atomic<uint8_t> head_{0};  // read by read_()
  std::atomic<uint8_t> tail_{0};  // written by push_()
  Held held_[HELD_SIZE]{};
  static constexpr uint8_t DOWN_SIZE = 8;
  uint32_t down_[DOWN_SIZE]{};
  uint8_t down_count_{0};
  uint8_t pointer_keys_{0};
  uint32_t key_{0};
  bool pressed_{false};
  bool release_next_{false};
  lv_indev_t *drv_{};
};

class LVHIDTouchListener final : public Parented<LvglComponent> {
 public:
  LVHIDTouchListener(hid::HIDInput *input, uint16_t long_press_time, uint16_t long_press_repeat_time,
                     LvglComponent *parent);
  lv_indev_t *get_drv() { return this->drv_; }

 protected:
  lv_indev_t *drv_{};
  uint16_t x_{0};
  uint16_t y_{0};
  bool pressed_{false};
  bool began_paused_{false};
};

// A HID mouse as an LVGL pointer with a cursor: motion moves it, the left button presses,
// the wheel scrolls whatever is under it.
class LVHIDPointerListener final : public Parented<LvglComponent> {
 public:
  LVHIDPointerListener(hid::HIDInput *input, uint16_t long_press_time, uint16_t long_press_repeat_time,
                       LvglComponent *parent);
#ifdef USE_LVGL_IMAGE
  void set_cursor_image(const void *src);
#endif
  void set_default_cursor();
  // The cursor hides after this long without motion (0: never) and shows again with the next.
  void set_hide_after(uint32_t ms);
  /// Motion times this (1: as the device reports it).
  void set_speed(float speed) { this->speed_ = speed; }
  /// Fast moves go further: a report's motion is multiplied more the larger it is (up to 3 times).
  void set_acceleration(bool on) { this->acceleration_ = on; }
  /// A wheel step scrolls this many lines (WHEEL_LINE each).
  void set_wheel_lines(uint8_t lines) { this->wheel_lines_ = lines; }
  void set_reverse_wheel(bool reverse) { this->reverse_wheel_ = reverse; }
  /// The built-in cursor's look (not a configured cursor image): style 0 dot, 1 ring, 2 arrow;
  /// size 0 small, 1 medium, 2 large. Drawn by LVGL itself: no image, no buffer.
  void set_cursor_look(uint8_t style, uint8_t size);
  /// Left-handed: the right button presses, the left one is the second button.
  void set_left_handed(bool on) { this->left_handed_ = on; }
  /// How long a press is held before it is a long press.
  void set_long_press_time(uint16_t ms) { lv_indev_set_long_press_time(this->drv_, ms); }
  /// The other buttons, pressed (true) and let go: 2 the second of left / right, 3 the middle one,
  /// 4 and 5 the side buttons. Called where the HID input reports (main loop).
  template<typename F> void add_on_button_callback(F &&cb) { this->button_cb_.add(std::forward<F>(cb)); }
  /// A long press on what is under the pointer (the clickable object or its clickable parent).
  void long_press_here();
  /// Key mode (remote controls): the keypads' direction keys move the pointer, Enter clicks.
  void set_key_mode(bool on);
  bool is_key_mode() const { return this->key_mode_; }
  /// Key mode: a step is this many pixels, every read while held.
  void set_key_step(uint8_t pixels) { this->key_step_ = pixels; }
  /// Key mode: held this long, the steps get faster, up to this many times after 2 s held.
  void set_key_hold(uint32_t after_ms, uint8_t most) {
    this->key_after_ms_ = after_ms;
    this->key_most_ = most;
  }
  /// A gamepad's touchpad as this pointer, while on; not while the capture widget shows (a page
  /// testing the gamepad). One finger moves it (a touchpad width: the display's width, times the
  /// speed, with the acceleration), a tap or the touchpad's button clicks, two fingers scroll (by the
  /// reverse wheel setting). Its fingers come as controls of this input and of those added here.
  void set_pad_touch(bool on) { this->pad_touch_ = on; }
  bool is_pad_touch() const { return this->pad_touch_; }
  void add_pad_touch_input(hid::HIDInput *input);
  /// Another input moving this pointer (a USB mouse next to the Bluetooth ones): its motion,
  /// buttons and wheel, and its touchpad as add_pad_touch_input().
  void add_input(hid::HIDInput *input);
  void set_pad_touch_capture(lv_obj_t *widget) { this->pad_capture_ = widget; }
  /// From a keypad (LVGL thread): its key code pressed as a direction (LV_KEY_UP..LEFT) or
  /// LV_KEY_ENTER, or a key let go (any code; those not held are passed over).
  void key_press(uint32_t code, uint32_t key);
  void key_release(uint32_t code);
  lv_indev_t *get_drv() { return this->drv_; }

  static constexpr int32_t WHEEL_LINE = 40;

 protected:
  void move_(int16_t dx, int16_t dy, int16_t wheel, int16_t pan, uint8_t buttons);
  void call_buttons_(uint8_t buttons, uint8_t changed);
  void set_cursor_(lv_obj_t *cursor);

  void key_read_();
  /// A control of a pad touch input (main loop): its fingers' motion gathered for the next read.
  void pad_control_(uint16_t page, uint16_t usage, int32_t value);
  /// A key of a pad touch input (main loop): the touchpad's button.
  void pad_key_(uint16_t page, uint16_t usage, bool down);
  /// LVGL thread, each read: the gathered motion moves the pointer or scrolls; true while it clicks.
  bool pad_read_();
  void pad_reset_();

  // A tap: down this short, moved this little (across the touchpad, 0..65535), one finger.
  static constexpr uint32_t PAD_TAP_MS = 200;
  static constexpr int32_t PAD_TAP_MOVE = 1300;
  struct PadFinger {
    int32_t x, y;
    bool down, has_x, has_y;
  };
  PadFinger pad_fingers_[2]{};
  int32_t pad_dx_{0};  // gathered since the last read, 0..65535 across the touchpad
  int32_t pad_dy_{0};
  int32_t pad_sx_{0};  // two fingers: to scroll
  int32_t pad_sy_{0};
  int32_t pad_moved_{0};  // this touch, for the tap
  uint32_t pad_since_{0};
  uint8_t pad_most_{0};  // most fingers down at once this touch
  float pad_rest_x_{0.0f};
  float pad_rest_y_{0.0f};
  lv_obj_t *pad_capture_{nullptr};
  bool pad_touch_{false};
  bool pad_button_{false};
  bool pad_no_tap_{false};  // the button was pressed this touch
  bool pad_tap_{false};
  bool pad_tap_shown_{false};

  static constexpr uint8_t KEYS_HELD = 4;
  struct KeyHeld {
    uint32_t code;
    uint32_t key;
  };
  KeyHeld keys_[KEYS_HELD]{};
  uint32_t key_since_{0};
  uint32_t key_after_ms_{400};
  uint8_t key_step_{6};
  uint8_t key_most_{8};
  bool key_mode_{false};
  bool key_pressed_{false};
  float speed_{1.0f};
  float rest_x_{0.0f};  // motion below a pixel, carried to the next report
  float rest_y_{0.0f};
  bool acceleration_{false};
  bool reverse_wheel_{false};
  uint8_t wheel_lines_{1};
  int32_t x_{0};
  int32_t y_{0};
  bool pressed_{false};
  // A press LVGL has not read yet: a quick click's press and release can come between two reads
  // (USB HID reports arrive together in one loop pass), so the press is held for one read.
  bool press_unread_{false};
  bool left_handed_{false};
  bool own_cursor_{false};  // the built-in cursor (set_cursor_look() may change it)
  bool look_pending_{false};  // changed while LVGL was paused: made at the next motion
  uint8_t look_style_{0};
  uint8_t look_size_{1};
  void apply_look_();
  uint8_t last_buttons_{0};
  CallbackManager<void(uint8_t, bool)> button_cb_{};
  lv_indev_t *drv_{};
  lv_obj_t *cursor_{};
  uint32_t hide_after_{0};
  uint32_t last_motion_{0};
};

#ifdef USE_LVGL_REMOTE_INPUT
/// Input from outside (the API), for testing and debugging: a pointer at LVGL screen coordinates (tap, press, move,
/// release, swipe) as a touch gives it, and keys (key_bindings actions by name) and text as a keyboard gives them.
/// Main loop only. While LVGL is paused only keys are taken: their action fires at once.
class LVRemoteInput final : public Parented<LvglComponent> {
 public:
  /// The object in PSRAM, its indevs created; nullptr without PSRAM.
  static LVRemoteInput *create(KeyBindings *bindings, uint16_t long_press_time, uint16_t long_press_repeat_time,
                               LvglComponent *parent, lv_group_t *group);
  /// tap / press / move (x, y), release, swipe (x, y to x2, y2 in ms), key (text: an action's name), text (text).
  /// nullptr when taken, else why not.
  const char *run(const std::string &command, int32_t x, int32_t y, int32_t x2, int32_t y2, int32_t ms,
                  const std::string &text);
  /// The widget with the key focus, or nullptr.
  lv_obj_t *focused();
  /// A short name of the widget's type ("button", "textarea", ... "obj").
  static const char *type_name(lv_obj_t *obj);
  /// The text of a label, a text area, or of the widget's first label child; "" for none.
  static const char *text_of(lv_obj_t *obj);

 protected:
  LVRemoteInput(KeyBindings *bindings, uint16_t long_press_time, uint16_t long_press_repeat_time,
                LvglComponent *parent);
  enum StepKind : uint8_t { STEP_TAP, STEP_PRESS, STEP_MOVE, STEP_RELEASE, STEP_SWIPE };
  struct Step {
    int16_t x, y, x2, y2;
    uint16_t ms;
    StepKind kind;
  };
  static constexpr uint8_t STEPS = 8;
  bool push_(const Step &step);
  void read_(lv_indev_data_t *data);

  LVHIDKeypadListener keypad_;
  KeyBindings *bindings_;
  Step steps_[STEPS]{};
  Step current_{};
  uint32_t started_{0};
  lv_indev_t *drv_{};
  int16_t x_{0};
  int16_t y_{0};
  uint8_t head_{0};
  uint8_t count_{0};
  bool running_{false};
  // The step's first read is done (a tap's or a swipe's press).
  bool begun_{false};
  bool pressed_{false};
};
#endif  // USE_LVGL_REMOTE_INPUT
#endif  // USE_LVGL_HID

#ifdef USE_LVGL_LINE
class LvLineType : public LvCompound {
 public:
  void set_points(FixedVector<lv_point_precise_t> points) {
    this->points_ = std::move(points);
    lv_line_set_points(this->obj, this->points_.begin(), this->points_.size());
  }

 protected:
  FixedVector<lv_point_precise_t> points_{};
};
#endif
#ifdef USE_LVGL_TABLE
// Unlike most size properties, lv_table_set_column_width() only accepts a literal pixel
// count, so percentage column widths must be recomputed by hand whenever the table's own
// content width changes.
class LvTableType : public LvCompound {
 public:
  struct ColumnPct {
    uint32_t col;
    uint8_t pct;
  };

  void set_obj(lv_obj_t *lv_obj) override;
  void set_column_pct_storage(std::span<ColumnPct> storage) { this->column_pct_.init(storage); }
  void add_column_width_pct(uint32_t col, uint8_t pct);

 protected:
  void update_column_widths_();

  StaticFixedVector<ColumnPct> column_pct_;
};
#endif  // USE_LVGL_TABLE
#if defined(USE_LVGL_DROPDOWN) || defined(LV_USE_ROLLER)
class LvSelectable : public LvCompound {
 public:
  virtual size_t get_selected_index() = 0;
  virtual void set_selected_index(size_t index, lv_anim_enable_t anim) = 0;
  void set_selected_text(const std::string &text, lv_anim_enable_t anim);
  std::string get_selected_text();
  const FixedVector<const char *> &get_options() { return this->options_; }
  void set_options(FixedVector<const char *> options);

 protected:
  virtual void set_option_string(const char *options) = 0;
  FixedVector<const char *> options_{};
};

#ifdef USE_LVGL_DROPDOWN
class LvDropdownType : public LvSelectable {
 public:
  size_t get_selected_index() override { return lv_dropdown_get_selected(this->obj); }
  void set_selected_index(size_t index, lv_anim_enable_t anim) override { lv_dropdown_set_selected(this->obj, index); }

 protected:
  void set_option_string(const char *options) override { lv_dropdown_set_options(this->obj, options); }
};
#endif  // USE_LVGL_DROPDOWN

#ifdef USE_LVGL_ROLLER
class LvRollerType : public LvSelectable {
 public:
  size_t get_selected_index() override { return lv_roller_get_selected(this->obj); }
  void set_selected_index(size_t index, lv_anim_enable_t anim) override {
    lv_roller_set_selected(this->obj, index, anim);
  }
  void set_mode(lv_roller_mode_t mode) { this->mode_ = mode; }

 protected:
  void set_option_string(const char *options) override { lv_roller_set_options(this->obj, options, this->mode_); }
  lv_roller_mode_t mode_{LV_ROLLER_MODE_NORMAL};
};
#endif
#endif  // defined(USE_LVGL_DROPDOWN) || defined(LV_USE_ROLLER)

#ifdef USE_LVGL_BUTTONMATRIX
class LvButtonMatrixType : public key_provider::KeyProvider, public LvCompound {
 public:
  void set_obj(lv_obj_t *lv_obj) override;
  uint16_t get_selected() { return lv_buttonmatrix_get_selected_button(this->obj); }
  void set_key(size_t idx, uint8_t key) { this->key_map_[idx] = key; }

 protected:
  std::map<size_t, uint8_t> key_map_{};
};
#endif  // USE_LVGL_BUTTONMATRIX

#ifdef USE_LVGL_KEYBOARD
class LvKeyboardType : public key_provider::KeyProvider, public LvCompound {
 public:
  void set_obj(lv_obj_t *lv_obj) override;
};
#endif  // USE_LVGL_KEYBOARD

inline void label_set_text_or(lv_obj_t *label, const std::string &text, const char *prefix, const char *empty,
                              const char *suffix = "") {
  if (label == nullptr)
    return;
  if (text.empty()) {
    lv_label_set_text(label, empty != nullptr ? empty : "");
    return;
  }
  const bool no_prefix = prefix == nullptr || *prefix == '\0';
  const bool no_suffix = suffix == nullptr || *suffix == '\0';
  if (no_prefix && no_suffix) {
    lv_label_set_text(label, text.c_str());
    return;
  }
  lv_label_set_text_fmt(label, "%s%s%s", no_prefix ? "" : prefix, text.c_str(), no_suffix ? "" : suffix);
}

#ifdef USE_LVGL_SETTINGS_PAGE
struct SettingsFn {
  using PageFn = bool (*)(int, int, lv_obj_t *, uint32_t *);
  PageFn fn{nullptr};
  int slot{-1};

  template<typename F> SettingsFn &operator=(F f) {
    this->fn = static_cast<PageFn>(f);
    this->slot = -1;
    return *this;
  }
  bool operator==(std::nullptr_t) const { return this->fn == nullptr && this->slot < 0; }
  bool operator!=(std::nullptr_t) const { return !(*this == nullptr); }
  bool operator()(int mode, int code, lv_obj_t *body, uint32_t *signature) const;
};

class SettingsPageSlot {
 public:
  using PageFn = SettingsFn::PageFn;
  static constexpr int BLOCK = 16;

  struct Entry {
    Trigger<> *fill{nullptr};
    Trigger<> *open{nullptr};
    lv_obj_t *page{nullptr};
    LvglComponent *lvgl{nullptr};
    Condition<> *nav_hidden{nullptr};
    uint32_t revision{0};
#ifdef USE_SWITCH
    switch_::Switch *idle{nullptr};
#endif
    SettingsFn fn{};
    lv_obj_t *nav{nullptr};
    const char *title{nullptr};
    int group{0};
    const char *idle_title{nullptr};
    bool numbered{false};
    std::string owner;
    lv_obj_t *core_nav{nullptr};
  };

  static Entry *find(int slot, bool create);
  static Entry &entry(int slot);
  static int count();
  static int acquire(lv_obj_t *page);
  static bool reserve(int slot);
  static void release(Entry &e);

  static int slot_of(lv_obj_t *page) {
    if (page == nullptr)
      return -1;
    const int n = count();
    for (int slot = 0; slot < n; slot++) {
      Entry *e = find(slot, false);
      if (e != nullptr && e->page == page)
        return slot;
    }
    return -1;
  }

  static Trigger<> *&fill(int slot) { return entry(slot).fill; }

  static void changed(int slot);

  static bool call(int slot, int mode, int code, lv_obj_t *body, uint32_t *signature) {
    Entry *found = find(slot, false);
    if (found == nullptr)
      return false;
    Entry &e = *found;
    if (mode == 0) {
      if (signature != nullptr)
        *signature = *signature * 31 + e.revision;
      return false;
    }
    if (mode == 1) {
      if (e.fill != nullptr)
        e.fill->trigger();
      return false;
    }
    if (mode == 9) {
      if (e.open != nullptr)
        e.open->trigger();
      return false;
    }
    if (mode == 10)
      return e.nav_hidden != nullptr && e.nav_hidden->check();
#ifdef USE_SWITCH
    if (mode == 20)
      return e.idle != nullptr && e.idle->state;
    if (mode == 21 && e.idle != nullptr) {
      if (code != 0)
        e.idle->turn_on();
      else
        e.idle->turn_off();
    }
#endif
    return false;
  }
};

inline bool SettingsFn::operator()(int mode, int code, lv_obj_t *body, uint32_t *signature) const {
  if (this->slot >= 0)
    return SettingsPageSlot::call(this->slot, mode, code, body, signature);
  return this->fn != nullptr && this->fn(mode, code, body, signature);
}

template<typename T, T SettingsPageSlot::Entry::*M> class SettingsColumn {
 public:
  T &operator[](int slot) { return SettingsPageSlot::entry(slot).*M; }
};
using SettingsFnColumn = SettingsColumn<SettingsFn, &SettingsPageSlot::Entry::fn>;
using SettingsNavColumn = SettingsColumn<lv_obj_t *, &SettingsPageSlot::Entry::nav>;
using SettingsTitleColumn = SettingsColumn<const char *, &SettingsPageSlot::Entry::title>;
using SettingsGroupColumn = SettingsColumn<int, &SettingsPageSlot::Entry::group>;
using SettingsPageColumn = SettingsColumn<lv_obj_t *, &SettingsPageSlot::Entry::page>;
using SettingsIdleTitleColumn = SettingsColumn<const char *, &SettingsPageSlot::Entry::idle_title>;
using SettingsOwnerColumn = SettingsColumn<std::string, &SettingsPageSlot::Entry::owner>;
using SettingsCoreNavColumn = SettingsColumn<lv_obj_t *, &SettingsPageSlot::Entry::core_nav>;

template<typename... Ts> class SettingsPageAttachAction : public Action<Ts...>, public Parented<LvglComponent> {
 public:
  explicit SettingsPageAttachAction(int slot) : slot_(slot) {}
  void set_widgets(lv_obj_t *page, lv_obj_t *beside, lv_obj_t *nav) {
    this->page_ = page;
    this->beside_ = beside;
    this->nav_ = nav;
  }
  void set_entry(const char *title, int group) {
    this->title_ = title;
    this->group_ = group;
  }
  Trigger<> *get_fill_trigger() { return &this->fill_; }
  Trigger<> *get_open_trigger() { return &this->open_; }
  void set_nav_hidden(Condition<> *condition) { this->nav_hidden_ = condition; }
#ifdef USE_SWITCH
  void set_idle(const char *title, switch_::Switch *sw) {
    this->idle_title_ = title;
    this->idle_switch_ = sw;
  }
#endif

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr || this->page_ == nullptr || this->beside_ == nullptr)
      return;
    lv_obj_t *holder = lv_obj_get_parent(this->beside_);
    if (holder == nullptr)
      return;
    if (this->slot_ >= 0 && !SettingsPageSlot::reserve(this->slot_))
      return;
    const int slot = this->slot_ >= 0 ? this->slot_ : SettingsPageSlot::acquire(this->page_);
    SettingsPageSlot::Entry *found = SettingsPageSlot::find(slot, true);
    if (found == nullptr)
      return;
    lv_obj_set_parent(this->page_, holder);
    lv_obj_set_flex_grow(this->page_, 1);
    SettingsPageSlot::Entry &e = *found;
    e.fill = &this->fill_;
    e.open = &this->open_;
    e.page = this->page_;
    e.lvgl = this->parent_;
    e.nav_hidden = this->nav_hidden_;
#ifdef USE_SWITCH
    e.idle = this->idle_switch_;
    e.idle_title = this->idle_switch_ != nullptr ? this->idle_title_ : nullptr;
#endif
    e.nav = this->nav_;
    e.title = this->title_;
    e.group = this->group_;
    e.fn.fn = nullptr;
    e.fn.slot = slot;
  }

 protected:
  int slot_;
  lv_obj_t *page_{nullptr};
  lv_obj_t *beside_{nullptr};
  lv_obj_t *nav_{nullptr};
  const char *title_{""};
  int group_{0};
  Trigger<> fill_;
  Trigger<> open_;
  Condition<> *nav_hidden_{nullptr};
#ifdef USE_SWITCH
  const char *idle_title_{nullptr};
  switch_::Switch *idle_switch_{nullptr};
#endif
};

#ifdef USE_LVGL_KEYBOARD
class KeyboardLift {
 public:
  static constexpr size_t MAX_BACKDROPS = 16;

  static void set(lv_obj_t *kb, bool shown, lv_obj_t *const *backdrops, size_t backdrop_count) {
    State &s = state();
    if (s.page != nullptr) {
      lv_obj_set_style_pad_bottom(s.page, s.page_pad, LV_PART_MAIN);
      s.page = nullptr;
    }
    if (s.card != nullptr) {
      lv_obj_remove_local_style_prop(lv_obj_get_parent(s.card), LV_STYLE_PAD_BOTTOM, LV_PART_MAIN);
      lv_obj_remove_local_style_prop(s.card, LV_STYLE_MAX_HEIGHT, LV_PART_MAIN);
      lv_obj_set_scrollable(s.card, false);
      s.card = nullptr;
    }
    if (kb == nullptr)
      return;
    lv_obj_set_hidden(kb, !shown);
    lv_obj_t *ta = lv_keyboard_get_textarea(kb);
    if (!shown || ta == nullptr)
      return;
    lv_obj_move_foreground(kb);
    lv_obj_update_layout(kb);
    const int32_t lift = lv_obj_get_height(kb);
    const int32_t gap = lvgl_layout::value("gap");
    lv_obj_t *list[MAX_BACKDROPS];
    size_t count = 0;
    for (size_t b = 0; b < backdrop_count && count < MAX_BACKDROPS; b++) {
      if (backdrops[b] != nullptr)
        list[count++] = backdrops[b];
    }
    lv_obj_t *top = lv_layer_top();
    for (uint32_t i = 0; i < lv_obj_get_child_count(top) && count < MAX_BACKDROPS; i++) {
      lv_obj_t *child = lv_obj_get_child(top, i);
      if (lv_obj_get_user_flag(child, 0))
        list[count++] = child;
    }
    for (size_t b = 0; b < count; b++) {
      lv_obj_t *backdrop = list[b];
      if (lv_obj_is_hidden(backdrop))
        continue;
      lv_obj_t *obj = ta;
      while (obj != nullptr && lv_obj_get_parent(obj) != backdrop)
        obj = lv_obj_get_parent(obj);
      if (obj == nullptr)
        continue;
      s.card = obj;
      lv_obj_set_style_pad_bottom(backdrop, lift, LV_PART_MAIN);
      lv_obj_update_layout(backdrop);
      lv_area_t kb_area, card_area;
      lv_obj_get_coords(kb, &kb_area);
      lv_obj_get_coords(s.card, &card_area);
      const int32_t room = kb_area.y1 - gap - card_area.y1;
      if (lv_obj_get_height(s.card) > room) {
        lv_obj_set_style_max_height(s.card, room, LV_PART_MAIN);
        lv_obj_set_scrollable(s.card, true);
        lv_obj_update_layout(s.card);
      }
      lv_obj_scroll_to_view_recursive(ta, LV_ANIM_ON);
      return;
    }
    s.page = lv_screen_active();
    s.page_pad = lv_obj_get_style_pad_bottom(s.page, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s.page, lift + gap, LV_PART_MAIN);
    lv_obj_update_layout(s.page);
    lv_obj_scroll_to_view_recursive(ta, LV_ANIM_ON);
  }

  static void gone_cb(lv_event_t *e) {
    auto *kb = static_cast<lv_obj_t *>(lv_event_get_user_data(e));
    if (kb != nullptr && lv_keyboard_get_textarea(kb) == lv_event_get_current_target_obj(e)) {
      lv_keyboard_set_textarea(kb, nullptr);
      set(kb, false, nullptr, 0);
    }
  }

 protected:
  struct State {
    lv_obj_t *page{nullptr};
    int32_t page_pad{0};
    lv_obj_t *card{nullptr};
  };
  static State &state() {
    static State s{};
    return s;
  }
};

template<typename... Ts> class KeyboardOpenAction : public Action<Ts...>, public Parented<LvglComponent> {
 public:
  void set_widgets(lv_obj_t *kb, lv_obj_t *textarea) {
    this->kb_ = kb;
    this->textarea_ = textarea;
  }
  void set_mode(lv_keyboard_mode_t mode) { this->mode_ = mode; }
  void set_pointer_only(bool pointer_only) { this->pointer_only_ = pointer_only; }
  void add_backdrop(lv_obj_t *backdrop) {
    if (this->backdrop_count_ < KeyboardLift::MAX_BACKDROPS)
      this->backdrops_[this->backdrop_count_++] = backdrop;
  }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr || this->parent_->is_paused() || this->kb_ == nullptr || this->textarea_ == nullptr)
      return;
    if (this->pointer_only_) {
      lv_indev_t *indev = lv_indev_active();
      if (indev == nullptr || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER)
        return;
    }
    lv_keyboard_set_textarea(this->kb_, this->textarea_);
    lv_keyboard_set_mode(this->kb_, this->mode_);
    lv_obj_remove_event_cb_with_user_data(this->textarea_, &KeyboardLift::gone_cb, this->kb_);
    lv_obj_add_event_cb(this->textarea_, &KeyboardLift::gone_cb, LV_EVENT_DELETE, this->kb_);
    KeyboardLift::set(this->kb_, true, this->backdrops_, this->backdrop_count_);
  }

 protected:
  lv_obj_t *kb_{nullptr};
  lv_obj_t *textarea_{nullptr};
  lv_keyboard_mode_t mode_{LV_KEYBOARD_MODE_TEXT_LOWER};
  bool pointer_only_{true};
  lv_obj_t *backdrops_[KeyboardLift::MAX_BACKDROPS]{};
  size_t backdrop_count_{0};
};

template<typename... Ts> class KeyboardCloseAction : public Action<Ts...>, public Parented<LvglComponent> {
 public:
  void set_keyboard(lv_obj_t *kb) { this->kb_ = kb; }
  void set_textarea(lv_obj_t *textarea) { this->textarea_ = textarea; }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr || this->parent_->is_paused() || this->kb_ == nullptr)
      return;
    if (this->textarea_ != nullptr && lv_keyboard_get_textarea(this->kb_) != this->textarea_)
      return;
    lv_keyboard_set_textarea(this->kb_, nullptr);
    KeyboardLift::set(this->kb_, false, nullptr, 0);
  }

 protected:
  lv_obj_t *kb_{nullptr};
  lv_obj_t *textarea_{nullptr};
};
#endif

template<typename... Ts> class WidgetHiddenCondition : public Condition<Ts...>, public Parented<LvglComponent> {
 public:
  void set_widget(lv_obj_t *widget) { this->widget_ = widget; }
  bool check(const Ts &...x) override {
    if (this->widget_ == nullptr || this->parent_ == nullptr || this->parent_->is_paused())
      return true;
    for (lv_obj_t *obj = this->widget_; obj != nullptr; obj = lv_obj_get_parent(obj)) {
      if (lv_obj_is_hidden(obj))
        return true;
    }
    return false;
  }

 protected:
  lv_obj_t *widget_{nullptr};
};

template<typename... Ts> class WidgetPressedCondition : public Condition<Ts...>, public Parented<LvglComponent> {
 public:
  void set_widget(lv_obj_t *widget) { this->widget_ = widget; }
  bool check(const Ts &...x) override {
    if (this->widget_ == nullptr || this->parent_ == nullptr || this->parent_->is_paused())
      return false;
    return lv_obj_has_state(this->widget_, LV_STATE_PRESSED);
  }

 protected:
  lv_obj_t *widget_{nullptr};
};

template<typename... Ts> class WidgetPlaceUnderAction : public Action<Ts...>, public Parented<LvglComponent> {
 public:
  void set_widgets(lv_obj_t *widget, lv_obj_t *anchor) {
    this->widget_ = widget;
    this->anchor_ = anchor;
  }
  TEMPLATABLE_VALUE(int32_t, y)
  TEMPLATABLE_VALUE(int32_t, margin)
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr || this->parent_->is_paused() || this->widget_ == nullptr ||
        this->anchor_ == nullptr)
      return;
    lv_area_t anchor;
    lv_obj_get_coords(this->anchor_, &anchor);
    const int32_t width = lv_obj_get_width(this->widget_);
    const int32_t margin = this->margin_.value(x...);
    const int32_t screen = lv_display_get_horizontal_resolution(lv_obj_get_display(this->widget_));
    int32_t left = (anchor.x1 + anchor.x2) / 2 - width / 2;
    left = std::max<int32_t>(margin, std::min<int32_t>(left, screen - width - margin));
    lv_obj_set_pos(this->widget_, left, this->y_.value(x...));
  }

 protected:
  lv_obj_t *widget_{nullptr};
  lv_obj_t *anchor_{nullptr};
};

class WidgetHosts {
 public:
  static constexpr size_t MAX = 16;
  static constexpr size_t NAME = 32;
  static void host(const char *name, lv_obj_t *box);
  static void unhost(const char *name);
  static void embed(lv_obj_t *part, const char *name);
  static void release(lv_obj_t *part);
};

template<typename... Ts> class WidgetEmbedAction : public Action<Ts...>, public Parented<LvglComponent> {
 public:
  void set_widgets(lv_obj_t *part, lv_obj_t *into) {
    this->part_ = part;
    this->into_ = into;
  }
  void set_host(lv_obj_t *part, const char *host) {
    this->part_ = part;
    this->host_ = host;
  }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr || this->part_ == nullptr)
      return;
    if (this->host_ != nullptr) {
      WidgetHosts::embed(this->part_, this->host_);
      return;
    }
    if (this->into_ != nullptr)
      lv_obj_set_parent(this->part_, this->into_);
  }

 protected:
  lv_obj_t *part_{nullptr};
  lv_obj_t *into_{nullptr};
  const char *host_{nullptr};
};

template<typename... Ts> class WidgetReleaseAction : public Action<Ts...>, public Parented<LvglComponent> {
 public:
  static constexpr size_t MAX_FROM = 8;
  void set_part(lv_obj_t *part) { this->part_ = part; }
  void add_from(lv_obj_t *box) {
    if (box != nullptr && this->from_count_ < MAX_FROM)
      this->from_[this->from_count_++] = box;
  }
  void play(const Ts &...x) override {
    if (this->parent_ == nullptr || this->part_ == nullptr)
      return;
    if (this->from_count_ > 0) {
      lv_obj_t *holder = lv_obj_get_parent(this->part_);
      bool inside = false;
      for (size_t i = 0; i < this->from_count_ && !inside; i++)
        inside = holder == this->from_[i];
      if (!inside)
        return;
    }
    WidgetHosts::release(this->part_);
  }

 protected:
  lv_obj_t *part_{nullptr};
  lv_obj_t *from_[MAX_FROM]{};
  size_t from_count_{0};
};

template<typename... Ts> class WidgetHostAction : public Action<Ts...> {
 public:
  void set_host(lv_obj_t *box, const char *name) {
    this->box_ = box;
    this->name_ = name;
  }
  void play(const Ts &...x) override { WidgetHosts::host(this->name_, this->box_); }

 protected:
  lv_obj_t *box_{nullptr};
  const char *name_{nullptr};
};

template<typename... Ts> class WidgetUnhostAction : public Action<Ts...> {
 public:
  void set_name(const char *name) { this->name_ = name; }
  void play(const Ts &...x) override { WidgetHosts::unhost(this->name_); }

 protected:
  const char *name_{nullptr};
};

template<typename... Ts> class SettingsPageChangedAction : public Action<Ts...> {
 public:
  explicit SettingsPageChangedAction(int slot) : slot_(slot) {}
  void set_page(lv_obj_t *page) { this->page_ = page; }
  void play(const Ts &...x) override {
    const int slot = this->page_ != nullptr ? SettingsPageSlot::slot_of(this->page_) : this->slot_;
    if (slot >= 0)
      SettingsPageSlot::changed(slot);
  }

 protected:
  int slot_;
  lv_obj_t *page_{nullptr};
};

#ifdef USE_TEXT
template<typename... Ts> class LabelTextOfAction : public Action<Ts...> {
 public:
  void set_label(lv_obj_t *label) { this->label_ = label; }
  void set_text(text::Text *text) { this->text_ = text; }
  void set_empty(const char *empty) { this->empty_ = empty; }
  void play(const Ts &...x) override {
    if (this->label_ == nullptr || this->text_ == nullptr)
      return;
    lv_label_set_text(this->label_, this->text_->state.empty() ? this->empty_ : this->text_->state.c_str());
  }

 protected:
  lv_obj_t *label_{nullptr};
  text::Text *text_{nullptr};
  const char *empty_{""};
};

#ifdef USE_LVGL_SCRIPT_ACTIONS
template<typename... Ts> class FolderPickAction : public Action<Ts...> {
 public:
  using PickScript = script::Script<text::Text *, std::string, std::string, int, int>;
  void set_script(PickScript *script) { this->script_ = script; }
  void set_text(text::Text *text) { this->text_ = text; }
  void set_title(const char *title) { this->title_ = title; }
  void set_page(lv_obj_t *page) { this->page_ = page; }
  void set_type(int type) { this->type_ = type; }
  void play(const Ts &...x) override {
    const int slot = SettingsPageSlot::slot_of(this->page_);
    if (this->script_ != nullptr && this->text_ != nullptr && slot >= 0)
      this->script_->execute(this->text_, this->text_->state, this->title_, 24 + slot, this->type_);
  }

 protected:
  PickScript *script_{nullptr};
  text::Text *text_{nullptr};
  const char *title_{""};
  lv_obj_t *page_{nullptr};
  int type_{0};
};

template<typename... Ts> class FolderPickDropAction : public Action<Ts...> {
 public:
  using DropScript = script::Script<text::Text *>;
  void set_script(DropScript *script) { this->script_ = script; }
  void set_text(text::Text *text) { this->text_ = text; }
  void play(const Ts &...x) override {
    if (this->script_ != nullptr && this->text_ != nullptr)
      this->script_->execute(this->text_);
  }

 protected:
  DropScript *script_{nullptr};
  text::Text *text_{nullptr};
};
#endif
#endif

#ifdef USE_LVGL_SCRIPT_ACTIONS
template<typename... Ts> class SettingsPageOpenAction : public Action<Ts...> {
 public:
  using ShowScript = script::Script<int>;
  void set_script(ShowScript *script) { this->script_ = script; }
  void set_page(lv_obj_t *page) { this->page_ = page; }
  void play(const Ts &...x) override {
    const int slot = SettingsPageSlot::slot_of(this->page_);
    if (this->script_ != nullptr && slot >= 0)
      this->script_->execute(24 + slot);
  }

 protected:
  ShowScript *script_{nullptr};
  lv_obj_t *page_{nullptr};
};
#endif

template<typename... Ts> class SettingsPageDetachAction : public Action<Ts...>, public Parented<LvglComponent> {
 public:
  explicit SettingsPageDetachAction(int slot) : slot_(slot) {}
  void set_page(lv_obj_t *page) { this->page_ = page; }

  void play(const Ts &...x) override {
    if (this->page_ == nullptr)
      return;
    const int slot = this->slot_ >= 0 ? this->slot_ : SettingsPageSlot::slot_of(this->page_);
    SettingsPageSlot::Entry *e = SettingsPageSlot::find(slot, false);
    if (e == nullptr || e->page != this->page_)
      return;
    SettingsPageSlot::release(*e);
    lv_obj_set_hidden(this->page_, true);
    lv_obj_set_parent(this->page_, lv_layer_top());
  }

 protected:
  int slot_;
  lv_obj_t *page_{nullptr};
};
#endif
}  // namespace esphome::lvgl
