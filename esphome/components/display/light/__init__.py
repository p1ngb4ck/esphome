import esphome.codegen as cg
from esphome.components import light
from esphome.components.display import Display, display_ns
import esphome.config_validation as cv
from esphome.const import CONF_DISPLAY_ID, CONF_OUTPUT_ID
from esphome.types import ConfigType

DisplayBacklightLight = display_ns.class_("DisplayBacklightLight", light.LightOutput)

CONFIG_SCHEMA = light.BRIGHTNESS_ONLY_LIGHT_SCHEMA.extend(
    {
        cv.GenerateID(CONF_OUTPUT_ID): cv.declare_id(DisplayBacklightLight),
        cv.Required(CONF_DISPLAY_ID): cv.use_id(Display),
    }
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_OUTPUT_ID])
    await light.register_light(var, config)
    await cg.add_variable(var.set_display, config[CONF_DISPLAY_ID])
