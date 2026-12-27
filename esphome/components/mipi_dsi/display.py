import importlib
import logging
import pkgutil
from typing import Any

from esphome import pins
import esphome.codegen as cg
from esphome.components import display, i2c
from esphome.components.const import (
    BYTE_ORDER_BIG,
    BYTE_ORDER_LITTLE,
    CONF_BYTE_ORDER,
    CONF_DRAW_ROUNDING,
)
from esphome.components import image
from esphome.components.display import CONF_SHOW_TEST_CARD
from esphome.components.esp32 import (
    VARIANT_ESP32P4,
    add_idf_sdkconfig_option,
    execute_from_psram,
    only_on_variant,
)
from esphome.components.mipi import (
    COLOR_ORDERS,
    CONF_COLOR_DEPTH,
    CONF_HSYNC_BACK_PORCH,
    CONF_HSYNC_FRONT_PORCH,
    CONF_HSYNC_PULSE_WIDTH,
    CONF_PCLK_FREQUENCY,
    CONF_PIXEL_MODE,
    CONF_USE_AXIS_FLIPS,
    CONF_VSYNC_BACK_PORCH,
    CONF_VSYNC_FRONT_PORCH,
    CONF_VSYNC_PULSE_WIDTH,
    DELAY_FLAG,
    I2C_FLAG,
    MODE_BGR,
    PIXEL_MODE_16BIT,
    PIXEL_MODE_24BIT,
    DriverChip,
    dimension_schema,
    flatten_sequence,
    get_color_depth,
    map_sequence,
    model_schema_extractor,
    power_of_two,
    requires_buffer,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_AUTO_CLEAR_ENABLED,
    CONF_BRIGHTNESS,
    CONF_COLOR_ORDER,
    CONF_DIMENSIONS,
    CONF_ENABLE_PIN,
    CONF_I2C_ID,
    CONF_ID,
    CONF_INIT_SEQUENCE,
    CONF_INVERT_COLORS,
    CONF_MODEL,
    CONF_RESET_PIN,
    CONF_ROTATION,
    CONF_TRANSFORM,
    CONF_WIDTH,
)
from esphome.core import CORE, ID
from esphome.final_validate import full_config
from esphome.types import ConfigType

from . import mipi_dsi_ns, models
from .models import (
    COMMAND_MODE_DCS,
    COMMAND_MODE_GENERIC,
    CONF_COMMAND_MODE,
    DsiDriverChip,
)

# Currently only ESP32-P4 is supported, so esp_ldo and psram are required
DEPENDENCIES = ["esp32", "esp_ldo", "psram"]
DOMAIN = "mipi_dsi"

LOGGER = logging.getLogger(DOMAIN)

MipiDsi = mipi_dsi_ns.class_("MipiDsi", display.Display, display.DisplayClient, cg.Component)
CONF_VIEW_ROTATION = "view_rotation"
ColorOrder = display.display_ns.enum("ColorMode")
ColorBitness = display.display_ns.enum("ColorBitness")

CONF_LANE_BIT_RATE = "lane_bit_rate"
CONF_LANES = "lanes"
CONF_FRAME_BUFFERS = "frame_buffers"
CONF_BOOT_IMAGE = "boot_image"
CONF_VIDEO_MODE = "video_mode"
CONF_FRAME_ACK = "frame_ack"
CONF_CONTINUOUS_CLOCK = "continuous_clock"
CONF_VIDEO_MODE_ONLY = "video_mode_only"
CONF_READ_REGISTERS = "read_registers"
CONF_EOTP = "eotp"
CONF_LP_HORIZONTAL_BLANKING = "lp_horizontal_blanking"
CONF_LP_VERTICAL_ACTIVE = "lp_vertical_active"

VIDEO_MODES = {
    "non_burst_sync_pulses": 0,
    "non_burst_sync_events": 1,
    "burst": 2,
}

DsiDriverChip("CUSTOM")

# Import all models dynamically from the models package

for module_info in pkgutil.iter_modules(models.__path__):
    importlib.import_module(f".models.{module_info.name}", package=__package__)

MODELS = DriverChip.get_models()

COLOR_DEPTHS = {
    16: ColorBitness.COLOR_BITNESS_565,
    24: ColorBitness.COLOR_BITNESS_888,
}


