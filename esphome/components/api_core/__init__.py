from esphome import automation
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_INDEX, CONF_NAME
from esphome.core import CORE

CONF_ON_CHANGE = "on_change"
CONF_ON_READ = "on_read"
CONF_ON_EMPTY = "on_empty"
CONF_ON_GROUPS = "on_groups"
CONF_GROUPS = "groups"
CONF_KIND = "kind"
CONF_GROUP = "group"
CONF_PAGE = "page"
CONF_PAGE_SIZE = "page_size"
CONF_FIRST_OPTION = "first_option"
CONF_WAY = "way"
CONF_WEB_GROUP = "web_group"
CONF_PREFIX = "prefix"
CONF_BY = "by"

KIND_TITLES = (
    "Alarm panels",
    "Binary sensors",
    "Buttons",
    "Climate",
    "Covers",
    "Dates",
    "Dates and times",
    "Events",
    "Fans",
    "Lights",
    "Locks",
    "Media players",
    "Numbers",
    "Selects",
    "Sensors",
    "Switches",
    "Texts",
    "Text sensors",
    "Times",
    "Updates",
    "Valves",
)

api_core_ns = cg.esphome_ns.namespace("api_core")
WatchAction = api_core_ns.class_("WatchAction", automation.Action)
SettingsReadAction = api_core_ns.class_("SettingsReadAction", automation.Action)
GroupsReadAction = api_core_ns.class_("GroupsReadAction", automation.Action)
EntityReadAction = api_core_ns.class_("EntityReadAction", automation.Action)
KindReadAction = api_core_ns.class_("KindReadAction", automation.Action)
GroupReadAction = api_core_ns.class_("GroupReadAction", automation.Action)
EntityToggleAction = api_core_ns.class_("EntityToggleAction", automation.Action)
EntitiesToggleAction = api_core_ns.class_("EntitiesToggleAction", automation.Action)
EntitiesResetAction = api_core_ns.class_("EntitiesResetAction", automation.Action)
EntityWebGroupAction = api_core_ns.class_("EntityWebGroupAction", automation.Action)
GroupAddAction = api_core_ns.class_("GroupAddAction", automation.Action)
GroupRenameAction = api_core_ns.class_("GroupRenameAction", automation.Action)
GroupMoveAction = api_core_ns.class_("GroupMoveAction", automation.Action)
GroupRemoveAction = api_core_ns.class_("GroupRemoveAction", automation.Action)

CONFIG_SCHEMA = cv.Schema({})


async def to_code(config):
    if "json" in CORE.loaded_integrations:
        cg.add_define("USE_API_CORE_COMMANDS")
        cg.add(api_core_ns.register_commands())
    if "runtime_language" in CORE.config:
        from esphome.components import runtime_language

        for title in KIND_TITLES:
            runtime_language.register_text(title)


_INT = cv.templatable(cv.int_)
_FILTER = {
    cv.Optional(CONF_KIND, default=-1): _INT,
    cv.Optional(CONF_GROUP, default=-1): _INT,
}
_WAY = cv.templatable(cv.int_range(min=0, max=2))


async def _ints(var, config, args, keys):
    for key in keys:
        if key in config:
            value = await cg.templatable(config[key], args, cg.int_)
            cg.add(getattr(var, f"set_{key}")(value))


@automation.register_action(
    "api_core.watch",
    WatchAction,
    cv.Schema({cv.Required(CONF_ON_CHANGE): automation.validate_automation(single=True)}),
    synchronous=True,
)
async def watch_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await automation.build_automation(var.get_change_trigger(), [], config[CONF_ON_CHANGE])
    return var


@automation.register_action(
    "api_core.settings_read",
    SettingsReadAction,
    cv.Schema(
        {
            **_FILTER,
            cv.Optional(CONF_PAGE, default=0): _INT,
            cv.Optional(CONF_PAGE_SIZE, default=20): _INT,
            cv.Optional(CONF_GROUPS, default=False): cv.templatable(cv.boolean),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_GROUPS): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_EMPTY): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def settings_read_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await _ints(var, config, args, (CONF_KIND, CONF_GROUP, CONF_PAGE, CONF_PAGE_SIZE))
    cg.add(var.set_groups(await cg.templatable(config[CONF_GROUPS], args, cg.bool_)))
    if groups_conf := config.get(CONF_ON_GROUPS):
        await automation.build_automation(
            var.get_groups_trigger(),
            [(cg.bool_, "has_api"), (cg.bool_, "has_mqtt"), (cg.bool_, "has_web")],
            groups_conf,
        )
    if empty_conf := config.get(CONF_ON_EMPTY):
        await automation.build_automation(var.get_empty_trigger(), [], empty_conf)
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.bool_, "has_api"),
            (cg.bool_, "has_mqtt"),
            (cg.bool_, "has_web"),
            (cg.int_, "count"),
            (cg.int_, "page"),
            (cg.int_, "pages"),
            (cg.int_, "first"),
            (cg.int_, "last"),
        ],
        config[CONF_ON_READ],
    )
    return var


