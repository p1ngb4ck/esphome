from dataclasses import dataclass
import logging
import os
from pathlib import Path

from esphome import pins
import esphome.codegen as cg
from esphome.components import esp32
from esphome.components.const import CONF_ACTIVE_HIGH, CONF_SLOT, CONF_USE_PSRAM
from esphome.components.esp32.const import NO_WIFI_VARIANTS
import esphome.config_validation as cv
from esphome.const import (
    CONF_CLK_PIN,
    CONF_CS_PIN,
    CONF_FREQUENCY,
    CONF_ID,
    CONF_MISO_PIN,
    CONF_MOSI_PIN,
    CONF_PLATFORM,
    CONF_RESET_PIN,
    CONF_TYPE,
    CONF_VARIANT,
)
from esphome.core import CORE, core_data_accessor
from esphome.coroutine import CoroPriority, coroutine_with_priority
from esphome.cpp_generator import add_build_flag, add_define
import esphome.final_validate as fv
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@swoboda1337"]
DEPENDENCIES = ["esp32"]
DOMAIN = "esp32_hosted"
# esp32_ble raises the task watchdog around the remote BT controller bring-up
AUTO_LOAD = ["watchdog"]

_SDIO_RX_STAGING_TARGET = "eh_host_bus_sdio_set_rx_staging_target"
_HOSTED_BT_HOST_STACK = "examples/common_components/esp_hosted_bt_host_stack"
_HOSTED_USB_STREAM_BUFFER = "port/os/idf/src/eh_host_port_stream_buffer.c"


@dataclass
class ESP32HostedData:
    variant: str | None = None
    sdio: bool = False


_get_data = core_data_accessor(DOMAIN, ESP32HostedData)


def _in_package_pass() -> bool:
    try:
        from esphome.components.package_manager.build import package_pass
    except ImportError:
        return False
    return package_pass()


def PACKAGE_LIBS() -> list[dict]:
    from . import esp_hosted_patch as patch

    hosted = {
        "lib": "espressif/esp_hosted",
        "exclude": [_HOSTED_BT_HOST_STACK, _HOSTED_USB_STREAM_BUFFER],
        "link_options": ["-Wl,--wrap=esp_netif_init", "-Wl,--wrap=esp_event_loop_create_default"],
        "stamp": patch.patch_set(True, True)[2],
    }
    if esp32.get_esp32_variant() in NO_WIFI_VARIANTS:
        hosted["with"] = ["esp_wifi", "espressif/esp_wifi_remote"]
    libs = [
        hosted,
        {
            "lib": "espressif/esp_hosted",
            "package": "esp_hosted_bt",
            "sources": [_HOSTED_BT_HOST_STACK],
            "may_be_empty": True,
            "stamp": hosted["stamp"],
        },
    ]
    if _get_data().sdio:
        libs.append({"lib": "esp_driver_sdmmc", "may_be_empty": True})
    return libs


def get_coprocessor_variant() -> str | None:
    """The co-processor's variant (``esp32.VARIANT_*``), known from final validation on."""
    return _get_data().variant


CONF_BUS_WIDTH = "bus_width"
CONF_CMD_PIN = "cmd_pin"
CONF_COPROCESSOR_FLASH = "coprocessor_flash"
CONF_D0_PIN = "d0_pin"
CONF_D1_PIN = "d1_pin"
CONF_D2_PIN = "d2_pin"
CONF_D3_PIN = "d3_pin"
CONF_DATA_READY_ACTIVE_HIGH = "data_ready_active_high"
CONF_DATA_READY_PIN = "data_ready_pin"
CONF_HANDSHAKE_ACTIVE_HIGH = "handshake_active_high"
CONF_HANDSHAKE_PIN = "handshake_pin"
CONF_SDIO_FREQUENCY = "sdio_frequency"
CONF_SPI_HD_LINES = "spi_hd_lines"
CONF_SPI_MODE = "spi_mode"
CONF_SPI_RUNTIME = "spi_runtime"
CONF_TRANSPORT = "transport"
_SPI_RUNTIME_PINS = (CONF_MOSI_PIN, CONF_MISO_PIN, CONF_CS_PIN, CONF_HANDSHAKE_PIN, CONF_DATA_READY_PIN)
_SPI_HD_RUNTIME_PINS = (CONF_CS_PIN, CONF_DATA_READY_PIN)
_C6_SPI_PINS = (
    "c6_clk_pin",
    "c6_mosi_pin",
    "c6_miso_pin",
    "c6_cs_pin",
    "c6_handshake_pin",
    "c6_data_ready_pin",
)
_C6_HD_DATA_PINS = ("c6_d0_pin", "c6_d1_pin", "c6_d2_pin", "c6_d3_pin")
_C6_PIN_UNSET = -1
_C6_SPI_PIN_SCHEMA = {
    cv.Optional(pin, default=_C6_PIN_UNSET): cv.int_range(min=_C6_PIN_UNSET, max=30)
    for pin in (*_C6_SPI_PINS, *_C6_HD_DATA_PINS)
}

