from esphome import automation
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_INDEX, CONF_KEY, CONF_TRIGGER_ID, CONF_VALUE
from esphome.core import CORE

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["esp32", "network", "http_request"]
AUTO_LOAD = ["json", "fixed_containers"]
DOMAIN = "relay_link"

CONF_ON_OPTIONS = "on_options"
CONF_ON_READ = "on_read"
CONF_LABELS = "labels"
CONF_ONCE = "once"
CONF_REFRESH = "refresh"
CONF_EMPTY_TEXT = "empty_text"
CONF_EMPTY_LABEL = "empty_label"
CONF_SWITCH = "switch"

relay_link_ns = cg.esphome_ns.namespace("relay_link")
RelayLink = relay_link_ns.class_("RelayLink", cg.Component)
ChannelsAction = relay_link_ns.class_("ChannelsAction", automation.Action)
OptionsTrigger = relay_link_ns.class_("OptionsTrigger", automation.Trigger.template())
OptionsFetchAction = relay_link_ns.class_("OptionsFetchAction", automation.Action)
OptionSetAction = relay_link_ns.class_("OptionSetAction", automation.Action)
OptionChooseAction = relay_link_ns.class_("OptionChooseAction", automation.Action)
OptionReadAction = relay_link_ns.class_("OptionReadAction", automation.Action)
OptionIsSetCondition = relay_link_ns.class_("OptionIsSetCondition", automation.Condition)
OptionPendingCondition = relay_link_ns.class_("OptionPendingCondition", automation.Condition)
OptionsKnownCondition = relay_link_ns.class_("OptionsKnownCondition", automation.Condition)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(RelayLink),
        cv.Optional(CONF_ON_OPTIONS): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(OptionsTrigger)}
        ),
    }
)


async def to_code(config):
    cg.add_define("USE_RELAY_LINK")
    from esphome.components.package_manager import build as package_build

    if not package_build.owner_pass(DOMAIN):
        return
    if package_build.package_pass():
        var = cg.new_Pvariable(config[CONF_ID])
    else:
        var = cg.Pvariable(config[CONF_ID], cg.MockObj(str(RelayLink), "::").create())
    await cg.register_component(var, config)
    http = CORE.config["http_request"]
    http = http[0] if isinstance(http, list) else http
    cg.add(var.set_http_request(await cg.get_variable(http[CONF_ID])))
    await package_triggers_to_code(var, config)


async def package_triggers_to_code(var, config):
    for conf in config.get(CONF_ON_OPTIONS, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)


async def get_relay_link():
    return await cg.get_variable(CORE.config[DOMAIN][CONF_ID])


@automation.register_action("relay_link.channels.refresh", ChannelsAction, cv.Schema({}), synchronous=True)
async def channels_refresh_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_mode(0))
    return var


@automation.register_action(
    "relay_link.channels.play",
    ChannelsAction,
    cv.Schema({cv.Required(CONF_INDEX): cv.templatable(cv.int_range(min=0))}),
    synchronous=True,
)
async def channels_play_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_mode(1))
    cg.add(var.set_index(await cg.templatable(config[CONF_INDEX], args, cg.int_)))
    return var


@automation.register_action("relay_link.replay", ChannelsAction, cv.Schema({}), synchronous=True)
async def replay_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_mode(3))
    return var


@automation.register_action("relay_link.channels.stop", ChannelsAction, cv.Schema({}), synchronous=True)
async def channels_stop_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_mode(2))
    return var


OPTION_KEY_SCHEMA = cv.Schema({cv.Required(CONF_KEY): cv.templatable(cv.string)})


@automation.register_action(
    "relay_link.options.fetch",
    OptionsFetchAction,
    cv.Schema({cv.Optional(CONF_REFRESH, default=False): cv.boolean}),
    synchronous=True,
)
async def options_fetch_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_refresh(config[CONF_REFRESH]))
    return var


@automation.register_action(
    "relay_link.option.set",
    OptionSetAction,
    OPTION_KEY_SCHEMA.extend(
        {
            cv.Required(CONF_VALUE): cv.templatable(cv.string),
            cv.Optional(CONF_ONCE, default=False): cv.boolean,
        }
    ),
    synchronous=True,
)
async def option_set_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_key(await cg.templatable(config[CONF_KEY], args, cg.std_string)))
    cg.add(var.set_value(await cg.templatable(config[CONF_VALUE], args, cg.std_string)))
    cg.add(var.set_once(config[CONF_ONCE]))
    return var


@automation.register_action(
    "relay_link.option.set_choice",
    OptionChooseAction,
    OPTION_KEY_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): cv.templatable(cv.int_),
            cv.Optional(CONF_SWITCH, default=False): cv.boolean,
        }
    ),
    synchronous=True,
)
async def option_choose_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_key(await cg.templatable(config[CONF_KEY], args, cg.std_string)))
    cg.add(var.set_index(await cg.templatable(config[CONF_INDEX], args, cg.int_)))
    cg.add(var.set_as_switch(config[CONF_SWITCH]))
    return var


@automation.register_action(
    "relay_link.option.read",
    OptionReadAction,
    OPTION_KEY_SCHEMA.extend(
        {
            cv.Optional(CONF_LABELS, default=[]): cv.ensure_list(cv.string),
            cv.Exclusive(CONF_EMPTY_TEXT, CONF_EMPTY_TEXT): cv.string,
            cv.Exclusive(CONF_EMPTY_LABEL, CONF_EMPTY_TEXT): cv.string,
            cv.Optional(CONF_SWITCH, default=False): cv.boolean,
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def option_read_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_key(await cg.templatable(config[CONF_KEY], args, cg.std_string)))
    if config[CONF_LABELS]:
        cg.add(var.set_labels(config[CONF_LABELS]))
    empty = config.get(CONF_EMPTY_LABEL, config.get(CONF_EMPTY_TEXT))
    if empty is not None:
        cg.add(var.set_empty_text(empty))
    cg.add(var.set_as_switch(config[CONF_SWITCH]))
    await automation.build_automation(
        var.get_read_trigger(),
        [(cg.bool_, "answered"), (cg.std_string, "value"), (cg.std_string, "options"), (cg.int_, "index")],
        config[CONF_ON_READ],
    )
    return var


@automation.register_condition(
    "relay_link.option.is_set",
    OptionIsSetCondition,
    cv.maybe_simple_value(OPTION_KEY_SCHEMA, key=CONF_KEY),
)
async def option_is_set_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    cg.add(var.set_key(await cg.templatable(config[CONF_KEY], args, cg.std_string)))
    return var


@automation.register_condition(
    "relay_link.option.pending",
    OptionPendingCondition,
    cv.maybe_simple_value(OPTION_KEY_SCHEMA, key=CONF_KEY),
)
async def option_pending_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    cg.add(var.set_key(await cg.templatable(config[CONF_KEY], args, cg.std_string)))
    return var


@automation.register_condition(
    "relay_link.options.known",
    OptionsKnownCondition,
    cv.maybe_simple_value(OPTION_KEY_SCHEMA, key=CONF_KEY),
)
async def options_known_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    cg.add(var.set_key(await cg.templatable(config[CONF_KEY], args, cg.std_string)))
    return var
