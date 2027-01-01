from collections.abc import Callable
from typing import Any

from esphome import automation
from esphome.automation import ApplyAction
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import (
    CONF_ACTION,
    CONF_GROUP,
    CONF_HIDDEN,
    CONF_ID,
    CONF_NAME,
    CONF_POSITION,
    CONF_ROTATION,
    CONF_TIMEOUT,
    CONF_Y,
)
from esphome.core import CORE, EsphomeError, Lambda
from esphome.cpp_generator import MockObj, StaticCastExpression
from esphome.cpp_types import nullptr

from .defines import (
    CONF_BG_OPA,
    CONF_BOTTOM_LAYER,
    CONF_EDITING,
    CONF_FREEZE,
    CONF_LAYOUT,
    CONF_LVGL_ID,
    CONF_MAIN,
    CONF_OBJ,
    CONF_SCROLLBAR,
    CONF_SHOW_SNOW,
    CONF_TOP_LAYER,
    CONF_WIDGETS,
    PARTS,
    add_warning,
    get_focused_widgets,
    get_options,
    get_refreshed_widgets,
    literal,
)
from .layout import layout_validator
from .lv_validation import lv_bool, lv_milliseconds, lv_rotation
from .lvcode import (
    UPDATE_EVENT,
    LvglComponent,
    LambdaContext,
    LocalVariable,
    LvConditional,
    add_line_marks,
    context_action,
    lv,
    lv_add,
    lv_expr,
    lv_global,
    lv_obj,
    lvgl_parent,
)
from .schemas import (
    ALL_STYLES,
    DISP_BG_SCHEMA,
    LIST_ACTION_SCHEMA,
    LVGL_SCHEMA,
    base_update_schema,
    part_schema,
)
from .types import (
    LV_STATE,
    lv_group_t,
    lv_obj_base_t,
    lv_obj_t,
    lv_pseudo_button_t,
    lv_style_t,
    lvgl_ns,
)
from .widgets import (
    Widget,
    WidgetType,
    add_widgets,
    get_screen_active,
    get_widgets,
    lvgl_unit,
    set_obj_properties,
)

# Widgets that are used in a focused/refreshed action are tracked in
# ``CORE.data`` (under the lvgl domain) so the state is cleared between
# successive compilations / unit tests via ``CORE.reset()``.


async def _layer_to_code(name: str, layer, conf):
    with LocalVariable(name, lv_obj_t, layer) as layer_obj:
        await set_obj_properties(Widget(layer_obj, layer_spec, conf), conf)
    for widget in conf.get(CONF_WIDGETS, ()):
        with CORE.codegen_unit(lvgl_unit(next(iter(widget.values())))):
            with LocalVariable(name, lv_obj_t, layer) as layer_obj:
                await add_widgets(Widget(layer_obj, layer_spec, conf), {CONF_WIDGETS: [widget]})


async def layers_to_code(lv_component, config):
    if top_conf := config.get(CONF_TOP_LAYER):
        await _layer_to_code(
            "top_layer", lv_expr.display_get_layer_top(lv_component.get_disp()), top_conf
        )
    if bottom_conf := config.get(CONF_BOTTOM_LAYER):
        await _layer_to_code(
            "bottom_layer", lv_expr.display_get_layer_bottom(lv_component.get_disp()), bottom_conf
        )


async def lvgl_update(lv_component, config):
    bottom = {k.removeprefix("disp_"): v for k, v in config.items() if k in DISP_PROPS}
    if not bottom:
        return
    plural = len(bottom) != 1
    add_warning(
        "The propert"
        + ("ies " if plural else "y ")
        + "'"
        + "','".join(k for k in config if k in DISP_PROPS)
        + "'"
        + (" are " if plural else " is ")
        + "deprecated, use 'bottom_layer' instead."
    )
    # Preserve default opacity from 8.x
    if CONF_BG_OPA not in bottom:
        bottom[CONF_BG_OPA] = 1.0
    await layers_to_code(lv_component, {CONF_BOTTOM_LAYER: bottom})


async def action_to_code(
    widgets: list[Widget],
    action: Callable[[Widget], Any],
    action_id,
    template_arg,
    args,
):
    async with LambdaContext(parameters=args, where=action_id) as context:
        for widget in widgets:
            await action(widget)
    return await context_action(context, action_id, template_arg, args)


async def update_to_code(config, action_id, template_arg, args):
    async def do_update(widget: Widget):
        await set_obj_properties(widget, config)
        await widget.type.update_to_code(widget, config)
        if (
            widget.type.w_type.value_property is not None
            and widget.type.w_type.value_property in config
        ):
            lv_obj.send_event(widget.obj, UPDATE_EVENT, nullptr)

    widgets = await get_widgets(config[CONF_ID])
    return await action_to_code(widgets, do_update, action_id, template_arg, args)


