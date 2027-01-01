#include "mqtt_client.h"

#if defined(USE_MQTT) && defined(USE_MQTT_RUNTIME_COMPANIONS)

#include <new>

#include "esphome/core/application.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "mqtt_alarm_control_panel.h"
#include "mqtt_binary_sensor.h"
#include "mqtt_button.h"
#include "mqtt_climate.h"
#include "mqtt_component.h"
#include "mqtt_cover.h"
#include "mqtt_date.h"
#include "mqtt_datetime.h"
#include "mqtt_event.h"
#include "mqtt_fan.h"
#include "mqtt_light.h"
#include "mqtt_lock.h"
#include "mqtt_number.h"
#include "mqtt_select.h"
#include "mqtt_sensor.h"
#include "mqtt_switch.h"
#include "mqtt_text.h"
#include "mqtt_text_sensor.h"
#include "mqtt_time.h"
#include "mqtt_update.h"
#include "mqtt_valve.h"

namespace esphome::mqtt {

static const char *const TAG = "mqtt.companions";

struct MQTTClientComponent::CompanionKind {
  const char *name;
  MQTTComponent *(*make)(EntityBase *entity);
  void (*destroy)(MQTTComponent *component);
  void (*each)(MQTTClientComponent *client, const CompanionKind *kind);
};

template<typename C, typename E> static MQTTComponent *make_companion(EntityBase *entity) {
  C *component = RAMAllocator<C>(RAMAllocator<C>::ALLOC_EXTERNAL).allocate(1);
  if (component == nullptr)
    return nullptr;
  return new (component) C(static_cast<E *>(entity));
}

template<typename C> static void destroy_companion(MQTTComponent *component) {
  C *typed = static_cast<C *>(component);
  typed->~C();
  RAMAllocator<C>(RAMAllocator<C>::ALLOC_EXTERNAL).deallocate(typed, 1);
}

#define MQTT_COMPANION_KIND(singular, plural, entity_type, companion_type) \
  {#singular, &make_companion<companion_type, entity_type>, &destroy_companion<companion_type>, \
   [](MQTTClientComponent *client, const MQTTClientComponent::CompanionKind *kind) { \
     for (auto *obj : App.get_##plural()) \
       client->companion_add_(kind, obj); \
   }},

static const MQTTClientComponent::CompanionKind KINDS[] = {
#ifdef USE_ALARM_CONTROL_PANEL
    MQTT_COMPANION_KIND(alarm_control_panel, alarm_control_panels, alarm_control_panel::AlarmControlPanel,
                        MQTTAlarmControlPanelComponent)
#endif
#ifdef USE_BINARY_SENSOR
    MQTT_COMPANION_KIND(binary_sensor, binary_sensors, binary_sensor::BinarySensor, MQTTBinarySensorComponent)
#endif
#ifdef USE_BUTTON
    MQTT_COMPANION_KIND(button, buttons, button::Button, MQTTButtonComponent)
#endif
#ifdef USE_CLIMATE
    MQTT_COMPANION_KIND(climate, climates, climate::Climate, MQTTClimateComponent)
#endif
#ifdef USE_COVER
    MQTT_COMPANION_KIND(cover, covers, cover::Cover, MQTTCoverComponent)
#endif
#ifdef USE_DATETIME_DATE
    MQTT_COMPANION_KIND(date, dates, datetime::DateEntity, MQTTDateComponent)
#endif
#ifdef USE_DATETIME_DATETIME
    MQTT_COMPANION_KIND(datetime, datetimes, datetime::DateTimeEntity, MQTTDateTimeComponent)
#endif
#ifdef USE_EVENT
    MQTT_COMPANION_KIND(event, events, event::Event, MQTTEventComponent)
#endif
#ifdef USE_FAN
    MQTT_COMPANION_KIND(fan, fans, fan::Fan, MQTTFanComponent)
#endif
#ifdef USE_LIGHT
    MQTT_COMPANION_KIND(light, lights, light::LightState, MQTTJSONLightComponent)
#endif
#ifdef USE_LOCK
    MQTT_COMPANION_KIND(lock, locks, lock::Lock, MQTTLockComponent)
#endif
#ifdef USE_NUMBER
    MQTT_COMPANION_KIND(number, numbers, number::Number, MQTTNumberComponent)
#endif
#ifdef USE_SELECT
    MQTT_COMPANION_KIND(select, selects, select::Select, MQTTSelectComponent)
#endif
#ifdef USE_SENSOR
    MQTT_COMPANION_KIND(sensor, sensors, sensor::Sensor, MQTTSensorComponent)
#endif
#ifdef USE_SWITCH
    MQTT_COMPANION_KIND(switch, switches, switch_::Switch, MQTTSwitchComponent)
#endif
#ifdef USE_TEXT
    MQTT_COMPANION_KIND(text, texts, text::Text, MQTTTextComponent)
#endif
#ifdef USE_TEXT_SENSOR
    MQTT_COMPANION_KIND(text_sensor, text_sensors, text_sensor::TextSensor, MQTTTextSensor)
#endif
#ifdef USE_DATETIME_TIME
    MQTT_COMPANION_KIND(time, times, datetime::TimeEntity, MQTTTimeComponent)
#endif
#ifdef USE_UPDATE
    MQTT_COMPANION_KIND(update, updates, update::UpdateEntity, MQTTUpdateComponent)
#endif
#ifdef USE_VALVE
    MQTT_COMPANION_KIND(valve, valves, valve::Valve, MQTTValveComponent)
#endif
    {nullptr, nullptr, nullptr, nullptr}};

int MQTTClientComponent::publish_find_(const EntityBase *entity) const {
  for (uint16_t i = 0; i < this->publish_count_; i++) {
    if (this->publish_[i].entity == entity)
      return i;
  }
  return -1;
}

bool MQTTClientComponent::companion_add_(const CompanionKind *kind, EntityBase *entity) {
  if (this->publish_find_(entity) >= 0)
    return false;
  if (this->publish_count_ >= this->publish_capacity_ && !this->publish_grow_())
    return false;
  MQTTComponent *component = kind->make(entity);
  if (component == nullptr) {
    ESP_LOGE(TAG, "No PSRAM for the MQTT side of a %s", kind->name);
    return false;
  }
  registration_scope = component;
  note_registration(&MQTTClientComponent::free_companion_, this, component,
                    reinterpret_cast<void *>(static_cast<uintptr_t>(kind - KINDS)));
  this->publish_[this->publish_count_] = {entity, component};
  this->publish_order_[this->publish_count_] = this->publish_count_;
  this->publish_count_++;
  note_registration(&MQTTClientComponent::remove_publish_entry_, this, entity, this);
  component->set_publish_off((entity->get_publish_off() & ENTITY_MQTT_OFF) != 0);
  component->call_setup();
  registration_scope = nullptr;
  return true;
}

void MQTTClientComponent::free_companion_(void *, void *component, void *kind) {
  auto *companion = static_cast<MQTTComponent *>(component);
  App.scheduler.cancel_component(companion);
  KINDS[reinterpret_cast<uintptr_t>(kind)].destroy(companion);
}

void MQTTClientComponent::companions_add_all_() {
  for (const CompanionKind *kind = KINDS; kind->name != nullptr; kind++)
    kind->each(this, kind);
}

void MQTTClientComponent::companion_remove_(EntityBase *entity) {
  const int index = this->publish_find_(entity);
  if (index >= 0)
    undo_registration_scope(this->publish_[index].component);
}

void MQTTClientComponent::companions_setup_() {
  App.add_on_entity_event_callback([this](const char *, EntityBase *entity, bool added) {
    if (added) {
      this->companions_pending_ = true;
    } else {
      this->companion_remove_(entity);
    }
  });
  this->companions_add_all_();
}

}

#endif
