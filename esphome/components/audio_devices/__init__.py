from esphome import automation
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_INDEX, CONF_TRIGGER_ID
from esphome.core import CORE

CODEOWNERS = ["@p1ngb4ck"]
AUTO_LOAD = ["speaker.mixer"]

CONF_AUDIO_DEVICES_ID = "audio_devices_id"
CONF_DEFAULT_VOLUME = "default_volume"
CONF_PACKAGE_MANAGER = "package_manager"
CONF_ON_DEVICES = "on_devices"
CONF_ON_USE = "on_use"
CONF_ON_VOLUME = "on_volume"
CONF_ON_MUTE = "on_mute"
CONF_STEP = "step"
CONF_PEAK = "peak"
CONF_RMS = "rms"
CONF_RANGE = "range"
CONF_ON_READ = "on_read"
CONF_ON_NONE = "on_none"
CONF_SCALE = "scale"
CONF_USER = "user"
CONF_OUTPUT = "output"
CONF_VOLUME = "volume"
CONF_SELECTED = "selected"

audio_devices_ns = cg.esphome_ns.namespace("audio_devices")
AudioDevices = audio_devices_ns.class_("AudioDevices", cg.Component)
OutputDevice = audio_devices_ns.class_("OutputDevice")
InputDevice = audio_devices_ns.class_("InputDevice")
DeviceType = audio_devices_ns.enum("DeviceType")
DEVICE_TYPES = {
    "i2s": DeviceType.DEVICE_I2S,
    "usb": DeviceType.DEVICE_USB,
    "bluetooth": DeviceType.DEVICE_BLUETOOTH,
    "other": DeviceType.DEVICE_OTHER,
}
MicrophonePtr = cg.esphome_ns.namespace("microphone").class_("Microphone").operator("ptr")

