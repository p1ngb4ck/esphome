import esphome.codegen as cg
from esphome.components import output
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_MAX_VALUE, CONF_VALUE
from esphome.types import ConfigType

from . import I2CDeviceComponent, i2c_device_ns

CONF_I2C_DEVICE_ID = "i2c_device_id"
CONF_POWER_ON = "power_on"
CONF_REGISTER = "register"
CONF_SET_BITS = "set_bits"

I2CDeviceOutput = i2c_device_ns.class_(
    "I2CDeviceOutput", output.FloatOutput, cg.Parented.template(I2CDeviceComponent)
)

POWER_ON_STEP = cv.Schema(
    {
        cv.Required(CONF_REGISTER): cv.hex_uint8_t,
        cv.Required(CONF_VALUE): cv.hex_uint8_t,
    }
)

CONFIG_SCHEMA = output.FLOAT_OUTPUT_SCHEMA.extend(
    {
        cv.Required(CONF_ID): cv.declare_id(I2CDeviceOutput),
        cv.GenerateID(CONF_I2C_DEVICE_ID): cv.use_id(I2CDeviceComponent),
        cv.Required(CONF_REGISTER): cv.hex_uint8_t,
        cv.Optional(CONF_MAX_VALUE, default=255): cv.int_range(min=1, max=255),
        cv.Optional(CONF_SET_BITS, default=0): cv.hex_uint8_t,
        cv.Optional(CONF_POWER_ON): cv.ensure_list(POWER_ON_STEP),
    }
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(
        config[CONF_ID],
        config[CONF_REGISTER],
        config[CONF_MAX_VALUE],
        config[CONF_SET_BITS],
    )
    await output.register_output(var, config)
    await cg.register_parented(var, config[CONF_I2C_DEVICE_ID])
    if steps := config.get(CONF_POWER_ON):
        cg.add(var.init_power_on(len(steps)))
        for step in steps:
            cg.add(var.add_power_on(step[CONF_REGISTER], step[CONF_VALUE]))
