from collections.abc import Callable
from dataclasses import dataclass, field
from typing import Any

import esphome.codegen as cg
from esphome.components.esp32 import (
    VARIANT_ESP32S3,
    add_idf_component,
    add_idf_sdkconfig_option,
    get_esp32_variant,
    request_http_client,
    require_certificate_bundle,
    require_idf_version,
    user_sdkconfig_bool,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_MEDIA_PLAYER,
    CONF_MICROPHONE,
    CONF_NUM_CHANNELS,
    CONF_PLATFORM,
    CONF_SAMPLE_RATE,
    CONF_SIZE,
    CONF_SPEAKER,
)
from esphome.core import CORE, core_data_accessor
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@kahrendt"]
DOMAIN = "audio"
audio_ns = cg.esphome_ns.namespace("audio")


def _package_system() -> bool:
    manager = (CORE.raw_config or {}).get("package_manager")
    return isinstance(manager, dict) and bool(manager.get("packages"))


def AUTO_LOAD(config: ConfigType) -> list[str]:
    loads = ["ring_buffer"]
    if not _package_system():
        return loads + list(CODEC_COMPONENTS.values())
    codecs = (config or {}).get(CONF_CODECS) or {}
    return loads + [
        component for codec, component in CODEC_COMPONENTS.items() if codec in codecs
    ]


AudioCodec = audio_ns.class_("AudioCodec", cg.Component)
AudioFile = audio_ns.struct("AudioFile")
AudioFileType = audio_ns.enum("AudioFileType", is_class=True)
AUDIO_FILE_TYPE_ENUM = AudioFileType.options("NONE", "WAV", "MP3", "FLAC", "OPUS")

MICRO_DECODER_VERSION = "0.6.0"
validate_micro_decoder_framework = require_idf_version(
    cv.Version(5, 5, 4), "microDecoder"
)
MICRO_FLAC_VERSION = "0.5.2"
MICRO_OPUS_VERSION = "0.6.2"

MEMORY_PSRAM = "psram"
MEMORY_INTERNAL = "internal"
MEMORY_LOCATIONS = [MEMORY_PSRAM, MEMORY_INTERNAL]


@dataclass
class FlacOptions:
    buffer_memory: str | None = None


@dataclass
class Mp3Options:
    buffer_memory: str | None = None


@dataclass
class OpusPseudostackOptions:
    threadsafe: bool | None = None
    buffer_memory: str | None = None
    size: int | None = None


@dataclass
class OpusOptions:
    floating_point: bool | None = None
    state_memory: str | None = None
    pseudostack: OpusPseudostackOptions = field(default_factory=OpusPseudostackOptions)


@dataclass
class AudioData:
    flac_support: bool = False
    mp3_support: bool = False
    opus_support: bool = False
    wav_support: bool = False
    micro_decoder_support: bool = False
    flac: FlacOptions = field(default_factory=FlacOptions)
    mp3: Mp3Options = field(default_factory=Mp3Options)
    opus: OpusOptions = field(default_factory=OpusOptions)


_get_data = core_data_accessor(DOMAIN, AudioData)


def request_flac_support() -> None:
    """Request FLAC codec support for audio decoding."""
    _get_data().flac_support = True


def request_mp3_support() -> None:
    """Request MP3 codec support for audio decoding."""
    _get_data().mp3_support = True


def request_opus_support() -> None:
    """Request Opus codec support for audio decoding."""
    _get_data().opus_support = True


def request_wav_support() -> None:
    """Request WAV codec support for audio decoding."""
    _get_data().wav_support = True


def request_micro_decoder_support() -> None:
    """Request micro-decoder library support for audio decoding."""
    _get_data().micro_decoder_support = True


CONF_MIN_BITS_PER_SAMPLE = "min_bits_per_sample"
CONF_MAX_BITS_PER_SAMPLE = "max_bits_per_sample"
CONF_MIN_CHANNELS = "min_channels"
CONF_MAX_CHANNELS = "max_channels"
CONF_MIN_SAMPLE_RATE = "min_sample_rate"
CONF_MAX_SAMPLE_RATE = "max_sample_rate"

