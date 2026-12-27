from esphome import automation
import esphome.codegen as cg
from esphome.components import select as select_domain, text_sensor as text_sensor_domain
from esphome.components.hid import layouts as hid_layouts
from esphome.components.storage import request_storage_worker
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_INDEX,
    CONF_INPUT,
    CONF_KEY,
    CONF_NAME,
    CONF_POSITION,
    CONF_TRIGGER_ID,
)
from esphome.core import CORE

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["storage", "hid"]

CONF_KEYBOARDS = "keyboards"
CONF_LAYOUT = "layout"
CONF_DIRECTORY = "directory"
CONF_DEVICE_SELECT = "device_select"
CONF_LAYOUT_SENSOR = "layout_sensor"
CONF_RELAY = "relay"
CONF_HTTP_SOURCES = "http_sources"
CONF_SUMMARY_SENSOR = "summary_sensor"
CONF_ON_CHANGE = "on_change"
CONF_ON_READ = "on_read"
CONF_ON_NONE = "on_none"
CONF_QUERY = "query"
CONF_OFFSET = "offset"
CONF_STEP = "step"
CONF_SIZE = "size"
CONF_MULTI = "multi"
CONF_GIVEN = "given"
CONF_SHOWN = "shown"
CONF_ON_DONE = "on_done"


def AUTO_LOAD(config=None) -> list[str]:
    load = ["fixed_containers"]
    if config and (config.get(CONF_RELAY) or config.get(CONF_HTTP_SOURCES)):
        load.append("relay_link")
    if config and CONF_DEVICE_SELECT in config:
        load.append("select")
    if config and (CONF_LAYOUT_SENSOR in config or CONF_SUMMARY_SENSOR in config):
        load.append("text_sensor")
    return load


keyboard_layouts_ns = cg.esphome_ns.namespace("keyboard_layouts")
KeyboardLayouts = keyboard_layouts_ns.class_("KeyboardLayouts", cg.Component)
KeyboardDeviceSelect = keyboard_layouts_ns.class_("KeyboardDeviceSelect", select_domain.Select)
HIDInput = cg.esphome_ns.namespace("hid").class_("HIDInput")
ChangeTrigger = automation.Trigger.template()
ListFetchAction = keyboard_layouts_ns.class_("ListFetchAction", automation.Action, cg.Parented.template(KeyboardLayouts))
SetDirectoryAction = keyboard_layouts_ns.class_(
    "SetDirectoryAction", automation.Action, cg.Parented.template(KeyboardLayouts)
)
AssignAction = keyboard_layouts_ns.class_("AssignAction", automation.Action, cg.Parented.template(KeyboardLayouts))
AddKeyboardAction = keyboard_layouts_ns.class_(
    "AddKeyboardAction", automation.Action, cg.Parented.template(KeyboardLayouts)
)
MarkAction = keyboard_layouts_ns.class_("MarkAction", automation.Action, cg.Parented.template(KeyboardLayouts))
MarksClearAction = keyboard_layouts_ns.class_(
    "MarksClearAction", automation.Action, cg.Parented.template(KeyboardLayouts)
)
DownloadMarkedAction = keyboard_layouts_ns.class_(
    "DownloadMarkedAction", automation.Action, cg.Parented.template(KeyboardLayouts)
)
DeviceReadAction = keyboard_layouts_ns.class_(
    "DeviceReadAction", automation.Action, cg.Parented.template(KeyboardLayouts)
)
LayoutReadAction = keyboard_layouts_ns.class_(
    "LayoutReadAction", automation.Action, cg.Parented.template(KeyboardLayouts)
)
DevicePageAction = keyboard_layouts_ns.class_(
    "DevicePageAction", automation.Action, cg.Parented.template(KeyboardLayouts)
)
LayoutFindAction = keyboard_layouts_ns.class_(
    "LayoutFindAction", automation.Action, cg.Parented.template(KeyboardLayouts)
)
FoundReadAction = keyboard_layouts_ns.class_(
    "FoundReadAction", automation.Action, cg.Parented.template(KeyboardLayouts)
)
StatusReadAction = keyboard_layouts_ns.class_(
    "StatusReadAction", automation.Action, cg.Parented.template(KeyboardLayouts)
)
ListedCondition = keyboard_layouts_ns.class_(
    "ListedCondition", automation.Condition, cg.Parented.template(KeyboardLayouts)
)
HasMarkedCondition = keyboard_layouts_ns.class_(
    "HasMarkedCondition", automation.Condition, cg.Parented.template(KeyboardLayouts)
)


