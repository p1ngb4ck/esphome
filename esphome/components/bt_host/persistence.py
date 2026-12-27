"""Bluedroid pairing data (and GATT cache) kept in PSRAM and saved to a file, or left in NVS."""

from esphome import automation
import esphome.codegen as cg
from esphome.components.esp32 import add_idf_sdkconfig_option
from esphome.components.esp32_ble import bt_override
from esphome.components.storage import request_storage_worker
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PATH, CONF_TRIGGER_ID
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["esp32"]

CONF_BACKEND = "backend"
CONF_GATT_CACHE = "gatt_cache"
CONF_WRITE_DELAY = "write_delay"
CONF_STORAGE_TIMEOUT = "storage_timeout"
CONF_ON_READY = "on_ready"
CONF_ON_ERROR = "on_error"

BACKEND_STORAGE = "storage"
BACKEND_NVS = "nvs"

bt_host_ns = cg.esphome_ns.namespace("bt_host")
BtPersistence = bt_host_ns.class_("BtPersistence", cg.Component)
ReadyTrigger = bt_host_ns.class_("ReadyTrigger", automation.Trigger.template())
ErrorTrigger = bt_host_ns.class_("ErrorTrigger", automation.Trigger.template())
SetPathAction = bt_host_ns.class_("SetPathAction", automation.Action)


def _vfs_path(value):
    value = cv.string_strict(value)
    if not value.startswith("/") or value.endswith("/") or value.count("/") < 2:
        raise cv.Invalid(
            "path must be a file on a storage, e.g. /sdcard/bluetooth/bt_store.bin"
        )
    if len(value) >= 192:
        raise cv.Invalid("path must be shorter than 192 characters")
    return value


_COMMON = {
    # Persist the GATT client cache (CONFIG_BT_GATTC_CACHE_NVS_FLASH); unset leaves it as is.
    cv.Optional(CONF_GATT_CACHE): cv.boolean,
}

CONFIG_SCHEMA = cv.typed_schema(
    {
        BACKEND_STORAGE: cv.Schema(
            {
                cv.GenerateID(): cv.declare_id(BtPersistence),
                cv.Required(CONF_PATH): _vfs_path,
                cv.Optional(
                    CONF_WRITE_DELAY, default="2s"
                ): cv.positive_time_period_milliseconds,
                cv.Optional(
                    CONF_STORAGE_TIMEOUT, default="20s"
                ): cv.positive_time_period_milliseconds,
                cv.Optional(CONF_ON_READY): automation.validate_automation(
                    {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ReadyTrigger)}
                ),
                cv.Optional(CONF_ON_ERROR): automation.validate_automation(
                    {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ErrorTrigger)}
                ),
                **_COMMON,
            }
        ).extend(cv.COMPONENT_SCHEMA),
        BACKEND_NVS: cv.Schema(_COMMON),
    },
    key=CONF_BACKEND,
    default_type=BACKEND_STORAGE,
    lower=True,
)


def _final_validate(config: ConfigType) -> ConfigType:
    full = fv.full_config.get()
    if "esp32_ble" not in full and "usb_bluetooth" not in full:
        raise cv.Invalid(
            "bt_host persistence needs Bluedroid: configure esp32_ble or usb_bluetooth"
        )
    if config[CONF_BACKEND] == BACKEND_STORAGE and "storage" not in full:
        raise cv.Invalid("backend 'storage' needs a storage component")
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    if (gatt_cache := config.get(CONF_GATT_CACHE)) is not None:
        add_idf_sdkconfig_option("CONFIG_BT_GATTC_CACHE_NVS_FLASH", gatt_cache)
    if config[CONF_BACKEND] != BACKEND_STORAGE:
        return

    bt_override.request()
    request_storage_worker()
    cg.add_define("USE_BT_PERSISTENCE")

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_default_path(config[CONF_PATH]))
    cg.add(var.set_write_delay(config[CONF_WRITE_DELAY]))
    cg.add(var.set_storage_timeout(config[CONF_STORAGE_TIMEOUT]))
    for conf in config.get(CONF_ON_READY, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)
    for conf in config.get(CONF_ON_ERROR, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)


@automation.register_action(
    "bt_host.persistence_set_path",
    SetPathAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(BtPersistence),
            cv.Required(CONF_PATH): cv.templatable(_vfs_path),
        }
    ),
    synchronous=True,
)
async def set_path_action_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    template_ = await cg.templatable(config[CONF_PATH], args, cg.std_string)
    cg.add(var.set_path(template_))
    return var
