from esphome import loader
import esphome.codegen as cg
from esphome.components import microphone, psram, speaker
from esphome.components.audio_devices import (
    CONF_AUDIO_DEVICES_ID,
    CONF_DEFAULT_VOLUME,
    DEVICE_TYPES,
    AudioDevices,
    InputDevice,
    OutputDevice,
)
from esphome.components.resampler.speaker import FORMAT_KEYS, resolve_speaker_format
import esphome.config_validation as cv
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_CHANNELS,
    CONF_GAIN_FACTOR,
    CONF_ID,
    CONF_MICROPHONE,
    CONF_NAME,
    CONF_NUM_CHANNELS,
    CONF_PLATFORM,
    CONF_SAMPLE_RATE,
    CONF_SPEAKER,
    CONF_TASK_STACK_IN_PSRAM,
    CONF_TYPE,
)
from esphome.core import CORE
from esphome.cpp_generator import MockObjClass
import esphome.final_validate as fv
from esphome.helpers import fnv1_hash

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["audio_devices"]
MULTI_CONF = True
DOMAIN = "audio_port"

CONF_REFERENCE_CHANNEL = "reference_channel"
MICROPHONE_KEYS = (CONF_GAIN_FACTOR, CONF_CHANNELS, CONF_REFERENCE_CHANNEL)
SPEAKER_BITS = (16, 24, 32)

audio_port_ns = cg.esphome_ns.namespace("audio_port")
AudioPort = audio_port_ns.class_("AudioPort", cg.Component)
AudioOutputPort = audio_port_ns.class_("AudioOutputPort", AudioPort, OutputDevice)
AudioInputPort = audio_port_ns.class_("AudioInputPort", AudioPort, InputDevice)


def _one_device(config):
    if (CONF_SPEAKER in config) == (CONF_MICROPHONE in config):
        raise cv.Invalid(f"exactly one of '{CONF_SPEAKER}' or '{CONF_MICROPHONE}'")
    if CONF_SPEAKER in config:
        for key in MICROPHONE_KEYS:
            if key in config:
                raise cv.Invalid(f"'{key}' is for a microphone", path=[key])
        if CONF_BITS_PER_SAMPLE in config and config[CONF_BITS_PER_SAMPLE] not in SPEAKER_BITS:
            raise cv.Invalid("a speaker has 16, 24 or 32 bits per sample", path=[CONF_BITS_PER_SAMPLE])
        config[CONF_ID].type = AudioOutputPort
        return config
    for key in (CONF_SAMPLE_RATE, CONF_NUM_CHANNELS, CONF_TASK_STACK_IN_PSRAM, CONF_DEFAULT_VOLUME):
        if key in config:
            raise cv.Invalid(f"'{key}' is for a speaker", path=[key])
    if config.get(CONF_BITS_PER_SAMPLE, 16) < 16:
        raise cv.Invalid("a microphone has 16 to 32 bits per sample", path=[CONF_BITS_PER_SAMPLE])
    config[CONF_ID].type = AudioInputPort
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(AudioPort),
            cv.GenerateID(CONF_AUDIO_DEVICES_ID): cv.use_id(AudioDevices),
            cv.Optional(CONF_SPEAKER): cv.use_id(speaker.Speaker),
            cv.Optional(CONF_MICROPHONE): cv.use_id(microphone.Microphone),
            cv.Required(CONF_NAME): cv.All(cv.string_strict, cv.Length(min=1, max=32)),
            cv.Required(CONF_TYPE): cv.enum(DEVICE_TYPES, lower=True),
            cv.Optional(CONF_SAMPLE_RATE): cv.int_range(min=8000, max=192000),
            cv.Optional(CONF_BITS_PER_SAMPLE): cv.int_range(8, 32),
            cv.Optional(CONF_NUM_CHANNELS): cv.int_range(min=1, max=8),
            cv.Optional(CONF_TASK_STACK_IN_PSRAM): psram.validate_task_stack_in_psram,
            cv.Optional(CONF_DEFAULT_VOLUME): cv.percentage,
            cv.Optional(CONF_GAIN_FACTOR): cv.int_range(1, 64),
            cv.Optional(CONF_CHANNELS): cv.All(cv.ensure_list(cv.int_range(0, 7)), cv.Length(min=1, max=2)),
            cv.Optional(CONF_REFERENCE_CHANNEL): cv.int_range(-1, 7),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _one_device,
)


