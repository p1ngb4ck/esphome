import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG

from .. import CONF_AUDIO_DEVICES_ID, AudioDevices, audio_devices_ns

PrioritySelect = audio_devices_ns.class_(
    "PrioritySelect", select.Select, cg.Component, cg.Parented.template(AudioDevices)
)

CONFIG_SCHEMA = (
    select.select_schema(
        PrioritySelect,
        entity_category=ENTITY_CATEGORY_CONFIG,
        icon="mdi:sort",
    )
    .extend(
        {
            cv.GenerateID(CONF_AUDIO_DEVICES_ID): cv.use_id(AudioDevices),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config):
    var = await select.new_select(config, options=[])
    await cg.register_component(var, config)
    await cg.register_parented(var, config[CONF_AUDIO_DEVICES_ID])
