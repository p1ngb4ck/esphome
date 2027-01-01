"""
LVGL Arc Label Widget
ESPHome compatible – LVGL 9.6
Native arclabel API (angle_start / angle_size / offset)
"""

import esphome.config_validation as cv
from esphome.const import CONF_HEIGHT, CONF_ROTATION, CONF_TEXT, CONF_WIDTH

from ..defines import CONF_END_ANGLE, CONF_MAIN, CONF_RADIUS, CONF_START_ANGLE
from ..lv_validation import angle, lv_angle_degrees, lv_text, pixels
from ..lvcode import lv
from ..types import LvType
from . import Widget, WidgetType

CONF_ARCLABEL = "arclabel"

lv_arclabel_t = LvType("lv_arclabel_t")

ARCLABEL_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_TEXT): lv_text,
        cv.Optional(CONF_RADIUS, default=100): pixels,
        cv.Optional(CONF_START_ANGLE, default=0): angle,
        cv.Optional(CONF_END_ANGLE, default=360): angle,
        cv.Optional(CONF_ROTATION, default=0): lv_angle_degrees,
    }
)


class ArcLabelType(WidgetType):
    def __init__(self):
        super().__init__(
            CONF_ARCLABEL,
            lv_arclabel_t,
            (CONF_MAIN,),
            ARCLABEL_SCHEMA,
            modify_schema={
                cv.Optional(CONF_TEXT): lv_text,
            },
        )

    async def to_code(self, w: Widget, config):
        lv.arclabel_set_text(w.obj, await lv_text.process(config[CONF_TEXT]))

        radius = await pixels.process(config[CONF_RADIUS])
        lv.arclabel_set_radius(w.obj, radius)

        start_angle = int(config[CONF_START_ANGLE])
        angle_size = int(config[CONF_END_ANGLE]) - start_angle
        if angle_size <= 0:
            angle_size += 360
        lv.arclabel_set_angle_start(w.obj, start_angle)
        lv.arclabel_set_angle_size(w.obj, angle_size)

        lv.arclabel_set_offset(w.obj, await lv_angle_degrees.process(config[CONF_ROTATION]))

        if (
            isinstance(radius, int)
            and CONF_WIDTH not in config
            and CONF_HEIGHT not in config
        ):
            size = radius * 2 + 40
            lv.obj_set_size(w.obj, size, size)

    async def update_to_code(self, w: Widget, config):
        if CONF_TEXT in config:
            lv.arclabel_set_text(w.obj, await lv_text.process(config[CONF_TEXT]))

    def get_uses(self):
        return ("label",)


arclabel_spec = ArcLabelType()