def display_schema() -> cv.Schema:
    return display.FULL_DISPLAY_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(MipiDsi),
            cv.Optional(CONF_VIEW_ROTATION, default=0): cv.one_of(0, 90, 180, 270, int=True),
            cv.Optional(CONF_DRAW_ROUNDING, default=2): power_of_two,
            cv.Optional(CONF_PIXEL_MODE, default=PIXEL_MODE_16BIT): cv.one_of(
                PIXEL_MODE_16BIT, PIXEL_MODE_24BIT, "16", "24", lower=True
            ),
            cv.Optional(CONF_COLOR_DEPTH, default="16"): cv.one_of(
                *[str(d) for d in COLOR_DEPTHS],
                *[f"{d}bit" for d in COLOR_DEPTHS],
                lower=True,
            ),
            cv.Optional(CONF_FRAME_BUFFERS, default=1): cv.int_range(1, 3),
            cv.Optional(CONF_BOOT_IMAGE): cv.use_id(image.Image_),
            cv.Optional(CONF_BYTE_ORDER, default=BYTE_ORDER_LITTLE): cv.one_of(
                BYTE_ORDER_LITTLE, BYTE_ORDER_BIG, lower=True
            ),
            cv.Optional(CONF_I2C_ID): cv.use_id(i2c.I2CBus),
        }
    )


def model_schema(config: ConfigType) -> cv.Schema:
    if CONF_MODEL not in config:
        return display_schema()
    model = MODELS[config[CONF_MODEL].upper()]
    transform = model.transform_schema()
    # CUSTOM model will need to provide a custom init sequence
    iseqconf = (
        cv.Required(CONF_INIT_SEQUENCE)
        if model.initsequence is None
        else cv.Optional(CONF_INIT_SEQUENCE)
    )
    # Dimensions are optional if the model has a default width
    cv_dimensions = cv.Optional if model.get_default(CONF_WIDTH) else cv.Required
    pixel_modes = (PIXEL_MODE_16BIT, PIXEL_MODE_24BIT, "16", "24")
    schema = display.FULL_DISPLAY_SCHEMA.extend(
        {
            model.option(CONF_RESET_PIN, cv.UNDEFINED): pins.gpio_output_pin_schema,
            cv.GenerateID(): cv.declare_id(MipiDsi),
            cv.Optional(CONF_VIEW_ROTATION, default=0): cv.one_of(0, 90, 180, 270, int=True),
            cv_dimensions(CONF_DIMENSIONS): dimension_schema(
                model.get_default(CONF_DRAW_ROUNDING, 1)
            ),
            **display.enable_pin_schema(model, config),
            model.option(CONF_COLOR_ORDER, MODE_BGR): cv.enum(COLOR_ORDERS, upper=True),
            model.option(CONF_DRAW_ROUNDING, 2): power_of_two,
            model.option(CONF_PIXEL_MODE, PIXEL_MODE_16BIT): cv.one_of(
                *pixel_modes, lower=True
            ),
            model.option(CONF_TRANSFORM, cv.UNDEFINED): transform,
            cv.Required(CONF_MODEL): cv.one_of(model.name, upper=True),
            model.option(CONF_INVERT_COLORS, False): cv.boolean,
            model.option(CONF_COLOR_DEPTH, "16"): cv.one_of(
                *[str(d) for d in COLOR_DEPTHS],
                *[f"{d}bit" for d in COLOR_DEPTHS],
                lower=True,
            ),
            model.option(CONF_USE_AXIS_FLIPS, True): cv.boolean,
            model.option(CONF_PCLK_FREQUENCY, "40MHz"): cv.All(
                cv.frequency, cv.Range(min=4e6, max=100e6)
            ),
            model.option(CONF_LANES, 2): cv.int_range(1, 2),
            model.option(CONF_VIDEO_MODE, "burst"): cv.one_of(*VIDEO_MODES, lower=True),
            model.option(CONF_FRAME_ACK, True): cv.boolean,
            model.option(CONF_CONTINUOUS_CLOCK, False): cv.boolean,
            model.option(CONF_VIDEO_MODE_ONLY, False): cv.boolean,
            model.option(CONF_EOTP, True): cv.boolean,
            model.option(CONF_LP_HORIZONTAL_BLANKING, True): cv.boolean,
            model.option(CONF_LP_VERTICAL_ACTIVE, True): cv.boolean,
            model.option(CONF_COMMAND_MODE, COMMAND_MODE_DCS): cv.one_of(
                COMMAND_MODE_DCS, COMMAND_MODE_GENERIC, lower=True
            ),
            model.option(CONF_READ_REGISTERS, []): cv.All(
                cv.ensure_list(cv.uint16_t), cv.Length(max=32)
            ),
            cv.Optional(CONF_FRAME_BUFFERS, default=1): cv.int_range(1, 3),
            cv.Optional(CONF_BOOT_IMAGE): cv.use_id(image.Image_),
            model.option(CONF_LANE_BIT_RATE, None): cv.All(
                cv.bps, cv.Range(min=100e6, max=3200e6)
            ),
            iseqconf: cv.ensure_list(map_sequence),
            model.option(CONF_BYTE_ORDER, BYTE_ORDER_LITTLE): cv.one_of(
                BYTE_ORDER_LITTLE, BYTE_ORDER_BIG, lower=True
            ),
            model.option(CONF_HSYNC_PULSE_WIDTH): cv.int_,
            model.option(CONF_HSYNC_BACK_PORCH): cv.int_,
            model.option(CONF_HSYNC_FRONT_PORCH): cv.int_,
            model.option(CONF_VSYNC_PULSE_WIDTH): cv.int_,
            model.option(CONF_VSYNC_BACK_PORCH): cv.int_,
            model.option(CONF_VSYNC_FRONT_PORCH): cv.int_,
        }
    )
    if any(
        isinstance(x, tuple) and x[0] == I2C_FLAG for x in model.initsequence or ()
    ):
        schema = schema.extend({cv.GenerateID(CONF_I2C_ID): cv.use_id(i2c.I2CBus)})
    # Allowed for every model so that schema extraction shows it; _config_schema rejects it where it is not supported
    return schema.extend({model.option(CONF_BRIGHTNESS, cv.UNDEFINED): cv.uint8_t})