DevicesTrigger = audio_devices_ns.class_("DevicesTrigger", automation.Trigger.template())
UseTrigger = audio_devices_ns.class_("UseTrigger", automation.Trigger.template())
VolumeTrigger = audio_devices_ns.class_("VolumeTrigger", automation.Trigger.template(cg.uint32))
MuteTrigger = audio_devices_ns.class_("MuteTrigger", automation.Trigger.template(cg.bool_))
MicLevelTrigger = audio_devices_ns.class_(
    "MicLevelTrigger", automation.Trigger.template(cg.float_, cg.float_, cg.int_)
)
CONF_ON_MIC_LEVEL = "on_mic_level"
_PARENTED = cg.Parented.template(AudioDevices)
MeterStartAction = audio_devices_ns.class_("MeterStartAction", automation.Action, _PARENTED)
MeterStopAction = audio_devices_ns.class_("MeterStopAction", automation.Action, _PARENTED)
MeterRunningCondition = audio_devices_ns.class_("MeterRunningCondition", automation.Condition, _PARENTED)
IsMutedCondition = audio_devices_ns.class_("IsMutedCondition", automation.Condition, _PARENTED)
IsPlayingCondition = audio_devices_ns.class_("IsPlayingCondition", automation.Condition, _PARENTED)
VolumeReadAction = audio_devices_ns.class_("VolumeReadAction", automation.Action, _PARENTED)
VolumeChangeAction = audio_devices_ns.class_("VolumeChangeAction", automation.Action, _PARENTED)
VolumeChange = audio_devices_ns.enum("VolumeChange")
CurrentUserReadAction = audio_devices_ns.class_("CurrentUserReadAction", automation.Action, _PARENTED)
CurrentOutputReadAction = audio_devices_ns.class_("CurrentOutputReadAction", automation.Action, _PARENTED)
CurrentOutputSelectAction = audio_devices_ns.class_("CurrentOutputSelectAction", automation.Action, _PARENTED)
LevelReadAction = audio_devices_ns.class_("LevelReadAction", automation.Action, _PARENTED)
VolumeRestoreAction = audio_devices_ns.class_("VolumeRestoreAction", automation.Action, _PARENTED)
VolumeKeys = audio_devices_ns.class_("VolumeKeys")
VolumeValues = audio_devices_ns.class_("VolumeValues")
CONF_KEYS = "keys"
CONF_VOLUMES = "volumes"
OutputReadAction = audio_devices_ns.class_("OutputReadAction", automation.Action, _PARENTED)
OutputVolumeSetAction = audio_devices_ns.class_("OutputVolumeSetAction", automation.Action, _PARENTED)
UserReadAction = audio_devices_ns.class_("UserReadAction", automation.Action, _PARENTED)
UserOutputReadAction = audio_devices_ns.class_("UserOutputReadAction", automation.Action, _PARENTED)
UserOutputSelectAction = audio_devices_ns.class_("UserOutputSelectAction", automation.Action, _PARENTED)
InputReadAction = audio_devices_ns.class_("InputReadAction", automation.Action, _PARENTED)
OutputInfoAction = audio_devices_ns.class_("OutputInfoAction", automation.Action, _PARENTED)
OutputInfoClearAction = audio_devices_ns.class_("OutputInfoClearAction", automation.Action, _PARENTED)
CONF_SHOWN = "shown"
CONF_DETAIL = "detail"
CONF_LATENCY_MS = "latency_ms"
CONF_ON_DETAIL = "on_detail"
_DETAIL_ARGS = [(cg.std_string, "name"), (cg.std_string, "detail")]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(AudioDevices),
        cv.Optional(CONF_DEFAULT_VOLUME): cv.percentage,
        cv.Optional(CONF_ON_DEVICES): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(DevicesTrigger)}
        ),
        cv.Optional(CONF_ON_USE): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(UseTrigger)}
        ),
        cv.Optional(CONF_ON_VOLUME): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(VolumeTrigger)}
        ),
        cv.Optional(CONF_ON_MUTE): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(MuteTrigger)}
        ),
        cv.Optional(CONF_ON_MIC_LEVEL): automation.validate_automation(
            {
                cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(MicLevelTrigger),
                cv.Optional(CONF_RANGE, default=60): cv.int_range(min=1, max=120),
            }
        ),
    }
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add_define("USE_AUDIO_DEVICES")
    if CONF_DEFAULT_VOLUME in config:
        cg.add(var.set_default_volume(config[CONF_DEFAULT_VOLUME]))
    manager = CORE.config.get(CONF_PACKAGE_MANAGER)
    if isinstance(manager, dict) and CONF_ID in manager:
        cg.add(var.set_package_manager(await cg.get_variable(manager[CONF_ID])))
    for key in (CONF_ON_DEVICES, CONF_ON_USE):
        for conf in config.get(key, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
            await automation.build_automation(trigger, [], conf)
    for conf in config.get(CONF_ON_VOLUME, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [(cg.uint32, "key")], conf)
    for conf in config.get(CONF_ON_MUTE, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [(cg.bool_, "muted")], conf)
    for conf in config.get(CONF_ON_MIC_LEVEL, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        cg.add(trigger.set_range(conf[CONF_RANGE]))
        await automation.build_automation(
            trigger, [(cg.float_, "peak"), (cg.float_, "rms"), (cg.int_, "level")], conf
        )


_ID_SCHEMA = cv.Schema({cv.GenerateID(): cv.use_id(AudioDevices)})
_INDEX = cv.templatable(cv.int_range(min=0))
_SCALE = cv.float_range(min=0.01, max=1.0)


def _automations(*keys):
    return {cv.Optional(key): automation.validate_automation(single=True) for key in keys}


_READ_SCHEMA = _ID_SCHEMA.extend(_automations(CONF_ON_READ, CONF_ON_NONE))


async def _action(config, action_id, template_arg, args, values):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    for key in values:
        if key in config:
            setter = getattr(var, f"set_{key}")
            cg.add(setter(await cg.templatable(config[key], args, cg.int_)))
    if CONF_SCALE in config:
        cg.add(var.set_scale(config[CONF_SCALE]))
    return var


async def _build(trigger, trigger_args, config, key):
    if key in config:
        await automation.build_automation(trigger, trigger_args, config[key])


async def _read_triggers(var, config, read_args):
    await _build(var.get_read_trigger(), read_args, config, CONF_ON_READ)
    await _build(var.get_none_trigger(), [], config, CONF_ON_NONE)


async def _plain_triggers(var, config, *keys):
    for key in keys:
        await _build(getattr(var, f"get_{key[3:]}_trigger")(), [], config, key)


@automation.register_action(
    "audio_devices.output_read",
    OutputReadAction,
    _READ_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): _INDEX,
            cv.Optional(CONF_SCALE, default=1.0): _SCALE,
            **_automations("on_playing", "on_idle", CONF_ON_DETAIL),
        }
    ),
    synchronous=True,
)
async def output_read_to_code(config, action_id, template_arg, args):
    var = await _action(config, action_id, template_arg, args, (CONF_INDEX,))
    await _read_triggers(var, config, [(cg.std_string, "name"), (cg.int_, "volume")])
    await _plain_triggers(var, config, "on_playing", "on_idle")
    await _build(var.get_detail_trigger(), _DETAIL_ARGS, config, CONF_ON_DETAIL)
    return var