# ESP-NOW-over-hosted shim (esp_now_hosted.cpp). esp-hosted proxies esp_wifi.h
# but not esp_now.h (espressif/esp-hosted-mcu#19), and esp_wifi_remote injects
# the esp_now.h header on the ESP32-P4 host with no implementation, leaving the
# esp_now_* symbols undefined at link. On a P4 host, esp_now_hosted.cpp DEFINES
# those symbols and forwards each call to the co-processor over esp-hosted's
# CustomRpc "peer data transfer" channel, so ESPHome's `espnow` component links
# and runs unchanged (proven on a Tab5, 2026-07-20). The .cpp is guarded to
# CONFIG_IDF_TARGET_ESP32P4 so it compiles to nothing on hosts with a native
# ESP-NOW stack. CustomRpc needs these two host-side Kconfig options. Host
# registers 3 handlers (RESP, RECV, SEND); the coprocessor registers 1 (REQ);
# we ask for 16 to leave room for other CustomRpc extensions alongside.
#
# The coprocessor must run the matching custom firmware (a parallel effort in
# esphome/esp-hosted-firmware). esp_now_hosted_rpc.h here is the canonical copy
# of the wire contract and MUST stay byte-identical to the copy that coprocessor
# firmware uses — the packed structs are the on-wire layout, so any divergence
# silently corrupts every ESP-NOW frame.
_MAX_CUSTOM_MSG_HANDLERS = 16

esp32_hosted_ns = cg.esphome_ns.namespace("esp32_hosted")
Esp32Hosted = esp32_hosted_ns.class_("Esp32Hosted", cg.Component)
Transport = esp32_hosted_ns.enum("Transport", is_class=True)
TRANSPORTS = {"sdio": Transport.SDIO, "spi": Transport.SPI, "spi_hd": Transport.SPI_HD}

# Shared fields for both transport modes
BASE_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(Esp32Hosted),
        cv.Required(CONF_VARIANT): cv.one_of(*esp32.VARIANTS, upper=True),
        cv.Optional(CONF_ACTIVE_HIGH): cv.boolean,
        cv.Required(CONF_RESET_PIN): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_USE_PSRAM, default=False): cv.boolean,
        cv.Optional(CONF_COPROCESSOR_FLASH, default=4): cv.int_range(min=2, max=128),
    }
)

SDIO_SCHEMA = BASE_SCHEMA.extend(
    {
        cv.Required(CONF_CLK_PIN): pins.internal_gpio_output_pin_number,
        cv.Required(CONF_CMD_PIN): pins.internal_gpio_output_pin_number,
        cv.Required(CONF_D0_PIN): pins.internal_gpio_output_pin_number,
        cv.Required(CONF_D1_PIN): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_D2_PIN): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_D3_PIN): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_BUS_WIDTH, default=4): cv.one_of(1, 4, int=True),
        cv.Optional(CONF_SLOT, default=1): cv.int_range(min=0, max=1),
        cv.Optional(CONF_SDIO_FREQUENCY, default="40MHz"): cv.All(
            cv.frequency, cv.Range(min=400e3, max=50e6)
        ),
        cv.Optional(CONF_SPI_RUNTIME, default=False): cv.boolean,
        cv.Optional(CONF_TRANSPORT, default="sdio"): cv.enum(TRANSPORTS, lower=True),
        cv.Optional(CONF_SPI_HD_LINES): cv.one_of(1, 2, 4, int=True),
        cv.Optional(CONF_MOSI_PIN): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_MISO_PIN): pins.internal_gpio_input_pin_number,
        cv.Optional(CONF_CS_PIN): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_HANDSHAKE_PIN): pins.internal_gpio_input_pin_number,
        cv.Optional(CONF_DATA_READY_PIN): pins.internal_gpio_input_pin_number,
        cv.Optional(CONF_SPI_MODE): cv.int_range(min=0, max=3),
        cv.Optional(CONF_FREQUENCY): cv.All(cv.frequency, cv.Range(min=1e6, max=40e6)),
        **_C6_SPI_PIN_SCHEMA,
    }
)


