#pragma once

#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/static_task.h"
#include "esphome/components/i2c/i2c.h"
#include "esphome/components/touchscreen/touchscreen.h"
#include "esphome/core/hal.h"

#include "gsl3680_firmware.h"
#include "gsl_point_id.h"

#include <atomic>

namespace esphome {
namespace gsl3680 {

#define TOUCH_MAX_POINTS 5

constexpr static const char *const TAG = "touchscreen.gsl3680";

class GSL3680 : public touchscreen::Touchscreen, public i2c::I2CDevice {
    public:
        void setup() override;
        void update_touches() override;
        bool can_proceed() override { return this->state_.load() != STATE_STARTING; }

        void set_interrupt_pin(InternalGPIOPin *pin) { this->interrupt_pin_ = pin; }
        void set_reset_pin(InternalGPIOPin *pin) { this->reset_pin_ = pin; }

    protected:
        enum : uint8_t { STATE_STARTING, STATE_READY, STATE_FAILED, STATE_RUNNING };

        InternalGPIOPin *interrupt_pin_{};
        InternalGPIOPin *reset_pin_{};
        std::atomic<uint8_t> state_{STATE_STARTING};
        StaticTask start_task_;

        static void start_task_fn_(void *arg);
        esphome::i2c::ErrorCode reset();
        esphome::i2c::ErrorCode init();
        esphome::i2c::ErrorCode read_configuration();
        esphome::i2c::ErrorCode clear_registers();
        esphome::i2c::ErrorCode load_firmware();
        esphome::i2c::ErrorCode start();
        esphome::i2c::ErrorCode read_ram();
};

}
}
