import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv

from .. import BTOffload

DEPENDENCIES = ["bt_offload"]

CONF_BT_OFFLOAD_ID = "bt_offload_id"

FIELDS = {
    "audio_connected": 0,
    "audio_streaming": 1,
    "audio_paging": 2,
    "audio_paired": 3,
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_BT_OFFLOAD_ID): cv.use_id(BTOffload),
        **{cv.Optional(name): binary_sensor.binary_sensor_schema() for name in FIELDS},
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_BT_OFFLOAD_ID])
    cg.add_define("USE_BT_OFFLOAD_BINARY_SENSOR")
    for name, field in FIELDS.items():
        if name in config:
            sens = await binary_sensor.new_binary_sensor(config[name])
            cg.add(parent.set_audio_binary_sensor(field, sens))
