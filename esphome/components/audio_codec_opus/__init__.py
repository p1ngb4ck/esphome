import esphome.codegen as cg
from esphome.components import audio
from esphome.const import CONF_ID
from esphome.coroutine import CoroPriority, coroutine_with_priority
from esphome.types import ConfigType

AUTO_LOAD = ["audio"]
CODEOWNERS = ["@p1ngb4ck"]
PACKAGE_CORE_DEFINES = ("USE_AUDIO_OPUS_SUPPORT",)

CONFIG_SCHEMA = audio.codec_schema(audio.CONF_OPUS)
FINAL_VALIDATE_SCHEMA = audio.final_validate_opus_codec


@coroutine_with_priority(CoroPriority.LATE)
async def to_code(config: ConfigType) -> None:
    if not audio.codec_to_code(audio.CONF_OPUS, config):
        return
    var = cg.new_Pvariable(config[CONF_ID], audio.audio_ns.opus_codec())
    await cg.register_component(var, config)