def _layout_name(value):
    value = cv.string_strict(value)
    if value:
        try:
            hid_layouts.resolve(value)
        except KeyError as err:
            raise cv.Invalid(f"{value} is not a keyboard layout (an XKB name as de or de(nodeadkeys))") from err
    return value


def _keyboard(value):
    if not isinstance(value, dict):
        value = {CONF_ID: value}
    return cv.Schema(
        {
            cv.Required(CONF_ID): cv.use_id(HIDInput),
            cv.Optional(CONF_NAME): cv.string_strict,
            cv.Optional(CONF_LAYOUT, default=""): _layout_name,
        }
    )(value)


def _storage_dir(value):
    value = cv.string_strict(value)
    if not value.startswith("/") or value.endswith("/"):
        raise cv.Invalid("a directory's storage path, as /sd/keyboard")
    return value


def layouts_schema(required=cv.Required):
    return cv.Schema(
        {
            required(CONF_KEYBOARDS): cv.ensure_list(_keyboard),
            cv.Optional(CONF_DIRECTORY): _storage_dir,
            cv.Optional(CONF_DEVICE_SELECT): select_domain.select_schema(KeyboardDeviceSelect, icon="mdi:keyboard"),
            cv.Optional(CONF_LAYOUT_SENSOR): text_sensor_domain.text_sensor_schema(icon="mdi:keyboard-settings"),
            cv.Optional(CONF_SUMMARY_SENSOR): text_sensor_domain.text_sensor_schema(icon="mdi:keyboard"),
            cv.Optional(CONF_ON_CHANGE): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ChangeTrigger)}
            ),
        }
    )


def _standalone(config):
    sources = CONF_DIRECTORY in config or config.get(CONF_RELAY) or config.get(CONF_HTTP_SOURCES)
    if CONF_KEYBOARDS in config and not sources:
        raise cv.Invalid(f"a source of layouts: {CONF_DIRECTORY}, {CONF_RELAY} and / or {CONF_HTTP_SOURCES}")
    if CONF_KEYBOARDS not in config and (
        sources or any(k in config for k in (CONF_DEVICE_SELECT, CONF_LAYOUT_SENSOR))
    ):
        raise cv.Invalid(f"{CONF_KEYBOARDS} is required")
    return config


