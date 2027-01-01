import esphome.codegen as cg
from esphome.components.lvgl.lv_validation import is_lv_font, lv_font
import esphome.config_validation as cv
from esphome.const import CONF_NAME
from esphome.coroutine import CoroPriority, coroutine_with_priority
import esphome.final_validate as fv

DEPENDENCIES = ["lvgl"]
MULTI_CONF = True

CONF_VALUES = "values"
CONF_FONTS = "fonts"

lvgl_layout_ns = cg.esphome_ns.namespace("lvgl_layout")


def _font(value):
    if is_lv_font(value):
        raise cv.Invalid("an ESPHome font id is required")
    return lv_font(value)


CONFIG_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NAME): cv.one_of("small", "medium", "big", lower=True),
        cv.Optional(CONF_VALUES, default={}): cv.Schema(
            {cv.validate_id_name: cv.int_range(min=-(2**31), max=2**31 - 1)}
        ),
        cv.Optional(CONF_FONTS, default={}): cv.Schema({cv.validate_id_name: _font}),
    }
)


def _final_validate(config):
    fconf = fv.full_config.get()
    # As packages all layouts are built and one is installed
    if "package_manager" not in fconf and len(fconf.get("lvgl_layout") or []) > 1:
        raise cv.Invalid("only one lvgl_layout: the last would win")
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config):
    cg.add_global(cg.RawStatement('#include "esphome/components/lvgl/lvgl_layout.h"'))
    name = config[CONF_NAME]
    values = config[CONF_VALUES]
    fonts = config[CONF_FONTS]
    values_var = "nullptr"
    fonts_var = "nullptr"
    if values:
        values_var = f"lvgl_layout_{name}_values"
        entries = ", ".join(f'{{"{key}", {value}}}' for key, value in values.items())
        cg.add(
            cg.RawStatement(
                f"static const esphome::lvgl_layout::Value {values_var}[] = {{{entries}}};"
            )
        )
    if fonts:
        fonts_var = f"lvgl_layout_{name}_fonts"
        entries = ", ".join(f'{{"{key}", &{font.id}}}' for key, font in fonts.items())
        cg.add(
            cg.RawStatement(
                f"static const esphome::lvgl_layout::FontEntry {fonts_var}[] = {{{entries}}};"
            )
        )
    cg.add(
        lvgl_layout_ns.set_layout(
            name,
            cg.RawExpression(values_var),
            len(values),
            cg.RawExpression(fonts_var),
            len(fonts),
        )
    )
    cg.add_define("USE_LVGL_LAYOUT")
