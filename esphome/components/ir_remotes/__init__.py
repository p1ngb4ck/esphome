from esphome import automation
import esphome.codegen as cg
from esphome.components import remote_base, storage
from esphome.components.hid import HID_INPUT_SCHEMA, HIDInput, setup_hid_input
import esphome.config_validation as cv
from esphome.const import (
    CONF_BUTTON,
    CONF_CARRIER_FREQUENCY,
    CONF_ID,
    CONF_INDEX,
    CONF_NAME,
    CONF_TRIGGER_ID,
)

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["storage", "psram"]
AUTO_LOAD = ["remote_base", "hid"]

CONF_FOLDER = "folder"
CONF_IN_USE = "in_use"
CONF_ON_CHANGE = "on_change"
CONF_ON_COMPLETE = "on_complete"
CONF_ON_MISSING = "on_missing"
CONF_ON_READ = "on_read"
CONF_ON_STARTED = "on_started"
CONF_RECEIVER = "receiver"
CONF_RECEIVERS = "receivers"
CONF_REMOTE = "remote"
CONF_SKIP = "skip"
CONF_TAP_ID = "tap_id"
CONF_TRANSMITTERS = "transmitters"
CONF_OFFSET = "offset"
CONF_SELECTED = "selected"
CONF_LIST = "list"
CONF_STEP = "step"
CONF_SIZE = "size"
CONF_ON_CURRENT = "on_current"
CONF_ON_LEARNED = "on_learned"
CONF_ON_SKIPPED = "on_skipped"
CONF_ON_OPEN = "on_open"

ir_remotes_ns = cg.esphome_ns.namespace("ir_remotes")
IRRemotes = ir_remotes_ns.class_("IRRemotes", cg.Component, HIDInput)
ReceiverTap = ir_remotes_ns.class_("ReceiverTap", remote_base.RemoteReceiverListener)
SendAction = ir_remotes_ns.class_("SendAction", automation.Action)
ChangeTrigger = ir_remotes_ns.class_("ChangeTrigger", automation.Trigger.template())
ScanAction = ir_remotes_ns.class_("ScanAction", automation.Action)
ReadAction = ir_remotes_ns.class_("ReadAction", automation.Action)
ReadRemoteAction = ir_remotes_ns.class_("ReadRemoteAction", automation.Action)
ReadButtonAction = ir_remotes_ns.class_("ReadButtonAction", automation.Action)
ReadReceiverAction = ir_remotes_ns.class_("ReadReceiverAction", automation.Action)
ReadTransmitterAction = ir_remotes_ns.class_("ReadTransmitterAction", automation.Action)
ReadDraftAction = ir_remotes_ns.class_("ReadDraftAction", automation.Action)
SetFolderAction = ir_remotes_ns.class_("SetFolderAction", automation.Action)
SetTransmitterAction = ir_remotes_ns.class_("SetTransmitterAction", automation.Action)
SetInUseAction = ir_remotes_ns.class_("SetInUseAction", automation.Action)
RenameAction = ir_remotes_ns.class_("RenameAction", automation.Action)
DeleteAction = ir_remotes_ns.class_("DeleteAction", automation.Action)
LearnDetectAction = ir_remotes_ns.class_("LearnDetectAction", automation.Action)
LearnMoreAction = ir_remotes_ns.class_("LearnMoreAction", automation.Action)
LearnNextAction = ir_remotes_ns.class_("LearnNextAction", automation.Action)
LearnKeyAction = ir_remotes_ns.class_("LearnKeyAction", automation.Action)
LearnButtonAction = ir_remotes_ns.class_("LearnButtonAction", automation.Action)
LearnRedoAction = ir_remotes_ns.class_("LearnRedoAction", automation.Action)
LearnCancelAction = ir_remotes_ns.class_("LearnCancelAction", automation.Action)
LearnSaveAction = ir_remotes_ns.class_("LearnSaveAction", automation.Action)
KeyLearnedCondition = ir_remotes_ns.class_("KeyLearnedCondition", automation.Condition)
DetectingCondition = ir_remotes_ns.class_("DetectingCondition", automation.Condition)
PageAction = ir_remotes_ns.class_("PageAction", automation.Action)
ReadKeyAction = ir_remotes_ns.class_("ReadKeyAction", automation.Action)
PageList = ir_remotes_ns.enum("PageList", is_class=True)
PAGE_LISTS = {
    "remotes": PageList.REMOTES,
    "buttons": PageList.BUTTONS,
    "receivers": PageList.RECEIVERS,
    "transmitters": PageList.TRANSMITTERS,
}
SkipMode = ir_remotes_ns.enum("SkipMode", is_class=True)
SKIP_MODES = {
    "none": SkipMode.NONE,
    "current": SkipMode.CURRENT,
    "digits": SkipMode.DIGITS,
}