automation.register_apply_condition(
    "lvgl.is_paused", LVGL_SCHEMA, "is_paused()", id_key=CONF_LVGL_ID
)
automation.register_apply_condition(
    "lvgl.is_idle",
    LVGL_SCHEMA.extend(
        {
            cv.Required(CONF_TIMEOUT): cv.templatable(
                lv_milliseconds,
            )
        }
    ),
    automation.ApplyCall(
        "is_idle({})",
        ((CONF_TIMEOUT, cg.uint32, lambda _, v: str(v.total_milliseconds)),),
    ),
    id_key=CONF_LVGL_ID,
)


def _validate_rotation(value):
    # Note that we need rotation
    get_options()[CONF_ROTATION] = True
    return lv_rotation(value)


@automation.register_action(
    "lvgl.display.set_rotation",
    ApplyAction,
    cv.maybe_simple_value(
        LVGL_SCHEMA.extend(
            {
                cv.Required(CONF_ROTATION): _validate_rotation,
            }
        ),
        key=CONF_ROTATION,
    ),
    synchronous=True,
)
async def lvgl_set_rotation(config, action_id, template_arg, args):
    lv_comp = await lvgl_parent(config)
    async with LambdaContext(args, where=action_id) as context:
        rotation = await lv_rotation.process(config[CONF_ROTATION])
        lv_add(lv_comp.set_rotation(rotation))
    return await context_action(context, action_id, template_arg, args)


@automation.register_action(
    "lvgl.widget.redraw",
    ApplyAction,
    cv.Any(
        cv.maybe_simple_value(
            {
                cv.Required(CONF_ID): cv.use_id(lv_obj_t),
            },
            key=CONF_ID,
        ),
        LVGL_SCHEMA,
    ),
    synchronous=True,
)
async def obj_invalidate_to_code(config, action_id, template_arg, args):
    if CONF_LVGL_ID in config:
        lv_comp = await lvgl_parent(config)
        widgets = [get_screen_active(lv_comp)]
    else:
        widgets = await get_widgets(config)

    async def do_invalidate(widget: Widget):
        lv_obj.invalidate(widget.obj)

    return await action_to_code(widgets, do_invalidate, action_id, template_arg, args)


layer_spec = WidgetType(CONF_OBJ, lv_obj_t, (CONF_MAIN, CONF_SCROLLBAR), is_mock=True)

DISP_PROPS = {str(x) for x in DISP_BG_SCHEMA.schema}


def _layer_update_schema() -> cv.Schema:
    """Schema for updating a display layer's styling and layout options."""
    return part_schema(layer_spec.parts).extend(
        {cv.Optional(CONF_LAYOUT): layout_validator}
    )


@automation.register_action(
    "lvgl.update",
    ApplyAction,
    part_schema(layer_spec.parts)
    .extend(LVGL_SCHEMA)
    .extend(DISP_BG_SCHEMA)
    .extend(
        {
            cv.Optional(CONF_LAYOUT): layout_validator,
            cv.Optional(CONF_TOP_LAYER): _layer_update_schema(),
            cv.Optional(CONF_BOTTOM_LAYER): _layer_update_schema(),
        }
    ),
    synchronous=True,
)
async def lvgl_update_to_code(config, action_id, template_arg, args):
    lv_comp = await lvgl_parent(config)
    async with LambdaContext(args, where=action_id) as context:
        # Apply the top-level properties (styles and layout) to the active screen...
        await set_obj_properties(get_screen_active(lv_comp), config)
        # ...the deprecated flat `disp_*` background properties...
        await lvgl_update(lv_comp, config)
        # ...and the `top_layer`/`bottom_layer` keys (styling and layout updates).
        await layers_to_code(lv_comp, config)
    return await context_action(context, action_id, template_arg, args)


@automation.register_action(
    "lvgl.pause",
    ApplyAction,
    LVGL_SCHEMA.extend(
        {
            cv.Optional(CONF_SHOW_SNOW, default=False): lv_bool,
        }
    ),
    synchronous=True,
)
async def pause_action_to_code(config, action_id, template_arg, args):
    async with LambdaContext(args) as context:
        add_line_marks(where=action_id)
        lv_add((await lvgl_parent(config)).set_paused(True, config[CONF_SHOW_SNOW]))
    return await context_action(context, action_id, template_arg, args)


@automation.register_action(
    "lvgl.resume",
    ApplyAction,
    LVGL_SCHEMA,
    synchronous=True,
)
async def resume_action_to_code(config, action_id, template_arg, args):
    async with LambdaContext(args, where=action_id) as context:
        lv_add((await lvgl_parent(config)).set_paused(False, False))
    return await context_action(context, action_id, template_arg, args)


@automation.register_action(
    "lvgl.widget.disable", ApplyAction, LIST_ACTION_SCHEMA, synchronous=True
)
async def obj_disable_to_code(config, action_id, template_arg, args):
    async def do_disable(widget: Widget):
        widget.set_state(LV_STATE.DISABLED, True)

    return await action_to_code(
        await get_widgets(config), do_disable, action_id, template_arg, args
    )


