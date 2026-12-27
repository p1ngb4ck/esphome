//
// Created by Clyde Stubbs on 29/10/2023.
//
#pragma once

// only applicable on ESP32-P4
#ifdef USE_ESP32_VARIANT_ESP32P4
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/gpio.h"

#include "esphome/components/display/display.h"
#include "esphome/components/display/display_color_utils.h"
#ifdef USE_MIPI_DSI_BOOT_IMAGE
#include "esphome/components/image/image.h"
#endif
#ifdef USE_I2C
#include "esphome/components/i2c/i2c.h"
#endif
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"

#include "esp_lcd_mipi_dsi.h"

#include <atomic>
#include <utility>

namespace esphome::mipi_dsi {

ESPHOME_LOG_TAG(TAG, "display.mipi_dsi");
const uint8_t SW_RESET_CMD = 0x01;
const uint8_t SLEEP_OUT = 0x11;
const uint8_t SDIR_CMD = 0xC7;
const uint8_t MADCTL_CMD = 0x36;
const uint8_t INVERT_OFF = 0x20;
const uint8_t INVERT_ON = 0x21;
const uint8_t DISPLAY_ON = 0x29;
const uint8_t BRIGHTNESS_CMD = 0x51;
static constexpr uint32_t BRIGHTNESS_RETRY_ID = 0;
static constexpr uint32_t BRIGHTNESS_RETRY_MS = 1000;
const uint8_t CMD2_BKSEL = 0xFF;
const uint8_t DELAY_FLAG = 0xFF;
const uint8_t I2C_FLAG = 0xFE;
const uint8_t MADCTL_BGR = 0x08;
const uint8_t MADCTL_MX = 0x40;
const uint8_t MADCTL_MY = 0x80;
const uint8_t MADCTL_MV = 0x20;     // row/column swap
const uint8_t MADCTL_XFLIP = 0x02;  // Mirror the display horizontally
const uint8_t MADCTL_YFLIP = 0x01;  // Mirror the display vertically

struct ModelData {
  const char *name;
  uint16_t width;
  uint16_t height;
  const uint8_t *init_sequence;
  uint16_t init_sequence_len;
  uint16_t hsync_pulse_width;
  uint16_t hsync_back_porch;
  uint16_t hsync_front_porch;
  uint16_t vsync_pulse_width;
  uint16_t vsync_back_porch;
  uint16_t vsync_front_porch;
  float pclk_frequency;
  float lane_bit_rate;
  uint8_t lanes;
  uint8_t video_mode;
  bool frame_ack;
  bool continuous_clock;
  bool video_mode_only;
  bool eotp;
  bool lp_horizontal_blanking;
  bool lp_vertical_active;
  bool generic_commands;
  bool invert_colors;
  const uint16_t *read_registers;
  uint8_t read_registers_count;
  uint8_t transforms;
};

class MipiDsi final : public display::Display, public display::DisplayClient {
 public:
  MipiDsi(size_t width, size_t height, display::ColorBitness color_depth, uint8_t pixel_mode)
      : display::DisplayClient(width, height), color_depth_(color_depth), pixel_mode_(pixel_mode) {}
  display::DisplayClient *get_display_client() override { return this; }
  void set_big_endian(bool big_endian) { this->big_endian_ = big_endian; }
  void set_invert_colors(bool invert_colors) { this->invert_colors_ = invert_colors; }
  display::DisplayType get_display_type() override { return display::DisplayType::DISPLAY_TYPE_COLOR; }

