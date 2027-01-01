import esphome.codegen as cg
from esphome.components.network_shares import NetworkShares
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_LN882X,
    PLATFORM_RTL87XX,
)

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["network", "network_shares"]
AUTO_LOAD = ["storage"]

CONF_NETWORK_SHARES_ID = "network_shares_id"

nfs_client_ns = cg.esphome_ns.namespace("nfs_client")
NfsShares = nfs_client_ns.class_("NfsShares", cg.Component)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(NfsShares),
            cv.GenerateID(CONF_NETWORK_SHARES_ID): cv.use_id(NetworkShares),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(
        [
            PLATFORM_BK72XX,
            PLATFORM_ESP32,
            PLATFORM_ESP8266,
            PLATFORM_LN882X,
            PLATFORM_RTL87XX,
        ]
    ),
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_network_shares(await cg.get_variable(config[CONF_NETWORK_SHARES_ID])))