@automation.register_action(
    "lvgl.widget.enable", ApplyAction, LIST_ACTION_SCHEMA, synchronous=True
)
async def obj_enable_to_code(config, action_id, template_arg, args):
    async def do_enable(widget: Widget):
        widget.set_state(LV_STATE.DISABLED, False)

    return await action_to_code(
        await get_widgets(config), do_enable, action_id, template_arg, args
    )


@automation.register_action(
    "lvgl.widget.hide", ApplyAction, LIST_ACTION_SCHEMA, synchronous=True
)
async def obj_hide_to_code(config, action_id, template_arg, args):
    async def do_hide(widget: Widget):
        widget.set_flag(CONF_HIDDEN, True)

    widgets = [widget.outer or widget for widget in await get_widgets(config)]
    return await action_to_code(widgets, do_hide, action_id, template_arg, args)


@automation.register_action(
    "lvgl.widget.show", ApplyAction, LIST_ACTION_SCHEMA, synchronous=True
)
async def obj_show_to_code(config, action_id, template_arg, args):
    async def do_show(widget: Widget):
        widget.set_flag(CONF_HIDDEN, False)
        if widget.move_to_foreground:
            lv_obj.move_foreground(widget.obj)

    widgets = [widget.outer or widget for widget in await get_widgets(config)]
    return await action_to_code(widgets, do_show, action_id, template_arg, args)


SET_Z_INDEX_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.ensure_list(
            cv.maybe_simple_value(
                {cv.Required(CONF_ID): cv.use_id(lv_obj_t)},
                key=CONF_ID,
            )
        ),
        cv.Required(CONF_POSITION): cv.Any(
            cv.one_of("TOP", "BOTTOM", "UP", "DOWN", upper=True), cv.int_
        ),
    }
)


@automation.register_action(
    "lvgl.widget.set_z_index", ApplyAction, SET_Z_INDEX_SCHEMA, synchronous=True
)
async def obj_set_z_index_to_code(config, action_id, template_arg, args):
    position = config[CONF_POSITION]

    async def do_set_z_index(widget: Widget):
        if position == "TOP":
            lv_obj.move_foreground(widget.obj)
        elif position == "BOTTOM":
            lv_obj.move_background(widget.obj)
        elif position == "UP":
            lv_obj.move_to_index(
                widget.obj, literal(f"{lv_expr.obj_get_index(widget.obj)} + 1")
            )
        elif position == "DOWN":
            with LvConditional(literal(f"{lv_expr.obj_get_index(widget.obj)} > 0")):
                lv_obj.move_to_index(
                    widget.obj, literal(f"{lv_expr.obj_get_index(widget.obj)} - 1")
                )
        else:
            lv_obj.move_to_index(widget.obj, position)

    widgets = [widget.outer or widget for widget in await get_widgets(config[CONF_ID])]
    return await action_to_code(widgets, do_set_z_index, action_id, template_arg, args)


def focused_id(value):
    value = cv.use_id(lv_pseudo_button_t)(value)
    get_focused_widgets().add(value)
    return value


@automation.register_action(
    "lvgl.widget.focus",
    ApplyAction,
    cv.Any(
        cv.maybe_simple_value(
            LVGL_SCHEMA.extend(
                {
                    cv.Optional(CONF_GROUP): cv.use_id(lv_group_t),
                    cv.Required(CONF_ACTION): cv.one_of(
                        "MARK", "RESTORE", "NEXT", "PREVIOUS", upper=True
                    ),
                    cv.Optional(CONF_FREEZE, default=False): cv.boolean,
                }
            ),
            key=CONF_ACTION,
        ),
        cv.maybe_simple_value(
            {
                cv.Required(CONF_ID): focused_id,
                cv.Optional(CONF_FREEZE, default=False): cv.boolean,
                cv.Optional(CONF_EDITING, default=False): cv.boolean,
            },
            key=CONF_ID,
        ),
    ),
    synchronous=True,
)
async def widget_focus(config, action_id, template_arg, args):
    widget = await get_widgets(config)
    if widget:
        widget = widget[0]
        group = StaticCastExpression(
            lv_group_t.operator("ptr"), lv_expr.obj_get_group(widget.obj)
        )
    elif group := config.get(CONF_GROUP):
        group = await lv_global(group)
    else:
        group = lv_expr.group_get_default()

    async with LambdaContext(parameters=args, where=action_id) as context:
        if widget:
            lv.group_focus_freeze(group, False)
            lv.group_focus_obj(widget.obj)
            if config[CONF_EDITING]:
                lv.group_set_editing(group, True)
        else:
            action = config[CONF_ACTION]
            lv_comp = await lvgl_parent(config)
            if action == "MARK":
                context.add(lv_comp.set_focus_mark(group))
            else:
                lv.group_focus_freeze(group, False)
                if action == "RESTORE":
                    context.add(lv_comp.restore_focus_mark(group))
                elif action == "NEXT":
                    lv.group_focus_next(group)
                else:
                    lv.group_focus_prev(group)

        if config[CONF_FREEZE]:
            lv.group_focus_freeze(group, True)
    return await context_action(context, action_id, template_arg, args)


