import esphome.codegen as cg
from esphome.components.web_file_api import WebServerFileApi
from esphome.components.web_server_base import CONF_WEB_SERVER_BASE_ID, WebServerBase
import esphome.config_validation as cv
from esphome.const import CONF_ID

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["web_server_base", "web_file_api", "network_services"]

CONF_WEB_FILE_API_ID = "web_file_api_id"
CONF_URL_PREFIX = "url_prefix"
CONF_ROOT = "root"

webdav_server_ns = cg.esphome_ns.namespace("webdav_server")
WebDavHandler = webdav_server_ns.class_("WebDavHandler", cg.Component)


def _path(value):
    value = cv.string_strict(value)
    if not value.startswith("/") or (len(value) > 1 and value.endswith("/")):
        raise cv.Invalid("a path starting with '/', without a trailing '/'")
    return value


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(WebDavHandler),
            cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(WebServerBase),
            cv.GenerateID(CONF_WEB_FILE_API_ID): cv.use_id(WebServerFileApi),
            cv.Optional(CONF_URL_PREFIX, default="/webdav"): _path,
            cv.Optional(CONF_ROOT, default="/"): _path,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_with_framework(cv.Framework.ESP_IDF),
)


async def to_code(config):
    cg.add_define("USE_WEBSERVER_FILE_API")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_web_server_base(await cg.get_variable(config[CONF_WEB_SERVER_BASE_ID])))
    cg.add(var.set_file_api(await cg.get_variable(config[CONF_WEB_FILE_API_ID])))
    cg.add(var.set_url_prefix(config[CONF_URL_PREFIX]))
    cg.add(var.set_root(config[CONF_ROOT]))