def _c6_pin_given(config: ConfigType, pin: str) -> bool:
    return config.get(pin, _C6_PIN_UNSET) != _C6_PIN_UNSET


def _spi_hd_lines(config: ConfigType) -> int:
    return config.get(CONF_SPI_HD_LINES, 4)


def _c6_hd_pins(config: ConfigType) -> list[str]:
    lines = _spi_hd_lines(config)
    return ["c6_clk_pin", "c6_cs_pin", "c6_data_ready_pin", *_C6_HD_DATA_PINS[:lines]]


def _validate_c6_spi_pins(config: ConfigType) -> ConfigType:
    given = [pin for pin in (*_C6_SPI_PINS, *_C6_HD_DATA_PINS) if _c6_pin_given(config, pin)]
    if not given:
        return config
    if config[CONF_VARIANT] != esp32.VARIANT_ESP32C6:
        raise cv.Invalid("The C6 SPI pins are for an ESP32-C6 coprocessor", path=[given[0]])
    hd = config.get(CONF_TRANSPORT) == "spi_hd"
    needed = _c6_hd_pins(config) if hd else list(_C6_SPI_PINS)
    missing = [pin for pin in needed if not _c6_pin_given(config, pin)]
    if missing:
        raise cv.Invalid(f"{missing[0]} is required with the other C6 SPI pins", path=[missing[0]])
    if len({config[pin] for pin in needed}) != len(needed):
        raise cv.Invalid(f"The C6 SPI pins must be {len(needed)} different GPIOs", path=[given[0]])
    if not hd and config.get(CONF_SPI_MODE) == 0:
        raise cv.Invalid("The C6 firmware runs SPI full duplex in modes 1 to 3", path=[CONF_SPI_MODE])
    return config


def _validate_active_high(config: ConfigType) -> ConfigType:
    # Remove before 2027.5.0
    if (active_high := config.get(CONF_ACTIVE_HIGH)) is None:
        return config
    if not active_high:
        raise cv.Invalid(
            "esp_hosted always parks the reset line high with a low pulse, so "
            "'active_high: false' is not supported.",
            path=[CONF_ACTIVE_HIGH],
        )
    _LOGGER.warning(
        "'active_high' is deprecated and ignored, remove it from esp32_hosted. "
        "Removed in 2027.5.0"
    )
    return config


def _validate_sdio(config: ConfigType) -> ConfigType:
    if config[CONF_BUS_WIDTH] == 4:
        for pin in (CONF_D2_PIN, CONF_D3_PIN):
            if pin not in config:
                raise cv.Invalid(
                    f"{pin} is required when bus_width is 4",
                    path=[pin],
                )
    return config


# SPI variant-dependent defaults and limits
_SPI_VARIANT_DEFAULTS = {
    "ESP32": {"spi_mode": 2, "frequency": 10, "max_frequency": 10},
    "ESP32C6": {"spi_mode": 3, "frequency": 26, "max_frequency": 40},
}
_SPI_DEFAULT = {"spi_mode": 3, "frequency": 40, "max_frequency": 40}

SPI_SCHEMA = BASE_SCHEMA.extend(
    {
        cv.Required(CONF_CLK_PIN): pins.internal_gpio_output_pin_number,
        cv.Required(CONF_MOSI_PIN): pins.internal_gpio_output_pin_number,
        cv.Required(CONF_MISO_PIN): pins.internal_gpio_input_pin_number,
        cv.Required(CONF_CS_PIN): pins.internal_gpio_output_pin_number,
        cv.Required(CONF_HANDSHAKE_PIN): pins.internal_gpio_input_pin_number,
        cv.Required(CONF_DATA_READY_PIN): pins.internal_gpio_input_pin_number,
        cv.Optional(CONF_SPI_MODE): cv.int_range(min=0, max=3),
        cv.Optional(CONF_FREQUENCY): cv.All(cv.frequency, cv.Range(min=1e6, max=40e6)),
        cv.Optional(CONF_HANDSHAKE_ACTIVE_HIGH, default=True): cv.boolean,
        cv.Optional(CONF_DATA_READY_ACTIVE_HIGH, default=True): cv.boolean,
        **_C6_SPI_PIN_SCHEMA,
    }
)