@automation.register_action(
    "lvgl.widget.update",
    ApplyAction,
    base_update_schema(lv_obj_base_t, PARTS),
    synchronous=True,
)
async def obj_update_to_code(config, action_id, template_arg, args):
    async def do_update(widget: Widget):
        await set_obj_properties(widget, config)

    widgets = await get_widgets(config[CONF_ID])
    return await action_to_code(widgets, do_update, action_id, template_arg, args)


CONF_STYLE_ADD = "add"
CONF_STYLE_ID_KEY = "style"


@automation.register_action(
    "lvgl.widget.style",
    ApplyAction,
    LVGL_SCHEMA.extend(
        {
            cv.Required(CONF_ID): cv.ensure_list(
                cv.maybe_simple_value(
                    {cv.Required(CONF_ID): cv.use_id(lv_obj_t)},
                    key=CONF_ID,
                )
            ),
            cv.Required(CONF_STYLE_ID_KEY): cv.use_id(lv_style_t),
            cv.Optional(CONF_STYLE_ADD, default=True): lv_bool,
        }
    ),
    synchronous=True,
)
async def obj_style_to_code(config, action_id, template_arg, args):
    lv_comp = await lvgl_parent(config)
    widgets = await get_widgets(config[CONF_ID])
    style = MockObj(config[CONF_STYLE_ID_KEY])
    async with LambdaContext(parameters=args, where=action_id) as context:
        add = await lv_bool.process(config[CONF_STYLE_ADD])
        with LvConditional(literal(f"!{lv_comp}->is_paused()")):
            for widget in widgets:
                with LvConditional(add) as cond:
                    lv_obj.add_style(widget.obj, style, literal("LV_PART_MAIN"))
                    cond.else_()
                    lv_obj.remove_style(widget.obj, style, literal("LV_PART_MAIN"))
    return await context_action(context, action_id, template_arg, args)


def validate_refresh_config(config):
    refreshed = get_refreshed_widgets()
    for w in config:
        refreshed.add(w[CONF_ID])
    return config


@automation.register_action(
    "lvgl.widget.refresh",
    ApplyAction,
    cv.All(
        cv.ensure_list(
            cv.maybe_simple_value(
                {
                    cv.Required(CONF_ID): cv.use_id(lv_obj_t),
                },
                key=CONF_ID,
            )
        ),
        validate_refresh_config,
    ),
    synchronous=True,
)
async def obj_refresh_to_code(config, action_id, template_arg, args):
    widget = await get_widgets(config)

    async def do_refresh(widget: Widget):
        # only update style properties that might have changed, i.e. are templated
        config = {k: v for k, v in widget.config.items() if isinstance(v, Lambda)}
        await set_obj_properties(widget, config)
        # must pass all widget-specific options here, even if not templated, but only do so if at least one is
        # templated. First filter out common style properties.
        config = {k: v for k, v in widget.config.items() if k not in ALL_STYLES}
        # Check if v is a Lambda or a dict, implying it is dynamic
        if any(isinstance(v, (Lambda, dict)) for v in config.values()):
            await widget.type.to_code(widget, config)
            if (
                widget.type.w_type.value_property is not None
                and widget.type.w_type.value_property in config
            ):
                lv_obj.send_event(widget.obj, UPDATE_EVENT, nullptr)

    return await action_to_code(widget, do_refresh, action_id, template_arg, args)


SettingsPageAttachAction = lvgl_ns.class_(
    "SettingsPageAttachAction", automation.Action, cg.Parented.template(LvglComponent)
)
SettingsPageDetachAction = lvgl_ns.class_(
    "SettingsPageDetachAction", automation.Action, cg.Parented.template(LvglComponent)
)
SettingsPageChangedAction = lvgl_ns.class_(
    "SettingsPageChangedAction", automation.Action
)
CONF_IDLE = "idle"
CONF_IDLE_TABLE = "table"
CONF_DETACH_IDLE_TABLE = "idle_table"
CONF_IDLE_SWITCH = "switch"
CONF_PAGE = "page"
CONF_BESIDE = "beside"
CONF_NAV = "nav"
CONF_SLOT = "slot"
CONF_TABLES = "tables"
CONF_TITLE = "title"
CONF_ON_FILL = "on_fill"
CONF_ON_OPEN = "on_open"
CONF_NAV_HIDDEN = "nav_hidden"
SETTINGS_TABLES = ("fn", "nav", "title", "group", "page")


def _settings_tables(value):
    from esphome.components.globals import GlobalsComponent

    return cv.Schema(
        {cv.Required(key): cv.use_id(GlobalsComponent) for key in SETTINGS_TABLES}
    )(value)


def _idle_table(value):
    from esphome.components.globals import GlobalsComponent

    return cv.use_id(GlobalsComponent)(value)


def _idle_schema(value):
    from esphome.components.switch import Switch

    return cv.Schema(
        {
            cv.Required(CONF_TITLE): cv.string_strict,
            cv.Optional(CONF_IDLE_TABLE): _idle_table,
            cv.Required(CONF_IDLE_SWITCH): cv.use_id(Switch),
        }
    )(value)