RECEIVER_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(remote_base.RemoteReceiverBase),
        cv.Required(CONF_NAME): cv.string_strict,
        cv.GenerateID(CONF_TAP_ID): cv.declare_id(ReceiverTap),
    }
)

TRANSMITTER_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(remote_base.RemoteTransmitterBase),
        cv.Required(CONF_NAME): cv.string_strict,
    }
)

CONFIG_SCHEMA = cv.COMPONENT_SCHEMA.extend(
    {
        cv.GenerateID(): cv.declare_id(IRRemotes),
        cv.Optional(CONF_FOLDER, default="/sdcard/ir"): cv.string_strict,
        cv.Optional(CONF_CARRIER_FREQUENCY, default="38kHz"): cv.All(
            cv.frequency, cv.Range(min=10000.0, max=1000000.0), cv.int_
        ),
        cv.Required(CONF_RECEIVERS): cv.All(
            cv.ensure_list(RECEIVER_SCHEMA), cv.Length(min=1, max=255)
        ),
        cv.Optional(CONF_TRANSMITTERS, default=[]): cv.ensure_list(TRANSMITTER_SCHEMA),
        cv.Optional(CONF_ON_CHANGE): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ChangeTrigger)}
        ),
    }
).extend(HID_INPUT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await setup_hid_input(var, config)
    cg.add_define("USE_IR_REMOTES")
    for protocol in (
        "nec",
        "samsung",
        "samsung36",
        "sony",
        "rc5",
        "rc6",
        "panasonic",
        "jvc",
        "lg",
        "dish",
    ):
        remote_base.request_protocol(protocol)
    storage.request_storage_worker()
    cg.add(var.set_default_folder(config[CONF_FOLDER]))
    cg.add(var.set_carrier_frequency(config[CONF_CARRIER_FREQUENCY]))
    for index, entry in enumerate(config[CONF_RECEIVERS]):
        receiver = await cg.get_variable(entry[CONF_ID])
        tap = cg.new_Pvariable(entry[CONF_TAP_ID], var, index)
        remote_base.add_listener(receiver, tap)
        cg.add(var.add_receiver(entry[CONF_NAME]))
    for entry in config[CONF_TRANSMITTERS]:
        transmitter = await cg.get_variable(entry[CONF_ID])
        cg.add(var.add_transmitter(transmitter, entry[CONF_NAME]))
    for conf in config.get(CONF_ON_CHANGE, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)


@automation.register_action(
    "ir_remotes.send",
    SendAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(IRRemotes),
            cv.Required(CONF_REMOTE): cv.templatable(cv.string),
            cv.Required(CONF_BUTTON): cv.templatable(cv.string),
        }
    ),
    synchronous=True,
)
async def ir_remotes_send_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    remote = await cg.templatable(config[CONF_REMOTE], args, cg.std_string)
    cg.add(var.set_remote(remote))
    button = await cg.templatable(config[CONF_BUTTON], args, cg.std_string)
    cg.add(var.set_button(button))
    return var


PARENT_SCHEMA = cv.Schema({cv.GenerateID(): cv.use_id(IRRemotes)})
INDEX = cv.templatable(cv.int_)
ON_READ = automation.validate_automation(single=True)

STRING = cg.std_string


async def _new(config, action_id, template_arg, *extra):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(action_id, template_arg, parent, *extra)


async def _set(var, config, key, args, kind):
    value = await cg.templatable(config[key], args, kind)
    cg.add(getattr(var, f"set_{key}")(value))


async def _trigger(var, config, key, getter, arguments):
    if conf := config.get(key):
        await automation.build_automation(getattr(var, getter)(), arguments, conf)


async def _optional(var, config, key, args, kind):
    if key in config:
        await _set(var, config, key, args, kind)


@automation.register_action(
    "ir_remotes.scan", ScanAction, automation.maybe_simple_id(PARENT_SCHEMA), synchronous=True
)
async def ir_remotes_scan_to_code(config, action_id, template_arg, args):
    return await _new(config, action_id, template_arg)


