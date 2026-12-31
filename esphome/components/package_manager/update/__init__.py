from esphome import automation
import esphome.codegen as cg
from esphome.components import network, update
from esphome.components.http_request import CONF_HTTP_REQUEST_ID, HttpRequestComponent
from esphome.components.time import RealTimeClock
import esphome.config_validation as cv
from esphome.const import (
    CONF_CHANNEL,
    CONF_CHECK,
    CONF_FILE,
    CONF_ID,
    CONF_ON_ERROR,
    CONF_TIME_ID,
    CONF_TRIGGER_ID,
)
from esphome.types import ConfigType

from .. import PackageManager, package_manager_ns

AUTO_LOAD = ["json"]
DEPENDENCIES = ["package_manager", "http_request", "network"]

PackageUpdate = package_manager_ns.class_(
    "PackageUpdate", update.UpdateEntity, cg.PollingComponent, cg.Parented.template(PackageManager)
)

UpdateChangeTrigger = package_manager_ns.class_("UpdateChangeTrigger", automation.Trigger.template())
UpdateProgressTrigger = package_manager_ns.class_("UpdateProgressTrigger", automation.Trigger.template(cg.int_))
UpdateErrorTrigger = package_manager_ns.class_("UpdateErrorTrigger", automation.Trigger.template())
UpdateReadAction = package_manager_ns.class_(
    "UpdateReadAction", automation.Action, cg.Parented.template(PackageUpdate)
)
UpdateSetAction = package_manager_ns.class_("UpdateSetAction", automation.Action, cg.Parented.template(PackageUpdate))
UpdateCheckAction = package_manager_ns.class_(
    "UpdateCheckAction", automation.Action, cg.Parented.template(PackageUpdate)
)
UpdateStartAction = package_manager_ns.class_(
    "UpdateStartAction", automation.Action, cg.Parented.template(PackageUpdate)
)
UpdateFileReadAction = package_manager_ns.class_(
    "UpdateFileReadAction", automation.Action, cg.Parented.template(PackageUpdate)
)

CONF_PACKAGE_MANAGER_ID = "package_manager_id"
CONF_AUTOMATIC = "automatic"
CONF_ON_CHANGE = "on_change"
CONF_ON_PROGRESS = "on_progress"
CONF_ON_READ = "on_read"

CONFIG_SCHEMA = (
    update.update_schema(PackageUpdate)
    .extend(
        {
            cv.GenerateID(CONF_PACKAGE_MANAGER_ID): cv.use_id(PackageManager),
            cv.GenerateID(CONF_HTTP_REQUEST_ID): cv.use_id(HttpRequestComponent),
            cv.OnlyWith(CONF_TIME_ID, "time"): cv.use_id(RealTimeClock),
            cv.Optional(CONF_ON_CHANGE): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(UpdateChangeTrigger)}
            ),
            cv.Optional(CONF_ON_PROGRESS): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(UpdateProgressTrigger)}
            ),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(UpdateErrorTrigger)}
            ),
        }
    )
    .extend(cv.polling_component_schema("never"))
)


async def to_code(config: ConfigType) -> None:
    var = await update.new_update(config)
    await cg.register_component(var, config)
    await cg.register_parented(var, config[CONF_PACKAGE_MANAGER_ID])
    cg.add(var.set_http_request(await cg.get_variable(config[CONF_HTTP_REQUEST_ID])))
    if CONF_TIME_ID in config:
        cg.add(var.set_time(await cg.get_variable(config[CONF_TIME_ID])))
    cg.add_define("USE_PACKAGE_MANAGER_UPDATE")
    await network.register_interface_listener(var)
    for key, args in ((CONF_ON_CHANGE, []), (CONF_ON_PROGRESS, [(cg.int_, "x")]), (CONF_ON_ERROR, [])):
        for conf in config.get(key, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
            await automation.build_automation(trigger, args, conf)


UPDATE_ACTION_SCHEMA = cv.Schema({cv.GenerateID(): cv.use_id(PackageUpdate)})
UPDATE_VALUES = [
    (cg.std_string, "installed"),
    (cg.std_string, "offer"),
    (cg.int_, "offer_kb"),
    (cg.int_, "check"),
    (cg.int_, "channel"),
    (cg.bool_, "automatic"),
    (cg.bool_, "restore"),
    (cg.bool_, "checking"),
    (cg.int_, "step"),
    (cg.int_, "percent"),
    (cg.std_string, "last"),
    (cg.std_string, "next"),
    (cg.std_string, "error"),
    (cg.std_string, "firmware_id"),
    (cg.std_string, "revision"),
    (cg.std_string, "published"),
    (cg.std_string, "target"),
]


async def _parented(action_id, template_arg, config):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_action(
    "package_manager.update_read",
    UpdateReadAction,
    UPDATE_ACTION_SCHEMA.extend({cv.Required(CONF_ON_READ): automation.validate_automation(single=True)}),
    synchronous=True,
)
async def update_read_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    await automation.build_automation(var.get_read_trigger(), UPDATE_VALUES, config[CONF_ON_READ])
    return var


@automation.register_action(
    "package_manager.update_set",
    UpdateSetAction,
    UPDATE_ACTION_SCHEMA.extend(
        {
            cv.Optional(CONF_CHECK): cv.templatable(cv.int_range(min=0, max=3)),
            cv.Optional(CONF_CHANNEL): cv.templatable(cv.int_range(min=0, max=2)),
            cv.Optional(CONF_AUTOMATIC): cv.templatable(cv.boolean),
        }
    ),
    synchronous=True,
)
async def update_set_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    if CONF_CHECK in config:
        cg.add(var.set_check(await cg.templatable(config[CONF_CHECK], args, cg.int_)))
    if CONF_CHANNEL in config:
        cg.add(var.set_channel(await cg.templatable(config[CONF_CHANNEL], args, cg.int_)))
    if CONF_AUTOMATIC in config:
        cg.add(var.set_automatic(await cg.templatable(config[CONF_AUTOMATIC], args, cg.bool_)))
    return var


@automation.register_action(
    "package_manager.update_check", UpdateCheckAction, UPDATE_ACTION_SCHEMA, synchronous=True
)
async def update_check_to_code(config, action_id, template_arg, args):
    return await _parented(action_id, template_arg, config)


@automation.register_action(
    "package_manager.update_start",
    UpdateStartAction,
    UPDATE_ACTION_SCHEMA.extend({cv.Optional(CONF_FILE): cv.templatable(cv.string_strict)}),
    synchronous=True,
)
async def update_start_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    if CONF_FILE in config:
        cg.add(var.set_file(await cg.templatable(config[CONF_FILE], args, cg.std_string)))
    return var


FILE_VALUES = [
    (cg.std_string, "firmware_id"),
    (cg.std_string, "revision"),
    (cg.int_, "size_kb"),
    (cg.int_, "packages"),
    (cg.std_string, "problem"),
]


@automation.register_action(
    "package_manager.update_file_read",
    UpdateFileReadAction,
    UPDATE_ACTION_SCHEMA.extend(
        {
            cv.Required(CONF_FILE): cv.templatable(cv.string_strict),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def update_file_read_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    cg.add(var.set_file(await cg.templatable(config[CONF_FILE], args, cg.std_string)))
    await automation.build_automation(var.get_read_trigger(), FILE_VALUES, config[CONF_ON_READ])
    return var
