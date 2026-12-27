from __future__ import annotations

import hashlib
from pathlib import Path
import re
import shutil
from typing import NamedTuple

from esphome.components.esp32 import (
    add_idf_component,
    get_esp32_variant,
    idf_version,
)
import esphome.config_validation as cv
from esphome.core import CORE

_HERE = Path(__file__).parent
_STORE_DIR = _HERE.parent / "bt_host" / "idf"

_MARKER = ".esphome_bt_override"
_KEY_REQUESTED = "esp32_ble_bt_override"

_STORE_SOURCE = "esphome_nvs_store.c"
_STORE_HEADERS = ("esphome_nvs_store.h", "esphome_nvs_redirect.h")
_REDIRECT_INCLUDE = '#include "osi/esphome_nvs_redirect.h"\n'
_NVS_INCLUDES = ('#include "nvs.h"\n', '#include "nvs_flash.h"\n')
_STORE_PATCHED = (
    "common/osi/config.c",
    "host/bluedroid/bta/gatt/bta_gattc_co.c",
)
_STORE_CMAKE = "common/CMakeLists.txt"
_STORE_ANCHOR = '"${CMAKE_CURRENT_LIST_DIR}/osi/config.c"'

_FIX_DIR = "esphome_fixes"
_BLUEDROID_DIR = "host/bluedroid"
_BYTES_HEADER = "bluedroid_bytes.h"
_HEADERS_DEFINE = "USE_ESP32_BLE_BLUEDROID_HEADERS"


class Fix(NamedTuple):
    symbols: tuple[str, ...]
    source: str
    headers: tuple[str, ...]
    defines: tuple[str, ...]


FIXES: dict[str, Fix] = {
    "hex": Fix(
        ("btc_config_get_bin", "string_to_bdaddr"),
        "bluedroid_hex_wraps.cpp",
        ("bluedroid_hex.h", _BYTES_HEADER),
        ("USE_ESP_IDF", "USE_ESP32_BLE_BLUEDROID_HEX_WRAPS", _HEADERS_DEFINE),
    ),
    "bond_keys": Fix(
        ("smp_check_auth_req", "btm_sec_clear_ble_keys"),
        "bluedroid_bond_keys.c",
        (),
        (_HEADERS_DEFINE,),
    ),
    "gattc_queue": Fix(
        (
            "bta_gattc_cfg_mtu",
            "bta_gattc_execute",
            "GATTC_ConfigureMTU",
            "GATTC_ExecuteWrite",
        ),
        "bluedroid_gattc_queue.c",
        (),
        (_HEADERS_DEFINE,),
    ),
    "gattc_order": Fix(
        ("gatt_client_handle_server_rsp",),
        "bluedroid_gattc_order.cpp",
        ("bluedroid_gattc_order.h", _BYTES_HEADER),
        ("USE_ESP32_BLE_GATTC_HANDLE_ORDER",),
    ),
    "conn_fail": Fix(
        ("btm_ble_conn_complete",),
        "bluedroid_conn_fail_handle.cpp",
        ("bluedroid_conn_fail_handle.h", _BYTES_HEADER),
        ("USE_ESP32_BLE_BLUEDROID_CONN_FAIL_HANDLE",),
    ),
}


def fixes_in_bt() -> bool:
    return (
        not CORE.using_arduino
        and "esp32_ble" in CORE.config
        and "package_manager" in CORE.config
    )


def _wanted_fixes() -> list[str]:
    if not fixes_in_bt():
        return []
    from esphome.components.esp32_ble import bluedroid_fixes

    return bluedroid_fixes()


def _store_wanted() -> bool:
    persistence = (CORE.config.get("bt_host") or {}).get("persistence")
    return persistence is not None and persistence.get("backend", "storage") == "storage"


def needed() -> bool:
    return bool(_wanted_fixes()) or _store_wanted()


def request() -> None:
    if CORE.data.get(_KEY_REQUESTED):
        return
    CORE.data[_KEY_REQUESTED] = True
    add_idf_component(name="bt", override_path=_sync())


def _definition_re(symbol: str) -> re.Pattern[str]:
    return re.compile(
        rf"^(?:[A-Za-z_][^;{{}}()\n]*[ \t*])?{re.escape(symbol)}[ \t]*\([^;{{}}]*\)\s*\{{",
        re.MULTILINE,
    )


def _defining_file(root: Path, symbol: str, idf_ver: str) -> Path:
    pattern = _definition_re(symbol)
    found = [
        path
        for path in sorted((root / _BLUEDROID_DIR).rglob("*.c"))
        if pattern.search(path.read_text(errors="replace"))
    ]
    if len(found) != 1:
        raise cv.Invalid(
            f"esp32_ble: {symbol} is defined in {len(found)} Bluedroid sources of IDF {idf_ver}, expected one"
        )
    return found[0]


