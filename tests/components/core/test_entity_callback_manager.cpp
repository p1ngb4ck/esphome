#include <gtest/gtest.h>

#include <type_traits>

#include "esphome/core/entity_base.h"

namespace esphome::testing {

static_assert(std::is_same_v<EntityCallbackManager<void(float)>, LazyCallbackManager<void(float)>>);
static_assert(sizeof(EntityCallbackManager<void(float)>) == sizeof(void *));

}  // namespace esphome::testing
