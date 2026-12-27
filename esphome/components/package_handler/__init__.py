from esphome import automation
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_CONDITION, CONF_ID, CONF_LAMBDA, CONF_NAME, CONF_TRIGGER_ID

DEPENDENCIES = ["package_manager"]
MULTI_CONF = True

CONF_ON_CALL = "on_call"

package_manager_ns = cg.esphome_ns.namespace("package_manager")
Handler = package_manager_ns.class_("Handler")
HandlerTrigger = automation.Trigger.template(cg.std_string, cg.int_)

HANDLER_ARGS = [(cg.std_string, "text"), (cg.int_, "number")]

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(Handler),
            cv.Required(CONF_NAME): cv.All(cv.string_strict, cv.Length(min=1, max=63)),
            cv.Exclusive(CONF_LAMBDA, "handler"): cv.returning_lambda,
            cv.Exclusive(CONF_ON_CALL, "handler"): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(HandlerTrigger)}, single=True
            ),
            cv.Optional(CONF_CONDITION): automation.validate_potentially_and_condition,
        }
    ),
    cv.has_exactly_one_key(CONF_LAMBDA, CONF_ON_CALL),
)


async def to_code(config):
    if CONF_LAMBDA in config:
        fn = await cg.process_lambda(config[CONF_LAMBDA], HANDLER_ARGS, capture="", return_type=cg.bool_)
        var = cg.new_Pvariable(config[CONF_ID], config[CONF_NAME], fn)
    else:
        trigger = cg.new_Pvariable(config[CONF_ON_CALL][CONF_TRIGGER_ID])
        await automation.build_automation(trigger, HANDLER_ARGS, config[CONF_ON_CALL])
        condition = cg.nullptr
        if CONF_CONDITION in config:
            condition = await automation.build_condition(
                config[CONF_CONDITION], cg.TemplateArguments(cg.std_string, cg.int_), HANDLER_ARGS
            )
        var = cg.new_Pvariable(config[CONF_ID], config[CONF_NAME], condition, trigger)
    cg.add(package_manager_ns.register_handler(var))
