import esphome.codegen as cg
from esphome.components import audio, esp32, microphone
from esphome.components.audio_devices import CONF_AUDIO_DEVICES_ID, AudioDevices
import esphome.config_validation as cv
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_CHANNELS,
    CONF_FILTERS,
    CONF_GAIN_FACTOR,
    CONF_ID,
    CONF_MICROPHONE,
    CONF_MODE,
    CONF_NAME,
    CONF_NUM_CHANNELS,
    CONF_PLATFORM,
    CONF_SAMPLE_RATE,
    PLATFORM_ESP32,
)
from esphome.cpp_generator import unique_global_id
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import CONF_TAPS, resampler_ns, validate_taps

def AUTO_LOAD(config=None) -> list[str]:
    if isinstance(config, dict) and CONF_AUDIO_DEVICES_ID in config:
        return ["audio", "audio_devices"]
    return ["audio"]
DEPENDENCIES = ["microphone"]

ResamplerMicrophone = resampler_ns.class_(
    "ResamplerMicrophone", cg.Component, microphone.Microphone
)
ResamplerEchoCanceller = resampler_ns.class_("ResamplerEchoCanceller")

CONF_USB_AUDIO = "usb_audio"
CONF_ECHO_CANCELLATION = "echo_cancellation"
CONF_REFERENCE_CHANNEL = "reference_channel"
CONF_FILTER_LENGTH = "filter_length"
CONF_DEFAULT_SOURCE = "_default_source"

AEC_MODES = {
    "sr_low_cost": 0,
    "sr_high_perf": 1,
    "voip_low_cost": 3,
    "voip_high_perf": 4,
    "fd_low_cost": 5,
    "fd_high_perf": 6,
}

AEC_FFT_FILTER_LENGTHS = (2, 4, 8)


def _validate_filter_length(value: ConfigType) -> ConfigType:
    if (
        not value[CONF_MODE].startswith("voip")
        and value[CONF_FILTER_LENGTH] not in AEC_FFT_FILTER_LENGTHS
    ):
        raise cv.Invalid(
            f"{CONF_FILTER_LENGTH} must be 2, 4 or 8 in mode {value[CONF_MODE]}",
            [CONF_FILTER_LENGTH],
        )
    return value


AEC_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_MODE, default="fd_low_cost"): cv.enum(
                AEC_MODES, lower=True
            ),
            cv.Optional(CONF_REFERENCE_CHANNEL, default=1): cv.int_range(0, 1),
            cv.Optional(CONF_FILTER_LENGTH, default=4): cv.int_range(1, 8),
        }
    ),
    _validate_filter_length,
)


def _validate_aec_variant(value):
    if esp32.get_esp32_variant() not in (esp32.VARIANT_ESP32S3, esp32.VARIANT_ESP32P4):
        raise cv.Invalid("echo_cancellation needs an ESP32-S3 or ESP32-P4 (esp-sr)")
    return value


DEVICES_AEC_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_MODE, default="fd_low_cost"): cv.enum(
                AEC_MODES, lower=True
            ),
            cv.Optional(CONF_FILTER_LENGTH, default=4): cv.int_range(1, 8),
        }
    ),
    _validate_filter_length,
)


def _devices_aec(value):
    return cv.All(DEVICES_AEC_SCHEMA, _validate_aec_variant)(value or {})


def _validate_mode(config: ConfigType) -> ConfigType:
    if CONF_AUDIO_DEVICES_ID in config:
        if CONF_MICROPHONE in config:
            raise cv.Invalid(
                f"{CONF_AUDIO_DEVICES_ID} and {CONF_MICROPHONE} exclude each other"
            )
        if CONF_NUM_CHANNELS not in config:
            raise cv.Invalid(
                f"{CONF_NUM_CHANNELS} is required with {CONF_AUDIO_DEVICES_ID}"
            )
    else:
        if CONF_MICROPHONE not in config:
            raise cv.Invalid(f"{CONF_MICROPHONE} or {CONF_AUDIO_DEVICES_ID} is required")
        if CONF_ECHO_CANCELLATION in config:
            raise cv.Invalid(
                f"{CONF_ECHO_CANCELLATION} at this level needs {CONF_AUDIO_DEVICES_ID}; "
                "with a microphone list it is set on the source"
            )
    return config

SOURCE_SCHEMA = microphone.microphone_source_schema(
    min_bits_per_sample=16,
    max_bits_per_sample=32,
    min_channels=1,
    max_channels=2,
)

