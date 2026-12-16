"""
LVGL v9.6 Image Button Widget Implementation

The image button widget is a button that displays images for different states
(released, pressed, disabled, checked).
"""

import esphome.config_validation as cv
from esphome.cpp_types import nullptr

from ..defines import CONF_MAIN, literal
from ..lv_validation import lv_image
from ..lvcode import lv
from ..types import LvType, lvgl_ns
from . import Widget, WidgetType

CONF_IMGBTN = "imgbtn"
CONF_SRC_RELEASED = "src_released"
CONF_SRC_PRESSED = "src_pressed"
CONF_SRC_DISABLED = "src_disabled"
CONF_SRC_CHECKED_RELEASED = "src_checked_released"
CONF_SRC_CHECKED_PRESSED = "src_checked_pressed"
CONF_SRC_CHECKED_DISABLED = "src_checked_disabled"

lv_imagebutton_t = LvType("lv_imagebutton_t")

IMAGEBUTTON_STATES = (
    (CONF_SRC_RELEASED, "LV_IMAGEBUTTON_STATE_RELEASED"),
    (CONF_SRC_PRESSED, "LV_IMAGEBUTTON_STATE_PRESSED"),
    (CONF_SRC_DISABLED, "LV_IMAGEBUTTON_STATE_DISABLED"),
    (CONF_SRC_CHECKED_RELEASED, "LV_IMAGEBUTTON_STATE_CHECKED_RELEASED"),
    (CONF_SRC_CHECKED_PRESSED, "LV_IMAGEBUTTON_STATE_CHECKED_PRESSED"),
    (CONF_SRC_CHECKED_DISABLED, "LV_IMAGEBUTTON_STATE_CHECKED_DISABLED"),
)

IMGBTN_SCHEMA = cv.Schema(
    {cv.Optional(conf_key): lv_image for conf_key, _ in IMAGEBUTTON_STATES}
)


class ImageButtonType(WidgetType):
    def __init__(self):
        super().__init__(
            CONF_IMGBTN,
            lv_imagebutton_t,
            (CONF_MAIN,),
            IMGBTN_SCHEMA,
            modify_schema={},
            lv_name="imagebutton",
        )

    async def to_code(self, w: Widget, config):
        """Generate C++ code for image button widget configuration"""
        for conf_key, state_const in IMAGEBUTTON_STATES:
            if conf_key in config:
                img = lvgl_ns.image_dsc(await lv_image.process(config[conf_key]))
                lv.imagebutton_set_src(
                    w.obj, literal(state_const), nullptr, img, nullptr
                )

    def get_uses(self):
        """Image button uses image component"""
        return ("imagebutton", "image")


imgbtn_spec = ImageButtonType()
