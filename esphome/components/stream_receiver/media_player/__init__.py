from esphome import automation
import esphome.codegen as cg
from esphome.components import media_player, speaker
from esphome.components.esp32 import VARIANT_ESP32P4, add_idf_sdkconfig_option, only_on_variant
from esphome.components.lvgl.defines import CONF_LVGL_ID
from esphome.components.lvgl.widgets.canvas import lv_canvas_t
from esphome.components.lvgl.video_output import (
    CONF_CANVASES,
    CONF_VIDEO_OUTPUT,
    CONF_VIDEO_OUTPUT_ID,
    VIDEO_OUTPUT_SCHEMA,
    VideoCanvas,
    final_validate_video_output,
    video_output_to_code,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_HEIGHT,
    CONF_ID,
    CONF_NUM_CHANNELS,
    CONF_PLATFORM,
    CONF_PORT,
    CONF_SAMPLE_RATE,
    CONF_SPEAKER,
    CONF_WIDTH,
)
from esphome.core import ID
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import stream_receiver_ns

DEPENDENCIES = ["esp32", "psram", "network"]
AUTO_LOAD = ["hid"]

CONF_MAX_FRAME_SIZE = "max_frame_size"
CONF_AVI_PLAYER = "avi_player"
CONF_SOUND = "sound"
CONF_RESAMPLER = "resampler"
CONF_RESAMPLERS = "resamplers"
CONF_AVI = "avi"
CONF_CODECS = "codecs"
CONF_CANVAS_ID = "canvas_id"
CONF_CANVAS_PAGE = "canvas_page"

StreamMediaPlayer = stream_receiver_ns.class_("StreamMediaPlayer", cg.Component, media_player.MediaPlayer)
AviMediaPlayer = cg.esphome_ns.namespace("avi").class_("AviMediaPlayer", cg.Component, media_player.MediaPlayer)
OutputAction = stream_receiver_ns.class_("OutputAction", automation.Action)
PlayingCondition = stream_receiver_ns.class_("PlayingCondition", automation.Condition)

CONFIG_SCHEMA = cv.All(
    media_player.media_player_schema(StreamMediaPlayer)
    .extend(
        {
            cv.Required(CONF_PORT): cv.port,
            cv.Optional(CONF_SPEAKER): cv.use_id(speaker.Speaker),
            cv.Optional(CONF_AVI_PLAYER): cv.use_id(AviMediaPlayer),
            cv.Optional(CONF_MAX_FRAME_SIZE, default="128kB"): cv.All(
                cv.validate_bytes, cv.Range(min=16 * 1024, max=1024 * 1024)
            ),
            cv.Optional(CONF_CANVAS_ID): cv.use_id(lv_canvas_t),
        }
    )
    .extend(VIDEO_OUTPUT_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA),
    cv.has_at_least_one_key(CONF_LVGL_ID),
    only_on_variant(supported=[VARIANT_ESP32P4]),
)

CODEC_BITS = {"pcm": 1, "mp3": 2, "flac": 4}


def _of_platform(fconf, domain: str, platform: str) -> list:
    return [
        conf
        for conf in fconf.get(domain) or []
        if isinstance(conf, dict) and conf.get(CONF_PLATFORM) == platform
    ]