GROUP_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_USB_AUDIO): cv.use_id(cg.Component),
        cv.Optional(CONF_BITS_PER_SAMPLE, default=16): cv.int_range(16, 32),
        cv.Optional(CONF_CHANNELS, default="0"): cv.All(
            cv.ensure_list(cv.int_range(0, 7)), cv.Length(min=1, max=2)
        ),
        cv.Optional(CONF_GAIN_FACTOR, default="1"): cv.int_range(1, 64),
    }
)


def _is_group(source) -> bool:
    return CONF_USB_AUDIO in source


def _source_entry(value):
    if isinstance(value, dict) and CONF_USB_AUDIO in value:
        return GROUP_SCHEMA(value)
    name = None
    aec = None
    if isinstance(value, dict) and CONF_NAME in value:
        value = dict(value)
        name = cv.All(cv.string_strict, cv.Length(min=1, max=32))(value.pop(CONF_NAME))
    if isinstance(value, dict) and CONF_ECHO_CANCELLATION in value:
        value = dict(value)
        aec = cv.All(AEC_SCHEMA, _validate_aec_variant)(value.pop(CONF_ECHO_CANCELLATION) or {})
    conf = SOURCE_SCHEMA(value)
    if name is not None:
        conf[CONF_NAME] = name
    if aec is not None:
        if len(conf[CONF_CHANNELS]) != 2 or conf[CONF_BITS_PER_SAMPLE] != 16:
            raise cv.Invalid(
                "echo_cancellation needs a 16 bit source with 2 channels: the microphone and the reference"
            )
        conf[CONF_ECHO_CANCELLATION] = aec
    return conf


def _same_format(config: ConfigType) -> ConfigType:
    # The users set up for one format: every source gives the same bits per sample and channel count
    if CONF_AUDIO_DEVICES_ID in config:
        return config
    sources = config[CONF_MICROPHONE]
    converts_channels = CONF_NUM_CHANNELS in config
    for source in sources[1:]:
        if source[CONF_BITS_PER_SAMPLE] != sources[0][CONF_BITS_PER_SAMPLE] or (
            not converts_channels and len(source[CONF_CHANNELS]) != len(sources[0][CONF_CHANNELS])
        ):
            raise cv.Invalid(
                "every source of a resampler microphone needs the same bits_per_sample and, without num_channels, "
                "the same number of channels",
                [CONF_MICROPHONE],
            )
    return config


def _set_stream_limits(config: ConfigType) -> ConfigType:
    # Only the sample rate changes; the bits and channels are those selected from the source microphone
    if CONF_AUDIO_DEVICES_ID in config:
        audio.set_stream_limits(
            min_bits_per_sample=16,
            max_bits_per_sample=16,
            min_channels=config[CONF_NUM_CHANNELS],
            max_channels=config[CONF_NUM_CHANNELS],
            min_sample_rate=config[CONF_SAMPLE_RATE],
            max_sample_rate=config[CONF_SAMPLE_RATE],
        )(config)
        return config
    source = config[CONF_MICROPHONE][0]
    audio.set_stream_limits(
        min_bits_per_sample=source[CONF_BITS_PER_SAMPLE],
        max_bits_per_sample=source[CONF_BITS_PER_SAMPLE],
        min_channels=config.get(CONF_NUM_CHANNELS, len(source[CONF_CHANNELS])),
        max_channels=config.get(CONF_NUM_CHANNELS, len(source[CONF_CHANNELS])),
        min_sample_rate=config[CONF_SAMPLE_RATE],
        max_sample_rate=config[CONF_SAMPLE_RATE],
    )(config)
    return config


CONFIG_SCHEMA = cv.All(
    microphone.MICROPHONE_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(ResamplerMicrophone),
            # One source, or a list: the first passed on at boot, the others by set_source() at runtime
            cv.Optional(CONF_MICROPHONE): cv.All(
                cv.ensure_list(_source_entry),
                cv.Length(min=1),
            ),
            cv.Optional(CONF_AUDIO_DEVICES_ID): cv.use_id(AudioDevices),
            cv.Optional(CONF_ECHO_CANCELLATION): _devices_aec,
            cv.Optional(CONF_SAMPLE_RATE, default=16000): cv.int_range(8000, 48000),
            cv.Optional(CONF_NUM_CHANNELS): cv.int_range(1, 2),
            cv.Optional(CONF_FILTERS, default=16): cv.int_range(min=2, max=1024),
            cv.Optional(CONF_TAPS, default=16): validate_taps,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on([PLATFORM_ESP32]),
    _validate_mode,
    _same_format,
    _set_stream_limits,
)


_FINAL_SOURCE = microphone.final_validate_microphone_source_schema("resampler")


