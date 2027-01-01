import esphome.codegen as cg
from esphome.components.esp32 import include_builtin_idf_component
import esphome.config_validation as cv
from esphome.types import ConfigType

DEPENDENCIES = ["esp32"]
PACKAGE_CORE_DEFINES = ("USE_I2S_AUDIO_ISR",)

CONFIG_SCHEMA = cv.Schema({})


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_I2S_AUDIO_ISR")
    include_builtin_idf_component("esp_driver_i2s")
