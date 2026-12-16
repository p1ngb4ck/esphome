import json
from pathlib import Path
import re

from esphome import codegen as cg, config_validation as cv
from esphome.const import CONF_FILE, CONF_HEIGHT, CONF_RAW_DATA_ID, CONF_WIDTH
from esphome.core import CORE

from .. import defines as df
from ..defines import CONF_MAIN, CONF_SRC
from ..lvcode import lv_add, lv_obj
from ..types import LvType, lvgl_ns
from . import Widget, WidgetType

CONF_SVG = "svg"
CONF_LOOP = "loop"

VectorWidget = lvgl_ns.class_("VectorWidget")
lv_canvas_t = LvType("lv_canvas_t")


def vector_source_path(suffixes: tuple[str, ...]):
    def validator(value):
        value = cv.string(value)
        if not value.startswith("/"):
            raise cv.Invalid(f"src must be a full path on a storage, e.g. /sdcard/picture{suffixes[0]}")
        if not value.lower().endswith(suffixes):
            raise cv.Invalid(f"src must end with {' or '.join(suffixes)}")
        return value

    return cv.All(cv.requires_component("storage"), validator)


def vector_file(value):
    return str(cv.file_(CORE.relative_config_path(cv.string(value))))


def _svg_size(text: str):
    match = re.search(r"viewBox\s*=\s*[\"']([^\"']*)[\"']", text)
    if match:
        parts = match.group(1).replace(",", " ").split()
        if len(parts) == 4:
            try:
                return round(float(parts[2])), round(float(parts[3]))
            except ValueError:
                pass
    width = re.search(r"\bwidth\s*=\s*[\"']?([\d.]+)", text)
    height = re.search(r"\bheight\s*=\s*[\"']?([\d.]+)", text)
    if width and height:
        return round(float(width.group(1))), round(float(height.group(1)))
    return None, None


def _lottie_size(text: str):
    data = json.loads(text)
    return data.get("w"), data.get("h")


def validate_vector_source(size_of):
    def validator(config):
        if (CONF_SRC in config) == (CONF_FILE in config):
            raise cv.Invalid("Give either 'src' (a file on a storage) or 'file' (built into the firmware)")
        if (CONF_WIDTH in config) != (CONF_HEIGHT in config):
            raise cv.Invalid("Give both 'width' and 'height', or neither")
        if CONF_WIDTH in config:
            return config
        if CONF_SRC in config:
            raise cv.Invalid("'width' and 'height' are needed with 'src'")
        try:
            width, height = size_of(Path(config[CONF_FILE]).read_text(encoding="utf-8"))
        except (OSError, ValueError) as err:
            raise cv.Invalid(f"Cannot read {config[CONF_FILE]}: {err}") from err
        if not width or not height:
            raise cv.Invalid(f"No size in {config[CONF_FILE]}: give 'width' and 'height'")
        config = dict(config)
        config[CONF_WIDTH] = int(width)
        config[CONF_HEIGHT] = int(height)
        return config

    return validator


def vector_schema(suffixes: tuple[str, ...], size_of, extra: dict | None = None):
    return cv.Schema(
        {
            cv.Optional(CONF_WIDTH): cv.int_range(min=1, max=4096),
            cv.Optional(CONF_HEIGHT): cv.int_range(min=1, max=4096),
            cv.Optional(CONF_SRC): vector_source_path(suffixes),
            cv.Optional(CONF_FILE): vector_file,
            cv.GenerateID(CONF_RAW_DATA_ID): cv.declare_id(cg.uint8),
            **(extra or {}),
        }
    ).add_extra(cv.All(cv.only_on_esp32, validate_vector_source(size_of)))


def vector_defines():
    cg.add_define("USE_LVGL_VECTOR")
    for define in ("LV_USE_THORVG", "LV_USE_VECTOR_GRAPHIC", "LV_USE_MATRIX", "LV_USE_FLOAT"):
        df.add_define(define, "1")
    df.add_define("LV_DRAW_SW_SUPPORT_ARGB8888_PREMULTIPLIED", "1")


def vector_to_code(w: Widget, config, animated: bool, loop: bool = False, auto_start: bool = False):
    vector_defines()
    width = config[CONF_WIDTH]
    height = config[CONF_HEIGHT]
    lv_obj.set_size(w.obj, width, height)
    data, data_len, path = cg.nullptr, 0, cg.nullptr
    if file := config.get(CONF_FILE):
        raw = Path(file).read_bytes()
        data = cg.progmem_array(config[CONF_RAW_DATA_ID], list(raw))
        data_len = len(raw)
    else:
        path = config[CONF_SRC]
    lv_add(VectorWidget.create(w.obj, data, data_len, path, width, height, animated, loop, auto_start))


class SvgType(WidgetType):
    vector = True

    def __init__(self):
        super().__init__(
            CONF_SVG,
            lv_canvas_t,
            (CONF_MAIN,),
            vector_schema((".svg",), _svg_size),
            modify_schema={},
            lv_name="canvas",
        )

    def get_uses(self):
        return ("CANVAS",)

    async def to_code(self, w: Widget, config):
        vector_to_code(w, config, animated=False)


svg_spec = SvgType()