SETTINGS_PAGE_DETACH_SCHEMA = LVGL_SCHEMA.extend(
    {
        cv.Required(CONF_PAGE): cv.use_id(lv_obj_t),
        cv.Optional(CONF_SLOT): cv.int_range(min=0),
        cv.Optional(CONF_TABLES): _settings_tables,
        cv.Optional(CONF_DETACH_IDLE_TABLE): _idle_table,
    }
)
SETTINGS_PAGE_ATTACH_SCHEMA = LVGL_SCHEMA.extend(
    {
        cv.Required(CONF_PAGE): cv.use_id(lv_obj_t),
        cv.Optional(CONF_SLOT): cv.int_range(min=0),
        cv.Optional(CONF_TABLES): _settings_tables,
        cv.Required(CONF_BESIDE): cv.use_id(lv_obj_t),
        cv.Required(CONF_NAV): cv.use_id(lv_obj_t),
        cv.Required(CONF_TITLE): cv.string_strict,
        cv.Required(CONF_GROUP): cv.int_range(min=0, max=7),
        cv.Optional(CONF_IDLE): _idle_schema,
        cv.Optional(CONF_ON_FILL): automation.validate_automation(single=True),
        cv.Optional(CONF_ON_OPEN): automation.validate_automation(single=True),
        cv.Optional(CONF_NAV_HIDDEN): automation.validate_potentially_and_condition,
    }
)


async def _settings_page_action(config, action_id, template_arg):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    var = cg.new_Pvariable(action_id, template_arg, config.get(CONF_SLOT, -1))
    await cg.register_parented(var, config[CONF_LVGL_ID])
    return var


@automation.register_action(
    "lvgl.settings_page.attach",
    SettingsPageAttachAction,
    SETTINGS_PAGE_ATTACH_SCHEMA,
    synchronous=True,
)
async def settings_page_attach_to_code(config, action_id, template_arg, args):
    var = await _settings_page_action(config, action_id, template_arg)
    page = (await get_widgets(config, CONF_PAGE))[0]
    beside = (await get_widgets(config, CONF_BESIDE))[0]
    nav = (await get_widgets(config, CONF_NAV))[0]
    cg.add(var.set_widgets(page.obj, beside.obj, nav.obj))
    cg.add(var.set_entry(config[CONF_TITLE], config[CONF_GROUP]))
    if idle := config.get(CONF_IDLE):
        switch = await cg.get_variable(idle[CONF_IDLE_SWITCH])
        cg.add(var.set_idle(idle[CONF_TITLE], switch))
    if fill_conf := config.get(CONF_ON_FILL):
        await automation.build_automation(var.get_fill_trigger(), [], fill_conf)
    if open_conf := config.get(CONF_ON_OPEN):
        await automation.build_automation(var.get_open_trigger(), [], open_conf)
    if CONF_NAV_HIDDEN in config:
        condition = await automation.build_condition(
            config[CONF_NAV_HIDDEN], cg.TemplateArguments(), []
        )
        cg.add(var.set_nav_hidden(condition))
    return var


@automation.register_action(
    "lvgl.settings_page.detach",
    SettingsPageDetachAction,
    SETTINGS_PAGE_DETACH_SCHEMA,
    synchronous=True,
)
async def settings_page_detach_to_code(config, action_id, template_arg, args):
    var = await _settings_page_action(config, action_id, template_arg)
    page = (await get_widgets(config, CONF_PAGE))[0]
    cg.add(var.set_page(page.obj))
    return var


WidgetEmbedAction = lvgl_ns.class_(
    "WidgetEmbedAction", automation.Action, cg.Parented.template(LvglComponent)
)
WidgetReleaseAction = lvgl_ns.class_(
    "WidgetReleaseAction", automation.Action, cg.Parented.template(LvglComponent)
)
CONF_INTO = "into"
CONF_TEXTAREA = "textarea"
CONF_MODE = "mode"
CONF_POINTER_ONLY = "pointer_only"
CONF_BACKDROPS = "backdrops"
KeyboardOpenAction = lvgl_ns.class_(
    "KeyboardOpenAction", automation.Action, cg.Parented.template(LvglComponent)
)
KeyboardCloseAction = lvgl_ns.class_(
    "KeyboardCloseAction", automation.Action, cg.Parented.template(LvglComponent)
)
KEYBOARD_MODES = ("TEXT_LOWER", "TEXT_UPPER", "SPECIAL", "NUMBER")