def _final_validate(config: ConfigType) -> ConfigType:
    config = final_validate_video_output(config)
    fconf = fv.full_config.get()
    own = fconf.get_config_for_path(fconf.get_path_for_id(config[CONF_ID])[:-1])
    if CONF_SPEAKER in config:
        speaker_conf = fconf.get_config_for_path(fconf.get_path_for_id(config[CONF_SPEAKER])[:-1])
        resampler = speaker_conf.get(CONF_PLATFORM) == "resampler"
        rate = speaker_conf.get(CONF_SAMPLE_RATE, 48000)
        channels = speaker_conf.get(CONF_NUM_CHANNELS)
        if channels is None:
            channels = 1 if speaker_conf.get("channel") in ("mono", "left", "right") else 2
        own[CONF_SOUND] = (int(rate), min(int(channels), 2))
        own[CONF_RESAMPLER] = resampler
    own[CONF_RESAMPLERS] = bool(_of_platform(fconf, "speaker", "resampler"))
    players = _of_platform(fconf, "media_player", "avi")
    own[CONF_AVI] = bool(players)
    if CONF_AVI_PLAYER in config:
        players = [fconf.get_config_for_path(fconf.get_path_for_id(config[CONF_AVI_PLAYER])[:-1])]
    codecs = 1
    if players:
        codecs = 0
        for avi_conf in players:
            for codec in avi_conf.get("audio_codecs", ["pcm"]):
                codecs |= CODEC_BITS.get(codec, 0)
    own[CONF_CODECS] = codecs
    if CONF_CANVAS_ID in config:
        lvgl = fconf.get_config_for_path(fconf.get_path_for_id(config[CONF_LVGL_ID])[:-1])
        canvases = [str(c) for c in lvgl[CONF_VIDEO_OUTPUT][CONF_CANVASES]]
        if str(config[CONF_CANVAS_ID]) not in canvases:
            raise cv.Invalid(f"canvas '{config[CONF_CANVAS_ID]}' is not one of the lvgl video_output canvases")
        canvas = fconf.get_config_for_path(fconf.get_path_for_id(config[CONF_CANVAS_ID])[:-1])
        width, height = canvas.get(CONF_WIDTH), canvas.get(CONF_HEIGHT)
        if not isinstance(width, int) or not isinstance(height, int):
            raise cv.Invalid(f"canvas '{config[CONF_CANVAS_ID]}' needs a pixel width and height")
        own[CONF_CANVAS_PAGE] = (canvases.index(str(config[CONF_CANVAS_ID])), width, height)
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = await media_player.new_media_player(config)
    await cg.register_component(var, config)
    add_idf_sdkconfig_option("CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM", True)
    cg.add(var.set_port(config[CONF_PORT]))
    cg.add(var.set_max_frame_size(config[CONF_MAX_FRAME_SIZE]))
    cg.add(var.set_codecs(config[CONF_CODECS]))
    await video_output_to_code(var, config)
    cg.add(var.set_lvgl(await cg.get_variable(config[CONF_LVGL_ID])))
    if config[CONF_RESAMPLERS]:
        cg.add_define("USE_STREAM_RESAMPLER")
    if config[CONF_AVI]:
        cg.add_define("USE_STREAM_AVI")
    if CONF_SPEAKER in config:
        spkr = await cg.get_variable(config[CONF_SPEAKER])
        cg.add(var.set_speaker(spkr))
        rate, channels = config[CONF_SOUND]
        cg.add(var.set_sound(rate, channels))
        if config[CONF_RESAMPLER]:
            cg.add(var.set_resampler(spkr))
    cg.add_define("USE_STREAM_TOUCH")
    if CONF_AVI_PLAYER in config:
        cg.add(var.set_avi_player(await cg.get_variable(config[CONF_AVI_PLAYER])))
    if (canvas_page := config.get(CONF_CANVAS_PAGE)) is not None:
        index, width, height = canvas_page
        canvas = await cg.get_variable(
            ID(f"{config[CONF_VIDEO_OUTPUT_ID].id}_canvas_{index}", is_declaration=False, type=VideoCanvas)
        )
        cg.add(var.set_canvas(canvas, width, height))
    try:
        from esphome.components import network

        network.require_high_performance_networking()
    except (ImportError, AttributeError):
        pass
    try:
        from esphome.components import wifi
    except ImportError:
        wifi = None
    for enable in ("enable_runtime_roaming_suppression", "enable_runtime_power_save_control"):
        request = getattr(wifi, enable, None)
        if request is not None:
            request()


@automation.register_condition(
    "media_player.stream.is_playing",
    PlayingCondition,
    automation.maybe_simple_id({cv.GenerateID(): cv.use_id(StreamMediaPlayer)}),
)
async def stream_playing_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_action(
    "media_player.stream.output",
    OutputAction,
    cv.Schema({cv.GenerateID(): cv.use_id(StreamMediaPlayer), cv.Required("fullscreen"): cv.templatable(cv.boolean)}),
    synchronous=True,
)
async def stream_output_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_fullscreen(await cg.templatable(config["fullscreen"], args, cg.bool_)))
    return var