def _validate_spi(config: ConfigType) -> ConfigType:
    variant = config[CONF_VARIANT]
    defaults = _SPI_VARIANT_DEFAULTS.get(variant, _SPI_DEFAULT)

    if CONF_SPI_MODE not in config:
        config[CONF_SPI_MODE] = defaults["spi_mode"]

    if CONF_FREQUENCY not in config:
        config[CONF_FREQUENCY] = float(defaults["frequency"] * 1e6)

    freq_mhz = int(config[CONF_FREQUENCY] // 1e6)
    if freq_mhz > defaults["max_frequency"]:
        raise cv.Invalid(
            f"SPI frequency {freq_mhz}MHz exceeds maximum {defaults['max_frequency']}MHz for {variant}",
            path=[CONF_FREQUENCY],
        )
    return config


def _validate_spi_runtime(config: ConfigType) -> ConfigType:
    spi_keys = [
        key for key in (*_SPI_RUNTIME_PINS, CONF_SPI_MODE, CONF_FREQUENCY, CONF_SPI_HD_LINES) if key in config
    ]
    if not config[CONF_SPI_RUNTIME]:
        if config[CONF_TRANSPORT] != "sdio" or spi_keys:
            raise cv.Invalid(
                f"'{CONF_TRANSPORT}: spi / spi_hd' and the SPI keys need '{CONF_SPI_RUNTIME}: true'",
                path=[spi_keys[0] if spi_keys else CONF_TRANSPORT],
            )
        return config
    if config[CONF_TRANSPORT] == "spi_hd":
        lines = _spi_hd_lines(config)
        for pin in (*_SPI_HD_RUNTIME_PINS, *(CONF_D2_PIN, CONF_D3_PIN)[: 2 if lines == 4 else 0]):
            if pin not in config:
                raise cv.Invalid(f"{pin} is required when transport is spi_hd with {lines} lines", path=[pin])
        if config[CONF_VARIANT] == esp32.VARIANT_ESP32C6:
            for pin in _c6_hd_pins(config):
                if not _c6_pin_given(config, pin):
                    raise cv.Invalid(f"{pin} is required when transport is spi_hd", path=[pin])
    elif config[CONF_TRANSPORT] == "spi":
        for pin in _SPI_RUNTIME_PINS:
            if pin not in config:
                raise cv.Invalid(f"{pin} is required when transport is spi", path=[pin])
        if config[CONF_VARIANT] == esp32.VARIANT_ESP32C6:
            for pin in _C6_SPI_PINS:
                if not _c6_pin_given(config, pin):
                    raise cv.Invalid(f"{pin} is required when transport is spi", path=[pin])
    return _validate_spi(config)


CONFIG_SCHEMA = cv.typed_schema(
    {
        "sdio": cv.All(
            SDIO_SCHEMA, _validate_sdio, _validate_spi_runtime, _validate_c6_spi_pins, _validate_active_high
        ),
        "spi": cv.All(SPI_SCHEMA, _validate_spi, _validate_c6_spi_pins, _validate_active_high),
    },
    default_type="sdio",
)


def PACKAGE_OPTION_SCHEMA(config: ConfigType) -> cv.Schema:
    return SDIO_SCHEMA if config[CONF_TYPE] == "sdio" else SPI_SCHEMA


ESP32C5_PARTITION_TABLE_URL = "https://github.com/esphome/esp-hosted-firmware/issues/34"


def _warn_esp32c5_update(config: ConfigType) -> None:
    """Warn that ESP32-C5 firmware has to match the partition table offset on the chip."""
    if config.get(CONF_VARIANT) != esp32.VARIANT_ESP32C5:
        return
    updates = fv.full_config.get().get("update", [])
    if not any(update.get(CONF_PLATFORM) == DOMAIN for update in updates):
        return
    _LOGGER.warning(
        "An ESP32-C5 coprocessor only starts firmware built for the partition table "
        "offset already on the chip: 0xc000 if it came with ESP-Hosted 2.x, 0x8000 if "
        "it was flashed with a stock 3.x build. An update built for the other offset "
        "leaves the coprocessor unable to start, and recovery needs a serial "
        "connection to it. See %s",
        ESP32C5_PARTITION_TABLE_URL,
    )


def _final_validate(config: ConfigType) -> None:
    if (idf_ver := esp32.idf_version()) < cv.Version(5, 5, 0):
        raise cv.Invalid(
            f"esp32_hosted requires ESP-IDF 5.5 or newer, got {idf_ver}. "
            "Remove the framework version from your configuration to use the "
            "recommended version, or pin a version at or above 5.5."
        )
    _warn_esp32c5_update(config)
    _get_data().variant = config.get(CONF_VARIANT)
    _get_data().sdio = config[CONF_TYPE] == "sdio"


FINAL_VALIDATE_SCHEMA = _final_validate


def _configure_sdio(config: ConfigType) -> None:
    esp32.add_idf_sdkconfig_option("CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO", True)
    esp32.add_idf_sdkconfig_option(
        f"CONFIG_ESP_HOSTED_SDIO_SLOT_{config[CONF_SLOT]}",
        True,
    )
    esp32.add_idf_sdkconfig_option(
        f"CONFIG_ESP_HOSTED_HOST_SDIO_BUS_WIDTH_{config[CONF_BUS_WIDTH]}",
        True,
    )
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_SDIO_PIN_CLK", config[CONF_CLK_PIN]
    )
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_SDIO_PIN_CMD", config[CONF_CMD_PIN]
    )
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_SDIO_PIN_D0", config[CONF_D0_PIN]
    )
    # D1 carries the card interrupt on a 1-bit bus too
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_SDIO_PIN_D1", config[CONF_D1_PIN]
    )
    if config[CONF_BUS_WIDTH] == 4:
        esp32.add_idf_sdkconfig_option(
            "CONFIG_ESP_HOSTED_HOST_SDIO_PIN_D2", config[CONF_D2_PIN]
        )
        esp32.add_idf_sdkconfig_option(
            "CONFIG_ESP_HOSTED_HOST_SDIO_PIN_D3", config[CONF_D3_PIN]
        )
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_SDIO_CLK_KHZ",
        int(config[CONF_SDIO_FREQUENCY] // 1000),
    )
    if _in_package_pass():
        esp32.add_sdmmc_auto_stop_fix()
        return
    add_define("USE_ESP32_HOSTED_RX_STAGING_WRAP")
    # sdio_rx_staging.cpp; the wrap sits in libsrc.a, so pull it in explicitly
    add_build_flag(f"-Wl,--wrap={_SDIO_RX_STAGING_TARGET}")
    add_build_flag(f"-Wl,--undefined=__wrap_{_SDIO_RX_STAGING_TARGET}")