def video_mode_sequence(model: DriverChip, config: ConfigType) -> list[tuple]:
    sequence = [*(model.initsequence or ()), *config.get(CONF_INIT_SEQUENCE, [])]
    return [x if isinstance(x, tuple) else (x,) for x in sequence]


@model_schema_extractor(MODELS, model_schema)
def _config_schema(config: ConfigType) -> ConfigType:
    config = cv.Schema(
        {
            cv.Optional(CONF_MODEL): cv.one_of(*MODELS, upper=True),
        },
        extra=cv.ALLOW_EXTRA,
    )(config)
    config = cv.All(cv.only_on_esp32, only_on_variant(supported=[VARIANT_ESP32P4]))(
        config
    )
    if CONF_MODEL not in config:
        config = display_schema()(config)
        display.add_metadata(
            config[CONF_ID],
            0,
            0,
            has_hardware_rotation=False,
            byte_order=config[CONF_BYTE_ORDER],
            has_writer=requires_buffer(config) or config.get(CONF_AUTO_CLEAR_ENABLED) is True,
            rotation=config.get(CONF_ROTATION, 0),
            draw_rounding=config[CONF_DRAW_ROUNDING],
        )
        return config
    # Check before the schema, which would fail on default pins of a missing expander
    model = MODELS[config[CONF_MODEL].upper()]
    model.check_requirements()
    config = model_schema(config)(config)
    if config[CONF_VIDEO_MODE_ONLY]:
        if config[CONF_INVERT_COLORS]:
            raise cv.Invalid(f"{CONF_VIDEO_MODE_ONLY} sends no commands, so no color inversion")
        if any(x[0] not in (DELAY_FLAG, I2C_FLAG) for x in video_mode_sequence(model, config)):
            raise cv.Invalid(f"{CONF_VIDEO_MODE_ONLY} allows only delays and I2C writes in the init sequence")
    if (
        CONF_BRIGHTNESS in config
        and model.get_default(CONF_BRIGHTNESS, None) is None
        and model.name != "CUSTOM"
    ):
        raise cv.Invalid(
            f"Display model {model.name} does not support setting brightness with a DSI command",
            path=[CONF_BRIGHTNESS],
        )
    width, height, _offset_width, _offset_height, _pad_width, _pad_height = (
        model.get_dimensions(config)
    )
    display.add_metadata(
        config[CONF_ID],
        width,
        height,
        has_hardware_rotation=False,
        byte_order=config[CONF_BYTE_ORDER],
        has_writer=requires_buffer(config)
        or config.get(CONF_AUTO_CLEAR_ENABLED) is True,
        rotation=config.get(CONF_ROTATION, 0),
        draw_rounding=config.get(CONF_DRAW_ROUNDING, 0),
    )
    return config