CONF_CODECS = "codecs"
CONF_WAV = "wav"
CONF_FLAC = "flac"
CONF_MP3 = "mp3"
CONF_OPUS = "opus"
CONF_BUFFER_MEMORY = "buffer_memory"
CONF_FLOATING_POINT = "floating_point"
CONF_STATE_MEMORY = "state_memory"
CONF_PSEUDOSTACK = "pseudostack"
CONF_THREADSAFE = "threadsafe"

CODEC_COMPONENTS = {
    CONF_FLAC: "audio_codec_flac",
    CONF_MP3: "audio_codec_mp3",
    CONF_OPUS: "audio_codec_opus",
    CONF_WAV: "audio_codec_wav",
}


_MEMORY_LOCATION_VALIDATOR = cv.one_of(*MEMORY_LOCATIONS, lower=True)


def _maybe_empty_codec(schema: cv.Schema) -> Callable[[Any], Any]:
    """Wrap a codec dict schema so that a bare key (None value) is treated as an empty dict."""

    def validator(value: Any) -> Any:
        if value is None:
            value = {}
        return schema(value)

    return validator


CODEC_FLAC_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_BUFFER_MEMORY): _MEMORY_LOCATION_VALIDATOR,
    }
)

CODEC_MP3_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_BUFFER_MEMORY): _MEMORY_LOCATION_VALIDATOR,
    }
)

# microOpus's Kconfig range, except in floating point, which keeps the earlier floor: sendspin-cpp still decodes
# whole Opus packets, which needs more there
OPUS_PSEUDOSTACK_MIN_SIZE = 16384
OPUS_FLOAT_PSEUDOSTACK_MIN_SIZE = 60000
OPUS_PSEUDOSTACK_MAX_SIZE = 240000

OPUS_PSEUDOSTACK_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_THREADSAFE): cv.boolean,
        cv.Optional(CONF_BUFFER_MEMORY): _MEMORY_LOCATION_VALIDATOR,
        cv.Optional(CONF_SIZE): cv.int_range(
            OPUS_PSEUDOSTACK_MIN_SIZE, OPUS_PSEUDOSTACK_MAX_SIZE
        ),
    }
)

CODEC_OPUS_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_FLOATING_POINT): cv.boolean,
        cv.Optional(CONF_STATE_MEMORY): _MEMORY_LOCATION_VALIDATOR,
        cv.Optional(CONF_PSEUDOSTACK): _maybe_empty_codec(OPUS_PSEUDOSTACK_SCHEMA),
    }
)

CODEC_WAV_SCHEMA = cv.Schema({})

CODECS_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_FLAC): _maybe_empty_codec(CODEC_FLAC_SCHEMA),
        cv.Optional(CONF_MP3): _maybe_empty_codec(CODEC_MP3_SCHEMA),
        cv.Optional(CONF_OPUS): _maybe_empty_codec(CODEC_OPUS_SCHEMA),
        cv.Optional(CONF_WAV): _maybe_empty_codec(CODEC_WAV_SCHEMA),
    }
)


def _final_validate_opus_pseudostack_size(config: ConfigType) -> None:
    """Check the Opus pseudostack size against the larger minimum of floating-point builds."""
    if (opus_config := config.get(CONF_CODECS, {}).get(CONF_OPUS)) is None:
        return
    if (size := opus_config.get(CONF_PSEUDOSTACK, {}).get(CONF_SIZE)) is None:
        return
    # floating_point overrides sdkconfig_options; without either, microOpus builds in floating point only on the
    # ESP32-S3
    if (floating_point := opus_config.get(CONF_FLOATING_POINT)) is None:
        floating_point = user_sdkconfig_bool("CONFIG_OPUS_FLOATING_POINT")
    if floating_point is None:
        floating_point = get_esp32_variant() == VARIANT_ESP32S3
    if floating_point and size < OPUS_FLOAT_PSEUDOSTACK_MIN_SIZE:
        raise cv.Invalid(
            f"The Opus pseudostack must be at least {OPUS_FLOAT_PSEUDOSTACK_MIN_SIZE} bytes in floating point; "
            f"raise {CONF_SIZE} or set {CONF_FLOATING_POINT}: false",
            path=[CONF_CODECS, CONF_OPUS, CONF_PSEUDOSTACK, CONF_SIZE],
        )


