#pragma once

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31)

#include "esphome/core/automation.h"
#include "usb_uvc.h"

#include <string>

namespace esphome::usb_uvc {

template<typename... Ts> class CameraReadAction : public Action<Ts...>, public Parented<UVCClient> {
 public:
  TEMPLATABLE_VALUE(int, camera)

  Trigger<int, int, int> *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    const int index = this->camera_.value(x...);
    const uint8_t address =
        this->parent_ != nullptr && index >= 0 && index < 256 ? this->parent_->camera_at(static_cast<uint8_t>(index)) : 0;
    if (address == 0) {
      this->read_trigger_.trigger(0, 0, -1);
      return;
    }
    this->read_trigger_.trigger(address, static_cast<int>(this->parent_->frame_count(address)),
                                this->parent_->selected(address));
  }

 protected:
  Trigger<int, int, int> read_trigger_;
};

template<typename... Ts> class FrameReadAction : public Action<Ts...>, public Parented<UVCClient> {
 public:
  TEMPLATABLE_VALUE(int, camera)
  TEMPLATABLE_VALUE(int, frame)

  Trigger<int, std::string, int, int, int, bool, bool> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<> *get_none_trigger() { return &this->none_trigger_; }

  void play(const Ts &...x) override {
    const int index = this->camera_.value(x...);
    const int frame = this->frame_.value(x...);
    const uint8_t address =
        this->parent_ != nullptr && index >= 0 && index < 256 ? this->parent_->camera_at(static_cast<uint8_t>(index)) : 0;
    const UvcFrameInfo *info =
        address != 0 && frame >= 0 ? this->parent_->frame_info(address, static_cast<size_t>(frame)) : nullptr;
    if (info == nullptr) {
      this->none_trigger_.trigger();
      return;
    }
    char name[5] = "MJPG";
    if (info->format != UvcFormat::MJPEG) {
      for (int c = 0; c < 4; c++) {
        const char ch = static_cast<char>((info->fourcc >> (8 * c)) & 0xFF);
        name[c] = ch >= 0x20 && ch < 0x7F ? ch : '?';
      }
    }
    const bool shown = info->format == UvcFormat::MJPEG || info->fourcc == 0x32595559 || info->fourcc == 0x59565955;
    const int fps = info->default_interval != 0 ? static_cast<int>(10000000u / info->default_interval) : 0;
    this->read_trigger_.trigger(frame, std::string(name), info->width, info->height, fps, shown,
                                this->parent_->selected(address) == frame);
  }

 protected:
  Trigger<int, std::string, int, int, int, bool, bool> read_trigger_;
  Trigger<> none_trigger_;
};

template<typename... Ts> class CameraPresentCondition : public Condition<Ts...>, public Parented<UVCClient> {
 public:
  TEMPLATABLE_VALUE(int, camera)

  bool check(const Ts &...x) override {
    const int index = this->camera_.value(x...);
    return this->parent_ != nullptr && index >= 0 && index < 256 &&
           this->parent_->camera_at(static_cast<uint8_t>(index)) != 0;
  }
};

template<typename... Ts> class SelectAction : public Action<Ts...>, public Parented<UVCClient> {
 public:
  TEMPLATABLE_VALUE(int, camera)
  TEMPLATABLE_VALUE(int, frame)

  Trigger<int> *get_selected_trigger() { return &this->selected_trigger_; }

  void play(const Ts &...x) override {
    const int index = this->camera_.value(x...);
    const int frame = this->frame_.value(x...);
    const uint8_t address =
        this->parent_ != nullptr && index >= 0 && index < 256 ? this->parent_->camera_at(static_cast<uint8_t>(index)) : 0;
    if (address == 0 || frame < 0 || static_cast<size_t>(frame) >= this->parent_->frame_count(address))
      return;
    if (this->parent_->select(address, static_cast<size_t>(frame)))
      this->selected_trigger_.trigger(frame);
  }

 protected:
  Trigger<int> selected_trigger_;
};

template<typename... Ts> class TurnAction : public Action<Ts...>, public Parented<UVCClient> {
 public:
  TEMPLATABLE_VALUE(bool, turned)

  void play(const Ts &...x) override {
    if (this->parent_ != nullptr)
      this->parent_->set_turned(this->turned_.value(x...));
  }
};

}  // namespace esphome::usb_uvc

#endif