def _sync_esp_hosted_override(spi_runtime: bool, library: bool) -> str:
    import io
    import shutil
    import zipfile

    from esphome.external_files import compute_local_file_path, download_content

    from . import esp_hosted_patch as patch

    dest = Path(CORE.build_path) / "components-src" / "espressif__esp_hosted"
    marker = dest / ".esphome_esp_hosted_patch"
    patches, files, stamp = patch.patch_set(spi_runtime, library)
    if marker.is_file() and marker.read_text() == stamp:
        return str(dest)
    archive = download_content(patch.ESP_HOSTED_URL, compute_local_file_path(DOMAIN, patch.ESP_HOSTED_URL))
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    with zipfile.ZipFile(io.BytesIO(archive)) as zf:
        zf.extractall(dest)
    for rel, old, new in patches:
        target = dest / rel
        text = target.read_text(encoding="utf-8") if target.is_file() else ""
        if text.count(old) != 1:
            raise cv.Invalid(
                f"esp32_hosted: the patch does not apply to {rel} in espressif/esp_hosted {patch.ESP_HOSTED_VERSION}"
            )
        target.write_text(text.replace(old, new, 1), encoding="utf-8")
    for rel, text in files.items():
        (dest / rel).write_text(text, encoding="utf-8")
    marker.write_text(stamp)
    return str(dest)