def final_validate_opus_codec(config: ConfigType) -> None:
    try:
        _final_validate_opus_pseudostack_size({CONF_CODECS: {CONF_OPUS: config}})
    except cv.Invalid as err:
        raise cv.Invalid(err.error_message, path=err.path[2:]) from err


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_CODECS): _maybe_empty_codec(CODECS_SCHEMA),
        }
    ),
    cv.only_on_esp32,
)

FINAL_VALIDATE_SCHEMA = _final_validate_opus_pseudostack_size

AUDIO_COMPONENT_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_BITS_PER_SAMPLE): cv.int_range(8, 32),
        # Surround sources are carried through unchanged; nothing here mixes channels up or
        # down. micro-flac decodes up to 8, and the resampler and mixer in esp-audio-libs
        # both iterate over the channel count rather than assuming two.
        cv.Optional(CONF_NUM_CHANNELS): cv.int_range(1, 8),
        cv.Optional(CONF_SAMPLE_RATE): cv.int_range(8000, 48000),
    }
)


def set_stream_limits(
    min_bits_per_sample: int = cv.UNDEFINED,
    max_bits_per_sample: int = cv.UNDEFINED,
    min_channels: int = cv.UNDEFINED,
    max_channels: int = cv.UNDEFINED,
    min_sample_rate: int = cv.UNDEFINED,
    max_sample_rate: int = cv.UNDEFINED,
) -> Callable[[ConfigType], None]:
    """Sets the limits for the audio stream that audio component can handle

    When the component sinks audio (e.g., a speaker), these indicate the limits to the audio it can receive.
    When the component sources audio (e.g., a microphone), these indicate the limits to the audio it can send.
    """

    def set_limits_in_config(config: ConfigType) -> None:
        if min_bits_per_sample is not cv.UNDEFINED:
            config[CONF_MIN_BITS_PER_SAMPLE] = min_bits_per_sample
        if max_bits_per_sample is not cv.UNDEFINED:
            config[CONF_MAX_BITS_PER_SAMPLE] = max_bits_per_sample
        if min_channels is not cv.UNDEFINED:
            config[CONF_MIN_CHANNELS] = min_channels
        if max_channels is not cv.UNDEFINED:
            config[CONF_MAX_CHANNELS] = max_channels
        if min_sample_rate is not cv.UNDEFINED:
            config[CONF_MIN_SAMPLE_RATE] = min_sample_rate
        if max_sample_rate is not cv.UNDEFINED:
            config[CONF_MAX_SAMPLE_RATE] = max_sample_rate

    return set_limits_in_config


_FORMAT_RESOLVERS: dict[str, Callable[[ConfigType], None]] = {}


def register_format_resolver(platform: str, resolver: Callable[[ConfigType], None]) -> None:
    _FORMAT_RESOLVERS[platform] = resolver


def resolve_device_format(device_id) -> None:
    device_config = fv.get_declaring_config(device_id)
    if (resolver := _FORMAT_RESOLVERS.get(device_config.get(CONF_PLATFORM))) is not None:
        resolver(device_config)