@automation.register_action(
    "lvgl.keyboard.open",
    KeyboardOpenAction,
    LVGL_SCHEMA.extend(
        {
            cv.Required(CONF_ID): cv.use_id(lv_obj_t),
            cv.Required(CONF_TEXTAREA): cv.use_id(lv_obj_t),
            cv.Optional(CONF_MODE, default="TEXT_LOWER"): cv.one_of(
                *KEYBOARD_MODES, upper=True
            ),
            cv.Optional(CONF_POINTER_ONLY, default=True): cv.boolean,
            cv.Optional(CONF_BACKDROPS, default=[]): cv.ensure_list(
                cv.use_id(lv_obj_t)
            ),
        }
    ),
    synchronous=True,
)
async def keyboard_open_to_code(config, action_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_LVGL_ID])
    kb = (await get_widgets(config, CONF_ID))[0]
    ta = (await get_widgets(config, CONF_TEXTAREA))[0]
    cg.add(var.set_widgets(kb.obj, ta.obj))
    cg.add(var.set_mode(literal(f"LV_KEYBOARD_MODE_{config[CONF_MODE]}")))
    cg.add(var.set_pointer_only(config[CONF_POINTER_ONLY]))
    for backdrop in config[CONF_BACKDROPS]:
        widget = await get_widgets({CONF_ID: backdrop})
        cg.add(var.add_backdrop(widget[0].obj))
    return var


@automation.register_action(
    "lvgl.keyboard.close",
    KeyboardCloseAction,
    cv.maybe_simple_value(
        LVGL_SCHEMA.extend(
            {
                cv.Required(CONF_ID): cv.use_id(lv_obj_t),
                cv.Optional(CONF_TEXTAREA): cv.use_id(lv_obj_t),
            }
        ),
        key=CONF_ID,
    ),
    synchronous=True,
)
async def keyboard_close_to_code(config, action_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_LVGL_ID])
    kb = (await get_widgets(config, CONF_ID))[0]
    cg.add(var.set_keyboard(kb.obj))
    if CONF_TEXTAREA in config:
        ta = (await get_widgets(config, CONF_TEXTAREA))[0]
        cg.add(var.set_textarea(ta.obj))
    return var


WidgetHiddenCondition = lvgl_ns.class_(
    "WidgetHiddenCondition", automation.Condition, cg.Parented.template(LvglComponent)
)


@automation.register_condition(
    "lvgl.widget.is_hidden",
    WidgetHiddenCondition,
    cv.maybe_simple_value(
        LVGL_SCHEMA.extend({cv.Required(CONF_ID): cv.use_id(lv_obj_t)}), key=CONF_ID
    ),
)
async def widget_is_hidden_to_code(config, condition_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_LVGL_ID])
    widget = (await get_widgets(config, CONF_ID))[0]
    cg.add(var.set_widget(widget.obj))
    return var


WidgetPressedCondition = lvgl_ns.class_(
    "WidgetPressedCondition", automation.Condition, cg.Parented.template(LvglComponent)
)
WidgetPlaceUnderAction = lvgl_ns.class_(
    "WidgetPlaceUnderAction", automation.Action, cg.Parented.template(LvglComponent)
)
CONF_ANCHOR = "anchor"
CONF_MARGIN = "margin"


@automation.register_condition(
    "lvgl.widget.is_pressed",
    WidgetPressedCondition,
    cv.maybe_simple_value(
        LVGL_SCHEMA.extend({cv.Required(CONF_ID): cv.use_id(lv_obj_t)}), key=CONF_ID
    ),
)
async def widget_is_pressed_to_code(config, condition_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_LVGL_ID])
    widget = (await get_widgets(config, CONF_ID))[0]
    cg.add(var.set_widget(widget.obj))
    return var


@automation.register_action(
    "lvgl.widget.place_under",
    WidgetPlaceUnderAction,
    LVGL_SCHEMA.extend(
        {
            cv.Required(CONF_ID): cv.use_id(lv_obj_t),
            cv.Required(CONF_ANCHOR): cv.use_id(lv_obj_t),
            cv.Required(CONF_Y): cv.templatable(cv.int_),
            cv.Optional(CONF_MARGIN, default=0): cv.templatable(cv.int_),
        }
    ),
    synchronous=True,
)
async def widget_place_under_to_code(config, action_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_LVGL_ID])
    widget = (await get_widgets(config, CONF_ID))[0]
    anchor = (await get_widgets(config, CONF_ANCHOR))[0]
    cg.add(var.set_widgets(widget.obj, anchor.obj))
    cg.add(var.set_y(await cg.templatable(config[CONF_Y], args, cg.int32)))
    cg.add(var.set_margin(await cg.templatable(config[CONF_MARGIN], args, cg.int32)))
    return var


CONF_HOST = "host"
CONF_FROM = "from"
HOST_NAME = cv.All(cv.string_strict, cv.Length(min=1, max=31))
WidgetHostAction = lvgl_ns.class_("WidgetHostAction", automation.Action)
WidgetUnhostAction = lvgl_ns.class_("WidgetUnhostAction", automation.Action)