CONFIG_SCHEMA = cv.All(
    layouts_schema(cv.Optional)
    .extend(
        {
            cv.GenerateID(): cv.declare_id(KeyboardLayouts),
            cv.Optional(CONF_RELAY, default=False): cv.boolean,
            cv.Optional(CONF_HTTP_SOURCES, default=[]): cv.All(cv.ensure_list(cv.url), cv.Length(max=4)),
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    _standalone,
)


async def new_layouts(config, layouts_id, relay=False):
    request_storage_worker()
    cg.add_define("USE_KEYBOARD_LAYOUTS")
    try:
        from esphome.components.package_manager.build import package_pass
    except ImportError:
        package_pass = None
    if package_pass is not None and package_pass():
        var = cg.new_Pvariable(layouts_id)
    else:
        var = cg.Pvariable(layouts_id, cg.MockObj(str(KeyboardLayouts), "::").create())
    await cg.register_component(var, config)
    sources = config.get(CONF_HTTP_SOURCES, [])
    if relay or sources:
        cg.add_define("USE_KEYBOARD_LAYOUTS_LINK")
    if relay:
        cg.add(var.set_relay_source())
    if sources:
        if http := CORE.config.get("http_request"):
            http = http[0] if isinstance(http, list) else http
            cg.add(var.set_http_request(await cg.get_variable(http[CONF_ID])))
        for base in sources:
            cg.add(var.add_http_source(base.rstrip("/")))
    if CONF_DIRECTORY in config:
        cg.add(var.set_keyboard_directory(config[CONF_DIRECTORY]))
    for keyboard in config[CONF_KEYBOARDS]:
        input_var = await cg.get_variable(keyboard[CONF_ID])
        name = keyboard.get(CONF_NAME, str(keyboard[CONF_ID]))
        cg.add(var.add_keyboard(input_var, name, keyboard[CONF_LAYOUT]))
    if device_select := config.get(CONF_DEVICE_SELECT):
        cg.add_define("USE_KEYBOARD_LAYOUTS_ENTITIES")
        sel = await select_domain.new_select(device_select, options=[])
        cg.add(sel.set_parent(var))
        cg.add(var.set_keyboard_select(sel))
    if layout_sensor := config.get(CONF_LAYOUT_SENSOR):
        cg.add_define("USE_KEYBOARD_LAYOUTS_ENTITIES")
        sensor = await text_sensor_domain.new_text_sensor(layout_sensor)
        cg.add(var.set_keyboard_layout_sensor(sensor))
    if summary_sensor := config.get(CONF_SUMMARY_SENSOR):
        sensor = await text_sensor_domain.new_text_sensor(summary_sensor)
        cg.add(var.set_summary_sensor(sensor))
    for conf in config.get(CONF_ON_CHANGE, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID])
        await automation.build_automation(trigger, [], conf)
        cg.add(var.add_on_change_trigger(trigger))
    return var


async def to_code(config):
    if CONF_KEYBOARDS not in config:
        return
    await new_layouts(config, config[CONF_ID], config[CONF_RELAY])


KEYBOARD_LAYOUTS_ID_SCHEMA = cv.Schema({cv.GenerateID(): cv.use_id(KeyboardLayouts)})
KEYBOARD_LAYOUTS_SIMPLE_SCHEMA = cv.maybe_simple_value(KEYBOARD_LAYOUTS_ID_SCHEMA, key=CONF_ID)


async def _parented(config, action_id, template_arg):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_action(
    "keyboard_layouts.list_fetch", ListFetchAction, KEYBOARD_LAYOUTS_SIMPLE_SCHEMA, synchronous=True
)
@automation.register_action(
    "keyboard_layouts.marks_clear", MarksClearAction, KEYBOARD_LAYOUTS_SIMPLE_SCHEMA, synchronous=True
)
@automation.register_action(
    "keyboard_layouts.download_marked", DownloadMarkedAction, KEYBOARD_LAYOUTS_SIMPLE_SCHEMA, synchronous=True
)
async def keyboard_layouts_simple_to_code(config, action_id, template_arg, args):
    return await _parented(config, action_id, template_arg)


@automation.register_condition("keyboard_layouts.is_listed", ListedCondition, KEYBOARD_LAYOUTS_SIMPLE_SCHEMA)
@automation.register_condition("keyboard_layouts.has_marked", HasMarkedCondition, KEYBOARD_LAYOUTS_SIMPLE_SCHEMA)
async def keyboard_layouts_condition_to_code(config, condition_id, template_arg, args):
    return await _parented(config, condition_id, template_arg)


@automation.register_action(
    "keyboard_layouts.set_directory",
    SetDirectoryAction,
    KEYBOARD_LAYOUTS_ID_SCHEMA.extend({cv.Required(CONF_DIRECTORY): cv.templatable(cv.string)}),
    synchronous=True,
)
async def keyboard_layouts_set_directory_to_code(config, action_id, template_arg, args):
    var = await _parented(config, action_id, template_arg)
    cg.add(var.set_directory(await cg.templatable(config[CONF_DIRECTORY], args, cg.std_string)))
    return var


@automation.register_action(
    "keyboard_layouts.add_keyboard",
    AddKeyboardAction,
    KEYBOARD_LAYOUTS_ID_SCHEMA.extend(
        {
            cv.Required(CONF_INPUT): cv.use_id(HIDInput),
            cv.Required(CONF_NAME): cv.string_strict,
            cv.Optional(CONF_LAYOUT, default=""): _layout_name,
        }
    ),
    synchronous=True,
)
async def keyboard_layouts_add_keyboard_to_code(config, action_id, template_arg, args):
    var = await _parented(config, action_id, template_arg)
    cg.add(var.set_input(await cg.get_variable(config[CONF_INPUT])))
    cg.add(var.set_name(config[CONF_NAME]))
    cg.add(var.set_layout(config[CONF_LAYOUT]))
    return var


@automation.register_action(
    "keyboard_layouts.assign",
    AssignAction,
    KEYBOARD_LAYOUTS_ID_SCHEMA.extend(
        {
            cv.Required(CONF_KEY): cv.templatable(cv.string),
            cv.Optional(CONF_LAYOUT, default=""): cv.templatable(cv.string),
        }
    ),
    synchronous=True,
)
async def keyboard_layouts_assign_to_code(config, action_id, template_arg, args):
    var = await _parented(config, action_id, template_arg)
    cg.add(var.set_key(await cg.templatable(config[CONF_KEY], args, cg.std_string)))
    cg.add(var.set_layout(await cg.templatable(config[CONF_LAYOUT], args, cg.std_string)))
    return var


@automation.register_action(
    "keyboard_layouts.mark",
    MarkAction,
    KEYBOARD_LAYOUTS_ID_SCHEMA.extend({cv.Required(CONF_INDEX): cv.templatable(cv.int_)}),
    synchronous=True,
)
async def keyboard_layouts_mark_to_code(config, action_id, template_arg, args):
    var = await _parented(config, action_id, template_arg)
    cg.add(var.set_index(await cg.templatable(config[CONF_INDEX], args, cg.int_)))
    return var


@automation.register_action(
    "keyboard_layouts.device_read",
    DeviceReadAction,
    cv.All(
        KEYBOARD_LAYOUTS_ID_SCHEMA.extend(
            {
                cv.Exclusive(CONF_INDEX, "device"): cv.templatable(cv.int_),
                cv.Exclusive(CONF_KEY, "device"): cv.templatable(cv.string),
                cv.Optional(CONF_OFFSET): cv.templatable(cv.int_),
                cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
                cv.Optional(CONF_ON_NONE): automation.validate_automation(single=True),
            }
        ),
        cv.has_exactly_one_key(CONF_INDEX, CONF_KEY),
    ),
    synchronous=True,
)
async def keyboard_layouts_device_read_to_code(config, action_id, template_arg, args):
    var = await _parented(config, action_id, template_arg)
    if CONF_KEY in config:
        cg.add(var.set_by_key(True))
        cg.add(var.set_key(await cg.templatable(config[CONF_KEY], args, cg.std_string)))
    else:
        cg.add(var.set_index(await cg.templatable(config[CONF_INDEX], args, cg.int_)))
    if CONF_OFFSET in config:
        cg.add(var.set_offset(await cg.templatable(config[CONF_OFFSET], args, cg.int_)))
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.std_string, "key"),
            (cg.std_string, "name"),
            (cg.bool_, "standard"),
            (cg.bool_, "connected"),
            (cg.std_string, "layout"),
            (cg.std_string, "label"),
            (cg.std_string, "standard_label"),
            (cg.bool_, "failed"),
            (cg.int_, "count"),
            (cg.std_string, "title"),
            (cg.std_string, "sub"),
            (cg.bool_, "own"),
            (cg.bool_, "lit"),
            (cg.std_string, "pick_title"),
            (cg.std_string, "standard_text"),
        ],
        config[CONF_ON_READ],
    )
    if none_conf := config.get(CONF_ON_NONE):
        await automation.build_automation(var.get_none_trigger(), [(cg.int_, "count")], none_conf)
    return var


