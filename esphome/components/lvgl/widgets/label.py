import esphome.codegen as cg
from esphome.components.const import CONF_LABEL
import esphome.config_validation as cv
from esphome.const import CONF_TEXT
from esphome.core import CORE
from esphome.helpers import cpp_string_escape

from ..defines import (
    CONF_LONG_MODE,
    CONF_MAIN,
    CONF_RECOLOR,
    CONF_SCROLLBAR,
    CONF_SELECTED,
    LV_LONG_MODES,
    literal,
)
from ..lv_validation import lv_bool, lv_text
from ..lvcode import lv, lv_add, lv_obj
from ..schemas import TEXT_SCHEMA
from ..types import LvText
from . import Widget, WidgetType


CONF_EMPTY_TEXT = "empty_text"
CONF_PREFIX = "prefix"
CONF_SUFFIX = "suffix"


def _literal_text(value: str) -> str:
    if value and "runtime_language" in CORE.config:
        from esphome.components import runtime_language

        key = runtime_language.register_text(value)
        if key is not None:
            return str(runtime_language.text_expression(key))
    return cpp_string_escape(value)


def unbind_on_delete(obj, config) -> None:
    """For a label that an action can delete."""
    if "runtime_language" not in CORE.config or any(
        key in config for key in (CONF_EMPTY_TEXT, CONF_PREFIX, CONF_SUFFIX)
    ):
        return
    from esphome.components import runtime_language

    if runtime_language.register_text(config.get(CONF_TEXT)) is None:
        return
    lv_obj.add_event_cb(
        obj,
        runtime_language.runtime_language_ns.label_deleted,
        literal("LV_EVENT_DELETE"),
        literal("nullptr"),
    )


class LabelType(WidgetType):
    def __init__(self):
        super().__init__(
            CONF_LABEL,
            LvText("lv_label_t"),
            (CONF_MAIN, CONF_SCROLLBAR, CONF_SELECTED),
            {
                **TEXT_SCHEMA,
                cv.Optional(CONF_RECOLOR): lv_bool,
                cv.Optional(CONF_LONG_MODE): LV_LONG_MODES.one_of,
                cv.Optional(CONF_EMPTY_TEXT): cv.string,
                cv.Optional(CONF_PREFIX): cv.string,
                cv.Optional(CONF_SUFFIX): cv.string,
            },
        )

    async def to_code(self, w: Widget, config):
        """For a text object, create and set text"""
        await self._text_to_code(w, config, True)

    async def update_to_code(self, w: Widget, config):
        await self._text_to_code(w, config, False)

    async def _text_to_code(self, w: Widget, config, create: bool):
        if (value := config.get(CONF_TEXT)) is not None and (
            CONF_EMPTY_TEXT in config or CONF_PREFIX in config or CONF_SUFFIX in config
        ):
            text = await lv_text.process(value)
            lv_add(
                cg.RawExpression(
                    f"esphome::lvgl::label_set_text_or({w.obj}, {text}, "
                    f"{_literal_text(config.get(CONF_PREFIX, ''))}, "
                    f"{_literal_text(config.get(CONF_EMPTY_TEXT, ''))}, "
                    f"{_literal_text(config.get(CONF_SUFFIX, ''))})"
                )
            )
            value = None
        if value is not None:
            key = None
            if isinstance(value, str) and "runtime_language" in CORE.config:
                from esphome.components import runtime_language

                key = runtime_language.register_text(value)
            if key is None:
                await w.set_property(CONF_TEXT, await lv_text.process(value))
            elif create and str(config.get(CONF_LONG_MODE, "")).upper().endswith("DOT"):
                lv.label_set_text(w.obj, runtime_language.key_expression(key))
                lv_add(runtime_language.bind_expression(w.obj, key, True))
            elif create:
                lv.label_set_text_static(w.obj, runtime_language.key_expression(key))
                lv_add(runtime_language.bind_expression(w.obj, key))
            else:
                lv.label_set_text(w.obj, runtime_language.text_expression(key))
        await w.set_property(CONF_LONG_MODE, config)
        await w.set_property(CONF_RECOLOR, config, processor=lv_bool)


label_spec = LabelType()