@automation.register_action(
    "audio_devices.output_info",
    OutputInfoAction,
    _ID_SCHEMA.extend(
        {
            cv.Required(CONF_OUTPUT): cv.templatable(cv.string),
            cv.Optional(CONF_SHOWN): cv.templatable(cv.boolean),
            cv.Optional(CONF_DETAIL): cv.templatable(cv.string),
            cv.Optional(CONF_LATENCY_MS): cv.templatable(cv.int_range(min=-10000, max=10000)),
        }
    ),
    synchronous=True,
)
async def output_info_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_output(await cg.templatable(config[CONF_OUTPUT], args, cg.std_string)))
    if CONF_SHOWN in config:
        cg.add(var.set_shown(await cg.templatable(config[CONF_SHOWN], args, cg.bool_)))
    if CONF_DETAIL in config:
        cg.add(var.set_detail(await cg.templatable(config[CONF_DETAIL], args, cg.std_string)))
    if CONF_LATENCY_MS in config:
        cg.add(var.set_latency_ms(await cg.templatable(config[CONF_LATENCY_MS], args, cg.int_)))
    return var


@automation.register_action(
    "audio_devices.output_info_clear",
    OutputInfoClearAction,
    _ID_SCHEMA.extend({cv.Required(CONF_OUTPUT): cv.templatable(cv.string)}),
    synchronous=True,
)
async def output_info_clear_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_output(await cg.templatable(config[CONF_OUTPUT], args, cg.std_string)))
    return var


@automation.register_action(
    "audio_devices.output_volume_set",
    OutputVolumeSetAction,
    _ID_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): _INDEX,
            cv.Required(CONF_VOLUME): cv.templatable(cv.int_range(min=0, max=100)),
            cv.Optional(CONF_SCALE, default=1.0): _SCALE,
        }
    ),
    synchronous=True,
)
async def output_volume_set_to_code(config, action_id, template_arg, args):
    return await _action(config, action_id, template_arg, args, (CONF_INDEX, CONF_VOLUME))


@automation.register_action(
    "audio_devices.user_read",
    UserReadAction,
    _READ_SCHEMA.extend({cv.Required(CONF_USER): _INDEX}),
    synchronous=True,
)
async def user_read_to_code(config, action_id, template_arg, args):
    var = await _action(config, action_id, template_arg, args, (CONF_USER,))
    await _read_triggers(var, config, [(cg.std_string, "title"), (cg.int_, "outputs")])
    return var


@automation.register_action(
    "audio_devices.user_output_read",
    UserOutputReadAction,
    _READ_SCHEMA.extend(
        {
            cv.Required(CONF_USER): _INDEX,
            cv.Required(CONF_OUTPUT): _INDEX,
            **_automations("on_active", "on_inactive", CONF_ON_DETAIL),
        }
    ),
    synchronous=True,
)
async def user_output_read_to_code(config, action_id, template_arg, args):
    var = await _action(config, action_id, template_arg, args, (CONF_USER, CONF_OUTPUT))
    await _read_triggers(var, config, [(cg.std_string, "name")])
    await _plain_triggers(var, config, "on_active", "on_inactive")
    await _build(var.get_detail_trigger(), _DETAIL_ARGS, config, CONF_ON_DETAIL)
    return var


