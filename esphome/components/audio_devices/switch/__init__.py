import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG

from .. import CONF_AUDIO_DEVICES_ID, AudioDevices, audio_devices_ns

CONF_AUTOSWITCH = "autoswitch"
CONF_BLUETOOTH_AUTOSWITCH = "bluetooth_autoswitch"

OptionSwitch = audio_devices_ns.class_(
    "OptionSwitch", switch.Switch, cg.Component, cg.Parented.template(AudioDevices)
)

OPTIONS = {
    CONF_AUTOSWITCH: (False, "mdi:swap-horizontal"),
    CONF_BLUETOOTH_AUTOSWITCH: (True, "mdi:bluetooth-audio"),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_AUDIO_DEVICES_ID): cv.use_id(AudioDevices),
        **{
            cv.Optional(key): switch.switch_schema(
                OptionSwitch,
                default_restore_mode="DISABLED",
                entity_category=ENTITY_CATEGORY_CONFIG,
                icon=icon,
            ).extend(cv.COMPONENT_SCHEMA)
            for key, (_, icon) in OPTIONS.items()
        },
    }
)


async def to_code(config):
    for key, (bluetooth, _) in OPTIONS.items():
        if (conf := config.get(key)) is None:
            continue
        var = await switch.new_switch(conf)
        await cg.register_component(var, conf)
        await cg.register_parented(var, config[CONF_AUDIO_DEVICES_ID])
        cg.add(var.set_bluetooth(bluetooth))
