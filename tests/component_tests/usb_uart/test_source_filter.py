"""Tests for the usb_uart component's driver selection."""

from collections.abc import Callable

import pytest

from esphome.components.esp32.const import KEY_VARIANT, VARIANT_ESP32
from esphome.components.usb_uart import (
    AUTO_LOAD,
    CONF_DRIVERS,
    CONFIG_SCHEMA,
    DRIVER_NAMES,
    FINAL_VALIDATE_SCHEMA,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_BAUD_RATE,
    CONF_CHANNELS,
    CONF_DEVICES,
    CONF_TYPE,
    PlatformFramework,
)
from esphome.core import CORE
from tests.component_tests.types import SetCoreConfigCallable

BASE_LOADS = ["uart", "usb_host", "bytebuffer"]


def test_driver_names() -> None:
    assert DRIVER_NAMES == ("ch34x", "ch934x", "cp210x", "ft23xx", "pl2303")


@pytest.mark.parametrize(
    "raw_config",
    [
        pytest.param({}, id="no_block"),
        pytest.param({"usb_uart": None}, id="empty_block"),
        pytest.param({"usb_uart": [{CONF_TYPE: "ft232"}]}, id="list_form"),
        pytest.param({"usb_uart": {}}, id="no_drivers_key"),
    ],
)
def test_every_driver_is_loaded_by_default(raw_config: dict) -> None:
    CORE.raw_config = raw_config
    assert AUTO_LOAD() == BASE_LOADS + [f"usb_uart_{name}" for name in DRIVER_NAMES]


@pytest.mark.parametrize(
    ("drivers", "expected"),
    [
        (["ft23xx"], ["usb_uart_ft23xx"]),
        ("FT23XX", ["usb_uart_ft23xx"]),
        (["pl2303", "cp210x"], ["usb_uart_cp210x", "usb_uart_pl2303"]),
        ([], []),
        (None, []),
    ],
)
def test_only_the_selected_drivers_are_loaded(
    drivers: list[str] | str | None, expected: list[str]
) -> None:
    CORE.raw_config = {"usb_uart": {CONF_DRIVERS: drivers}}
    assert AUTO_LOAD() == BASE_LOADS + expected


def test_default_registers_every_driver(
    generate_main: Callable[[str], str],
) -> None:
    main_cpp = generate_main("tests/component_tests/usb_uart/test_usb_uart_ft232.yaml")
    for name in DRIVER_NAMES:
        assert f"make_{name}" in main_cpp


def _ft232_config() -> dict:
    return CONFIG_SCHEMA(
        {
            CONF_DRIVERS: ["cp210x"],
            CONF_DEVICES: [
                {CONF_TYPE: "ft232", CONF_CHANNELS: [{CONF_BAUD_RATE: 9600}]}
            ],
        }
    )


def test_device_type_without_its_driver_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_VARIANT: VARIANT_ESP32},
        full_config={"usb_uart_cp210x": {}},
    )
    with pytest.raises(cv.Invalid, match="needs the driver 'ft23xx'") as exc_info:
        FINAL_VALIDATE_SCHEMA(_ft232_config())
    assert exc_info.value.path == [CONF_DEVICES, 0, CONF_TYPE]


def test_device_type_with_its_driver_is_accepted(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_VARIANT: VARIANT_ESP32},
        full_config={"usb_uart_ft23xx": {}},
    )
    config = _ft232_config()
    assert FINAL_VALIDATE_SCHEMA(config) is config
