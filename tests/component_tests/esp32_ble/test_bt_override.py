from __future__ import annotations

from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.esp32_ble import bt_override


@pytest.mark.parametrize(
    "text",
    [
        "void bta_gattc_cfg_mtu(tBTA_GATTC_CLCB *p_clcb, tBTA_GATTC_DATA *p_data)\n{\n}\n",
        "tGATT_STATUS GATTC_ConfigureMTU (UINT16 conn_id)\n{\n",
        "tGATT_STATUS\nGATTC_ConfigureMTU(UINT16 conn_id) {\n",
        "BOOLEAN *string_to_bdaddr(const char *string,\n                     bt_bdaddr_t *addr)\n{\n",
    ],
)
def test_definition_found(text: str) -> None:
    symbol = next(
        name
        for fix in bt_override.FIXES.values()
        for name in fix.symbols
        if f"{name}(" in text or f"{name} (" in text
    )
    assert bt_override._definition_re(symbol).search(text)


@pytest.mark.parametrize(
    "text",
    [
        "void bta_gattc_cfg_mtu(tBTA_GATTC_CLCB *p_clcb, tBTA_GATTC_DATA *p_data);\n",
        "    bta_gattc_cfg_mtu(p_clcb, p_data);\n",
        "void my_bta_gattc_cfg_mtu(tBTA_GATTC_CLCB *p_clcb)\n{\n",
        "    if (x) bta_gattc_cfg_mtu(a, b) {\n",
    ],
)
def test_no_definition(text: str) -> None:
    assert not bt_override._definition_re("bta_gattc_cfg_mtu").search(text)


def test_defining_file_must_be_unique(tmp_path: Path) -> None:
    bluedroid = tmp_path / "host" / "bluedroid"
    bluedroid.mkdir(parents=True)
    (bluedroid / "a.c").write_text("void bta_gattc_execute(int x)\n{\n}\n")
    assert bt_override._defining_file(tmp_path, "bta_gattc_execute", "test") == bluedroid / "a.c"
    (bluedroid / "b.c").write_text("void bta_gattc_execute(int x)\n{\n}\n")
    with pytest.raises(cv.Invalid):
        bt_override._defining_file(tmp_path, "bta_gattc_execute", "test")
