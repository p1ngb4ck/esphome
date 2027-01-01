#include "io_expander.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cstdlib>

namespace esphome::io_expander {

static const char *const TAG = "io_expander";
static constexpr long WAIT_MAX_MS = 100;

bool IOExpander::level_(const char *&at) {
  char *stop = nullptr;
  if (*at == '~') {
    const long wait = std::strtol(at + 1, &stop, 10);
    if (stop == at + 1 || wait < 0 || wait > WAIT_MAX_MS)
      return false;
    delay(static_cast<uint32_t>(wait));
    at = stop;
    return true;
  }
  const long pin = std::strtol(at, &stop, 10);
  if (stop == at || !this->hub_.has(static_cast<int>(pin)))
    return false;
  const bool wired_only = *stop == ',' || *stop == '\0';
  if (!wired_only) {
    if (*stop != ':' || (stop[1] != '0' && stop[1] != '1'))
      return false;
    this->hub_.digital_write(static_cast<uint8_t>(pin), stop[1] == '1');
    this->hub_.pin_mode(static_cast<uint8_t>(pin), gpio::FLAG_OUTPUT);
  }
  if (this->hub_.holder(static_cast<int>(pin)) == nullptr)
    this->hub_.claim(static_cast<int>(pin), this->hub_.name());
  at = wired_only ? stop : stop + 2;
  return true;
}

void IOExpander::setup() {
  if ((this->expander_->get_component_state() & COMPONENT_STATE_MASK) == COMPONENT_STATE_CONSTRUCTION)
    this->expander_->call();
  if (this->expander_->is_failed()) {
    this->hub_.set_failed();
    this->mark_failed(LOG_STR("The chip does not answer"));
    return;
  }
  const char *at = this->levels_;
  while (*at != '\0' && *at != '-') {
    if (!this->level_(at)) {
      ESP_LOGE(TAG, "%s: level list ends at '%s'", this->hub_.name(), at);
      return;
    }
    if (*at == ',')
      at++;
  }
}

void IOExpander::dump_config() {
  ESP_LOGCONFIG(TAG, "IO expander %s:\n  Fixed levels: %s", this->hub_.name(), this->levels_);
}

}
