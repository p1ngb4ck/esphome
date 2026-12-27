from esphome import automation
import esphome.codegen as cg
from esphome.components.package_manager import PackageManager
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_TRIGGER_ID
from esphome.helpers import cpp_string_escape

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["network", "package_manager"]
AUTO_LOAD = ["storage"]

CONF_PACKAGE_MANAGER_ID = "package_manager_id"
CONF_SHARE = "share"
CONF_ON_READ = "on_read"
CONF_ON_CHANGE = "on_change"

MULTI_CONF = False

network_shares_ns = cg.esphome_ns.namespace("network_shares")
NetworkShares = network_shares_ns.class_("NetworkShares", cg.Component)
ShareReadAction = network_shares_ns.class_("ShareReadAction", automation.Action, cg.Parented.template(NetworkShares))
ShareMountAction = network_shares_ns.class_("ShareMountAction", automation.Action, cg.Parented.template(NetworkShares))
ShareMountedCondition = network_shares_ns.class_(
    "ShareMountedCondition", automation.Condition, cg.Parented.template(NetworkShares)
)
SharesWatchAction = network_shares_ns.class_(
    "SharesWatchAction", automation.Action, cg.Parented.template(NetworkShares)
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(NetworkShares),
        cv.GenerateID(CONF_PACKAGE_MANAGER_ID): cv.use_id(PackageManager),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    cg.add_define("USE_NETWORK_SHARES")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_package_manager(await cg.get_variable(config[CONF_PACKAGE_MANAGER_ID])))


SHARE_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(NetworkShares),
        cv.Required(CONF_SHARE): cv.templatable(cv.string),
    }
)


async def _share_action(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_share(await cg.templatable(config[CONF_SHARE], args, cg.std_string)))
    return var


@automation.register_action(
    "network_shares.read",
    ShareReadAction,
    SHARE_SCHEMA.extend({cv.Required(CONF_ON_READ): automation.validate_automation(single=True)}),
    synchronous=True,
)
async def read_to_code(config, action_id, template_arg, args):
    var = await _share_action(config, action_id, template_arg, args)
    await automation.build_automation(
        var.get_read_trigger(), [(cg.int_, "state"), (cg.std_string, "reason")], config[CONF_ON_READ]
    )
    return var


STRING_VECTOR = cg.std_vector.template(cg.std_string)
ShareRowTrigger = automation.Trigger.template(cg.std_string, cg.int_, cg.std_string, STRING_VECTOR)
ShareListAction = network_shares_ns.class_("ShareListAction", automation.Action, cg.Parented.template(NetworkShares))
CONF_FIELDS = "fields"
CONF_OFFSET = "offset"
CONF_ROWS = "rows"
CONF_ON_DONE = "on_done"


@automation.register_action(
    "network_shares.list",
    ShareListAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(NetworkShares),
            cv.Optional(CONF_FIELDS, default=[]): cv.All(
                cv.ensure_list(cv.All(cv.string_strict, cv.Length(min=1, max=31))), cv.Length(max=16)
            ),
            cv.Optional(CONF_OFFSET, default=0): cv.templatable(cv.int_range(min=0)),
            cv.Required(CONF_ROWS): cv.All(
                cv.ensure_list(
                    automation.validate_automation(
                        {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ShareRowTrigger)}, single=True
                    )
                ),
                cv.Length(min=1, max=32),
            ),
            cv.Optional(CONF_ON_DONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def list_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(
        var.set_fields(
            cg.RawExpression(
                "std::vector<const char *>{" + ", ".join(cpp_string_escape(f) for f in config[CONF_FIELDS]) + "}"
            )
        )
    )
    cg.add(var.set_offset(await cg.templatable(config[CONF_OFFSET], args, cg.int_)))
    for conf in config[CONF_ROWS]:
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID])
        await automation.build_automation(
            trigger,
            [(cg.std_string, "share"), (cg.int_, "state"), (cg.std_string, "reason"), (STRING_VECTOR, "values")],
            conf,
        )
        cg.add(var.add_row(trigger))
    if conf := config.get(CONF_ON_DONE):
        await automation.build_automation(var.get_done_trigger(), [(cg.int_, "total"), (cg.int_, "shown")], conf)
    return var


@automation.register_action(
    "network_shares.mount", ShareMountAction, cv.maybe_simple_value(SHARE_SCHEMA, key=CONF_SHARE), synchronous=True
)
async def mount_to_code(config, action_id, template_arg, args):
    var = await _share_action(config, action_id, template_arg, args)
    cg.add(var.set_mount(True))
    return var


@automation.register_action(
    "network_shares.unmount", ShareMountAction, cv.maybe_simple_value(SHARE_SCHEMA, key=CONF_SHARE), synchronous=True
)
async def unmount_to_code(config, action_id, template_arg, args):
    var = await _share_action(config, action_id, template_arg, args)
    cg.add(var.set_mount(False))
    return var


@automation.register_condition(
    "network_shares.mounted", ShareMountedCondition, cv.maybe_simple_value(SHARE_SCHEMA, key=CONF_SHARE)
)
async def mounted_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_share(await cg.templatable(config[CONF_SHARE], args, cg.std_string)))
    return var


@automation.register_action(
    "network_shares.watch",
    SharesWatchAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(NetworkShares),
            cv.Required(CONF_ON_CHANGE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def watch_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    await automation.build_automation(var.get_change_trigger(), [], config[CONF_ON_CHANGE])
    return var