@automation.register_action(
    "ir_remotes.read",
    ReadAction,
    PARENT_SCHEMA.extend({cv.Required(CONF_ON_READ): ON_READ}),
    synchronous=True,
)
async def ir_remotes_read_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _trigger(
        var,
        config,
        CONF_ON_READ,
        "get_read_trigger",
        [
            (cg.int_, "remotes"),
            (cg.int_, "receivers"),
            (cg.int_, "transmitters"),
            (cg.int_, "transmitter"),
            (STRING, "folder"),
        ],
    )
    return var


@automation.register_action(
    "ir_remotes.read_remote",
    ReadRemoteAction,
    PARENT_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): INDEX,
            cv.Optional(CONF_OFFSET): INDEX,
            cv.Optional(CONF_ON_READ): ON_READ,
            cv.Optional(CONF_ON_MISSING): ON_READ,
        }
    ),
    synchronous=True,
)
async def ir_remotes_read_remote_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_INDEX, args, cg.int_)
    await _optional(var, config, CONF_OFFSET, args, cg.int_)
    await _trigger(
        var,
        config,
        CONF_ON_READ,
        "get_read_trigger",
        [
            (cg.int_, "index"),
            (STRING, "name"),
            (STRING, "path"),
            (cg.int_, "buttons"),
            (cg.bool_, "in_use"),
            (cg.bool_, "loaded"),
        ],
    )
    await _trigger(var, config, CONF_ON_MISSING, "get_missing_trigger", [])
    return var


@automation.register_action(
    "ir_remotes.read_button",
    ReadButtonAction,
    PARENT_SCHEMA.extend(
        {
            cv.Required(CONF_REMOTE): INDEX,
            cv.Required(CONF_INDEX): INDEX,
            cv.Optional(CONF_OFFSET): INDEX,
            cv.Optional(CONF_ON_READ): ON_READ,
            cv.Optional(CONF_ON_MISSING): ON_READ,
        }
    ),
    synchronous=True,
)
async def ir_remotes_read_button_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_REMOTE, args, cg.int_)
    await _set(var, config, CONF_INDEX, args, cg.int_)
    await _optional(var, config, CONF_OFFSET, args, cg.int_)
    await _trigger(
        var,
        config,
        CONF_ON_READ,
        "get_read_trigger",
        [
            (cg.int_, "index"),
            (STRING, "remote"),
            (STRING, "name"),
            (STRING, "label"),
            (cg.int_, "khz"),
        ],
    )
    await _trigger(var, config, CONF_ON_MISSING, "get_missing_trigger", [])
    return var


@automation.register_action(
    "ir_remotes.read_receiver",
    ReadReceiverAction,
    PARENT_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): INDEX,
            cv.Optional(CONF_OFFSET): INDEX,
            cv.Optional(CONF_SELECTED): INDEX,
            cv.Optional(CONF_ON_READ): ON_READ,
            cv.Optional(CONF_ON_MISSING): ON_READ,
        }
    ),
    synchronous=True,
)
async def ir_remotes_read_receiver_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_INDEX, args, cg.int_)
    await _optional(var, config, CONF_OFFSET, args, cg.int_)
    await _optional(var, config, CONF_SELECTED, args, cg.int_)
    await _trigger(
        var,
        config,
        CONF_ON_READ,
        "get_read_trigger",
        [(cg.int_, "index"), (STRING, "name"), (cg.bool_, "chosen")],
    )
    await _trigger(var, config, CONF_ON_MISSING, "get_missing_trigger", [])
    return var


@automation.register_action(
    "ir_remotes.read_transmitter",
    ReadTransmitterAction,
    PARENT_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): INDEX,
            cv.Optional(CONF_OFFSET): INDEX,
            cv.Optional(CONF_ON_READ): ON_READ,
            cv.Optional(CONF_ON_MISSING): ON_READ,
        }
    ),
    synchronous=True,
)
async def ir_remotes_read_transmitter_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_INDEX, args, cg.int_)
    await _optional(var, config, CONF_OFFSET, args, cg.int_)
    await _trigger(
        var,
        config,
        CONF_ON_READ,
        "get_read_trigger",
        [(cg.int_, "index"), (STRING, "name"), (cg.bool_, "chosen")],
    )
    await _trigger(var, config, CONF_ON_MISSING, "get_missing_trigger", [])
    return var


