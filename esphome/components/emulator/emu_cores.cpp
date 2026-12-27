#include "emulator.h"

#ifdef USE_EMULATOR

#include <new>

#include "emu_ports.h"

namespace esphome::emulator {

static_assert(static_cast<int>(EMU_UP) == static_cast<int>(EMU_PORT_UP) &&
                  static_cast<int>(EMU_START) == static_cast<int>(EMU_PORT_START) &&
                  static_cast<int>(EMU_SELECT) == static_cast<int>(EMU_PORT_SELECT),
              "button bits differ from the ports'");

class PortCore final : public EmuCore {
 public:
  explicit PortCore(const emu_port_api_t *api) : api_(api) {}
  bool load(uint8_t *rom, size_t size, const char *path, uint32_t rate, uint8_t channels) override {
    this->rate_ = this->api_->fixed_rate != 0 ? this->api_->fixed_rate : rate;
    this->channels_ = channels > 1 ? 2 : 1;
    return this->api_->load(rom, size, path, this->rate_, this->channels_);
  }
  void run_frame(const uint16_t *pads) override { this->api_->frame(pads[0], pads[1]); }
  EmuVideo video() override {
    emu_port_video_t v{};
    this->api_->video(&v);
    return {v.pixels, v.palette, v.stride, v.width, v.height, v.buffers > 1};
  }
  const int16_t *audio(size_t *frames) override { return this->api_->audio(frames); }
  uint32_t sample_rate() const override { return this->rate_; }
  uint8_t channels() const override { return this->channels_; }
  uint32_t frame_us() const override { return this->api_->frame_us(); }
  bool owns_loop() const override { return this->api_->key != nullptr; }
  bool keyboard() const override { return this->api_->key != nullptr; }
  void key(uint16_t usage, bool pressed) override {
    if (this->api_->key != nullptr)
      this->api_->key(usage, pressed);
  }
  void add_file(const char *name, const uint8_t *data, size_t size) override {
    if (this->api_->add_file != nullptr)
      this->api_->add_file(name, data, size);
  }
  uint8_t *sram(size_t *size) override { return this->api_->sram != nullptr ? this->api_->sram(size) : nullptr; }
  size_t save_state(uint8_t *buf, size_t cap) override {
    return this->api_->save_state != nullptr ? this->api_->save_state(buf, cap) : 0;
  }
  bool load_state(const uint8_t *buf, size_t len) override {
    return this->api_->load_state != nullptr && this->api_->load_state(buf, len);
  }

 protected:
  const emu_port_api_t *api_;
  uint32_t rate_{32000};
  uint8_t channels_{1};
};
static_assert(sizeof(PortCore) <= EMU_CORE_STORE, "core object too large");

EmuCore *emu_make_core(const emu_port_api_t *api, void *store) {
  return api != nullptr ? new (store) PortCore(api) : nullptr;
}

#ifndef USE_EMULATOR_CORE_FILES
EmuCore *emu_make_core(EmuSystem system, void *store) {
  const emu_port_api_t *api = nullptr;
  switch (system) {
#ifdef USE_EMULATOR_NES
    case EmuSystem::NES:
      api = &nes_port_api;
      break;
#endif
#ifdef USE_EMULATOR_GB
    case EmuSystem::GB:
      api = &gb_port_api;
      break;
#endif
#ifdef USE_EMULATOR_SMS
    case EmuSystem::SMS:
      api = &sms_port_api;
      break;
#endif
#ifdef USE_EMULATOR_PCE
    case EmuSystem::PCE:
      api = &pce_port_api;
      break;
#endif
#ifdef USE_EMULATOR_LYNX
    case EmuSystem::LYNX:
      api = &lynx_port_api;
      break;
#endif
#ifdef USE_EMULATOR_SNES
    case EmuSystem::SNES:
      api = &snes_port_api;
      break;
#endif
#ifdef USE_EMULATOR_MD
    case EmuSystem::MD:
      api = &md_port_api;
      break;
#endif
#ifdef USE_EMULATOR_GW
    case EmuSystem::GW:
      api = &gw_port_api;
      break;
#endif
#ifdef USE_EMULATOR_MSX
    case EmuSystem::MSX:
      api = &msx_port_api;
      break;
#endif
    default:
      break;
  }
  return emu_make_core(api, store);
}
#endif

}

#endif