def _final_validate(config: ConfigType) -> None:
    global_config = full_config.get()
    models_for = {str(entry["display_id"]) for entry in global_config.get("mipi_dsi_model", [])}
    if CONF_MODEL not in config and str(config[CONF_ID]) not in models_for:
        raise cv.Invalid(
            f"'{CONF_MODEL}' is required here, or a mipi_dsi_model entry that gives this display its model",
            path=[CONF_MODEL],
        )

    from esphome.components.lvgl import DOMAIN as LVGL_DOMAIN

    if not requires_buffer(config) and LVGL_DOMAIN not in global_config:
        # If no drawing methods are configured, and LVGL is not enabled, show a test card
        config[CONF_SHOW_TEST_CARD] = True


CONFIG_SCHEMA = _config_schema
FINAL_VALIDATE_SCHEMA = _final_validate
PACKAGE_OPTION_SCHEMA = model_schema


async def to_code(config: ConfigType) -> None:
    # While flash is written (NVS, OTA) the cache is off; a DSI interrupt that waits for it makes the
    # panel miss a frame, seen as a white flash. Code run from PSRAM does not wait for the flash.
    if not execute_from_psram():
        add_idf_sdkconfig_option("CONFIG_LCD_DSI_ISR_CACHE_SAFE", True)

    color_depth = COLOR_DEPTHS[get_color_depth(config)]
    pixel_mode = int(config[CONF_PIXEL_MODE].removesuffix("bit"))
    if CONF_MODEL not in config:
        var = cg.new_Pvariable(config[CONF_ID], 0, 0, color_depth, pixel_mode)
        await _display_to_code(var, config)
        return
    model = MODELS[config[CONF_MODEL].upper()]
    width, height, _offset_width, _offset_height, _pad_width, _pad_height = (
        model.get_dimensions(config)
    )
    var = cg.new_Pvariable(config[CONF_ID], width, height, color_depth, pixel_mode)

    if config[CONF_VIDEO_MODE_ONLY]:
        sequence = flatten_sequence(video_mode_sequence(model, config))
    else:
        sequence = model.get_sequence(config)
    cg.add(var.set_video_mode_only(config[CONF_VIDEO_MODE_ONLY]))
    cg.add(var.set_model(config[CONF_MODEL]))
    table = cg.shared_progmem_array("mipi_dsi_init_sequence", cg.uint8, sequence)
    cg.add(var.set_init_sequence(table, len(sequence)))
    cg.add(var.set_invert_colors(config[CONF_INVERT_COLORS]))
    cg.add(var.set_hsync_pulse_width(config[CONF_HSYNC_PULSE_WIDTH]))
    cg.add(var.set_hsync_back_porch(config[CONF_HSYNC_BACK_PORCH]))
    cg.add(var.set_hsync_front_porch(config[CONF_HSYNC_FRONT_PORCH]))
    cg.add(var.set_vsync_pulse_width(config[CONF_VSYNC_PULSE_WIDTH]))
    cg.add(var.set_vsync_back_porch(config[CONF_VSYNC_BACK_PORCH]))
    cg.add(var.set_vsync_front_porch(config[CONF_VSYNC_FRONT_PORCH]))
    cg.add(var.set_pclk_frequency(config[CONF_PCLK_FREQUENCY] / 1.0e6))
    cg.add(var.set_lanes(int(config[CONF_LANES])))
    cg.add(var.set_video_mode(VIDEO_MODES[config[CONF_VIDEO_MODE]]))
    cg.add(var.set_frame_ack(config[CONF_FRAME_ACK]))
    cg.add(var.set_continuous_clock(config[CONF_CONTINUOUS_CLOCK]))
    cg.add(var.set_eotp(config[CONF_EOTP]))
    cg.add(var.set_lp_horizontal_blanking(config[CONF_LP_HORIZONTAL_BLANKING]))
    cg.add(var.set_lp_vertical_active(config[CONF_LP_VERTICAL_ACTIVE]))
    cg.add(
        var.set_generic_commands(config[CONF_COMMAND_MODE] == COMMAND_MODE_GENERIC)
    )
    if registers := config[CONF_READ_REGISTERS]:
        table = cg.shared_progmem_array("mipi_dsi_read_registers", cg.uint16, registers)
        cg.add(var.set_read_registers(table, len(registers)))
    cg.add(var.set_lane_bit_rate(config[CONF_LANE_BIT_RATE] / 1.0e6))
    await cg.add_pin(var.set_reset_pin, config.get(CONF_RESET_PIN))
    if enable_pin := config.get(CONF_ENABLE_PIN):
        enable = [await cg.gpio_pin_expression(pin) for pin in enable_pin]
        cg.add(var.set_enable_pins(enable))

    cg.add(var.set_hw_transforms(_transform_bits(model)))
    if model.rotation_as_transform(config):
        config[CONF_ROTATION] = 0
    await _display_to_code(var, config)


