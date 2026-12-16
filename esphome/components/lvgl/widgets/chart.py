"""
LVGL v9.6 Chart Widget Implementation

The chart widget displays data visualization with support for:
- LINE charts: Connected line series
- BAR charts: Vertical or horizontal bars
- SCATTER charts: Point-based data
- CURVE charts: Smooth Bézier curves (requires Vector Graphics/ThorVG)
- Multiple series per chart
- Configurable axes and division lines
- Cursors for point selection
"""

from esphome import automation
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import (
    CONF_COLOR,
    CONF_DIRECTION,
    CONF_ID,
    CONF_ITEMS,
    CONF_MAX_VALUE,
    CONF_MIN_VALUE,
    CONF_TYPE,
    CONF_VALUE,
)

from ..automation import action_to_code
from ..defines import CONF_CURSOR, CONF_INDICATOR, CONF_MAIN, CONF_SCROLLBAR, literal
from ..lv_validation import lv_color, lv_int
from ..lvcode import lv, lv_assign, lv_expr, lv_global, lv_Pvariable
from ..types import LvType
from . import Widget, WidgetType, get_widgets

CONF_CHART = "chart"
CONF_SERIES = "series"
CONF_POINT_COUNT = "point_count"
CONF_POINTS = "points"
CONF_DIV_LINE_COUNT = "div_line_count"
CONF_AXIS_PRIMARY_Y = "axis_primary_y"
CONF_AXIS_SECONDARY_Y = "axis_secondary_y"
CONF_AXIS_PRIMARY_X = "axis_primary_x"
CONF_AXIS_SECONDARY_X = "axis_secondary_x"
CONF_UPDATE_MODE = "update_mode"

lv_chart_t = LvType(
    "lv_chart_t",
    largs=[(cg.int32, "point_index")],
    lvalue=lambda w: lv_expr.chart_get_pressed_point(w.obj),
    has_on_value=True,
)
lv_chart_series_t = cg.global_ns.struct("lv_chart_series_t")
lv_chart_cursor_t = cg.global_ns.struct("lv_chart_cursor_t")

CURSOR_DIRECTIONS = {
    "NONE": "LV_DIR_NONE",
    "LEFT": "LV_DIR_LEFT",
    "RIGHT": "LV_DIR_RIGHT",
    "TOP": "LV_DIR_TOP",
    "BOTTOM": "LV_DIR_BOTTOM",
    "HOR": "LV_DIR_HOR",
    "VER": "LV_DIR_VER",
    "ALL": "LV_DIR_ALL",
}

CHART_TYPE_NONE = "NONE"
CHART_TYPE_LINE = "LINE"
CHART_TYPE_BAR = "BAR"
CHART_TYPE_SCATTER = "SCATTER"
CHART_TYPE_CURVE = "CURVE"

CHART_TYPES = {
    CHART_TYPE_NONE: "LV_CHART_TYPE_NONE",
    CHART_TYPE_LINE: "LV_CHART_TYPE_LINE",
    CHART_TYPE_BAR: "LV_CHART_TYPE_BAR",
    CHART_TYPE_SCATTER: "LV_CHART_TYPE_SCATTER",
    CHART_TYPE_CURVE: "LV_CHART_TYPE_CURVE",
}

UPDATE_MODE_SHIFT = "SHIFT"
UPDATE_MODE_CIRCULAR = "CIRCULAR"

UPDATE_MODES = {
    UPDATE_MODE_SHIFT: "LV_CHART_UPDATE_MODE_SHIFT",
    UPDATE_MODE_CIRCULAR: "LV_CHART_UPDATE_MODE_CIRCULAR",
}

CONF_AXIS = "axis"
CHART_AXES = {
    "PRIMARY_Y": "LV_CHART_AXIS_PRIMARY_Y",
    "SECONDARY_Y": "LV_CHART_AXIS_SECONDARY_Y",
    "PRIMARY_X": "LV_CHART_AXIS_PRIMARY_X",
    "SECONDARY_X": "LV_CHART_AXIS_SECONDARY_X",
}

