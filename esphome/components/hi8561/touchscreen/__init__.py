from esphome import pins
import esphome.codegen as cg
from esphome.components import i2c, touchscreen
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_RESET_PIN
from esphome.types import ConfigType

from .. import hi8561_ns

HI8561Touchscreen = hi8561_ns.class_(
    "HI8561Touchscreen",
    touchscreen.Touchscreen,
    i2c.I2CDevice,
)

# Coordinates come in panel pixels; the size of the panel is not reported
CONFIG_SCHEMA = (
    touchscreen.touchscreen_schema(calibration_required=True)
    .extend(
        {
            cv.GenerateID(): cv.declare_id(HI8561Touchscreen),
            cv.Optional(CONF_RESET_PIN): pins.gpio_output_pin_schema,
        }
    )
    .extend(i2c.i2c_device_schema(0x68))
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await touchscreen.register_touchscreen(var, config)
    await i2c.register_i2c_device(var, config)
    await cg.add_pin(var.set_reset_pin, config.get(CONF_RESET_PIN))
