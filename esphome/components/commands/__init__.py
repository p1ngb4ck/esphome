from esphome import automation
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_COMMAND, CONF_DATA, CONF_TRIGGER_ID, CONF_VARIABLES
from esphome.core import ID, EsphomeError
from esphome.cpp_generator import MockObj

AUTO_LOAD = ["json"]

CONF_SUCCESS = "success"
CONF_ERROR_MESSAGE = "error_message"

commands_ns = cg.esphome_ns.namespace("commands")
YamlCommand = commands_ns.class_("YamlCommand", automation.Trigger)
CommandRespondAction = commands_ns.class_("CommandRespondAction", automation.Action)
CommandFinishAction = commands_ns.class_("CommandFinishAction", automation.Action)
CommandArgType = cg.esphome_ns.enum("CommandArgType")

_SCALARS = {
    "bool": (cg.bool_, "COMMAND_ARG_BOOL"),
    "int": (cg.int32, "COMMAND_ARG_INT"),
    "float": (cg.float_, "COMMAND_ARG_FLOAT"),
    "string": (cg.std_string, "COMMAND_ARG_STRING"),
}
ARG_TYPES = {
    **_SCALARS,
    **{
        f"{name}[]": (cg.std_vector.template(native), f"{enum}_ARRAY")
        for name, (native, enum) in _SCALARS.items()
    },
}

CONFIG_SCHEMA = automation.validate_automation(
    {
        cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(YamlCommand),
        cv.Required(CONF_COMMAND): cv.valid_name,
        cv.Optional(CONF_VARIABLES, default={}): cv.Schema(
            {cv.validate_id_name: cv.one_of(*ARG_TYPES, lower=True)}
        ),
    }
)


async def to_code(config):
    registry = MockObj("global_commands")
    for index, conf in enumerate(config):
        variables = conf[CONF_VARIABLES]
        strings = cg.progmem_array(
            ID(f"command{index}_strings", is_declaration=True, type=cg.const_char_ptr),
            [cg.shared_progmem_string(text) for text in (conf[CONF_COMMAND], *variables)],
        )
        types = cg.nullptr
        if variables:
            types = cg.progmem_array(
                ID(f"command{index}_types", is_declaration=True, type=CommandArgType),
                [cg.RawExpression(ARG_TYPES[kind][1]) for kind in variables.values()],
            )
        natives = [ARG_TYPES[kind][0] for kind in variables.values()]
        trigger = cg.new_Pvariable(
            conf[CONF_TRIGGER_ID], cg.TemplateArguments(*natives), strings, types
        )
        cg.add(registry.add(trigger))
        args = [(cg.uint32, "call_id"), *zip(natives, variables)]
        auto = await automation.build_automation(trigger, args, conf)
        finish = cg.new_Pvariable(
            ID(
                f"{conf[CONF_TRIGGER_ID]}__finish",
                is_declaration=True,
                type=CommandFinishAction.template(
                    cg.TemplateArguments(*(native for native, _name in args))
                ),
            )
        )
        cg.add(auto.add_action(finish))


COMMAND_RESPOND_ACTION_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_SUCCESS, default=True): cv.templatable(cv.boolean),
        cv.Optional(CONF_ERROR_MESSAGE, default=""): cv.templatable(cv.string),
        cv.Optional(CONF_DATA): cv.lambda_,
    }
)


@automation.register_action(
    "command.respond",
    CommandRespondAction,
    COMMAND_RESPOND_ACTION_SCHEMA,
    synchronous=True,
)
async def command_respond_to_code(config, action_id, template_arg, args):
    if not any(name == "call_id" for _type, name in args):
        raise EsphomeError(
            "command.respond can only be used inside the 'then:' of a command"
        )
    var = cg.new_Pvariable(action_id, template_arg)
    templ = await cg.templatable(config[CONF_SUCCESS], args, cg.bool_)
    cg.add(var.set_success(templ))
    templ = await cg.templatable(config[CONF_ERROR_MESSAGE], args, cg.std_string)
    cg.add(var.set_error_message(templ))
    if CONF_DATA in config:
        lambda_ = await cg.process_lambda(
            config[CONF_DATA], args + [(cg.JsonObject, "root")], return_type=cg.void
        )
        cg.add(var.set_data(lambda_))
    return var