def final_validate_audio_schema(
    name: str,
    *,
    audio_device: str,
    bits_per_sample: int = cv.UNDEFINED,
    channels: int = cv.UNDEFINED,
    sample_rate: int = cv.UNDEFINED,
    enabled_channels: list[int] = cv.UNDEFINED,
    audio_device_issue: bool = False,
) -> cv.Schema:
    """Validates audio compatibility when passed between different components.

    The component derived from ``AUDIO_COMPONENT_SCHEMA`` should call ``set_stream_limits`` in a validator to specify its compatible settings

      - If audio_device_issue is True, then the error message indicates the user should adjust the AUDIO_COMPONENT_SCHEMA derived component's configuration to match the values passed to this function
      - If audio_device_issue is False, then the error message indicates the user should adjust the configuration of the component calling this function, as it falls out of the valid stream limits

    Args:
        name (str): Friendly name of the component calling this function with an audio component to validate
        audio_device (str): The configuration parameter name that contains the ID of an AUDIO_COMPONENT_SCHEMA derived component to validate against
        bits_per_sample (int, optional): The desired bits per sample
        channels (int, optional): The desired number of channels
        sample_rate (int, optional): The desired sample rate
        enabled_channels (list[int], optional): The desired enabled channels
        audio_device_issue (bool, optional): Format the error message to indicate the problem is in the configuration for the ``audio_device`` component. Defaults to False.
    """

    def validate_audio_compatibility(audio_config: ConfigType) -> ConfigType:
        audio_schema = {}

        if bits_per_sample is not cv.UNDEFINED:
            try:
                cv.int_range(
                    min=audio_config.get(CONF_MIN_BITS_PER_SAMPLE),
                    max=audio_config.get(CONF_MAX_BITS_PER_SAMPLE),
                )(bits_per_sample)
            except cv.Invalid as exc:
                if audio_device_issue:
                    error_string = f"Invalid configuration for the specified {audio_device}. The {name} component requires {bits_per_sample} bits per sample."
                else:
                    error_string = f"Invalid configuration for the {name} component. The {CONF_BITS_PER_SAMPLE} {str(exc)}"
                raise cv.Invalid(error_string) from exc

        if channels is not cv.UNDEFINED:
            try:
                cv.int_range(
                    min=audio_config.get(CONF_MIN_CHANNELS),
                    max=audio_config.get(CONF_MAX_CHANNELS),
                )(channels)
            except cv.Invalid as exc:
                if audio_device_issue:
                    error_string = f"Invalid configuration for the specified {audio_device}. The {name} component requires {channels} channels."
                else:
                    error_string = f"Invalid configuration for the {name} component. The {CONF_NUM_CHANNELS} {str(exc)}"
                raise cv.Invalid(error_string) from exc

        if sample_rate is not cv.UNDEFINED:
            try:
                cv.int_range(
                    min=audio_config.get(CONF_MIN_SAMPLE_RATE),
                    max=audio_config.get(CONF_MAX_SAMPLE_RATE),
                )(sample_rate)
            except cv.Invalid as exc:
                if audio_device_issue:
                    error_string = f"Invalid configuration for the specified {audio_device}. The {name} component requires a {sample_rate} sample rate."
                else:
                    error_string = f"Invalid configuration for the {name} component. The {CONF_SAMPLE_RATE} {str(exc)}"
                raise cv.Invalid(error_string) from exc

        if enabled_channels is not cv.UNDEFINED:
            for channel in enabled_channels:
                try:
                    # Channels are 0-indexed
                    cv.int_range(
                        min=0,
                        max=audio_config.get(CONF_MAX_CHANNELS) - 1,
                    )(channel)
                except cv.Invalid as exc:
                    if audio_device_issue:
                        error_string = f"Invalid configuration for the specified {audio_device}. The {name} component requires channel {channel}."
                    else:
                        error_string = f"Invalid configuration for the {name} component. Enabled channel {channel} {str(exc)}"
                    raise cv.Invalid(error_string) from exc

        return cv.Schema(audio_schema, extra=cv.ALLOW_EXTRA)(audio_config)

    return cv.Schema(
        {
            cv.Required(audio_device): fv.id_declaration_match_schema(
                validate_audio_compatibility
            )
        },
        extra=cv.ALLOW_EXTRA,
    )


# Domains whose entries describe a PCM audio format. num_channels means something else
# entirely elsewhere -- sm16716 and my9231 count LED driver outputs with it, up to 1020 -- so
# the search is limited to these rather than run over the whole configuration.
_CHANNEL_COUNT_DOMAINS = (CONF_MEDIA_PLAYER, CONF_MICROPHONE, CONF_SPEAKER)


def _channel_counts(node: Any):
    """Every num_channels value inside a configuration subtree.

    A speaker platform declares its count directly, a media player inside each of its pipeline
    blocks, and components like mixer and router in the entry that describes their own output,
    so the walk has to descend rather than read one fixed key.
    """
    if isinstance(node, dict):
        channels = node.get(CONF_NUM_CHANNELS)
        if isinstance(channels, int):
            yield channels
        for value in node.values():
            yield from _channel_counts(value)
    elif isinstance(node, list):
        for value in node:
            yield from _channel_counts(value)


