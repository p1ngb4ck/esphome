from __future__ import annotations

from pathlib import Path

from esphome.components import web_server
from esphome.types import ConfigType

DEPENDENCIES = ["web_server", "package_manager"]
DOMAIN = "web_packages"

TAB_ID = "packages"
TAB_ORDER = 30

CONFIG_SCHEMA = web_server.tab_schema()


def _final_validate(config: ConfigType) -> None:
    web_server.final_validate_addition(DOMAIN)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    script = (Path(__file__).parent / "packages_card.js").read_text(encoding="utf-8")
    await web_server.new_script_tab(config, TAB_ID, "Packages", TAB_ORDER, script)