  void set_reset_pin(GPIOPin *reset_pin) { this->reset_pin_ = reset_pin; }
  void set_enable_pins(std::vector<GPIOPin *> enable_pins) { this->enable_pins_ = std::move(enable_pins); }
  void set_pclk_frequency(float pclk_frequency) { this->pclk_frequency_ = pclk_frequency; }
  int get_width_internal() override { return this->width_; }
  int get_height_internal() override { return this->height_; }
  uint8_t get_bytes_per_pixel() const { return 3 - static_cast<uint8_t>(this->color_depth_); }
  void set_hsync_back_porch(uint16_t hsync_back_porch) { this->hsync_back_porch_ = hsync_back_porch; }
  void set_hsync_front_porch(uint16_t hsync_front_porch) { this->hsync_front_porch_ = hsync_front_porch; }
  void set_hsync_pulse_width(uint16_t hsync_pulse_width) { this->hsync_pulse_width_ = hsync_pulse_width; }
  void set_vsync_pulse_width(uint16_t vsync_pulse_width) { this->vsync_pulse_width_ = vsync_pulse_width; }
  void set_vsync_back_porch(uint16_t vsync_back_porch) { this->vsync_back_porch_ = vsync_back_porch; }
  void set_vsync_front_porch(uint16_t vsync_front_porch) { this->vsync_front_porch_ = vsync_front_porch; }
  void set_init_sequence(const uint8_t *init_sequence, size_t len) {
    this->init_sequence_ = init_sequence;
    this->init_sequence_len_ = len;
  }
  void set_model(const char *model) { this->model_ = model; }
  void apply_model(const ModelData &data, GPIOPin *reset_pin, std::vector<GPIOPin *> enable_pins);
  void set_lane_bit_rate(float lane_bit_rate) { this->lane_bit_rate_ = lane_bit_rate; }
  void set_lanes(uint8_t lanes) { this->lanes_ = lanes; }
  /// Set the panel brightness with the MIPI DCS command; before setup the value is stored and sent after the init
  /// sequence.
  void set_brightness(uint8_t brightness);
  void set_frame_buffers(uint8_t n) { this->num_fbs_ = n; }
#ifdef USE_MIPI_DSI_BOOT_IMAGE
  void set_boot_image(image::Image *boot_image) { this->boot_image_ = boot_image; }
  void set_boot_progress(uint8_t percent) override {
    this->boot_percent_ = percent;
    this->boot_paint_();
  }
#endif
  void set_video_mode(uint8_t mode) { this->video_mode_ = mode; }
  void set_frame_ack(bool frame_ack) { this->frame_ack_ = frame_ack; }
  void set_continuous_clock(bool continuous) { this->continuous_clock_ = continuous; }
  void set_video_mode_only(bool video_mode_only) { this->video_mode_only_ = video_mode_only; }
  void set_eotp(bool eotp) { this->eotp_ = eotp; }
  void set_lp_horizontal_blanking(bool lp) { this->lp_horizontal_blanking_ = lp; }
  void set_lp_vertical_active(bool lp) { this->lp_vertical_active_ = lp; }
  void set_generic_commands(bool generic) { this->generic_commands_ = generic; }
  void set_read_registers(const uint16_t *registers, uint8_t count) {
    this->read_registers_ = registers;
    this->read_registers_count_ = count;
  }
#ifdef USE_I2C
  void set_i2c_bus(i2c::I2CBus *bus) { this->i2c_device_.set_i2c_bus(bus); }
#endif

  void get_dsi_frame_buffers(void **out, uint8_t *count) const {
    *count = this->dsi_fbs_[0] != nullptr ? this->num_fbs_ : 0;
    for (uint8_t i = 0; i < *count && i < 3; i++)
      out[i] = this->dsi_fbs_[i];
  }
  void present_dsi_frame_buffer(void *fb);

  uint8_t get_scanout_buffers(void **out, uint8_t max, display::ColorBitness *bitness) override;
  void present_scanout_buffer(void *buffer) override;
  bool scanout_flipped() override;
  bool wait_scanout_flipped(uint32_t timeout_ms) override;
  uint8_t *get_draw_buffer(display::ColorBitness *bitness) override;

  void smark_failed(const LogString *message, esp_err_t err);

  void update() override;

  void setup() override;

  void draw_pixel_at(int x, int y, Color color) override;
  void fill(Color color) override;
  int get_width() override;
  int get_height() override;

  void dump_config() override;

 protected:
  void send_brightness_();
  void draw_pixels_internal(int x_start, int y_start, int w, int h, const uint8_t *ptr, display::ColorBitness bitness,
                            bool big_endian, int x_offset, int y_offset, int x_pad) override;