def _configure_spi(config: ConfigType) -> None:
    esp32.add_idf_sdkconfig_option("CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SPI", True)
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_SPI_MODE", config[CONF_SPI_MODE]
    )
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_SPI_CLK_MHZ", int(config[CONF_FREQUENCY] // 1e6)
    )
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_SPI_MOSI_GPIO", config[CONF_MOSI_PIN]
    )
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_SPI_MISO_GPIO", config[CONF_MISO_PIN]
    )
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_SPI_CLK_GPIO", config[CONF_CLK_PIN]
    )
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_SPI_CS_GPIO", config[CONF_CS_PIN]
    )
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_HANDSHAKE_GPIO", config[CONF_HANDSHAKE_PIN]
    )
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_DATA_READY_GPIO", config[CONF_DATA_READY_PIN]
    )
    # Handshake and data_ready polarity
    if config[CONF_HANDSHAKE_ACTIVE_HIGH]:
        esp32.add_idf_sdkconfig_option(
            "CONFIG_ESP_HOSTED_SPI_HANDSHAKE_ACTIVE_HIGH", True
        )
    else:
        esp32.add_idf_sdkconfig_option(
            "CONFIG_ESP_HOSTED_SPI_HANDSHAKE_ACTIVE_LOW", True
        )
    if config[CONF_DATA_READY_ACTIVE_HIGH]:
        esp32.add_idf_sdkconfig_option(
            "CONFIG_ESP_HOSTED_SPI_DATAREADY_ACTIVE_HIGH", True
        )
    else:
        esp32.add_idf_sdkconfig_option(
            "CONFIG_ESP_HOSTED_SPI_DATAREADY_ACTIVE_LOW", True
        )


def _transport_setters(var: cg.MockObj, config: ConfigType) -> None:
    cg.add(var.set_coprocessor_flash(config[CONF_COPROCESSOR_FLASH]))
    cg.add(var.set_reset_pin(config[CONF_RESET_PIN]))
    cg.add(var.set_clk_pin(config[CONF_CLK_PIN]))
    runtime = config[CONF_TYPE] == "sdio" and config[CONF_SPI_RUNTIME]
    hd = runtime and config[CONF_TRANSPORT] == "spi_hd"
    for pin in (*_C6_SPI_PINS, *_C6_HD_DATA_PINS):
        if _c6_pin_given(config, pin) or (runtime and config[CONF_VARIANT] == esp32.VARIANT_ESP32C6):
            cg.add(getattr(var, f"set_{pin}")(config.get(pin, _C6_PIN_UNSET)))
    if config[CONF_TYPE] == "sdio":
        cg.add(var.set_cmd_pin(config[CONF_CMD_PIN]))
        cg.add(var.set_d0_pin(config[CONF_D0_PIN]))
        cg.add(var.set_d1_pin(config[CONF_D1_PIN]))
        if config[CONF_BUS_WIDTH] == 4 or (hd and _spi_hd_lines(config) == 4):
            cg.add(var.set_d2_pin(config[CONF_D2_PIN]))
            cg.add(var.set_d3_pin(config[CONF_D3_PIN]))
        cg.add(var.set_bus_width(config[CONF_BUS_WIDTH]))
        cg.add(var.set_slot(config[CONF_SLOT]))
        cg.add(var.set_sdio_frequency(config[CONF_SDIO_FREQUENCY]))
        if config[CONF_SPI_RUNTIME]:
            cg.add(var.set_transport(config[CONF_TRANSPORT]))
            cg.add(var.set_spi_hd_lines(_spi_hd_lines(config)))
            for pin in _SPI_RUNTIME_PINS:
                cg.add(getattr(var, f"set_{pin}")(config.get(pin, -1)))
            cg.add(var.set_spi_mode(config[CONF_SPI_MODE]))
            cg.add(var.set_frequency(config[CONF_FREQUENCY]))
        return
    cg.add(var.set_transport(Transport.SPI))
    cg.add(var.set_mosi_pin(config[CONF_MOSI_PIN]))
    cg.add(var.set_miso_pin(config[CONF_MISO_PIN]))
    cg.add(var.set_cs_pin(config[CONF_CS_PIN]))
    cg.add(var.set_handshake_pin(config[CONF_HANDSHAKE_PIN]))
    cg.add(var.set_data_ready_pin(config[CONF_DATA_READY_PIN]))
    cg.add(var.set_spi_mode(config[CONF_SPI_MODE]))
    cg.add(var.set_frequency(config[CONF_FREQUENCY]))