@automation.register_action(
    "lvgl.widget.embed",
    WidgetEmbedAction,
    cv.All(
        LVGL_SCHEMA.extend(
            {
                cv.Required(CONF_ID): cv.use_id(lv_obj_t),
                cv.Exclusive(CONF_INTO, "target"): cv.use_id(lv_obj_t),
                cv.Exclusive(CONF_HOST, "target"): HOST_NAME,
            }
        ),
        cv.has_exactly_one_key(CONF_INTO, CONF_HOST),
    ),
    synchronous=True,
)
async def widget_embed_to_code(config, action_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_LVGL_ID])
    part = (await get_widgets(config, CONF_ID))[0]
    if CONF_HOST in config:
        cg.add(var.set_host(part.obj, config[CONF_HOST]))
    else:
        into = (await get_widgets(config, CONF_INTO))[0]
        cg.add(var.set_widgets(part.obj, into.obj))
    return var


@automation.register_action(
    "lvgl.widget.release",
    WidgetReleaseAction,
    cv.maybe_simple_value(
        LVGL_SCHEMA.extend(
            {
                cv.Required(CONF_ID): cv.use_id(lv_obj_t),
                cv.Optional(CONF_FROM): cv.ensure_list(cv.use_id(lv_obj_t)),
            }
        ),
        key=CONF_ID,
    ),
    synchronous=True,
)
async def widget_release_to_code(config, action_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_LVGL_ID])
    part = (await get_widgets(config, CONF_ID))[0]
    cg.add(var.set_part(part.obj))
    for ident in config.get(CONF_FROM, []):
        box = (await get_widgets({CONF_ID: ident}, CONF_ID))[0]
        cg.add(var.add_from(box.obj))
    return var