CONF_DIV_LINE_COUNT_HOR = "div_line_count_hor"
CONF_DIV_LINE_COUNT_VER = "div_line_count_ver"
CONF_X_POINTS = "x_points"
CONF_Y_POINTS = "y_points"
CONF_POINT_INDEX = "point_index"
CONF_X_VALUE = "x_value"
CONF_Y_VALUE = "y_value"

CONF_CURSORS = "cursors"
CONF_CURSOR_ID = "cursor_id"

AXIS_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_MIN_VALUE): lv_int,
        cv.Optional(CONF_MAX_VALUE): lv_int,
        cv.Optional(CONF_DIV_LINE_COUNT): cv.int_range(min=0, max=255),
    }
)

CURSOR_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.declare_id(lv_chart_cursor_t),
        cv.Optional(CONF_COLOR, default=0xFF0000): lv_color,
        cv.Optional(CONF_DIRECTION, default="ALL"): cv.enum(
            CURSOR_DIRECTIONS, upper=True
        ),
    }
)

SERIES_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.declare_id(lv_chart_series_t),
        cv.Optional(CONF_COLOR): lv_color,
        cv.Optional(CONF_AXIS, default="PRIMARY_Y"): cv.enum(CHART_AXES, upper=True),
        cv.Optional(CONF_POINTS): cv.ensure_list(lv_int),
        cv.Optional(CONF_X_POINTS): cv.ensure_list(lv_int),
        cv.Optional(CONF_Y_POINTS): cv.ensure_list(lv_int),
    }
)

CHART_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_TYPE, default=CHART_TYPE_LINE): cv.enum(
            CHART_TYPES, upper=True
        ),
        cv.Optional(CONF_POINT_COUNT, default=10): cv.int_range(min=1, max=4096),
        cv.Optional(CONF_UPDATE_MODE, default=UPDATE_MODE_SHIFT): cv.enum(
            UPDATE_MODES, upper=True
        ),
        cv.Optional(CONF_DIV_LINE_COUNT_HOR, default=3): cv.int_range(min=0, max=255),
        cv.Optional(CONF_DIV_LINE_COUNT_VER, default=5): cv.int_range(min=0, max=255),
        cv.Optional(CONF_SERIES): cv.ensure_list(SERIES_SCHEMA),
        cv.Optional(CONF_AXIS_PRIMARY_Y): AXIS_SCHEMA,
        cv.Optional(CONF_AXIS_SECONDARY_Y): AXIS_SCHEMA,
        cv.Optional(CONF_AXIS_PRIMARY_X): AXIS_SCHEMA,
        cv.Optional(CONF_AXIS_SECONDARY_X): AXIS_SCHEMA,
        cv.Optional(CONF_CURSORS): cv.ensure_list(CURSOR_SCHEMA),
    }
)