@automation.register_action(
    "audio_devices.user_output_select",
    UserOutputSelectAction,
    _ID_SCHEMA.extend({cv.Required(CONF_USER): _INDEX, cv.Required(CONF_OUTPUT): _INDEX}),
    synchronous=True,
)
async def user_output_select_to_code(config, action_id, template_arg, args):
    return await _action(config, action_id, template_arg, args, (CONF_USER, CONF_OUTPUT))


@automation.register_condition("audio_devices.is_muted", IsMutedCondition, _ID_SCHEMA)
async def is_muted_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_condition("audio_devices.is_playing", IsPlayingCondition, _ID_SCHEMA)
async def is_playing_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_action(
    "audio_devices.volume_read",
    VolumeReadAction,
    _READ_SCHEMA.extend({cv.Optional(CONF_SCALE, default=1.0): _SCALE}),
    synchronous=True,
)
async def volume_read_to_code(config, action_id, template_arg, args):
    var = await _action(config, action_id, template_arg, args, ())
    await _read_triggers(var, config, [(cg.int_, "volume")])
    return var


async def _volume_change(config, action_id, template_arg, args, mode, amount):
    var = await _action(config, action_id, template_arg, args, ())
    cg.add(var.set_mode(mode))
    if amount in config:
        cg.add(var.set_amount(await cg.templatable(config[amount], args, cg.int_)))
    return var


@automation.register_action(
    "audio_devices.volume_step",
    VolumeChangeAction,
    _ID_SCHEMA.extend(
        {
            cv.Required(CONF_STEP): cv.templatable(cv.int_range(min=-100, max=100)),
            cv.Optional(CONF_SCALE, default=1.0): _SCALE,
        }
    ),
    synchronous=True,
)
async def volume_step_to_code(config, action_id, template_arg, args):
    return await _volume_change(config, action_id, template_arg, args, VolumeChange.VOLUME_STEP, CONF_STEP)


@automation.register_action(
    "audio_devices.volume_set",
    VolumeChangeAction,
    _ID_SCHEMA.extend(
        {
            cv.Required(CONF_VOLUME): cv.templatable(cv.int_range(min=0, max=100)),
            cv.Optional(CONF_SCALE, default=1.0): _SCALE,
        }
    ),
    synchronous=True,
)
async def volume_set_to_code(config, action_id, template_arg, args):
    return await _volume_change(config, action_id, template_arg, args, VolumeChange.VOLUME_SET, CONF_VOLUME)


@automation.register_action(
    "audio_devices.mute_toggle",
    VolumeChangeAction,
    _ID_SCHEMA.extend({cv.Optional(CONF_SCALE, default=1.0): _SCALE}),
    synchronous=True,
)
async def mute_toggle_to_code(config, action_id, template_arg, args):
    return await _volume_change(config, action_id, template_arg, args, VolumeChange.VOLUME_MUTE_TOGGLE, None)


@automation.register_action(
    "audio_devices.current_user_read",
    CurrentUserReadAction,
    _READ_SCHEMA.extend(_automations("on_several", "on_single")),
    synchronous=True,
)
async def current_user_read_to_code(config, action_id, template_arg, args):
    var = await _action(config, action_id, template_arg, args, ())
    await _read_triggers(var, config, [(cg.std_string, "title"), (cg.int_, "outputs")])
    await _plain_triggers(var, config, "on_several", "on_single")
    return var


