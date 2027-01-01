from __future__ import annotations

import esphome.codegen as cg
from esphome.components import web_server, web_server_base
from esphome.components.esp32 import add_idf_component
from esphome.components.web_server_base import CONF_WEB_SERVER_BASE_ID
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.core import CORE
from esphome.types import ConfigType

DEPENDENCIES = ["web_server"]
AUTO_LOAD = ["storage"]
DOMAIN = "web_file_api"

PACKAGE_CORE_DEFINES = ("USE_STORAGE_CHANGE_FEED",)

CONF_WEB_FILE_API_ID = "web_file_api_id"

web_file_api_ns = cg.esphome_ns.namespace("web_file_api")
WebServerFileApi = web_file_api_ns.class_("WebServerFileApi", cg.Component)


def _validate(config: ConfigType) -> ConfigType:
    if CORE.target_framework != "esp-idf":
        raise cv.Invalid("web_file_api requires the esp-idf framework")
    return config


CONFIG_SCHEMA = cv.All(
    web_server.FILE_API_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(WebServerFileApi),
            cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(
                web_server_base.WebServerBase
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    _validate,
)


def _final_validate(config: ConfigType) -> None:
    web_server.final_validate_addition(DOMAIN, web_server.CONF_FILE_API)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    settings = (
        web_server.addition_config(config, DOMAIN, web_server.CONF_FILE_API)
        or web_server.FILE_API_DEFAULTS
    )
    base = await cg.get_variable(config[CONF_WEB_SERVER_BASE_ID])
    cg.add_define("USE_WEBSERVER_FILE_API")
    cg.add_define("USE_STORAGE_CHANGE_FEED")
    add_idf_component(name="zorxx/multipart-parser", ref="1.0.1")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_web_server_base(base))
    cg.add(var.set_max_dir_entries(settings[web_server.CONF_MAX_DIR_ENTRIES]))
    cg.add(var.set_enable_list(settings[web_server.CONF_ENABLE_LIST]))
    cg.add(var.set_enable_read(settings[web_server.CONF_ENABLE_READ]))
    cg.add(var.set_enable_write(settings[web_server.CONF_ENABLE_WRITE]))
    cg.add(var.set_enable_delete(settings[web_server.CONF_ENABLE_DELETE]))
    cg.add(var.set_enable_mount(settings[web_server.CONF_ENABLE_MOUNT]))
    cg.add(var.set_enable_unmount(settings[web_server.CONF_ENABLE_UNMOUNT]))
    cg.add(var.set_enable_format(settings[web_server.CONF_ENABLE_FORMAT]))
    if storage_id := settings.get(web_server.CONF_STORAGE_ID):
        cg.add(var.set_scoped_storage(await cg.get_variable(storage_id)))