@automation.register_action(
    "api_core.groups_read",
    GroupsReadAction,
    cv.Schema(
        {
            cv.Optional(CONF_PAGE, default=0): _INT,
            cv.Optional(CONF_PAGE_SIZE, default=20): _INT,
            cv.Optional(CONF_FIRST_OPTION, default=""): cv.templatable(cv.string),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def groups_read_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await _ints(var, config, args, (CONF_PAGE, CONF_PAGE_SIZE))
    cg.add(
        var.set_first_option(
            await cg.templatable(config[CONF_FIRST_OPTION], args, cg.std_string)
        )
    )
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.int_, "count"),
            (cg.int_, "page"),
            (cg.int_, "pages"),
            (cg.int_, "first"),
            (cg.int_, "last"),
            (cg.std_string, "options"),
        ],
        config[CONF_ON_READ],
    )
    return var


@automation.register_action(
    "api_core.entity_read",
    EntityReadAction,
    cv.Schema(
        {
            cv.Required(CONF_INDEX): _INT,
            **_FILTER,
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_EMPTY): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def entity_read_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await _ints(var, config, args, (CONF_INDEX, CONF_KIND, CONF_GROUP))
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.std_string, "name"),
            (cg.std_string, "kind_title"),
            (cg.bool_, "api_on"),
            (cg.bool_, "mqtt_on"),
            (cg.bool_, "web_on"),
            (cg.int_, "web_group"),
        ],
        config[CONF_ON_READ],
    )
    if empty_conf := config.get(CONF_ON_EMPTY):
        await automation.build_automation(var.get_empty_trigger(), [], empty_conf)
    return var


@automation.register_action(
    "api_core.kind_read",
    KindReadAction,
    cv.Schema(
        {
            cv.Required(CONF_KIND): _INT,
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_EMPTY): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def kind_read_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await _ints(var, config, args, (CONF_KIND,))
    await automation.build_automation(
        var.get_read_trigger(),
        [(cg.std_string, "title"), (cg.int_, "count")],
        config[CONF_ON_READ],
    )
    if empty_conf := config.get(CONF_ON_EMPTY):
        await automation.build_automation(var.get_empty_trigger(), [], empty_conf)
    return var


@automation.register_action(
    "api_core.group_read",
    GroupReadAction,
    cv.Schema(
        {
            cv.Required(CONF_GROUP): _INT,
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_EMPTY): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def group_read_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await _ints(var, config, args, (CONF_GROUP,))
    await automation.build_automation(
        var.get_read_trigger(),
        [(cg.std_string, "name"), (cg.int_, "index"), (cg.int_, "count")],
        config[CONF_ON_READ],
    )
    if empty_conf := config.get(CONF_ON_EMPTY):
        await automation.build_automation(var.get_empty_trigger(), [], empty_conf)
    return var


@automation.register_action(
    "api_core.entity_toggle",
    EntityToggleAction,
    cv.Schema({cv.Required(CONF_INDEX): _INT, **_FILTER, cv.Required(CONF_WAY): _WAY}),
    synchronous=True,
)
async def entity_toggle_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await _ints(var, config, args, (CONF_INDEX, CONF_KIND, CONF_GROUP, CONF_WAY))
    return var


@automation.register_action(
    "api_core.entities_toggle",
    EntitiesToggleAction,
    cv.Schema({**_FILTER, cv.Required(CONF_WAY): _WAY}),
    synchronous=True,
)
async def entities_toggle_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await _ints(var, config, args, (CONF_KIND, CONF_GROUP, CONF_WAY))
    return var


@automation.register_action(
    "api_core.entities_reset",
    EntitiesResetAction,
    cv.Schema(_FILTER),
    synchronous=True,
)
async def entities_reset_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await _ints(var, config, args, (CONF_KIND, CONF_GROUP))
    return var


@automation.register_action(
    "api_core.entity_web_group",
    EntityWebGroupAction,
    cv.Schema(
        {cv.Required(CONF_INDEX): _INT, **_FILTER, cv.Required(CONF_WEB_GROUP): _INT}
    ),
    synchronous=True,
)
async def entity_web_group_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await _ints(var, config, args, (CONF_INDEX, CONF_KIND, CONF_GROUP, CONF_WEB_GROUP))
    return var


@automation.register_action(
    "api_core.group_add",
    GroupAddAction,
    cv.Schema({cv.Required(CONF_PREFIX): cv.templatable(cv.string)}),
    synchronous=True,
)
async def group_add_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_prefix(await cg.templatable(config[CONF_PREFIX], args, cg.std_string)))
    return var


@automation.register_action(
    "api_core.group_rename",
    GroupRenameAction,
    cv.Schema(
        {cv.Required(CONF_GROUP): _INT, cv.Required(CONF_NAME): cv.templatable(cv.string)}
    ),
    synchronous=True,
)
async def group_rename_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await _ints(var, config, args, (CONF_GROUP,))
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    return var


@automation.register_action(
    "api_core.group_move",
    GroupMoveAction,
    cv.Schema(
        {cv.Required(CONF_GROUP): _INT, cv.Required(CONF_BY): cv.templatable(cv.int_range(min=-1, max=1))}
    ),
    synchronous=True,
)
async def group_move_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await _ints(var, config, args, (CONF_GROUP, CONF_BY))
    return var


@automation.register_action(
    "api_core.group_remove",
    GroupRemoveAction,
    cv.Schema({cv.Required(CONF_GROUP): _INT}),
    synchronous=True,
)
async def group_remove_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await _ints(var, config, args, (CONF_GROUP,))
    return var