  void write_to_display_(int x_start, int y_start, int w, int h, const uint8_t *ptr, int x_offset, int y_offset,
                         int x_pad);
  bool check_buffer_();
  static bool notify_refresh_ready_(esp_lcd_panel_handle_t panel, esp_lcd_dpi_panel_event_data_t *edata,
                                    void *user_ctx);
  static bool notify_frame_started_(esp_lcd_panel_handle_t panel, esp_lcd_dpi_panel_event_data_t *edata,
                                    void *user_ctx);
  /// Send the region touched since the last flush to the panel.
  void flush_dirty_();
  // Maps drawn coordinates to the buffer the way draw_pixel_at() stores them
  void rotate_(int &x, int &y) const {
    switch (this->rotation_) {
      case display::DISPLAY_ROTATION_0_DEGREES:
        break;
      case display::DISPLAY_ROTATION_90_DEGREES:
        std::swap(x, y);
        x = this->width_ - x - 1;
        break;
      case display::DISPLAY_ROTATION_180_DEGREES:
        x = this->width_ - x - 1;
        y = this->height_ - y - 1;
        break;
      case display::DISPLAY_ROTATION_270_DEGREES:
        std::swap(x, y);
        y = this->height_ - y - 1;
        break;
    }
  }
  void mark_dirty_(int x_start, int y_start, int w, int h);
  bool send_init_sequence_(uint32_t when);
  void write_generic_(uint8_t cmd, const uint8_t *args, uint8_t num_args);
  void log_read_registers_();
  /// Pack a colour as the 565 value the panel's byte order expects in memory.
  uint16_t to_panel_565_(Color color) const {
    const uint16_t rgb565 = display::ColorUtil::color_to_565(color);
    return this->big_endian_ ? convert_big_endian(rgb565) : rgb565;
  }
  GPIOPin *reset_pin_{nullptr};
  std::vector<GPIOPin *> enable_pins_{};
  uint16_t hsync_pulse_width_ = 10;
  uint16_t hsync_back_porch_ = 10;
  uint16_t hsync_front_porch_ = 20;
  uint16_t vsync_pulse_width_ = 10;
  uint16_t vsync_back_porch_ = 10;
  uint16_t vsync_front_porch_ = 10;
  const char *model_{"Unknown"};
  // Shared PROGMEM table
  const uint8_t *init_sequence_{nullptr};
  size_t init_sequence_len_{0};
  float pclk_frequency_ = 16;  // in MHz
  float lane_bit_rate_{1500};  // in Mbps
  uint8_t lanes_{2};           // 1, 2, 3 or 4 lanes
  uint8_t num_fbs_{1};
  uint8_t video_mode_{2};
  bool frame_ack_{true};
  bool continuous_clock_{false};
  bool video_mode_only_{false};
  bool eotp_{true};
  bool lp_horizontal_blanking_{true};
  bool lp_vertical_active_{true};
  bool generic_commands_{false};
  uint8_t read_registers_count_{0};
  const uint16_t *read_registers_{nullptr};
#ifdef USE_I2C
  i2c::I2CDevice i2c_device_;
#endif

  bool invert_colors_{};
  display::ColorBitness color_depth_;
  bool big_endian_{false};
  bool updating_{false};
  uint8_t pixel_mode_{};
  optional<uint8_t> brightness_{};

  esp_lcd_panel_handle_t handle_{};
  void *dsi_fbs_[3]{};
#ifdef USE_MIPI_DSI_BOOT_IMAGE
  void boot_start_();
  void boot_rect_(int x, int y, int w, int h, Color color);
  void boot_sync_(int top, int rows);
  void boot_ring_paint_(int head);
  void boot_head_paint_(int head, Color color);
  void boot_paint_();
  void boot_end_();
  image::Image *boot_image_{nullptr};
  bool boot_active_{false};
  Color boot_background_{};
  int boot_cx_{0};
  int boot_cy_{0};
  uint32_t boot_step_{0};
  uint8_t boot_percent_{0};
  uint8_t boot_shown_{0};
  uint8_t boot_base_{0};
#endif
  void *draw_fb_{nullptr};
  esp_lcd_dsi_bus_handle_t bus_handle_{};
  esp_lcd_panel_io_handle_t io_handle_{};
  SemaphoreHandle_t io_lock_{};
  std::atomic<uint32_t> scan_frames_{0};
  std::atomic<uint32_t> flip_frame_{0};
  SemaphoreHandle_t flip_sem_{};
  std::atomic<bool> flip_waiting_{false};
  uint8_t *buffer_{nullptr};
  uint16_t x_low_{1};
  uint16_t y_low_{1};
  uint16_t x_high_{0};
  uint16_t y_high_{0};
};

}  // namespace esphome::mipi_dsi
#endif