class ChartType(WidgetType):
    def __init__(self):
        super().__init__(
            CONF_CHART,
            lv_chart_t,
            (CONF_MAIN, CONF_ITEMS, CONF_INDICATOR, CONF_CURSOR, CONF_SCROLLBAR),
            CHART_SCHEMA,
            modify_schema={},
        )

    async def to_code(self, w: Widget, config):
        """Generate C++ code for chart widget configuration"""
        lv.chart_set_type(w.obj, literal(CHART_TYPES[config[CONF_TYPE]]))
        lv.chart_set_point_count(w.obj, config[CONF_POINT_COUNT])
        lv.chart_set_update_mode(w.obj, literal(UPDATE_MODES[config[CONF_UPDATE_MODE]]))
        lv.chart_set_div_line_count(
            w.obj, config[CONF_DIV_LINE_COUNT_HOR], config[CONF_DIV_LINE_COUNT_VER]
        )

        for axis_key, axis_const in (
            (CONF_AXIS_PRIMARY_Y, "LV_CHART_AXIS_PRIMARY_Y"),
            (CONF_AXIS_SECONDARY_Y, "LV_CHART_AXIS_SECONDARY_Y"),
            (CONF_AXIS_PRIMARY_X, "LV_CHART_AXIS_PRIMARY_X"),
            (CONF_AXIS_SECONDARY_X, "LV_CHART_AXIS_SECONDARY_X"),
        ):
            await self._configure_axis(w, config, axis_key, axis_const)

        for series in config.get(CONF_SERIES, ()):
            await self._add_series(w, series)

        for cursor in config.get(CONF_CURSORS, ()):
            await self._add_cursor(w, cursor)

    async def _configure_axis(self, w: Widget, config, axis_key, axis_const):
        """Configure a specific axis range"""
        if axis_config := config.get(axis_key):
            if CONF_MIN_VALUE in axis_config and CONF_MAX_VALUE in axis_config:
                min_val = await lv_int.process(axis_config[CONF_MIN_VALUE])
                max_val = await lv_int.process(axis_config[CONF_MAX_VALUE])
                lv.chart_set_axis_range(w.obj, literal(axis_const), min_val, max_val)

    async def _add_series(self, w: Widget, series_config):
        """Add a data series to the chart"""
        if CONF_COLOR in series_config:
            color = await lv_color.process(series_config[CONF_COLOR])
        else:
            color = literal("lv_palette_main(LV_PALETTE_RED)")
        axis = literal(CHART_AXES[series_config[CONF_AXIS]])
        series_var = lv_Pvariable(lv_chart_series_t, series_config[CONF_ID])
        lv_assign(series_var, lv_expr.chart_add_series(w.obj, color, axis))

        x_points = series_config.get(CONF_X_POINTS)
        y_points = series_config.get(CONF_Y_POINTS)
        if x_points and y_points:
            for i, (x_val, y_val) in enumerate(zip(x_points, y_points)):
                x = await lv_int.process(x_val)
                y = await lv_int.process(y_val)
                lv.chart_set_series_value_by_id2(w.obj, series_var, i, x, y)
            lv.chart_refresh(w.obj)
        elif points := series_config.get(CONF_POINTS):
            for point_value in points:
                point = await lv_int.process(point_value)
                lv.chart_set_next_value(w.obj, series_var, point)

    async def _add_cursor(self, w: Widget, cursor_config):
        """Add a cursor to the chart for point selection"""
        color = await lv_color.process(cursor_config[CONF_COLOR])
        direction = literal(CURSOR_DIRECTIONS[cursor_config[CONF_DIRECTION]])
        cursor_var = lv_Pvariable(lv_chart_cursor_t, cursor_config[CONF_ID])
        lv_assign(cursor_var, lv_expr.chart_add_cursor(w.obj, color, direction))

    def get_uses(self):
        """Chart widget uses label for axis labels"""
        return ("label",)


chart_spec = ChartType()

CONF_SERIES_ID = "series_id"

CHART_SET_NEXT_VALUE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(lv_chart_t),
        cv.Required(CONF_SERIES_ID): cv.use_id(lv_chart_series_t),
        cv.Required(CONF_VALUE): lv_int,
    }
)


@automation.register_action(
    "lvgl.chart.set_next_value",
    automation.ApplyAction,
    CHART_SET_NEXT_VALUE_SCHEMA,
    synchronous=True,
)
async def chart_set_next_value(config, action_id, template_arg, args):
    """Add a data point to a chart series using SHIFT or CIRCULAR mode"""
    widgets = await get_widgets(config)
    series = await lv_global(config[CONF_SERIES_ID])

    async def do_set_next_value(w: Widget):
        lv.chart_set_next_value(w.obj, series, await lv_int.process(config[CONF_VALUE]))
        lv.chart_refresh(w.obj)

    return await action_to_code(widgets, do_set_next_value, action_id, template_arg, args)


@automation.register_action(
    "lvgl.chart.refresh",
    automation.ApplyAction,
    cv.maybe_simple_value(
        {
            cv.Required(CONF_ID): cv.use_id(lv_chart_t),
        },
        key=CONF_ID,
    ),
    synchronous=True,
)
async def chart_refresh(config, action_id, template_arg, args):
    """Refresh the chart to update display after data changes"""
    widgets = await get_widgets(config)

    async def do_refresh(w: Widget):
        lv.chart_refresh(w.obj)

    return await action_to_code(widgets, do_refresh, action_id, template_arg, args)


CHART_SET_VALUE_BY_ID_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(lv_chart_t),
        cv.Required(CONF_SERIES_ID): cv.use_id(lv_chart_series_t),
        cv.Required(CONF_POINT_INDEX): lv_int,
        cv.Required(CONF_VALUE): lv_int,
    }
)