@automation.register_action(
    "ir_remotes.read_draft",
    ReadDraftAction,
    PARENT_SCHEMA.extend(
        {
            cv.Optional(CONF_ON_READ): ON_READ,
            cv.Optional(CONF_ON_MISSING): ON_READ,
        }
    ),
    synchronous=True,
)
async def ir_remotes_read_draft_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _trigger(
        var,
        config,
        CONF_ON_READ,
        "get_read_trigger",
        [
            (STRING, "name"),
            (cg.bool_, "detected"),
            (STRING, "protocol"),
            (cg.int_, "buttons"),
            (cg.int_, "standard"),
            (cg.int_, "key"),
            (STRING, "key_name"),
            (STRING, "key_label"),
            (cg.int_, "state"),
            (cg.int_, "presses"),
            (cg.bool_, "mismatch"),
            (cg.int_, "seen"),
            (cg.uint32, "learned"),
            (cg.uint32, "skipped"),
            (STRING, "learned_labels"),
            (STRING, "missing_labels"),
            (STRING, "own"),
        ],
    )
    await _trigger(var, config, CONF_ON_MISSING, "get_missing_trigger", [])
    return var


@automation.register_action(
    "ir_remotes.set_folder",
    SetFolderAction,
    PARENT_SCHEMA.extend({cv.Required(CONF_FOLDER): cv.templatable(cv.string)}),
    synchronous=True,
)
async def ir_remotes_set_folder_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_FOLDER, args, STRING)
    return var


@automation.register_action(
    "ir_remotes.set_transmitter",
    SetTransmitterAction,
    PARENT_SCHEMA.extend({cv.Required(CONF_INDEX): INDEX}),
    synchronous=True,
)
async def ir_remotes_set_transmitter_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_INDEX, args, cg.int_)
    return var


@automation.register_action(
    "ir_remotes.set_in_use",
    SetInUseAction,
    PARENT_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): INDEX,
            cv.Required(CONF_IN_USE): cv.templatable(cv.boolean),
        }
    ),
    synchronous=True,
)
async def ir_remotes_set_in_use_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_INDEX, args, cg.int_)
    await _set(var, config, CONF_IN_USE, args, cg.bool_)
    return var


@automation.register_action(
    "ir_remotes.rename",
    RenameAction,
    PARENT_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): INDEX,
            cv.Required(CONF_NAME): cv.templatable(cv.string),
        }
    ),
    synchronous=True,
)
async def ir_remotes_rename_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_INDEX, args, cg.int_)
    await _set(var, config, CONF_NAME, args, STRING)
    return var


@automation.register_action(
    "ir_remotes.delete",
    DeleteAction,
    PARENT_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): INDEX,
            cv.Optional(CONF_ON_STARTED): ON_READ,
        }
    ),
    synchronous=True,
)
async def ir_remotes_delete_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_INDEX, args, cg.int_)
    await _trigger(var, config, CONF_ON_STARTED, "get_started_trigger", [])
    return var


@automation.register_action(
    "ir_remotes.learn_detect",
    LearnDetectAction,
    PARENT_SCHEMA.extend(
        {
            cv.Required(CONF_NAME): cv.templatable(cv.string),
            cv.Required(CONF_RECEIVER): INDEX,
            cv.Optional(CONF_ON_STARTED): ON_READ,
        }
    ),
    synchronous=True,
)
async def ir_remotes_learn_detect_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_NAME, args, STRING)
    await _set(var, config, CONF_RECEIVER, args, cg.int_)
    await _trigger(var, config, CONF_ON_STARTED, "get_started_trigger", [])
    return var


@automation.register_action(
    "ir_remotes.learn_more",
    LearnMoreAction,
    PARENT_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): INDEX,
            cv.Required(CONF_RECEIVER): INDEX,
            cv.Optional(CONF_ON_STARTED): ON_READ,
        }
    ),
    synchronous=True,
)
async def ir_remotes_learn_more_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_INDEX, args, cg.int_)
    await _set(var, config, CONF_RECEIVER, args, cg.int_)
    await _trigger(
        var, config, CONF_ON_STARTED, "get_started_trigger", [(cg.bool_, "in_use")]
    )
    return var


@automation.register_action(
    "ir_remotes.learn_next",
    LearnNextAction,
    PARENT_SCHEMA.extend(
        {
            cv.Optional(CONF_SKIP, default="none"): cv.enum(SKIP_MODES, lower=True),
            cv.Optional(CONF_ON_COMPLETE): ON_READ,
        }
    ),
    synchronous=True,
)
async def ir_remotes_learn_next_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg, config[CONF_SKIP])
    await _trigger(var, config, CONF_ON_COMPLETE, "get_complete_trigger", [])
    return var