def _final_validate(config):
    fconf = fv.full_config.get()
    kind = CONF_SPEAKER if CONF_SPEAKER in config else CONF_MICROPHONE
    same = [
        port
        for port in fconf.get(DOMAIN) or []
        if kind in port and port[CONF_NAME] == config[CONF_NAME]
    ]
    if len(same) > 1:
        raise cv.Invalid(f"audio_port '{config[CONF_NAME]}': the name is used by more than one {kind}")
    if kind != CONF_SPEAKER:
        return
    known = {key: config[key] for key in FORMAT_KEYS if key in config}
    fmt = resolve_speaker_format(fconf, config[CONF_SPEAKER], known)
    if missing := [key for key in FORMAT_KEYS if key not in fmt]:
        raise cv.Invalid(
            f"audio_port '{config[CONF_NAME]}': its speaker does not fix {', '.join(missing)} "
            f"-- set {', '.join(missing)} on the port"
        )
    if fmt[CONF_BITS_PER_SAMPLE] not in SPEAKER_BITS:
        raise cv.Invalid(
            f"audio_port '{config[CONF_NAME]}': {fmt[CONF_BITS_PER_SAMPLE]} bits per sample is not supported "
            "(16, 24 or 32)"
        )
    config.update(fmt)


FINAL_VALIDATE_SCHEMA = _final_validate


def _device_config(device_id):
    path = CORE.config.get_path_for_id(device_id)[:-1]
    conf = CORE.config.get_config_for_path(path)
    return conf if isinstance(conf, dict) else {}


async def _hardware(speaker_id):
    devices = []
    for device_id in (speaker_id, *speaker.get_audio_dac_ids(_device_config(speaker_id))):
        declared = _device_config(device_id).get(CONF_ID)
        declared_type = getattr(declared, "type", None)
        if not isinstance(declared_type, MockObjClass) or not declared_type.inherits_from(cg.Component):
            continue
        device = await cg.get_variable(device_id)
        if cg.is_static_pointer(device):
            devices.append(device)
    return devices


async def _platform_to_code(domain, device_id, var):
    conf = _device_config(device_id)
    if CONF_PLATFORM not in conf:
        return
    manifest = loader.get_platform(domain, conf[CONF_PLATFORM])
    hook = getattr(manifest.module, "audio_port_to_code", None) if manifest is not None else None
    if hook is not None:
        await hook(var, conf)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    register = await cg.get_variable(config[CONF_AUDIO_DEVICES_ID])
    cg.add(var.set_audio_devices(register))
    cg.add(var.set_name(config[CONF_NAME], fnv1_hash(config[CONF_NAME])))
    cg.add(var.set_type(config[CONF_TYPE]))
    if CONF_SPEAKER in config:
        device = await cg.get_variable(config[CONF_SPEAKER])
        cg.add(var.set_speaker(device))
        cg.add(
            var.set_format(
                config[CONF_SAMPLE_RATE],
                config[CONF_BITS_PER_SAMPLE],
                config[CONF_NUM_CHANNELS],
            )
        )
        stack_in_psram = config.get(CONF_TASK_STACK_IN_PSRAM, True)
        cg.add(var.set_task_stack_in_psram(stack_in_psram))
        if stack_in_psram:
            psram.request_external_task_stack()
        if CONF_DEFAULT_VOLUME in config:
            cg.add(var.set_default_volume(config[CONF_DEFAULT_VOLUME]))
        if hardware := await _hardware(config[CONF_SPEAKER]):
            table = cg.shared_progmem_array(
                "audio_port_hardware",
                cg.Component.operator("ptr"),
                cg.ArrayInitializer(*hardware),
                constexpr=False,
            )
            cg.add(var.set_hardware(table, len(hardware)))
        await _platform_to_code(CONF_SPEAKER, config[CONF_SPEAKER], var)
        return
    device = await cg.get_variable(config[CONF_MICROPHONE])
    cg.add(var.set_microphone(device))
    cg.add(
        var.set_source(
            config.get(CONF_BITS_PER_SAMPLE, 16),
            config.get(CONF_GAIN_FACTOR, 1),
            sum(1 << channel for channel in config.get(CONF_CHANNELS, [0])),
        )
    )
    if CONF_REFERENCE_CHANNEL in config:
        cg.add(var.set_reference_channel(config[CONF_REFERENCE_CHANNEL]))
    await _platform_to_code(CONF_MICROPHONE, config[CONF_MICROPHONE], var)