@coroutine_with_priority(CoroPriority.FINAL)
async def _add_log_command() -> None:
    if "json" not in CORE.loaded_integrations:
        return
    cg.add_define("USE_ESP32_HOSTED_LOG_COMMAND")
    cg.add(esp32_hosted_ns.register_log_command())


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    _transport_setters(var, config)
    add_define("USE_ESP32_HOSTED")
    CORE.add_job(_add_log_command)
    esp32.add_idf_sdkconfig_option("CONFIG_ESP_HOSTED_AUTO_CALL_INIT_BEFORE_APP_MAIN", False)
    # The board choice defaults to an Espressif dev board, which locks every
    # pin's Kconfig range to that board and silently drops other values
    esp32.add_idf_sdkconfig_option("CONFIG_ESP_HOSTED_P4_DEV_BOARD_NONE", True)
    esp32.add_idf_sdkconfig_option(
        "CONFIG_ESP_HOSTED_HOST_RESET_GPIO", config[CONF_RESET_PIN]
    )
    # Co-processor variant. Wi-Fi Remote owns the choice and esp_hosted only
    # offers the matching CP target, so both must name the same chip
    esp32.add_idf_sdkconfig_option(
        f"CONFIG_SLAVE_IDF_TARGET_{config[CONF_VARIANT]}",  # NOLINT
        True,
    )
    esp32.add_idf_sdkconfig_option(
        f"CONFIG_ESP_HOSTED_CP_TARGET_{config[CONF_VARIANT]}",
        True,
    )
    if config[CONF_TYPE] == "sdio":
        _configure_sdio(config)
    else:
        _configure_spi(config)
    if esp32.get_esp32_variant() == esp32.VARIANT_ESP32P4:
        esp32.add_idf_sdkconfig_option("CONFIG_ESP_HOSTED_HOST_FEAT_PEER_DATA", True)
        esp32.add_idf_sdkconfig_option(
            "CONFIG_ESP_HOSTED_HOST_FEAT_PEER_DATA_MAX_CUSTOM_MSG_HANDLERS",
            _MAX_CUSTOM_MSG_HANDLERS,
        )
    if config[CONF_USE_PSRAM]:
        esp32.add_idf_sdkconfig_option("CONFIG_EH_HOST_PORT_DMA_PREFER_SPIRAM", True)
        # use_psram covers the transport buffers only. The task stacks stay internal: the
        # SDIO workers are the Wi-Fi hot path, and PSRAM stacks corrupted the heap on
        # 3.0.10 (esp-hosted-mcu#254).
        esp32.add_idf_sdkconfig_option("CONFIG_ESP_HOSTED_DFLT_TASK_FROM_SPIRAM", False)

    # ESP-NOW-over-hosted shim: only the radio-less ESP32-P4 host needs it (see
    # the note by _MAX_CUSTOM_MSG_HANDLERS). Enabled for every P4 host, not
    # gated on the `espnow` component being present: the shim is tiny and the
    # esp_now_* symbols/CustomRpc calls it defines require the peer-data Kconfig
    # options (set above) to link whenever esp_now_hosted.cpp compiles (which is
    # on any P4 host), so coupling the two keeps the build consistent. When
    # `espnow` is absent the symbols are simply unused and never register a
    # callback at runtime.
    if esp32.get_esp32_variant() == esp32.VARIANT_ESP32P4:
        add_define("USE_ESP_NOW_HOSTED")
        # esp_now_hosted.cpp includes esp_now.h, which esp_wifi provides
        esp32.include_builtin_idf_component("esp_wifi")

    # Library versions; this component set requires ESP-IDF 5.5 or newer,
    # which is enforced at validation time.
    idf_ver = esp32.idf_version()
    os.environ["ESP_IDF_VERSION"] = f"{idf_ver.major}.{idf_ver.minor}"
    esp32.add_idf_component(name="espressif/esp_wifi_remote", ref="1.6.5")
    esp32.add_idf_component(name="espressif/wifi_remote_over_eppp", ref="0.3.3")
    esp32.add_idf_component(name="espressif/eppp_link", ref="1.1.6")
    spi_runtime = config[CONF_TYPE] == "sdio" and config[CONF_SPI_RUNTIME]
    library = _in_package_pass()
    if spi_runtime:
        add_define("USE_ESP32_HOSTED_SPI_RUNTIME")
    if spi_runtime or library:
        esp32.add_idf_component(
            name="espressif/esp_hosted", override_path=_sync_esp_hosted_override(spi_runtime, library)
        )
    else:
        esp32.add_idf_component(name="espressif/esp_hosted", ref="3.1.0")
    esp32.add_extra_script(
        "post",
        "esp32_hosted.py",
        Path(__file__).parent / "esp32_hosted.py.script",
    )