@automation.register_action(
    "ir_remotes.learn_key",
    LearnKeyAction,
    PARENT_SCHEMA.extend({cv.Required(CONF_INDEX): INDEX}),
    synchronous=True,
)
async def ir_remotes_learn_key_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_INDEX, args, cg.int_)
    return var


@automation.register_action(
    "ir_remotes.learn_button",
    LearnButtonAction,
    PARENT_SCHEMA.extend({cv.Required(CONF_NAME): cv.templatable(cv.string)}),
    synchronous=True,
)
async def ir_remotes_learn_button_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_NAME, args, STRING)
    return var


@automation.register_action(
    "ir_remotes.learn_redo",
    LearnRedoAction,
    automation.maybe_simple_id(PARENT_SCHEMA),
    synchronous=True,
)
async def ir_remotes_learn_redo_to_code(config, action_id, template_arg, args):
    return await _new(config, action_id, template_arg)


@automation.register_action(
    "ir_remotes.learn_cancel",
    LearnCancelAction,
    automation.maybe_simple_id(PARENT_SCHEMA),
    synchronous=True,
)
async def ir_remotes_learn_cancel_to_code(config, action_id, template_arg, args):
    return await _new(config, action_id, template_arg)


@automation.register_action(
    "ir_remotes.learn_save",
    LearnSaveAction,
    PARENT_SCHEMA.extend({cv.Required(CONF_IN_USE): cv.templatable(cv.boolean)}),
    synchronous=True,
)
async def ir_remotes_learn_save_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_IN_USE, args, cg.bool_)
    return var


@automation.register_condition(
    "ir_remotes.key_learned",
    KeyLearnedCondition,
    automation.maybe_simple_id(PARENT_SCHEMA),
)
async def ir_remotes_key_learned_to_code(config, condition_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(condition_id, template_arg, parent)


@automation.register_condition(
    "ir_remotes.is_detecting",
    DetectingCondition,
    automation.maybe_simple_id(PARENT_SCHEMA),
)
async def ir_remotes_is_detecting_to_code(config, condition_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(condition_id, template_arg, parent)


@automation.register_action(
    "ir_remotes.page",
    PageAction,
    PARENT_SCHEMA.extend(
        {
            cv.Required(CONF_LIST): cv.enum(PAGE_LISTS, lower=True),
            cv.Optional(CONF_REMOTE): INDEX,
            cv.Required(CONF_OFFSET): INDEX,
            cv.Optional(CONF_STEP): INDEX,
            cv.Optional(CONF_SIZE, default=8): cv.int_range(min=1, max=64),
            cv.Required(CONF_ON_READ): ON_READ,
        }
    ),
    synchronous=True,
)
async def ir_remotes_page_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg, config[CONF_LIST], config[CONF_SIZE])
    await _optional(var, config, CONF_REMOTE, args, cg.int_)
    await _set(var, config, CONF_OFFSET, args, cg.int_)
    await _optional(var, config, CONF_STEP, args, cg.int_)
    await _trigger(
        var,
        config,
        CONF_ON_READ,
        "get_read_trigger",
        [
            (cg.int_, "offset"),
            (cg.int_, "first_shown"),
            (cg.int_, "last_shown"),
            (cg.int_, "total"),
            (cg.bool_, "filled"),
            (cg.bool_, "single"),
            (cg.bool_, "at_start"),
            (cg.bool_, "at_end"),
        ],
    )
    return var


@automation.register_action(
    "ir_remotes.read_key",
    ReadKeyAction,
    PARENT_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): INDEX,
            cv.Optional(CONF_ON_CURRENT): ON_READ,
            cv.Optional(CONF_ON_LEARNED): ON_READ,
            cv.Optional(CONF_ON_SKIPPED): ON_READ,
            cv.Optional(CONF_ON_OPEN): ON_READ,
        }
    ),
    synchronous=True,
)
async def ir_remotes_read_key_to_code(config, action_id, template_arg, args):
    var = await _new(config, action_id, template_arg)
    await _set(var, config, CONF_INDEX, args, cg.int_)
    await _trigger(var, config, CONF_ON_CURRENT, "get_current_trigger", [])
    await _trigger(var, config, CONF_ON_LEARNED, "get_learned_trigger", [])
    await _trigger(var, config, CONF_ON_SKIPPED, "get_skipped_trigger", [])
    await _trigger(var, config, CONF_ON_OPEN, "get_open_trigger", [])
    return var
