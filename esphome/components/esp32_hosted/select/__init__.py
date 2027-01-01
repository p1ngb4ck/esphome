import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.types import ConfigType

from ..update import Esp32HostedUpdate, esp32_hosted_ns

DEPENDENCIES = ["esp32_hosted", "update"]

CONF_UPDATE_ID = "update_id"
OPTIONS = ["Official (stock)", "Bluetooth offload"]

FirmwareSelect = esp32_hosted_ns.class_(
    "FirmwareSelect", select.Select, cg.Component, cg.Parented.template(Esp32HostedUpdate)
)

CONFIG_SCHEMA = (
    select.select_schema(FirmwareSelect)
    .extend({cv.GenerateID(CONF_UPDATE_ID): cv.use_id(Esp32HostedUpdate)})
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    var = await select.new_select(config, options=OPTIONS)
    await cg.register_component(var, config)
    await cg.register_parented(var, config[CONF_UPDATE_ID])