@automation.register_action(
    "lvgl.chart.set_value_by_id",
    automation.ApplyAction,
    CHART_SET_VALUE_BY_ID_SCHEMA,
    synchronous=True,
)
async def chart_set_value_by_id(config, action_id, template_arg, args):
    """Set a specific point value by index (useful for animations)"""
    widgets = await get_widgets(config)
    series = await lv_global(config[CONF_SERIES_ID])

    async def do_set_value(w: Widget):
        lv.chart_set_series_value_by_id(
            w.obj,
            series,
            await lv_int.process(config[CONF_POINT_INDEX]),
            await lv_int.process(config[CONF_VALUE]),
        )
        lv.chart_refresh(w.obj)

    return await action_to_code(widgets, do_set_value, action_id, template_arg, args)


CHART_SET_VALUE_BY_ID2_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(lv_chart_t),
        cv.Required(CONF_SERIES_ID): cv.use_id(lv_chart_series_t),
        cv.Required(CONF_POINT_INDEX): lv_int,
        cv.Required(CONF_X_VALUE): lv_int,
        cv.Required(CONF_Y_VALUE): lv_int,
    }
)


@automation.register_action(
    "lvgl.chart.set_value_by_id2",
    automation.ApplyAction,
    CHART_SET_VALUE_BY_ID2_SCHEMA,
    synchronous=True,
)
async def chart_set_value_by_id2(config, action_id, template_arg, args):
    """Set X and Y values for scatter chart point by index."""
    widgets = await get_widgets(config)
    series = await lv_global(config[CONF_SERIES_ID])

    async def do_set_value2(w: Widget):
        lv.chart_set_series_value_by_id2(
            w.obj,
            series,
            await lv_int.process(config[CONF_POINT_INDEX]),
            await lv_int.process(config[CONF_X_VALUE]),
            await lv_int.process(config[CONF_Y_VALUE]),
        )
        lv.chart_refresh(w.obj)

    return await action_to_code(widgets, do_set_value2, action_id, template_arg, args)


CONF_SERIES_COLOR = "series_color"
CHART_SET_SERIES_COLOR_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(lv_chart_t),
        cv.Required(CONF_SERIES_ID): cv.use_id(lv_chart_series_t),
        cv.Required(CONF_SERIES_COLOR): lv_color,
    }
)


@automation.register_action(
    "lvgl.chart.set_series_color",
    automation.ApplyAction,
    CHART_SET_SERIES_COLOR_SCHEMA,
    synchronous=True,
)
async def chart_set_series_color(config, action_id, template_arg, args):
    """Change the color of a chart series dynamically"""
    widgets = await get_widgets(config)
    series = await lv_global(config[CONF_SERIES_ID])

    async def do_set_color(w: Widget):
        color = await lv_color.process(config[CONF_SERIES_COLOR])
        lv.chart_set_series_color(w.obj, series, color)
        lv.chart_refresh(w.obj)

    return await action_to_code(widgets, do_set_color, action_id, template_arg, args)


CHART_SET_CURSOR_POINT_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(lv_chart_t),
        cv.Required(CONF_CURSOR_ID): cv.use_id(lv_chart_cursor_t),
        cv.Required(CONF_SERIES_ID): cv.use_id(lv_chart_series_t),
        cv.Required(CONF_POINT_INDEX): lv_int,
    }
)


@automation.register_action(
    "lvgl.chart.set_cursor_point",
    automation.ApplyAction,
    CHART_SET_CURSOR_POINT_SCHEMA,
    synchronous=True,
)
async def chart_set_cursor_point(config, action_id, template_arg, args):
    """Move a cursor to a specific point on a series"""
    widgets = await get_widgets(config)
    cursor = await lv_global(config[CONF_CURSOR_ID])
    series = await lv_global(config[CONF_SERIES_ID])

    async def do_set_cursor(w: Widget):
        lv.chart_set_cursor_point(
            w.obj, cursor, series, await lv_int.process(config[CONF_POINT_INDEX])
        )
        lv.chart_refresh(w.obj)

    return await action_to_code(widgets, do_set_cursor, action_id, template_arg, args)
