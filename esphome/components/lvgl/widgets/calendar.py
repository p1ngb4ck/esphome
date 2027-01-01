import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_DAY, CONF_ID, CONF_ITEMS, CONF_MONTH, CONF_YEAR
from esphome.core import ID, Lambda
from esphome.cpp_generator import ArrayInitializer

from ..defines import CONF_MAIN, add_lv_use, literal
from ..lv_validation import lv_int
from ..lvcode import LocalVariable, LvConditional, lv, lv_add, lv_expr
from ..types import LvType, char_ptr
from . import Widget, WidgetType

CONF_CALENDAR = "calendar"
CONF_TODAY_DATE = "today_date"
CONF_SHOWED_DATE = "showed_date"
CONF_HIGHLIGHTED_DATES = "highlighted_dates"
CONF_HEADER_MODE = "header_mode"
CONF_DAY_NAMES = "day_names"

HEADER_ARROW = "arrow"
HEADER_DROPDOWN = "dropdown"
HEADER_NONE = "none"


def _pressed_date(field: str):
    return lambda w: cg.RawExpression(
        "[](lv_obj_t *cal) { lv_calendar_date_t date{}; "
        f"lv_calendar_get_pressed_date(cal, &date); return date.{field}; }}({w.obj})"
    )


lv_calendar_t = LvType(
    "lv_calendar_t",
    largs=[
        (cg.uint16, "year"),
        (cg.uint8, "month"),
        (cg.uint8, "day"),
    ],
    lvalue=lambda w: [
        _pressed_date("year")(w),
        _pressed_date("month")(w),
        _pressed_date("day")(w),
    ],
    has_on_value=True,
)


def date_schema(required=False):
    """Schema for date specification (year, month, day)"""
    key = cv.Required if required else cv.Optional
    return cv.Schema(
        {
            key(CONF_YEAR): cv.int_range(min=1970, max=2099),
            key(CONF_MONTH): cv.int_range(min=1, max=12),
            key(CONF_DAY): cv.int_range(min=1, max=31),
        }
    )


def date_schema_templatable():
    """Schema for date specification with lambda support (for runtime updates)"""
    return cv.Schema(
        {
            cv.Optional(CONF_YEAR): lv_int,
            cv.Optional(CONF_MONTH): lv_int,
            cv.Optional(CONF_DAY): lv_int,
        }
    )


CALENDAR_MODIFY_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_TODAY_DATE): date_schema_templatable(),
        cv.Optional(CONF_SHOWED_DATE): date_schema_templatable(),
        cv.Optional(CONF_HIGHLIGHTED_DATES): cv.ensure_list(date_schema(required=True)),
    }
)

CALENDAR_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_TODAY_DATE): date_schema(),
        cv.Optional(CONF_SHOWED_DATE): date_schema(),
        cv.Optional(CONF_HIGHLIGHTED_DATES): cv.ensure_list(date_schema(required=True)),
        cv.Optional(CONF_HEADER_MODE, default=HEADER_ARROW): cv.one_of(
            HEADER_ARROW, HEADER_DROPDOWN, HEADER_NONE, lower=True
        ),
        cv.Optional(CONF_DAY_NAMES): cv.All(
            cv.ensure_list(cv.string), cv.Length(min=7, max=7)
        ),
    }
)


def _highlighted_dates(w: Widget, highlighted: list, name: str) -> None:
    dates = ArrayInitializer(
        *(
            ArrayInitializer(d[CONF_YEAR], d[CONF_MONTH], d[CONF_DAY])
            for d in highlighted
        )
    )
    lv_add(cg.RawStatement(f"static lv_calendar_date_t {name}[] = {dates};"))
    lv.calendar_set_highlighted_dates(w.obj, literal(name), len(highlighted))


async def _set_dates(w: Widget, config: dict, dates_name: str) -> None:
    if today := config.get(CONF_TODAY_DATE):
        year = await lv_int.process(today.get(CONF_YEAR, 2024))
        month = await lv_int.process(today.get(CONF_MONTH, 1))
        day = await lv_int.process(today.get(CONF_DAY, 1))
        if any(isinstance(today.get(k), Lambda) for k in (CONF_YEAR, CONF_MONTH, CONF_DAY)):
            with LocalVariable("_td_y", cg.int32, year, modifier="") as y_var:
                with LvConditional(literal(f"{y_var} > 0")):
                    lv.calendar_set_today_date(w.obj, y_var, month, day)
        else:
            lv.calendar_set_today_date(w.obj, year, month, day)

    if showed := config.get(CONF_SHOWED_DATE):
        year = await lv_int.process(showed.get(CONF_YEAR, 2024))
        month = await lv_int.process(showed.get(CONF_MONTH, 1))
        if any(isinstance(showed.get(k), Lambda) for k in (CONF_YEAR, CONF_MONTH)):
            with LocalVariable("_sd_y", cg.int32, year, modifier="") as y_var:
                with LvConditional(literal(f"{y_var} > 0")):
                    lv.calendar_set_month_shown(w.obj, y_var, month)
        else:
            lv.calendar_set_month_shown(w.obj, year, month)

    if highlighted := config.get(CONF_HIGHLIGHTED_DATES):
        _highlighted_dates(w, highlighted, dates_name)


class CalendarType(WidgetType):
    def __init__(self):
        super().__init__(
            CONF_CALENDAR,
            lv_calendar_t,
            (CONF_MAIN, CONF_ITEMS),
            CALENDAR_SCHEMA,
            modify_schema=CALENDAR_MODIFY_SCHEMA,
        )

    def part_targets(self, w: Widget, part: str) -> list[tuple[Widget, str]]:
        if part == CONF_ITEMS:
            return [(Widget(lv_expr.calendar_get_btnmatrix(w.obj), self), part)]
        return [(w, part)]

    async def to_code(self, w: Widget, config):
        """Generate code for calendar widget"""
        wid = str(config[CONF_ID])
        header = config.get(CONF_HEADER_MODE, HEADER_ARROW)
        if header == HEADER_ARROW:
            add_lv_use("calendar_header_arrow", "button")
            lv.calendar_add_header_arrow(w.obj)
        elif header == HEADER_DROPDOWN:
            add_lv_use("calendar_header_dropdown", "dropdown")
            lv.calendar_add_header_dropdown(w.obj)
            year_list = "\n".join(str(y) for y in range(2036, 2019, -1))
            lv.calendar_header_dropdown_set_year_list(w.obj, year_list)

        if day_names := config.get(CONF_DAY_NAMES):
            names = cg.static_const_array(
                ID(f"{wid}_day_names", is_declaration=True, type=char_ptr),
                ArrayInitializer(*day_names),
            )
            lv.calendar_set_day_names(w.obj, names)

        await _set_dates(w, config, f"{wid}_highlighted_dates")

    async def update_to_code(self, w: Widget, config: dict) -> None:
        await _set_dates(w, config, f"{w.obj}_hl_dates_upd")

    def get_uses(self):
        return ("buttonmatrix", "label")


calendar_spec = CalendarType()
