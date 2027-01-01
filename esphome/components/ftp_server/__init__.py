import esphome.codegen as cg
from esphome.components import cert_store
from esphome.components.package_manager import PackageManager
from esphome.components.storage import request_storage_worker
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PORT, PLATFORM_ESP32
from esphome.core import CORE

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["network", "package_manager", "network_services"]
AUTO_LOAD = ["storage"]
DOMAIN = "ftp_server"

CONF_ROOT = "root"
CONF_PACKAGE_MANAGER_ID = "package_manager_id"
CONF_ACCESS = "access"
CONF_MAX_SESSIONS = "max_sessions"
CONF_TFTP = "tftp"
CONF_ENABLED = "enabled"
CONF_MAX_FILE_SIZE = "max_file_size"
CONF_TLS = "tls"
CONF_TLS_CERTIFICATE = "tls_certificate"
CONF_CERT_STORE_ID = "cert_store_id"

ACCESS = {"read_only": False, "read_write": True}

ftp_ns = cg.esphome_ns.namespace("ftp")
FtpServer = ftp_ns.class_("FtpServer", cg.Component)


def _storage_root(value):
    value = cv.string_strict(value)
    if not value.startswith("/") or (len(value) > 1 and value.endswith("/")):
        raise cv.Invalid("a storage path, as /sdcard")
    return value


def _cert_name(value):
    value = cv.string_strict(value)
    if value and not all(c.isalnum() or c in "_-" for c in value):
        raise cv.Invalid("a certificate name of the certificate store: letters, digits, '_' and '-'")
    return value


TFTP_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_ENABLED, default=False): cv.boolean,
        cv.Optional(CONF_PORT, default=69): cv.port,
        cv.Optional(CONF_ACCESS, default="read_only"): cv.one_of(*ACCESS, lower=True),
        cv.Optional(CONF_MAX_FILE_SIZE, default="1MB"): cv.All(cv.validate_bytes, cv.Range(min=512, max=33554432)),
    }
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(FtpServer),
            cv.Optional(CONF_PORT, default=21): cv.port,
            cv.GenerateID(CONF_PACKAGE_MANAGER_ID): cv.use_id(PackageManager),
            cv.Optional(CONF_ROOT, default="/"): _storage_root,
            cv.Optional(CONF_MAX_SESSIONS, default=2): cv.int_range(min=1, max=4),
            cv.Optional(CONF_TFTP, default={}): TFTP_SCHEMA,
            cv.Optional(CONF_TLS, default=False): cv.boolean,
            cv.Optional(CONF_TLS_CERTIFICATE, default=""): cv.All(_cert_name, cv.Length(max=31)),
            cv.OnlyWith(CONF_CERT_STORE_ID, "cert_store"): cv.use_id(cert_store.CertStore),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on([PLATFORM_ESP32]),
)


async def to_code(config):
    cg.add_define("USE_FTP_SERVER")
    from esphome.components.package_manager import build as package_build

    if package_build.package_pass():
        var = cg.new_Pvariable(config[CONF_ID])
    else:
        var = cg.Pvariable(config[CONF_ID], cg.MockObj(str(FtpServer), "::").create())
    await cg.register_component(var, config)
    cg.add(var.set_port(config[CONF_PORT]))
    cg.add(var.set_root(config[CONF_ROOT]))
    cg.add(var.set_max_sessions(config[CONF_MAX_SESSIONS]))
    cg.add(var.set_package_manager(await cg.get_variable(config[CONF_PACKAGE_MANAGER_ID])))
    tftp = config[CONF_TFTP]
    cg.add_define("USE_FTP_TFTP_SERVER")
    cg.add(
        var.set_tftp(tftp[CONF_ENABLED], tftp[CONF_PORT], ACCESS[tftp[CONF_ACCESS]], tftp[CONF_MAX_FILE_SIZE])
    )
    if CORE.is_esp32:
        cg.add_define("USE_FTP_SERVER_TLS")
        cg.add(var.set_tls(config[CONF_TLS]))
        cg.add(var.set_tls_certificate(config[CONF_TLS_CERTIFICATE]))
        if (store := config.get(CONF_CERT_STORE_ID)) is not None:
            cg.add_define("USE_FTP_SERVER_CERT_STORE")
            cg.add(var.set_cert_store(await cg.get_variable(store)))
    request_storage_worker(task_safe=True)
