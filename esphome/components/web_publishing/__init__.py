from __future__ import annotations

from pathlib import Path

from esphome.components import web_server
from esphome.types import ConfigType

DEPENDENCIES = ["web_server"]
DOMAIN = "web_publishing"

TAB_ID = "publishing"
TAB_ORDER = 40

CONFIG_SCHEMA = web_server.tab_schema()


def _final_validate(config: ConfigType) -> None:
    web_server.final_validate_addition(DOMAIN)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    script = (Path(__file__).parent / "publishing_card.js").read_text(encoding="utf-8")
    await web_server.new_script_tab(config, TAB_ID, "Publishing", TAB_ORDER, script)