@automation.register_action(
    "keyboard_layouts.device_page",
    DevicePageAction,
    KEYBOARD_LAYOUTS_ID_SCHEMA.extend(
        {
            cv.Required(CONF_OFFSET): cv.templatable(cv.int_),
            cv.Optional(CONF_STEP): cv.templatable(cv.int_),
            cv.Optional(CONF_SIZE, default=8): cv.int_range(min=1, max=64),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def keyboard_layouts_device_page_to_code(config, action_id, template_arg, args):
    var = await _parented(config, action_id, template_arg)
    cg.add(var.set_offset(await cg.templatable(config[CONF_OFFSET], args, cg.int_)))
    if CONF_STEP in config:
        cg.add(var.set_step(await cg.templatable(config[CONF_STEP], args, cg.int_)))
    cg.add(var.set_size(config[CONF_SIZE]))
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.int_, "offset"),
            (cg.int_, "first_shown"),
            (cg.int_, "last_shown"),
            (cg.int_, "total"),
            (cg.bool_, "single"),
            (cg.bool_, "at_start"),
            (cg.bool_, "at_end"),
        ],
        config[CONF_ON_READ],
    )
    return var


@automation.register_action(
    "keyboard_layouts.layout_find",
    LayoutFindAction,
    KEYBOARD_LAYOUTS_ID_SCHEMA.extend(
        {
            cv.Optional(CONF_QUERY, default=""): cv.templatable(cv.string),
            cv.Optional(CONF_MULTI): cv.templatable(cv.boolean),
            cv.Optional(CONF_SHOWN, default=8): cv.int_range(min=1, max=16),
            cv.Required(CONF_ON_DONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def keyboard_layouts_layout_find_to_code(config, action_id, template_arg, args):
    var = await _parented(config, action_id, template_arg)
    cg.add(var.set_query(await cg.templatable(config[CONF_QUERY], args, cg.std_string)))
    if CONF_MULTI in config:
        cg.add(var.set_multi(await cg.templatable(config[CONF_MULTI], args, cg.bool_)))
    cg.add(var.set_shown(config[CONF_SHOWN]))
    await automation.build_automation(
        var.get_done_trigger(),
        [
            (cg.int_, "total"),
            (cg.bool_, "listed"),
            (cg.bool_, "more"),
            (cg.int_, "more_count"),
            (cg.bool_, "none_found"),
            (cg.bool_, "search_hint"),
        ],
        config[CONF_ON_DONE],
    )
    return var


@automation.register_action(
    "keyboard_layouts.found_read",
    FoundReadAction,
    KEYBOARD_LAYOUTS_ID_SCHEMA.extend(
        {
            cv.Required(CONF_POSITION): cv.templatable(cv.int_range(min=0, max=15)),
            cv.Optional(CONF_GIVEN): cv.templatable(cv.string),
            cv.Optional(CONF_MULTI): cv.templatable(cv.boolean),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_NONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def keyboard_layouts_found_read_to_code(config, action_id, template_arg, args):
    var = await _parented(config, action_id, template_arg)
    cg.add(var.set_position(await cg.templatable(config[CONF_POSITION], args, cg.int_)))
    if CONF_GIVEN in config:
        cg.add(var.set_given(await cg.templatable(config[CONF_GIVEN], args, cg.std_string)))
    if CONF_MULTI in config:
        cg.add(var.set_multi(await cg.templatable(config[CONF_MULTI], args, cg.bool_)))
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.int_, "index"),
            (cg.std_string, "name"),
            (cg.std_string, "text"),
            (cg.bool_, "kept"),
            (cg.bool_, "checked"),
            (cg.bool_, "mark"),
            (cg.std_string, "right"),
        ],
        config[CONF_ON_READ],
    )
    if none_conf := config.get(CONF_ON_NONE):
        await automation.build_automation(var.get_none_trigger(), [], none_conf)
    return var


@automation.register_action(
    "keyboard_layouts.layout_read",
    LayoutReadAction,
    KEYBOARD_LAYOUTS_ID_SCHEMA.extend(
        {
            cv.Optional(CONF_QUERY, default=""): cv.templatable(cv.string),
            cv.Required(CONF_POSITION): cv.templatable(cv.int_range(min=0, max=15)),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_NONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def keyboard_layouts_layout_read_to_code(config, action_id, template_arg, args):
    var = await _parented(config, action_id, template_arg)
    cg.add(var.set_query(await cg.templatable(config[CONF_QUERY], args, cg.std_string)))
    cg.add(var.set_position(await cg.templatable(config[CONF_POSITION], args, cg.int_)))
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.int_, "index"),
            (cg.std_string, "name"),
            (cg.std_string, "description"),
            (cg.bool_, "kept"),
            (cg.bool_, "marked"),
            (cg.int_, "total"),
        ],
        config[CONF_ON_READ],
    )
    if none_conf := config.get(CONF_ON_NONE):
        await automation.build_automation(
            var.get_none_trigger(), [(cg.int_, "total"), (cg.bool_, "listed")], none_conf
        )
    return var


@automation.register_action(
    "keyboard_layouts.status_read",
    StatusReadAction,
    KEYBOARD_LAYOUTS_ID_SCHEMA.extend({cv.Required(CONF_ON_READ): automation.validate_automation(single=True)}),
    synchronous=True,
)
async def keyboard_layouts_status_read_to_code(config, action_id, template_arg, args):
    var = await _parented(config, action_id, template_arg)
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.bool_, "listed"),
            (cg.bool_, "remote"),
            (cg.int_, "count"),
            (cg.int_, "kept"),
            (cg.int_, "marked"),
            (cg.int_, "downloads"),
            (cg.std_string, "directory"),
            (cg.std_string, "status"),
            (cg.bool_, "quiet"),
            (cg.std_string, "folder"),
            (cg.std_string, "marked_text"),
        ],
        config[CONF_ON_READ],
    )
    return var
