from esphome import pins
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_INVERTED,
    CONF_MODE,
    CONF_NAME,
    CONF_NUMBER,
)
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType

DOMAIN = "io_expander"
DEPENDENCIES = ["package_manager"]
MULTI_CONF = True

CONF_CHIP = "chip"
CONF_EXPANDER_ID = "expander_id"
CONF_LEVELS = "levels"

PINS = {
    "xl9535": (*range(8), *range(10, 18)),
    "tca9555": range(16),
    "pca9554": range(8),
    "pca6416a": range(16),
    "pca9505": range(40),
    "pcf8574": range(8),
    "pcf8575": range(16),
    "mcp23008": range(8),
    "mcp23016": range(16),
    "mcp23017": range(16),
    "mcp23s08": range(8),
    "mcp23s17": range(16),
    "pi4ioe5v6408": range(8),
    "ch422g": range(12),
    "ch423": range(24),
    "sx1509": range(16),
    "max6956": range(4, 32),
    "waveshare_io_ch32v003": range(8),
}

IOExpander = cg.esphome_ns.namespace(DOMAIN).class_("IOExpander", cg.Component)
HubPin = cg.esphome_ns.namespace("package_manager").class_("HubPin", cg.GPIOPin)

_package_name = cv.All(cv.string_strict, cv.Length(min=1, max=23))

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(IOExpander),
        cv.Required(CONF_CHIP): cv.one_of(*PINS, lower=True),
        cv.Required(CONF_EXPANDER_ID): cv.use_id(cg.Component),
        cv.Required(CONF_NAME): _package_name,
        cv.Optional(CONF_LEVELS, default=""): cv.string_strict,
    }
).extend(cv.COMPONENT_SCHEMA)

PIN_SCHEMA = pins.gpio_base_schema(HubPin, cv.int_range(min=0, max=63)).extend(
    {cv.Required(DOMAIN): _package_name}
)


async def to_code(config: ConfigType) -> None:
    var = await cg.new_component(config)
    expander = await cg.get_variable(config[CONF_EXPANDER_ID])
    mask = sum(1 << pin for pin in PINS[config[CONF_CHIP]])
    cg.add(var.set_expander(expander, config[CONF_NAME], cg.RawExpression(f"{mask:#x}ULL")))
    cg.add(var.set_levels(config[CONF_LEVELS]))


@pins.PIN_SCHEMA_REGISTRY.register(DOMAIN, PIN_SCHEMA)
async def io_expander_pin_to_code(config: ConfigType) -> MockObj:
    var = cg.new_Pvariable(config[CONF_ID])
    cg.add(var.set_inverted(config[CONF_INVERTED]))
    cg.add(var.set_flags(pins.gpio_flags_expr(config[CONF_MODE])))
    cg.add(var.set_hub(config[DOMAIN], config[CONF_NUMBER]))
    return var
