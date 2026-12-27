import esphome.codegen as cg
from esphome.components.network_shares import NetworkShares
import esphome.config_validation as cv
from esphome.const import CONF_ID

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["network", "network_shares"]
AUTO_LOAD = ["storage", "socket", "md5", "sha256", "hmac_sha256"]

CONF_NETWORK_SHARES_ID = "network_shares_id"

smb_client_ns = cg.esphome_ns.namespace("smb_client")
SmbShares = smb_client_ns.class_("SmbShares", cg.Component)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SmbShares),
            cv.GenerateID(CONF_NETWORK_SHARES_ID): cv.use_id(NetworkShares),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_with_framework(cv.Framework.ESP_IDF),
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_network_shares(await cg.get_variable(config[CONF_NETWORK_SHARES_ID])))