async def _display_to_code(var: cg.MockObj, config: ConfigType) -> None:
    cg.add(var.set_big_endian(config[CONF_BYTE_ORDER] == BYTE_ORDER_BIG))
    cg.add(var.set_frame_buffers(config[CONF_FRAME_BUFFERS]))
    if boot_image := config.get(CONF_BOOT_IMAGE):
        cg.add_define("USE_MIPI_DSI_BOOT_IMAGE")
        cg.add(var.set_boot_image(await cg.get_variable(boot_image)))
    if CONF_I2C_ID in config:
        cg.add(var.set_i2c_bus(await cg.get_variable(config[CONF_I2C_ID])))
    cg.add(var.set_view_rotation(config[CONF_VIEW_ROTATION]))
    cg.add(var.set_color_depths(_color_depth_mask(), get_color_depth(config)))
    cg.add(var.set_color_depth(str(config[CONF_COLOR_DEPTH])))
    await display.register_display(var, config)
    await display.add_writer(var, config)


ModelData = mipi_dsi_ns.struct("ModelData")


def _color_depth_mask() -> int:
    return sum({16: 0x01, 24: 0x02}[depth] for depth in COLOR_DEPTHS)


def _transform_bits(model: DriverChip) -> int:
    from esphome.const import CONF_MIRROR_X, CONF_MIRROR_Y, CONF_SWAP_XY

    supported = model.transforms
    return (
        (1 if CONF_MIRROR_X in supported else 0)
        | (2 if CONF_MIRROR_Y in supported else 0)
        | (4 if CONF_SWAP_XY in supported else 0)
    )


def model_config(name: str, config: ConfigType, index: int, settings: ConfigType) -> ConfigType | None:
    model = MODELS[name]
    if model.initsequence is None:
        return None
    needs_i2c = any(isinstance(x, tuple) and x[0] == I2C_FLAG for x in model.initsequence)
    if needs_i2c and CONF_I2C_ID not in settings and CONF_I2C_ID not in config:
        return None
    raw = {
        CONF_MODEL: name,
        CONF_ID: ID(f"{config[CONF_ID].id}_model_{index}", is_declaration=True, type=MipiDsi),
        CONF_COLOR_DEPTH: config[CONF_COLOR_DEPTH],
        CONF_PIXEL_MODE: config[CONF_PIXEL_MODE],
        CONF_BYTE_ORDER: config[CONF_BYTE_ORDER],
    }
    if needs_i2c and CONF_I2C_ID in config:
        raw[CONF_I2C_ID] = config[CONF_I2C_ID]
    raw.update(settings)
    if not needs_i2c:
        raw.pop(CONF_I2C_ID, None)
    from esphome.config import path_context

    token = path_context.set(["display", str(config[CONF_ID].id), "model", name])
    try:
        model.check_requirements()
        built = model_schema(raw)(raw)
    except (cv.Invalid, ValueError, KeyError, TypeError) as err:
        LOGGER.debug("mipi_dsi model %s not built into the package: %s", name, err)
        return None
    finally:
        path_context.reset(token)
    if built.get(CONF_LANE_BIT_RATE) is None:
        return None
    _name_ids(built, {declared.id for declared, _path in CORE.config.declare_ids})
    return built


