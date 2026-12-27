"""Tests for dtr, rts and flow_control on channels whose chip has no pin for them."""

from collections.abc import Generator

import pytest

from esphome.components.usb_uart import (
    CONF_DEVICES,
    CONF_DTR,
    CONF_FLOW_CONTROL,
    CONF_RTS,
    FINAL_VALIDATE_SCHEMA,
)
import esphome.config_validation as cv
from esphome.const import CONF_CHANNELS, CONF_TYPE
import esphome.final_validate as fv


@pytest.fixture(autouse=True)
def driver_loaded() -> Generator[None]:
    token = fv.full_config.set({"usb_uart_ch934x": {}})
    yield
    fv.full_config.reset(token)


def _config(type_: str, channel: int, option: str, value: bool | str) -> dict:
    channels = [{} for _ in range(channel)] + [{option: value}]
    return {CONF_DEVICES: [{CONF_TYPE: type_, CONF_CHANNELS: channels}]}


@pytest.mark.parametrize(
    ("type_", "channel", "option", "value"),
    [
        ("CH348Q", 4, CONF_DTR, True),
        ("CH348Q", 4, CONF_RTS, True),
        ("CH348Q", 7, CONF_FLOW_CONTROL, "RTS_CTS"),
        ("CH9344", 1, CONF_DTR, True),
        ("CH9344L", 1, CONF_DTR, True),
        ("CH9344Q", 3, CONF_DTR, True),
    ],
)
def test_line_without_a_pin_is_rejected(
    type_: str, channel: int, option: str, value: bool | str
) -> None:
    with pytest.raises(cv.Invalid, match="only on its first") as exc_info:
        FINAL_VALIDATE_SCHEMA(_config(type_, channel, option, value))
    assert exc_info.value.path == [CONF_DEVICES, 0, CONF_CHANNELS, channel, option]


@pytest.mark.parametrize(
    ("type_", "channel", "option", "value"),
    [
        ("CH348Q", 3, CONF_DTR, True),
        ("CH348Q", 3, CONF_FLOW_CONTROL, "RTS_CTS"),
        ("CH348Q", 4, CONF_DTR, False),
        ("CH348Q", 4, CONF_FLOW_CONTROL, "NONE"),
        ("CH348", 7, CONF_DTR, True),
        ("CH348L", 7, CONF_RTS, True),
        ("CH9344", 0, CONF_DTR, True),
        ("CH9344", 1, CONF_DTR, False),
        ("CH9344", 3, CONF_RTS, True),
        ("CH9344", 3, CONF_FLOW_CONTROL, "RTS_CTS"),
    ],
)
def test_line_with_a_pin_or_off_is_accepted(
    type_: str, channel: int, option: str, value: bool | str
) -> None:
    config = _config(type_, channel, option, value)
    assert FINAL_VALIDATE_SCHEMA(config) is config