def _final_validate(config: ConfigType) -> ConfigType:
    fconf = fv.full_config.get()
    plain = [source for source in config.get(CONF_MICROPHONE, []) if not _is_group(source)]
    for source in plain:
        _FINAL_SOURCE(source)
    if len(plain) > 1:
        for index, source in enumerate(plain):
            path = fconf.get_path_for_id(source[CONF_MICROPHONE])[:-1]
            if fconf.get_config_for_path(path).get(CONF_PLATFORM) == "i2s_audio":
                config[CONF_DEFAULT_SOURCE] = index
                break
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


def _sync_dl_fft_override() -> str:
    import io
    from pathlib import Path
    import shutil
    import zipfile

    from esphome.core import CORE
    from esphome.external_files import compute_local_file_path, download_content

    from . import dl_fft_patch as patch

    dest = Path(CORE.build_path) / "components-src" / "espressif__dl_fft"
    marker = dest / ".esphome_dl_fft_patch"
    if marker.is_file() and marker.read_text() == patch.PATCH_STAMP:
        return str(dest)
    archive = download_content(patch.DL_FFT_URL, compute_local_file_path("resampler", patch.DL_FFT_URL))
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    with zipfile.ZipFile(io.BytesIO(archive)) as zf:
        zf.extractall(dest)
    for rel, old, new in patch.PATCHES:
        target = dest / rel
        if not target.is_file() or target.read_text().count(old) != 1:
            raise cv.Invalid(
                f"resampler: the dl_fft table release patch does not apply to {rel} in espressif/dl_fft "
                f"{patch.DL_FFT_VERSION}"
            )
        target.write_text(target.read_text().replace(old, new, 1))
    marker.write_text(patch.PATCH_STAMP)
    return str(dest)


def _echo_canceller(config: ConfigType, var) -> None:
    cg.add_define("USE_RESAMPLER_MICROPHONE_AEC")
    esp32.add_idf_component(name="espressif/esp-dsp", ref="^1.8.0")
    esp32.add_idf_component(name="espressif/esp-sr", ref="^2.5.3")
    esp32.add_idf_component(name="espressif/dl_fft", override_path=_sync_dl_fft_override())
    cg.add_cxx_build_flag("-includecstdint")
    canceller_id = unique_global_id(f"{config[CONF_ID]}_echo_canceller", ResamplerEchoCanceller)
    canceller = cg.new_Pvariable(canceller_id, var)
    cg.add(var.set_echo_canceller(canceller))


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    index = 0
    groups = 0
    cancels = False
    if CONF_AUDIO_DEVICES_ID in config:
        devices = await cg.get_variable(config[CONF_AUDIO_DEVICES_ID])
        cg.add(var.set_audio_devices(devices))
        if (aec := config.get(CONF_ECHO_CANCELLATION)) is not None:
            _echo_canceller(config, var)
            cancels = True
            cg.add(
                var.set_devices_echo_cancellation(
                    aec[CONF_MODE], aec[CONF_FILTER_LENGTH]
                )
            )
    for source in config.get(CONF_MICROPHONE, []):
        if _is_group(source):
            mask = sum(1 << channel for channel in source[CONF_CHANNELS])
            cg.add(var.add_source_group(source[CONF_BITS_PER_SAMPLE], source[CONF_GAIN_FACTOR], mask))
            hub = await cg.get_variable(source[CONF_USB_AUDIO])
            cg.add(
                hub.add_microphone_route(
                    cg.RawExpression(
                        "[](esphome::microphone::Microphone *mic, const char *name, uint32_t key, bool added) { "
                        f"if (added) {{ {var}->add_group_source({groups}, mic, name, key); }} "
                        f"else {{ {var}->remove_source(mic); }} }}"
                    )
                )
            )
            groups += 1
            continue
        cg.add(var.add_source(await microphone.microphone_source_to_code(source)))
        cg.add(var.set_source_name(index, source.get(CONF_NAME, str(source[CONF_MICROPHONE]))))
        if aec := source.get(CONF_ECHO_CANCELLATION):
            if not cancels:
                _echo_canceller(config, var)
                cancels = True
            cg.add(
                var.set_source_echo_cancellation(
                    index, aec[CONF_MODE], aec[CONF_REFERENCE_CHANNEL], aec[CONF_FILTER_LENGTH]
                )
            )
        index += 1
    await cg.register_component(var, config)
    await microphone.register_microphone(var, config)

    if CONF_DEFAULT_SOURCE in config:
        cg.add(var.set_default_source(config[CONF_DEFAULT_SOURCE]))
    cg.add(var.set_target_sample_rate(config[CONF_SAMPLE_RATE]))
    if CONF_NUM_CHANNELS in config:
        cg.add(var.set_num_channels(config[CONF_NUM_CHANNELS]))
    cg.add(var.set_filters(config[CONF_FILTERS]))
    cg.add(var.set_taps(config[CONF_TAPS]))
