from esphome import pins
import esphome.codegen as cg
from esphome.components import i2c, output
from esphome.components.mipi_dsi import display as dsi
import esphome.config_validation as cv
from esphome.const import CONF_DISPLAY_ID, CONF_I2C_ID, CONF_ID, CONF_MODEL, CONF_RESET_PIN
from esphome.core import CORE

DEPENDENCIES = ["display"]
MULTI_CONF = True

CONF_BACKLIGHT_ID = "backlight_id"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_DISPLAY_ID): cv.use_id(dsi.MipiDsi),
        cv.Required(CONF_MODEL): cv.one_of(*dsi.MODELS, upper=True),
        cv.Optional(CONF_BACKLIGHT_ID): cv.use_id(output.FloatOutput),
        cv.Optional(CONF_I2C_ID): cv.use_id(i2c.I2CBus),
        cv.Optional(CONF_RESET_PIN): pins.gpio_output_pin_schema,
    },
    extra=cv.ALLOW_EXTRA,
)


async def to_code(config):
    var = await cg.get_variable(config[CONF_DISPLAY_ID])
    display_conf = next(
        conf
        for conf in CORE.config.get("display", [])
        if conf.get(CONF_ID) is not None and conf[CONF_ID].id == config[CONF_DISPLAY_ID].id
    )
    name = config[CONF_MODEL].upper()
    settings = {
        key: value
        for key, value in config.items()
        if key not in (CONF_DISPLAY_ID, CONF_MODEL, CONF_BACKLIGHT_ID, CONF_RESET_PIN)
    }
    await dsi.apply_model_code(
        var, name, display_conf, sorted(dsi.MODELS).index(name), settings, config.get(CONF_RESET_PIN)
    )
    if CONF_I2C_ID in config:
        cg.add(var.set_i2c_bus(await cg.get_variable(config[CONF_I2C_ID])))
    if CONF_BACKLIGHT_ID in config:
        cg.add(var.set_backlight(await cg.get_variable(config[CONF_BACKLIGHT_ID])))
