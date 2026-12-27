"""
LVGL v9.6 Window Widget Implementation

The window widget provides modal window functionality with:
- Title bar/header
- Content area
- Header buttons (close, minimize, etc.)
- Draggable window
"""

import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.core import CORE
from esphome.cpp_generator import MockObj
from esphome.cpp_types import nullptr

from ..defines import (
    CONF_BODY,
    CONF_HEADER_BUTTONS,
    CONF_MAIN,
    CONF_SRC,
    CONF_TITLE,
    CONF_WIDGETS,
    add_lv_use,
)
from ..lv_validation import lv_image, lv_int, lv_text
from ..lvcode import LocalVariable, lv, lv_assign, lv_expr, lv_obj, lv_Pvariable
from ..types import LvType, lv_obj_t, lvgl_ns
from . import Widget, WidgetType, add_widgets, lvgl_unit
from .button import button_spec, lv_button_t
from .obj import obj_spec

CONF_WIN = "win"
CONF_HEADER = "header"
CONF_HEADER_HEIGHT = "header_height"

lv_win_t = LvType("lv_win_t")

HEADER_BUTTON_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(lv_button_t),
        cv.Optional(CONF_SRC): lv_image,
    }
)

WIN_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_TITLE): lv_text,
        cv.Optional(CONF_HEADER_HEIGHT): lv_int,
        cv.Optional(CONF_HEADER_BUTTONS): cv.ensure_list(HEADER_BUTTON_SCHEMA),
    }
)


class WindowType(WidgetType):
    def __init__(self):
        super().__init__(
            CONF_WIN,
            lv_win_t,
            (CONF_MAIN, CONF_HEADER, CONF_BODY),
            WIN_SCHEMA,
            modify_schema={},
        )

    async def create_to_code(self, config: dict, parent: MockObj) -> Widget:
        outer_config = {k: v for k, v in config.items() if k != CONF_WIDGETS}
        w = await super().create_to_code(outer_config, parent)
        for widget in config.get(CONF_WIDGETS, ()):
            with CORE.codegen_unit(lvgl_unit(next(iter(widget.values())))):
                with LocalVariable(
                    "win_content", lv_obj_t, lv_expr.win_get_content(w.obj)
                ) as content:
                    await add_widgets(
                        Widget(content, obj_spec, {}), {CONF_WIDGETS: [widget]}
                    )
        return w

    async def to_code(self, w: Widget, config):
        """Generate C++ code for window widget configuration"""
        lv.win_add_title(w.obj, await lv_text.process(config[CONF_TITLE]))

        if (header_height := config.get(CONF_HEADER_HEIGHT)) is not None:
            lv_obj.set_height(
                lv_expr.win_get_header(w.obj), await lv_int.process(header_height)
            )

        for button_conf in config.get(CONF_HEADER_BUTTONS, ()):
            await self._add_header_button(w, button_conf)

    async def _add_header_button(self, w: Widget, button_conf):
        """Add a button to the window header"""
        if CONF_SRC in button_conf:
            add_lv_use("image")
            icon = lvgl_ns.image_dsc(await lv_image.process(button_conf[CONF_SRC]))
        else:
            icon = nullptr
        button_id = button_conf[CONF_ID]
        button_var = lv_Pvariable(lv_obj_t, button_id)
        lv_assign(button_var, lv_expr.win_add_button(w.obj, icon, 40))
        Widget.create(button_id, button_var, button_spec, button_conf)

    def get_uses(self):
        """Window widget uses button and label"""
        return ("button", "label")


win_spec = WindowType()
