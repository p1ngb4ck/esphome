"""Tests for the optional serial number that tells adapters of one type apart."""

import pytest

from esphome.components.const import CONF_SERIAL_NUMBER
from esphome.components.esp32.const import KEY_VARIANT, VARIANT_ESP32P4
from esphome.components.usb_uart import CONFIG_SCHEMA
import esphome.config_validation as cv
from esphome.const import (
    CONF_BAUD_RATE,
    CONF_CHANNELS,
    CONF_DEVICES,
    CONF_TYPE,
    PlatformFramework,
)
from tests.component_tests.types import SetCoreConfigCallable


@pytest.fixture(autouse=True)
def target(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32P4}
    )


def _adapters(*serial_numbers: object) -> list[dict]:
    entries = []
    for number in serial_numbers:
        entry = {CONF_TYPE: "CP210X", CONF_CHANNELS: [{CONF_BAUD_RATE: 9600}]}
        if number is not None:
            entry[CONF_SERIAL_NUMBER] = number
        entries.append(entry)
    return entries


@pytest.mark.parametrize(
    "numbers", [(None,), ("0001",), ("0001", "0002"), ("0001", None)]
)
def test_adapters_of_one_type_are_accepted(numbers: tuple) -> None:
    devices = CONFIG_SCHEMA(_adapters(*numbers))[CONF_DEVICES]
    assert tuple(d.get(CONF_SERIAL_NUMBER) for d in devices) == numbers


@pytest.mark.parametrize("numbers", [("0001", "0001"), (None, None)])
def test_two_entries_for_the_same_adapter_are_rejected(numbers: tuple) -> None:
    with pytest.raises(cv.Invalid, match="overlap"):
        CONFIG_SCHEMA(_adapters(*numbers))


@pytest.mark.parametrize("number", ["", "\u00e41", "x" * 127, 1])
def test_impossible_serial_number_is_rejected(number: object) -> None:
    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA(_adapters(number))