@automation.register_action(
    "audio_devices.current_output_read",
    CurrentOutputReadAction,
    _READ_SCHEMA.extend(
        {
            cv.Optional(CONF_INDEX): _INDEX,
            **_automations("on_bluetooth", "on_usb", "on_other", "on_active", "on_inactive", CONF_ON_DETAIL),
        }
    ),
    synchronous=True,
)
async def current_output_read_to_code(config, action_id, template_arg, args):
    var = await _action(config, action_id, template_arg, args, (CONF_INDEX,))
    await _read_triggers(var, config, [(cg.std_string, "name")])
    await _plain_triggers(var, config, "on_bluetooth", "on_usb", "on_other", "on_active", "on_inactive")
    await _build(var.get_detail_trigger(), _DETAIL_ARGS, config, CONF_ON_DETAIL)
    return var


@automation.register_action(
    "audio_devices.current_output_select",
    CurrentOutputSelectAction,
    _ID_SCHEMA.extend({cv.Required(CONF_INDEX): _INDEX}),
    synchronous=True,
)
async def current_output_select_to_code(config, action_id, template_arg, args):
    return await _action(config, action_id, template_arg, args, (CONF_INDEX,))


@automation.register_action(
    "audio_devices.volume_restore",
    VolumeRestoreAction,
    _ID_SCHEMA.extend(
        {
            cv.Required(CONF_KEYS): cv.returning_lambda,
            cv.Required(CONF_VOLUMES): cv.returning_lambda,
            cv.Optional(CONF_SCALE, default=1.0): _SCALE,
        }
    ),
    synchronous=True,
)
async def volume_restore_to_code(config, action_id, template_arg, args):
    var = await _action(config, action_id, template_arg, args, ())
    cg.add(var.set_keys(await cg.templatable(config[CONF_KEYS], args, VolumeKeys)))
    cg.add(var.set_volumes(await cg.templatable(config[CONF_VOLUMES], args, VolumeValues)))
    return var


@automation.register_action(
    "audio_devices.level_read",
    LevelReadAction,
    _ID_SCHEMA.extend(
        {
            cv.Required(CONF_PEAK): cv.templatable(cv.int_range(min=0, max=65535)),
            cv.Required(CONF_RMS): cv.templatable(cv.int_range(min=0, max=65535)),
            cv.Optional(CONF_RANGE, default=60): cv.int_range(min=1, max=120),
            cv.Optional(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def level_read_to_code(config, action_id, template_arg, args):
    var = await _action(config, action_id, template_arg, args, (CONF_PEAK, CONF_RMS))
    cg.add(var.set_range(config[CONF_RANGE]))
    await _build(
        var.get_read_trigger(), [(cg.float_, "peak"), (cg.float_, "rms"), (cg.int_, "level")], config, CONF_ON_READ
    )
    return var


@automation.register_action(
    "audio_devices.meter_start",
    MeterStartAction,
    _ID_SCHEMA.extend({cv.Required(CONF_INDEX): cv.templatable(cv.int_range(min=0))}),
    synchronous=True,
)
async def meter_start_to_code(config, action_id, template_arg, args):
    return await _action(config, action_id, template_arg, args, (CONF_INDEX,))


@automation.register_action(
    "audio_devices.meter_stop",
    MeterStopAction,
    automation.maybe_simple_id(_ID_SCHEMA),
    synchronous=True,
)
async def meter_stop_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_condition(
    "audio_devices.meter_running", MeterRunningCondition, automation.maybe_simple_id(_ID_SCHEMA)
)
async def meter_running_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_action(
    "audio_devices.input_read",
    InputReadAction,
    _READ_SCHEMA.extend(
        {
            cv.Required(CONF_INDEX): _INDEX,
            cv.Optional(CONF_SELECTED): _INDEX,
            **_automations("on_i2s", "on_usb", "on_other", "on_selected", "on_unselected"),
        }
    ),
    synchronous=True,
)
async def input_read_to_code(config, action_id, template_arg, args):
    var = await _action(config, action_id, template_arg, args, (CONF_INDEX, CONF_SELECTED))
    await _read_triggers(
        var, config, [(cg.std_string, "name"), (cg.int_, "khz"), (MicrophonePtr, "source")]
    )
    await _plain_triggers(
        var, config, "on_i2s", "on_usb", "on_other", "on_selected", "on_unselected"
    )
    return var
