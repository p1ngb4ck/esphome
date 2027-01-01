from esphome import automation
import esphome.codegen as cg
from esphome.components.const import CONF_HOST
from esphome.components.remote_desktop import PROTOCOLS, RemoteDesktop
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PASSWORD, CONF_PORT, CONF_PROTOCOL

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["remote_desktop"]

CONF_ON_CHANGE = "on_change"
CONF_RELAY = "relay"
CONF_REMOTE_DESKTOP_ID = "remote_desktop_id"


def AUTO_LOAD(config=None) -> list[str]:
    return ["json", "relay_link"] if config and config.get(CONF_RELAY) else []


browser_ns = cg.esphome_ns.namespace("browser")
Browser = browser_ns.class_("Browser", cg.Component)
OpenAction = browser_ns.class_("OpenAction", automation.Action)
CloseAction = browser_ns.class_("CloseAction", automation.Action)
IsOpenCondition = browser_ns.class_("IsOpenCondition", automation.Condition)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(Browser),
        cv.GenerateID(CONF_REMOTE_DESKTOP_ID): cv.use_id(RemoteDesktop),
        cv.Optional(CONF_PROTOCOL, default="auto"): cv.one_of(*PROTOCOLS, lower=True),
        cv.Optional(CONF_HOST, default=""): cv.All(cv.string_strict, cv.Length(max=63)),
        cv.Optional(CONF_PORT, default=5900): cv.port,
        cv.Optional(CONF_PASSWORD, default=""): cv.sensitive(
            cv.All(cv.string, cv.Length(max=63))
        ),
        cv.Optional(CONF_RELAY, default=False): cv.boolean,
        cv.Optional(CONF_ON_CHANGE): automation.validate_automation(single=True),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    cg.add_define("USE_BROWSER")
    try:
        from esphome.components.package_manager.build import package_pass
    except ImportError:
        package_pass = None
    if package_pass is not None and package_pass():
        var = cg.new_Pvariable(config[CONF_ID])
    else:
        var = cg.Pvariable(config[CONF_ID], cg.MockObj(str(Browser), "::").create())
    await cg.register_component(var, config)
    cg.add(var.set_remote_desktop(await cg.get_variable(config[CONF_REMOTE_DESKTOP_ID])))
    cg.add(var.set_protocol(PROTOCOLS[config[CONF_PROTOCOL]]))
    cg.add(var.set_host(config[CONF_HOST]))
    cg.add(var.set_port(config[CONF_PORT]))
    cg.add(var.set_password(config[CONF_PASSWORD]))
    if config[CONF_RELAY]:
        cg.add_define("USE_BROWSER_RELAY")
    if conf := config.get(CONF_ON_CHANGE):
        await automation.build_automation(var.get_change_trigger(), [], conf)


BROWSER_ACTION_SCHEMA = automation.maybe_simple_id({cv.GenerateID(): cv.use_id(Browser)})


@automation.register_action("browser.open", OpenAction, BROWSER_ACTION_SCHEMA, synchronous=True)
@automation.register_action("browser.close", CloseAction, BROWSER_ACTION_SCHEMA, synchronous=True)
async def browser_action_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_condition("browser.is_open", IsOpenCondition, BROWSER_ACTION_SCHEMA)
async def browser_is_open_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var
