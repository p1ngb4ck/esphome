from __future__ import annotations

from pathlib import Path

import esphome.codegen as cg
from esphome.components import web_server
from esphome.types import ConfigType

DEPENDENCIES = ["web_server"]
DOMAIN = "web_settings"

TAB_ID = "settings"
TAB_ORDER = 50

web_settings_ns = cg.esphome_ns.namespace("web_settings")
WebSettings = web_settings_ns.class_("WebSettings", web_server.WebScriptTab)

CONFIG_SCHEMA = web_server.tab_schema(WebSettings)


def _final_validate(config: ConfigType) -> None:
    web_server.final_validate_addition(DOMAIN)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_WEB_SETTINGS")
    script = (Path(__file__).parent / "settings_card.js").read_text(encoding="utf-8")
    await web_server.new_script_tab(config, TAB_ID, "Settings", TAB_ORDER, script)
