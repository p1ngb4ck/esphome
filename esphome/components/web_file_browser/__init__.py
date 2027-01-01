from __future__ import annotations

import gzip
import json
from pathlib import Path

import esphome.codegen as cg
from esphome.components import web_file_api, web_server
from esphome.components.web_file_api import CONF_WEB_FILE_API_ID
from esphome.components.web_server import (
    ASSETS_FLASH,
    ASSETS_STORAGE,
    BROWSER_ADVANCED,
    CONF_ACTIONS_AS_ICONS,
    CONF_ASSET_PATH,
    CONF_ASSET_SOURCE,
    CONF_CHANGE_POLL_INTERVAL,
    CONF_FILE_BROWSER,
    CONF_TEXT_FILE_FORMATS,
    CONF_VARIANT,
)
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_WEB_SERVER_ID
import esphome.final_validate as fv
from esphome.types import ConfigType

DEPENDENCIES = ["web_file_api"]
DOMAIN = "web_file_browser"

TAB_ID = "files"
TAB_ORDER = 20

web_file_browser_ns = cg.esphome_ns.namespace("web_file_browser")
FileExplorerAssets = web_file_browser_ns.class_("FileExplorerAssets", cg.Component)

_ADAPTER_ASSETS = (
    ("file_explorer/adapter.js", "/file-explorer/adapter.js", "text/javascript", True),
    ("file_explorer/adapter.css", "/file-explorer/adapter.css", "text/css", True),
)

_WIDGET_ASSETS = (
    (
        "file_explorer/file-explorer.js",
        "/file-explorer/file-explorer.js",
        "text/javascript",
        True,
    ),
    (
        "file_explorer/file-explorer.css",
        "/file-explorer/file-explorer.css",
        "text/css",
        True,
    ),
    (
        "file_explorer/fileexplorer_sprites.png",
        "/file-explorer/fileexplorer_sprites.png",
        "image/png",
        False,
    ),
    (
        "file_explorer/fileexplorer_actions.woff",
        "/file-explorer/fileexplorer_actions.woff",
        "font/woff",
        False,
    ),
)

CONFIG_SCHEMA = cv.All(
    web_server.FILE_BROWSER_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(FileExplorerAssets),
            cv.GenerateID(CONF_WEB_FILE_API_ID): cv.use_id(
                web_file_api.WebServerFileApi
            ),
            cv.GenerateID(CONF_WEB_SERVER_ID): cv.use_id(web_server.WebServer),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    web_server._validate_file_browser,
)


def _settings(config: ConfigType) -> ConfigType:
    return web_server.addition_config(config, DOMAIN, CONF_FILE_BROWSER)