def _max_configured_channels() -> int:
    """Widest audio frame this configuration can ask a decoder to produce.

    AAC carries its channel count in the stream, and the decoder has to size its output buffer
    at start(), before a frame has been parsed. The count therefore cannot come from the file;
    it comes from the configuration, which is the only place a bound exists at compile time.

    Two is the floor rather than the minimum found. What the buffer has to hold is what the
    decoder writes, which is whatever the file has, and a stereo file played through a mono
    speaker is the pipeline's business rather than the buffer's. A configuration that declares
    fewer channels than it plays therefore keeps today's sizing; only a wider one raises it.
    """
    return max(
        [2]
        + [
            count
            for domain in _CHANNEL_COUNT_DOMAINS
            for count in _channel_counts(CORE.config.get(domain))
        ]
    )


def _emit_memory_pair(value: str | None, psram_key: str, internal_key: str) -> None:
    if value == MEMORY_PSRAM:
        add_idf_sdkconfig_option(psram_key, True)
        add_idf_sdkconfig_option(internal_key, False)
    elif value == MEMORY_INTERNAL:
        add_idf_sdkconfig_option(psram_key, False)
        add_idf_sdkconfig_option(internal_key, True)


def _apply_codec_config(data: AudioData, codec: str, codec_config: ConfigType) -> None:
    if codec == CONF_FLAC:
        data.flac_support = True
        if (buffer_memory := codec_config.get(CONF_BUFFER_MEMORY)) is not None:
            data.flac.buffer_memory = buffer_memory
    elif codec == CONF_MP3:
        data.mp3_support = True
        if (buffer_memory := codec_config.get(CONF_BUFFER_MEMORY)) is not None:
            data.mp3.buffer_memory = buffer_memory
    elif codec == CONF_OPUS:
        data.opus_support = True
        floating_point = codec_config.get(CONF_FLOATING_POINT)
        if floating_point is not None:
            data.opus.floating_point = floating_point
        if (state_memory := codec_config.get(CONF_STATE_MEMORY)) is not None:
            data.opus.state_memory = state_memory
        if (pseudostack_config := codec_config.get(CONF_PSEUDOSTACK)) is not None:
            threadsafe = pseudostack_config.get(CONF_THREADSAFE)
            if threadsafe is not None:
                data.opus.pseudostack.threadsafe = threadsafe
            if (
                buffer_memory := pseudostack_config.get(CONF_BUFFER_MEMORY)
            ) is not None:
                data.opus.pseudostack.buffer_memory = buffer_memory
            if (size := pseudostack_config.get(CONF_SIZE)) is not None:
                data.opus.pseudostack.size = size
    elif codec == CONF_WAV:
        data.wav_support = True


def _flac_to_code(data: AudioData) -> None:
    cg.add_define("USE_AUDIO_FLAC_SUPPORT")
    add_idf_component(name="esphome/micro-flac", ref=MICRO_FLAC_VERSION)
    _emit_memory_pair(
        data.flac.buffer_memory,
        "CONFIG_MICRO_FLAC_PREFER_PSRAM",
        "CONFIG_MICRO_FLAC_PREFER_INTERNAL",
    )


def _mp3_to_code(data: AudioData) -> None:
    cg.add_define("USE_AUDIO_MP3_SUPPORT")
    add_idf_component(name="esphome/micro-mp3", ref="0.6.0")
    _emit_memory_pair(
        data.mp3.buffer_memory,
        "CONFIG_MICRO_MP3_PREFER_PSRAM",
        "CONFIG_MICRO_MP3_PREFER_INTERNAL",
    )


