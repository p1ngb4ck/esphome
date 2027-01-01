#pragma once
#include "esphome/core/defines.h"
#include "esphome/core/color.h"
#include "esphome/components/display/display.h"

namespace esphome::image {

enum ImageType {
  IMAGE_TYPE_BINARY = 0,
  IMAGE_TYPE_GRAYSCALE = 1,
  IMAGE_TYPE_RGB = 2,
  IMAGE_TYPE_RGB565 = 3,
  IMAGE_TYPE_RGB111 = 4,  // one bit per channel plus an optional alpha bit, for colour e-paper
};

enum Transparency {
  TRANSPARENCY_OPAQUE = 0,
  TRANSPARENCY_CHROMA_KEY = 1,
  TRANSPARENCY_ALPHA_CHANNEL = 2,
};

class Image : public display::BaseImage {
 public:
  /// big_endian is the RGB565 byte order; codegen writes little endian unless configured otherwise.
  Image(const uint8_t *data_start, int width, int height, ImageType type, Transparency transparency,
        bool big_endian = false);
  Color get_pixel(int x, int y, Color color_on = display::COLOR_ON, Color color_off = display::COLOR_OFF) const;
  int get_width() const override;
  int get_height() const override;
  const uint8_t *get_data_start() const { return this->data_start_; }
  ImageType get_type() const;

  int get_bpp() const { return this->bpp_; }

  /// Return the stride of the image in bytes, that is, the distance in bytes
  /// between two consecutive rows of pixels.
  size_t get_width_stride() const { return (this->width_ * this->get_bpp() + 7u) / 8u; }
  void draw(int x, int y, display::Display *display, Color color_on, Color color_off) override;

  bool has_transparency() const { return this->transparency_ != TRANSPARENCY_OPAQUE; }
  Transparency get_transparency() const { return this->transparency_; }
  virtual Image *get_placeholder() const { return nullptr; }
  virtual bool can_change() const { return false; }

 protected:
  /// Per-pixel draw of the clipped range, rows (true) or columns (false) outer.
  template<bool ROWS_OUTER>
  void draw_(int x, int y, display::Display *display, Color color_on, Color color_off, int x_start, int x_end,
             int y_start, int y_end);
  bool get_binary_pixel_(int x, int y) const;
  Color get_rgb111_pixel_(int x, int y) const;
  Color get_rgb_pixel_(int x, int y) const;
  Color get_rgb565_pixel_(int x, int y) const;
  Color get_grayscale_pixel_(int x, int y) const;

  int width_;
  int height_;
  ImageType type_;
  const uint8_t *data_start_;
  Transparency transparency_;
  bool big_endian_;
  uint8_t bpp_{};
};

extern void (*image_change_hook)(Image *image, bool gone);
inline void notify_image_changed(Image *image, bool gone = false) {
  if (image_change_hook != nullptr)
    image_change_hook(image, gone);
}

#ifdef USE_ESP32
class PackedImage : public Image {
 public:
  PackedImage(const uint8_t *packed, size_t packed_size, size_t size, int width, int height, ImageType type,
              Transparency transparency, bool big_endian = false)
      : Image(nullptr, width, height, type, transparency, big_endian),
        packed_(packed),
        packed_size_(packed_size),
        size_(size) {}
  ~PackedImage();

  bool load();
  void unload();
  void set_loaded(bool loaded) {
    if (loaded) {
      this->load();
    } else {
      this->unload();
    }
  }
  bool can_change() const override { return true; }
  void draw(int x, int y, display::Display *display, Color color_on, Color color_off) override;

 protected:
  const uint8_t *packed_;
  size_t packed_size_;
  size_t size_;
  uint8_t *pixels_{nullptr};
};
#endif

}  // namespace esphome::image