def _name_ids(node: Any, used: set[str]) -> None:
    if isinstance(node, ID):
        if node.is_declaration and node.id is None:
            used.add(node.resolve(used))
    elif isinstance(node, dict):
        for value in node.values():
            _name_ids(value, used)
    elif isinstance(node, (list, tuple)):
        for value in node:
            _name_ids(value, used)


async def apply_model_code(
    var: cg.MockObj,
    name: str,
    config: ConfigType,
    index: int,
    settings: ConfigType,
    reset_pin: ConfigType | None = None,
) -> None:
    built = model_config(name, config, index, settings)
    if built is None:
        raise cv.Invalid(f"mipi_dsi model {name} cannot be built as a model package (needs an IO expander, "
                         f"an I2C bus or a lane bit rate the display config does not give)")
    if True:
        model = MODELS[name]
        slug = "".join(c if c.isalnum() else "_" for c in name.lower())
        width, height, *_ = model.get_dimensions(built)
        if built[CONF_VIDEO_MODE_ONLY]:
            sequence = flatten_sequence(video_mode_sequence(model, built))
        else:
            sequence = model.get_sequence(built)
        table = cg.shared_progmem_array(f"mipi_dsi_init_{slug}", cg.uint8, sequence)
        registers = built[CONF_READ_REGISTERS]
        read_table = (
            cg.shared_progmem_array(f"mipi_dsi_read_{slug}", cg.uint16, registers) if registers else cg.nullptr
        )
        data = cg.StructInitializer(
            ModelData,
            ("name", name),
            ("width", width),
            ("height", height),
            ("init_sequence", table),
            ("init_sequence_len", len(sequence)),
            ("hsync_pulse_width", built[CONF_HSYNC_PULSE_WIDTH]),
            ("hsync_back_porch", built[CONF_HSYNC_BACK_PORCH]),
            ("hsync_front_porch", built[CONF_HSYNC_FRONT_PORCH]),
            ("vsync_pulse_width", built[CONF_VSYNC_PULSE_WIDTH]),
            ("vsync_back_porch", built[CONF_VSYNC_BACK_PORCH]),
            ("vsync_front_porch", built[CONF_VSYNC_FRONT_PORCH]),
            ("pclk_frequency", built[CONF_PCLK_FREQUENCY] / 1.0e6),
            ("lane_bit_rate", built[CONF_LANE_BIT_RATE] / 1.0e6),
            ("lanes", int(built[CONF_LANES])),
            ("video_mode", VIDEO_MODES[built[CONF_VIDEO_MODE]]),
            ("frame_ack", built[CONF_FRAME_ACK]),
            ("continuous_clock", built[CONF_CONTINUOUS_CLOCK]),
            ("video_mode_only", built[CONF_VIDEO_MODE_ONLY]),
            ("eotp", built[CONF_EOTP]),
            ("lp_horizontal_blanking", built[CONF_LP_HORIZONTAL_BLANKING]),
            ("lp_vertical_active", built[CONF_LP_VERTICAL_ACTIVE]),
            ("generic_commands", built[CONF_COMMAND_MODE] == COMMAND_MODE_GENERIC),
            ("invert_colors", built[CONF_INVERT_COLORS]),
            ("read_registers", read_table),
            ("read_registers_count", len(registers)),
            ("transforms", _transform_bits(model)),
        )
        reset = cg.nullptr
        if reset_pin is None:
            reset_pin = built.get(CONF_RESET_PIN)
        if reset_pin is not None:
            reset = await cg.gpio_pin_expression(reset_pin)
        enable = [await cg.gpio_pin_expression(pin) for pin in built.get(CONF_ENABLE_PIN) or []]
        cg.add(var.apply_model(data, reset, enable))