def _apply_store(dest: Path, idf_ver: str) -> None:
    for rel in _STORE_PATCHED:
        target = dest / rel
        text = target.read_text() if target.is_file() else ""
        positions = [text.find(line) for line in _NVS_INCLUDES]
        if any(text.count(line) != 1 for line in _NVS_INCLUDES):
            raise cv.Invalid(
                f"bt_host persistence: unexpected NVS includes in {rel} of IDF {idf_ver}"
            )
        last = max(positions)
        line = _NVS_INCLUDES[positions.index(last)]
        cut = last + len(line)
        target.write_text(text[:cut] + _REDIRECT_INCLUDE + text[cut:])

    cmake = dest / _STORE_CMAKE
    text = cmake.read_text()
    if text.count(_STORE_ANCHOR) != 1:
        raise cv.Invalid(
            f"bt_host persistence: unexpected source list in {_STORE_CMAKE} of IDF {idf_ver}"
        )
    text = text.replace(
        _STORE_ANCHOR,
        f'{_STORE_ANCHOR}\n    "${{CMAKE_CURRENT_LIST_DIR}}/osi/{_STORE_SOURCE}"',
        1,
    )
    cmake.write_text(text)

    shutil.copyfile(_STORE_DIR / _STORE_SOURCE, dest / "common" / "osi" / _STORE_SOURCE)
    for name in _STORE_HEADERS:
        shutil.copyfile(
            _STORE_DIR / name, dest / "common" / "osi" / "include" / "osi" / name
        )


def _apply_fixes(dest: Path, names: list[str], idf_ver: str) -> None:
    fix_dir = dest / _FIX_DIR
    fix_dir.mkdir()
    renamed: dict[Path, list[str]] = {}
    symbols: list[str] = []
    for name in names:
        fix = FIXES[name]
        for file in (fix.source, *fix.headers):
            shutil.copyfile(_HERE / file, fix_dir / file)
        for symbol in fix.symbols:
            renamed.setdefault(_defining_file(dest, symbol, idf_ver), []).append(symbol)
            symbols.append(symbol)
    for path, names_in_file in renamed.items():
        head = "".join(
            f"#undef {symbol}\n#define {symbol} __real_{symbol}\n" for symbol in names_in_file
        )
        path.write_text(head + path.read_text(errors="replace"))

    sources = [f'"${{CMAKE_CURRENT_LIST_DIR}}/{_FIX_DIR}/{FIXES[name].source}"' for name in names]
    lines = [
        "",
        "if(CONFIG_BT_ENABLED)",
        f"    target_sources(${{COMPONENT_LIB}} PRIVATE {' '.join(sources)})",
        "    target_compile_definitions(${COMPONENT_LIB} PRIVATE "
        + " ".join(f'"{symbol}=__wrap_{symbol}"' for symbol in symbols)
        + ")",
    ]
    for name, source in zip(names, sources):
        lines.append(
            f"    set_source_files_properties({source} PROPERTIES COMPILE_DEFINITIONS "
            f'"{";".join(FIXES[name].defines)}")'
        )
    lines.append("endif()")
    cmake = dest / "CMakeLists.txt"
    cmake.write_text(cmake.read_text() + "\n".join(lines) + "\n")


def _sync() -> str:
    from esphome.espidf.framework import _get_framework_path, check_esp_idf_install

    fixes = _wanted_fixes()
    store = _store_wanted()
    idf_ver = str(idf_version())
    digest = hashlib.sha256(Path(__file__).read_bytes())
    digest.update(f"{fixes}:{store}".encode())
    for name in fixes:
        for file in (FIXES[name].source, *FIXES[name].headers):
            digest.update((_HERE / file).read_bytes())
    if store:
        for name in (_STORE_SOURCE, *_STORE_HEADERS):
            digest.update((_STORE_DIR / name).read_bytes())
    stamp = f"v2:{idf_ver}:{digest.hexdigest()}"
    dest = Path(CORE.build_path) / "components-src" / "bt"
    marker = dest / _MARKER
    if marker.is_file() and marker.read_text() == stamp:
        return str(dest)

    src = _get_framework_path(idf_ver) / "components" / "bt"
    if not src.is_dir():
        check_esp_idf_install(idf_ver, targets=[get_esp32_variant()])
    if not src.is_dir():
        raise cv.Invalid(
            f"esp32_ble: cannot locate the ESP-IDF bt component (looked in {src})"
        )
    if dest.exists():
        shutil.rmtree(dest)
    shutil.copytree(src, dest, ignore=shutil.ignore_patterns("test_apps", ".git"))
    if store:
        _apply_store(dest, idf_ver)
    if fixes:
        _apply_fixes(dest, fixes, idf_ver)
    marker.write_text(stamp)
    return str(dest)