def _final_validate(config: ConfigType) -> None:
    web_server.final_validate_addition(DOMAIN, CONF_FILE_BROWSER)
    browser = _settings(config)
    if browser[CONF_VARIANT] == BROWSER_ADVANCED and "psram" not in fv.full_config.get():
        raise cv.Invalid(
            f"'{CONF_VARIANT}: {BROWSER_ADVANCED}' serves its assets from external RAM and "
            f"needs the 'psram' component configured",
            path=[CONF_VARIANT],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


def _asset_symbol(name: str) -> str:
    return "FE_" + name.replace(".", "_").replace("-", "_").upper()


def _flash_row(
    here: Path, rel: str, url: str, ctype: str, compress: bool, head: bytes = b""
) -> str:
    data = head + (here / rel).read_bytes()
    if compress:
        data = gzip.compress(data, 9, mtime=0)
    symbol = _asset_symbol(Path(rel).name)
    bytes_as_int = ", ".join(str(x) for x in data)
    cg.add_global(
        cg.RawExpression(
            f"constexpr uint8_t ESPHOME_WEBSERVER_{symbol}[{len(data)}] "
            f"PROGMEM = {{{bytes_as_int}}}"
        )
    )
    cg.add_global(
        cg.RawExpression(
            f"constexpr size_t ESPHOME_WEBSERVER_{symbol}_SIZE = {len(data)}"
        )
    )
    return (
        f'{{"{url}", "{ctype}", ESPHOME_WEBSERVER_{symbol}, '
        f"ESPHOME_WEBSERVER_{symbol}_SIZE, nullptr, "
        f"{'true' if compress else 'false'}, nullptr, 0}}"
    )


def _simple_script(browser: ConfigType) -> str:
    name = (
        "file_browser_icons.js"
        if browser[CONF_ACTIONS_AS_ICONS]
        else "file_browser.js"
    )
    script = (Path(__file__).parent / name).read_text(encoding="utf-8")
    poll_ms = int(browser[CONF_CHANGE_POLL_INTERVAL].total_milliseconds)
    if poll_ms != 5000:
        script = script.replace(
            "const CHANGE_POLL_MS = 5000;",
            f"const CHANGE_POLL_MS = {poll_ms};",
            1,
        )
    return script


async def to_code(config: ConfigType) -> None:
    browser = _settings(config)
    api = await cg.get_variable(config[CONF_WEB_FILE_API_ID])
    server = await cg.get_variable(config[CONF_WEB_SERVER_ID])
    cg.add_define("USE_WEBSERVER_FILE_EXPLORER")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_file_api(api))
    cg.add(var.set_web_server(server))

    if browser[CONF_VARIANT] != BROWSER_ADVANCED:
        data, size = web_server.tab_script(TAB_ID, _simple_script(browser))
        cg.add(var.set_tab(TAB_ID, "Files", f"/tab/{TAB_ID}.js", TAB_ORDER))
        cg.add(var.set_tab_script(data, size))
        return

    cg.add(var.set_tab(TAB_ID, "File-Explorer", _ADAPTER_ASSETS[0][1], TAB_ORDER))
    source = browser[CONF_ASSET_SOURCE]
    base_dir = browser[CONF_ASSET_PATH].rstrip("/")
    here = Path(__file__).parent
    if source == ASSETS_STORAGE:
        from esphome.components.storage import request_storage_worker

        request_storage_worker()

    settings = (
        "window.ESPHFE={textFormats:"
        + json.dumps(browser[CONF_TEXT_FILE_FORMATS])
        + ",changePollMs:"
        + str(int(browser[CONF_CHANGE_POLL_INTERVAL].total_milliseconds))
        + "};\n"
    )
    rows = [
        _flash_row(here, *entry, head=settings.encode("utf-8") if index == 0 else b"")
        for index, entry in enumerate(_ADAPTER_ASSETS)
    ]
    missing = []
    for rel, url, ctype, compress in _WIDGET_ASSETS:
        name = Path(rel).name
        if source == ASSETS_FLASH:
            if not (here / rel).is_file():
                missing.append(name)
                continue
            rows.append(_flash_row(here, rel, url, ctype, compress))
        else:
            disk = f"{base_dir}/{name}"
            rows.append(
                f'{{"{url}", "{ctype}", nullptr, 0, "{disk}", false, nullptr, 0}}'
            )
    if missing:
        raise cv.Invalid(
            f"'{CONF_ASSET_SOURCE}: {ASSETS_FLASH}' compiles the file explorer widget in, but "
            f"{', '.join(missing)} is not in {here / 'file_explorer'}. Either place the "
            f"widget files there, or use '{CONF_ASSET_SOURCE}: {ASSETS_STORAGE}' and put them "
            f"on the medium instead."
        )
    table = ",\n    ".join(rows)
    cg.add_global(
        cg.RawExpression(
            "static esphome::web_file_browser::FileExplorerAssets::Asset "
            f"ESPHOME_WEBSERVER_FE_ASSETS[] = {{\n    {table}\n}}"
        )
    )
    cg.add(var.set_assets(cg.RawExpression("ESPHOME_WEBSERVER_FE_ASSETS"), len(rows)))