def _opus_to_code(data: AudioData) -> None:
    cg.add_define("USE_AUDIO_OPUS_SUPPORT")
    add_idf_component(name="esphome/micro-opus", ref=MICRO_OPUS_VERSION)
    if data.opus.floating_point is not None:
        add_idf_sdkconfig_option("CONFIG_OPUS_FLOATING_POINT", data.opus.floating_point)
    _emit_memory_pair(
        data.opus.state_memory,
        "CONFIG_OPUS_STATE_PREFER_PSRAM",
        "CONFIG_OPUS_STATE_PREFER_INTERNAL",
    )
    if data.opus.pseudostack.threadsafe is True:
        add_idf_sdkconfig_option("CONFIG_OPUS_THREADSAFE_PSEUDOSTACK", True)
        add_idf_sdkconfig_option("CONFIG_OPUS_NONTHREADSAFE_PSEUDOSTACK", False)
    elif data.opus.pseudostack.threadsafe is False:
        add_idf_sdkconfig_option("CONFIG_OPUS_THREADSAFE_PSEUDOSTACK", False)
        add_idf_sdkconfig_option("CONFIG_OPUS_NONTHREADSAFE_PSEUDOSTACK", True)
    _emit_memory_pair(
        data.opus.pseudostack.buffer_memory,
        "CONFIG_OPUS_PSEUDOSTACK_PREFER_PSRAM",
        "CONFIG_OPUS_PSEUDOSTACK_PREFER_INTERNAL",
    )
    if data.opus.pseudostack.size is not None:
        add_idf_sdkconfig_option(
            "CONFIG_OPUS_PSEUDOSTACK_SIZE", data.opus.pseudostack.size
        )


def _wav_to_code(data: AudioData) -> None:
    cg.add_define("USE_AUDIO_WAV_SUPPORT")
    add_idf_component(name="esphome/micro-wav", ref="0.2.2")


_CODEC_TO_CODE: dict[str, Callable[[AudioData], None]] = {
    CONF_FLAC: _flac_to_code,
    CONF_MP3: _mp3_to_code,
    CONF_OPUS: _opus_to_code,
    CONF_WAV: _wav_to_code,
}


def codec_schema(codec: str) -> Callable[[Any], Any]:
    schemas = {
        CONF_FLAC: CODEC_FLAC_SCHEMA,
        CONF_MP3: CODEC_MP3_SCHEMA,
        CONF_OPUS: CODEC_OPUS_SCHEMA,
        CONF_WAV: CODEC_WAV_SCHEMA,
    }
    return cv.All(
        schemas[codec]
        .extend({cv.GenerateID(): cv.declare_id(AudioCodec)})
        .extend(cv.COMPONENT_SCHEMA),
        cv.only_on_esp32,
    )


def codec_to_code(codec: str, config: ConfigType) -> bool:
    data = _get_data()
    if CODEC_COMPONENTS[codec] in (CORE.raw_config or {}):
        _apply_codec_config(data, codec, config)
    elif not getattr(data, f"{codec}_support"):
        return False
    _CODEC_TO_CODE[codec](data)
    cg.add_define(f"USE_AUDIO_CODEC_{codec.upper()}")
    return True


async def to_code(config: ConfigType) -> None:
    request_http_client()
    # HTTPS streams verify the server against the root certificate bundle
    require_certificate_bundle()

    add_idf_component(name="esphome/esp-audio-libs", ref="4.1.0")

    cg.add_define("AUDIO_MAX_CHANNELS", _max_configured_channels())

    data = _get_data()

    if codecs_config := config.get(CONF_CODECS):
        for codec in CODEC_COMPONENTS:
            if (codec_config := codecs_config.get(codec)) is not None:
                _apply_codec_config(data, codec, codec_config)

    if data.micro_decoder_support:
        add_idf_component(name="esphome/micro-decoder", ref=MICRO_DECODER_VERSION)

        # All codecs are enabled by default in micro-decoder, so disable the ones that aren't requested to save flash
        if not data.flac_support:
            add_idf_sdkconfig_option("CONFIG_MICRO_DECODER_CODEC_FLAC", False)
        if not data.mp3_support:
            add_idf_sdkconfig_option("CONFIG_MICRO_DECODER_CODEC_MP3", False)
        if not data.opus_support:
            add_idf_sdkconfig_option("CONFIG_MICRO_DECODER_CODEC_OPUS", False)
        # Vorbis is unsupported in ESPHome, so always disable it
        add_idf_sdkconfig_option("CONFIG_MICRO_DECODER_CODEC_VORBIS", False)
        if not data.wav_support:
            add_idf_sdkconfig_option("CONFIG_MICRO_DECODER_CODEC_WAV", False)
