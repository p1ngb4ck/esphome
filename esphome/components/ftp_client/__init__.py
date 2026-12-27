import esphome.codegen as cg
from esphome.components import cert_store, esp32
from esphome.components.network_shares import NetworkShares
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.core import CORE

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["network", "network_shares"]
AUTO_LOAD = ["storage", "socket"]

CONF_NETWORK_SHARES_ID = "network_shares_id"
CONF_CERT_STORE_ID = "cert_store_id"

ftp_ns = cg.esphome_ns.namespace("ftp")
FtpShares = ftp_ns.class_("FtpShares", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(FtpShares),
        cv.GenerateID(CONF_NETWORK_SHARES_ID): cv.use_id(NetworkShares),
        cv.OnlyWith(CONF_CERT_STORE_ID, "cert_store"): cv.use_id(cert_store.CertStore),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_network_shares(await cg.get_variable(config[CONF_NETWORK_SHARES_ID])))
    if CORE.is_esp32:
        cg.add_define("USE_FTP_TFTP_CLIENT")
    if CORE.is_esp32:
        cg.add_define("USE_FTP_CLIENT_TLS")
        esp32.require_certificate_bundle()
        if (store := config.get(CONF_CERT_STORE_ID)) is not None:
            cg.add_define("USE_FTP_CLIENT_CERT_STORE")
            cg.add(var.set_cert_store(await cg.get_variable(store)))