@automation.register_action(
    "lvgl.widget.host",
    WidgetHostAction,
    cv.Schema(
        {
            cv.Required(CONF_ID): cv.use_id(lv_obj_t),
            cv.Required(CONF_NAME): HOST_NAME,
        }
    ),
    synchronous=True,
)
async def widget_host_to_code(config, action_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    var = cg.new_Pvariable(action_id, template_arg)
    box = (await get_widgets(config, CONF_ID))[0]
    cg.add(var.set_host(box.obj, config[CONF_NAME]))
    return var


@automation.register_action(
    "lvgl.widget.unhost",
    WidgetUnhostAction,
    cv.maybe_simple_value({cv.Required(CONF_NAME): HOST_NAME}, key=CONF_NAME),
    synchronous=True,
)
async def widget_unhost_to_code(config, action_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_name(config[CONF_NAME]))
    return var


def _settings_page_changed_value(value):
    if isinstance(value, dict):
        return value
    return {CONF_SLOT: value}


@automation.register_action(
    "lvgl.settings_page.changed",
    SettingsPageChangedAction,
    cv.All(
        _settings_page_changed_value,
        cv.Schema(
            {
                cv.Optional(CONF_SLOT): cv.int_range(min=0),
                cv.Optional(CONF_PAGE): cv.use_id(lv_obj_t),
            }
        ),
        cv.has_exactly_one_key(CONF_SLOT, CONF_PAGE),
    ),
    synchronous=True,
)
async def settings_page_changed_to_code(config, action_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    if CONF_PAGE not in config:
        return cg.new_Pvariable(action_id, template_arg, config[CONF_SLOT])
    var = cg.new_Pvariable(action_id, template_arg, -1)
    page = (await get_widgets(config, CONF_PAGE))[0]
    cg.add(var.set_page(page.obj))
    return var


TextEntity = cg.esphome_ns.namespace("text").class_("Text")
ScriptObj = cg.esphome_ns.namespace("script").class_("Script")
LabelTextOfAction = lvgl_ns.class_("LabelTextOfAction", automation.Action)
FolderPickAction = lvgl_ns.class_("FolderPickAction", automation.Action)
FolderPickDropAction = lvgl_ns.class_("FolderPickDropAction", automation.Action)
CONF_EMPTY_TEXT = "empty_text"
CONF_SCRIPT = "script"
CONF_TEXT_ID = "text"
CONF_PICK_TYPE = "type"


@automation.register_action(
    "lvgl.label.text_of",
    LabelTextOfAction,
    cv.Schema(
        {
            cv.Required(CONF_ID): cv.use_id(lv_obj_t),
            cv.Required(CONF_TEXT_ID): cv.use_id(TextEntity),
            cv.Optional(CONF_EMPTY_TEXT, default=""): cv.string,
        }
    ),
    synchronous=True,
)
async def label_text_of_to_code(config, action_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    var = cg.new_Pvariable(action_id, template_arg)
    label = (await get_widgets(config, CONF_ID))[0]
    cg.add(var.set_label(label.obj))
    cg.add(var.set_text(await cg.get_variable(config[CONF_TEXT_ID])))
    cg.add(var.set_empty(config[CONF_EMPTY_TEXT]))
    return var


@automation.register_action(
    "lvgl.folder_pick",
    FolderPickAction,
    cv.Schema(
        {
            cv.Required(CONF_SCRIPT): cv.use_id(ScriptObj),
            cv.Required(CONF_TEXT_ID): cv.use_id(TextEntity),
            cv.Required(CONF_TITLE): cv.string,
            cv.Required(CONF_PAGE): cv.use_id(lv_obj_t),
            cv.Optional(CONF_PICK_TYPE, default=10): cv.int_range(min=0, max=17),
        }
    ),
    synchronous=True,
)
async def folder_pick_to_code(config, action_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    cg.add_define("USE_LVGL_SCRIPT_ACTIONS")
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_script(await cg.get_variable(config[CONF_SCRIPT])))
    cg.add(var.set_text(await cg.get_variable(config[CONF_TEXT_ID])))
    cg.add(var.set_title(config[CONF_TITLE]))
    page = (await get_widgets(config, CONF_PAGE))[0]
    cg.add(var.set_page(page.obj))
    cg.add(var.set_type(config[CONF_PICK_TYPE]))
    return var


SettingsPageOpenAction = lvgl_ns.class_("SettingsPageOpenAction", automation.Action)


@automation.register_action(
    "lvgl.settings_page.open",
    SettingsPageOpenAction,
    cv.Schema(
        {
            cv.Required(CONF_SCRIPT): cv.use_id(ScriptObj),
            cv.Required(CONF_PAGE): cv.use_id(lv_obj_t),
        }
    ),
    synchronous=True,
)
async def settings_page_open_to_code(config, action_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    cg.add_define("USE_LVGL_SCRIPT_ACTIONS")
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_script(await cg.get_variable(config[CONF_SCRIPT])))
    page = (await get_widgets(config, CONF_PAGE))[0]
    cg.add(var.set_page(page.obj))
    return var


@automation.register_action(
    "lvgl.folder_pick_drop",
    FolderPickDropAction,
    cv.Schema(
        {
            cv.Required(CONF_SCRIPT): cv.use_id(ScriptObj),
            cv.Required(CONF_TEXT_ID): cv.use_id(TextEntity),
        }
    ),
    synchronous=True,
)
async def folder_pick_drop_to_code(config, action_id, template_arg, args):
    cg.add_define("USE_LVGL_SETTINGS_PAGE")
    cg.add_define("USE_LVGL_SCRIPT_ACTIONS")
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_script(await cg.get_variable(config[CONF_SCRIPT])))
    cg.add(var.set_text(await cg.get_variable(config[CONF_TEXT_ID])))
    return var


CONF_PACKAGE_MANAGER_ID = "package_manager_id"
CONF_ENABLED = "enabled"
DisplayInvalidationAction = lvgl_ns.class_("DisplayInvalidationAction", automation.Action)
ConfigGeneratedCondition = lvgl_ns.class_("ConfigGeneratedCondition", automation.Condition)
ConfigRestoreAction = lvgl_ns.class_("ConfigRestoreAction", automation.Action)
ConfigStoreAction = lvgl_ns.class_("ConfigStoreAction", automation.Action)


PackageManagerClass = cg.esphome_ns.namespace("package_manager").class_("PackageManager", cg.Component)
CONFIG_CACHE_SCHEMA = LVGL_SCHEMA.extend(
    {cv.GenerateID(CONF_PACKAGE_MANAGER_ID): cv.use_id(PackageManagerClass)}
)


def _needs_config_cache(name):
    lvgl_conf = CORE.config.get("lvgl")
    entries = lvgl_conf if isinstance(lvgl_conf, list) else [lvgl_conf or {}]
    if not any(isinstance(entry, dict) and entry.get("config_cache") for entry in entries):
        raise EsphomeError(f"{name} needs lvgl config_cache: true")


@automation.register_action(
    "lvgl.display.invalidation",
    DisplayInvalidationAction,
    cv.maybe_simple_value(
        LVGL_SCHEMA.extend({cv.Required(CONF_ENABLED): cv.templatable(cv.boolean)}),
        key=CONF_ENABLED,
    ),
    synchronous=True,
)
async def display_invalidation_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_LVGL_ID])
    cg.add(var.set_enabled(await cg.templatable(config[CONF_ENABLED], args, cg.bool_)))
    return var


@automation.register_condition("lvgl.config.generated", ConfigGeneratedCondition, LVGL_SCHEMA)
async def config_generated_to_code(config, condition_id, template_arg, args):
    _needs_config_cache("lvgl.config.generated")
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_LVGL_ID])
    return var


@automation.register_action(
    "lvgl.config.restore",
    ConfigRestoreAction,
    CONFIG_CACHE_SCHEMA,
)
async def config_restore_to_code(config, action_id, template_arg, args):
    _needs_config_cache("lvgl.config.restore")
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_LVGL_ID])
    cg.add(var.set_manager(await cg.get_variable(config[CONF_PACKAGE_MANAGER_ID])))
    return var


@automation.register_action(
    "lvgl.config.store",
    ConfigStoreAction,
    CONFIG_CACHE_SCHEMA,
    synchronous=True,
)
async def config_store_to_code(config, action_id, template_arg, args):
    _needs_config_cache("lvgl.config.store")
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_LVGL_ID])
    cg.add(var.set_manager(await cg.get_variable(config[CONF_PACKAGE_MANAGER_ID])))
    return var
