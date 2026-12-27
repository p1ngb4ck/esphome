#include "camera.h"

#include "esphome/core/helpers.h"
#ifdef USE_COMPONENT_ITERATOR_CAMERA
#include "esphome/core/component_iterator.h"
#endif

namespace esphome::camera {

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
Camera *Camera::global_camera = nullptr;
Camera *Camera::second_camera = nullptr;

Camera::Camera(bool second) {
  Camera **slot = second ? &second_camera : &global_camera;
  if (*slot != nullptr) {
    this->status_set_error(LOG_STR("Multiple cameras are configured, but only one is supported."));
    this->mark_failed();
    return;
  }

  *slot = this;
#ifdef USE_COMPONENT_ITERATOR_CAMERA
  ComponentIterator::camera_step_hook = &ComponentIterator::camera_step;
#endif
  note_registration(
      [](void *target, void *, void *camera) {
        auto **held = static_cast<Camera **>(target);
        if (*held == camera)
          *held = nullptr;
#ifdef USE_COMPONENT_ITERATOR_CAMERA
        if (instance() == nullptr)
          ComponentIterator::camera_step_hook = nullptr;
#endif
      },
      slot, nullptr, this);
}

Camera *Camera::instance() { return global_camera != nullptr ? global_camera : second_camera; }

Camera *Camera::pick(bool second) { return second && second_camera != nullptr ? second_camera : instance(); }

bool Camera::present(const Camera *camera) {
  return camera != nullptr && (camera == global_camera || camera == second_camera);
}

void Camera::listen(CameraListener *listener) {
  for (Camera *camera : {global_camera, second_camera}) {
    if (camera != nullptr)
      camera->add_listener(listener);
  }
}

}  // namespace esphome::camera

#ifdef USE_COMPONENT_ITERATOR_CAMERA
namespace esphome {

bool ComponentIterator::camera_step(ComponentIterator *iterator) {
  camera::Camera *camera_instance = camera::Camera::instance();
  if (camera_instance != nullptr && (!camera_instance->is_internal() || iterator->include_internal_) &&
      !iterator->on_camera(camera_instance))
    return false;
  iterator->advance_platform_();
  return true;
}

}
#endif
