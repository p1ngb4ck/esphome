from __future__ import annotations

import logging
from typing import Any

import voluptuous as vol

from esphome.core import CORE, ID, Lambda, TimePeriod

ENTITY_KEYS = {
    "internal", "disabled_by_default", "icon", "entity_category", "device_class", "state_class", "unit_of_measurement",
    "force_update", "expire_after", "web_server", "device_id", "mqtt_id",
}
SKIP_KEYS = {"id", "platform", "setup_priority"} | ENTITY_KEYS
MAX_GPIO = 64


def _extract(validator: Any) -> list[str] | None:
    from esphome.schema_extractors import SCHEMA_EXTRACT

    candidates = [validator]
    if isinstance(validator, vol.All):
        candidates += list(validator.validators)
    for candidate in candidates:
        if not callable(candidate) or isinstance(candidate, vol.Schema):
            continue
        try:
            found = candidate(SCHEMA_EXTRACT)
        except Exception:
            continue
        if isinstance(found, dict) and found:
            return [str(key) for key in found]
        if isinstance(found, (list, tuple)) and found and all(isinstance(v, (str, int, float)) for v in found):
            return [str(v) for v in found]
    return None


def _range(validator: Any) -> list[str] | None:
    if not isinstance(validator, vol.All):
        return None
    for candidate in validator.validators:
        if isinstance(candidate, vol.Range) and (candidate.min is not None or candidate.max is not None):
            return [f"{'' if candidate.min is None else candidate.min}..{'' if candidate.max is None else candidate.max}"]
    return None


def _expander_pin(value: dict) -> bool:
    from esphome.pins import PIN_SCHEMA_REGISTRY

    return any(key in value for key in PIN_SCHEMA_REGISTRY if key != CORE.target_platform)


def _pin_numbers(node: Any, skip: set[int], found: set[int]) -> None:
    if id(node) in skip:
        return
    if isinstance(node, dict):
        if ("number" in node and isinstance(node.get("number"), int) and "mode" in node
                and not _expander_pin(node)):
            found.add(node["number"])
        for value in node.values():
            _pin_numbers(value, skip, found)
    elif isinstance(node, list):
        for value in node:
            _pin_numbers(value, skip, found)


def free_pins(package_confs: list[Any]) -> list[str]:
    from esphome import pins

    used: set[int] = set()
    _pin_numbers(CORE.config, {id(conf) for conf in package_confs}, used)
    logger = logging.getLogger("esphome")
    level = logger.level
    logger.setLevel(logging.ERROR)
    valid = []
    try:
        for number in range(MAX_GPIO):
            if number in used:
                continue
            try:
                pins.internal_gpio_output_pin_schema(number)
            except Exception:
                continue
            valid.append(f"GPIO{number}")
    finally:
        logger.setLevel(level)
    return valid


def _pin_choices(validator: Any, pin_list: list[str]) -> list[str]:
    logger = logging.getLogger("esphome")
    level = logger.level
    logger.setLevel(logging.ERROR)
    valid = []
    try:
        for name in pin_list:
            try:
                validator(name)
            except Exception:
                continue
            valid.append(name)
    finally:
        logger.setLevel(level)
    return valid or pin_list


def _clean(text: str) -> str:
    return text.replace("\t", " ").replace("\n", " ").replace("\r", " ")


def _enum_map(validator: Any) -> dict[str, str] | None:
    from esphome.schema_extractors import SCHEMA_EXTRACT

    candidates = [validator]
    if isinstance(validator, vol.All):
        candidates += list(validator.validators)
    for candidate in candidates:
        if not callable(candidate) or isinstance(candidate, vol.Schema):
            continue
        try:
            found = candidate(SCHEMA_EXTRACT)
        except Exception:
            continue
        if isinstance(found, dict) and found:
            return {str(key): str(value) for key, value in found.items()}
    return None


def _sensitive(validator: Any, value: Any = None) -> bool:
    from esphome.config_validation import SensitiveValidator
    from esphome.yaml_util import Sensitive

    if isinstance(value, Sensitive):
        return True
    candidates = [validator]
    if isinstance(validator, vol.All):
        candidates += list(validator.validators)
    return any(isinstance(candidate, SensitiveValidator) for candidate in candidates)


def _is_lvgl(value: ID) -> bool:
    from esphome.components.audio_devices import AudioDevices
    from esphome.components.bt_offload import BTOffload
    from esphome.components.lvgl.hid_input import KeyBindings
    from esphome.components.lvgl.lvcode import LvglComponent
    from esphome.components.usb_storage import USBStorageClient
    from esphome.components.usb_uart import USBUartClient

    return value.type is not None and hasattr(value.type, "inherits_from") and any(
        value.type.inherits_from(kind)
        for kind in (LvglComponent, AudioDevices, BTOffload, KeyBindings, USBStorageClient, USBUartClient)
    )


def _usb_driver(conf: dict) -> bool:
    import esphome.codegen as cg

    declared = conf.get("id")
    client = cg.esphome_ns.namespace("usb_host").class_("USBClient")
    return (isinstance(declared, ID) and declared.type is not None and hasattr(declared.type, "inherits_from")
            and declared.type.inherits_from(client))


def _usb_host(conf: dict) -> bool:
    import esphome.codegen as cg

    declared = conf.get("id")
    host = cg.esphome_ns.namespace("usb_host").class_("USBHost")
    return (isinstance(declared, ID) and declared.type is not None and hasattr(declared.type, "inherits_from")
            and declared.type.inherits_from(host))


def _mode_switch_text(entries: list[dict]) -> str:
    from esphome.components.usb_host import HID2HCI_METHODS

    texts = []
    for entry in entries:
        head = f"{entry['vid']:04X}:{entry['pid']:04X}"
        if "bulk_messages" in entry:
            messages = "/".join(bytes(message).hex().upper() for message in entry["bulk_messages"])
            texts.append(f"{head}:b:{1 if entry.get('need_response') else 0}:{messages}")
            continue
        if "hid2hci" in entry:
            request_type, request, value, index, data = HID2HCI_METHODS[entry["hid2hci"]]
        else:
            control = entry["control"]
            request_type, request = control["request_type"], control["request"]
            value, index, data = control["value"], control["index"], control["data"]
        texts.append(f"{head}:c:{request_type:02X}:{request:02X}:{value:04X}:{index:04X}:{bytes(data).hex().upper()}")
    return ",".join(texts)


def _single_ids() -> set[str]:
    return {declared.id for declared, path in CORE.config.declare_ids if not any(isinstance(part, int) for part in path)}


def _one_of_its_kind(value: ID, singles: frozenset[str] | set[str]) -> bool:
    if value.id not in singles:
        return False
    kind = value.type
    if kind is None or not hasattr(kind, "inherits_from"):
        return True
    same = 0
    for declared, _path in CORE.config.declare_ids:
        if declared.type is not None and hasattr(declared.type, "inherits_from") and declared.type.inherits_from(kind):
            same += 1
            if same > 1:
                return False
    return True


def _typed(schema: Any, conf: dict) -> tuple[Any, list[str], str] | None:
    if not isinstance(schema, vol.All):
        return None
    for validator in schema.validators:
        names = getattr(getattr(validator, "__code__", None), "co_freevars", ())
        cells: dict[str, Any] = {}
        for name, cell in zip(names, getattr(validator, "__closure__", None) or ()):
            try:
                cells[name] = cell.cell_contents
            except ValueError:
                continue
        field = cells.get("key") if "schemas" in cells and isinstance(cells.get("key"), str) else "type"
        kind = conf.get(field)
        if not isinstance(kind, str):
            continue
        for content in cells.values():
            if (isinstance(content, dict) and kind in content and all(isinstance(key, str) for key in content)
                    and isinstance(content[kind], (vol.Schema, vol.All))):
                return content[kind], [str(key) for key in content], field
    return None


def _pin_number(validator: Any) -> bool:
    from esphome import pins

    return validator in (pins.internal_gpio_output_pin_number, pins.internal_gpio_input_pin_number,
                         pins.internal_gpio_pin_number)


def _any_pin(validator: Any) -> bool:
    from esphome import pins

    return validator in (pins.gpio_output_pin_schema, pins.gpio_input_pin_schema)


def _pin_schema(validator: Any) -> bool:
    from esphome import pins

    return validator in (pins.gpio_output_pin_schema, pins.internal_gpio_output_pin_schema,
                         pins.gpio_input_pin_schema, pins.internal_gpio_input_pin_schema)


def _walk(schema: Any, conf: dict, prefix: str, var: str | None, pin_list: list[str], options: list[dict],
          outer: str | None = None, parent: str | None = None, singles: frozenset[str] | set[str] = frozenset()) -> None:
    typed = _typed(schema, conf)
    if typed is not None:
        schema, choices, field = typed
        declared = conf.get("id")
        options.append({"path": f"{prefix}{field}", "kind": "enum", "value": str(conf[field]), "allowed": choices,
                        "var": declared.id if isinstance(declared, ID) else var, "key": field, "enum": None,
                        "outer": outer, "parent": parent, "typed": True})
    if isinstance(schema, vol.All):
        schema = next((item for item in schema.validators if isinstance(item, vol.Schema)), None)
    if not isinstance(schema, vol.Schema) or not isinstance(schema.schema, dict):
        return
    if isinstance(conf.get("id"), ID):
        var = conf["id"].id
    output_var = conf["output_id"].id if isinstance(conf.get("output_id"), ID) else None
    first = len(options)
    keys = {str(getattr(key, "schema", key)) for key in schema.schema}
    if var is not None and "blacklist" in keys and "vid" not in keys and _usb_driver(conf):
        options.append({"path": f"{prefix}whitelist", "kind": "usb_list", "value": "-", "allowed": [], "var": var,
                        "key": "whitelist", "enum": None, "outer": outer, "parent": parent, "usb_list": True})
    for key, validator in schema.schema.items():
        name = str(getattr(key, "schema", key))
        if name in SKIP_KEYS:
            continue
        path = f"{prefix}{name}"
        if name in ("vid", "pid") and var is not None and _usb_driver(conf):
            if name == "vid":
                vid, pid = conf.get("vid") or 0, conf.get("pid") or 0
                options.append({"path": f"{prefix}whitelist", "kind": "usb_list",
                                "value": f"{vid:04X}:{pid:04X}:0" if vid or pid else "-", "allowed": [], "var": var,
                                "key": "whitelist", "enum": None, "outer": outer, "parent": parent, "usb_list": True})
            continue
        if name == "device_quirks" and var is not None and _usb_driver(conf):
            text = ",".join(f"{q['vid']:04X}:{q['pid']:04X}:{q['volume_encoding']}" for q in conf.get(name) or [])
            options.append({"path": path, "kind": "string", "value": text or "-", "allowed": [], "var": var,
                            "key": name, "enum": None, "outer": outer, "parent": parent, "usb_quirks": True})
            continue
        if name == "mode_switch" and var is not None and _usb_host(conf):
            options.append({"path": path, "kind": "usb_modeswitch", "value": _mode_switch_text(conf.get(name) or []) or "-",
                            "allowed": [], "var": var, "key": name, "enum": None, "outer": outer, "parent": parent})
            continue
        if name not in conf:
            if name == "blacklist" and var is not None and _usb_driver(conf):
                options.append({"path": path, "kind": "usb_list", "value": "-", "allowed": [], "var": var, "key": name,
                                "enum": None, "outer": outer, "parent": parent, "usb_list": True})
            elif _sensitive(validator):
                options.append({"path": path, "kind": "secret", "value": "", "allowed": [], "var": var, "key": name,
                                "enum": None, "outer": outer, "parent": parent})
            elif var is not None and (_pin_schema(validator) or _pin_number(validator)):
                options.append({"path": path, "kind": "pin", "value": "-", "allowed": _pin_choices(validator, pin_list),
                                "var": var, "key": name, "outer": outer, "parent": parent, "enum": None,
                                "any_pin": _any_pin(validator)})
            continue
        value = conf[name]
        if isinstance(value, ID):
            if not value.is_declaration and not _is_lvgl(value) and not _one_of_its_kind(value, singles):
                options.append({"path": path, "kind": "ref", "value": value.id, "allowed": [], "var": var, "key": name,
                                "outer": outer, "parent": parent, "enum": None})
            continue
        if isinstance(value, Lambda):
            continue
        if isinstance(value, list):
            if name == "blacklist" and _usb_driver(conf) and all(isinstance(item, dict) and "vid" in item and "pid" in item
                                                                 for item in value):
                text = ",".join(
                    f"{item['vid']:04X}:{item['pid']:04X}:{interface}"
                    for item in value
                    for interface in ([n + 1 for n in item["interfaces"]] if item.get("interfaces") else [0])
                )
                options.append({"path": path, "kind": "usb_list", "value": text or "-", "allowed": [], "var": var,
                                "key": name, "enum": None, "outer": outer, "parent": parent, "usb_list": True})
            elif all(isinstance(item, str) and "," not in item for item in value):
                secret = _sensitive(validator) or any(_sensitive(None, item) for item in value)
                options.append({"path": path, "kind": "secret" if secret else "string",
                                "value": "" if secret else ",".join(value), "allowed": [], "var": var, "key": name,
                                "enum": None, "outer": outer, "parent": parent, "unset": not value})
            continue
        if isinstance(value, dict):
            if isinstance(value.get("number"), int) and "mode" in value:
                if _expander_pin(value):
                    if "io_expander" in value:
                        options.append({"path": path, "kind": "pin", "value": f"{value['io_expander']}:{value['number']}",
                                        "allowed": [], "var": None, "key": name, "enum": None})
                    continue
                pin = value["id"].id if isinstance(value.get("id"), ID) else None
                options.append({"path": path, "kind": "pin", "value": f"GPIO{value['number']}",
                                "allowed": _pin_choices(validator, pin_list), "var": pin, "key": "pin",
                                "output_var": output_var, "shared": bool(value.get("allow_other_uses")),
                                "any_pin": _any_pin(validator)})
                if pin is not None and isinstance(value.get("inverted"), bool):
                    options.append({"path": f"{path}.inverted", "kind": "bool",
                                    "value": "true" if value["inverted"] else "false", "allowed": ["true", "false"],
                                    "var": pin, "key": "inverted", "enum": None, "pin_inverted": True})
            else:
                inner = value["id"].id if isinstance(value.get("id"), ID) else None
                if inner is not None and var is not None:
                    options.append({"path": f"{path}.enabled", "kind": "bool", "value": "true",
                                    "allowed": ["true", "false"], "var": inner, "key": "enabled", "outer": var,
                                    "parent": name, "enum": None})
                _walk(validator, value, f"{path}.", var, pin_list, options, var, name, singles)
            continue
        enum = None
        if isinstance(value, int) and not isinstance(value, bool) and _pin_number(validator):
            options.append({"path": path, "kind": "pin", "value": f"GPIO{value}",
                            "allowed": _pin_choices(validator, pin_list), "var": var, "key": name, "outer": outer,
                            "parent": parent, "enum": None})
            continue
        if getattr(validator, "package_option_kind", None) == "string":
            kind, allowed = "string", []
        elif isinstance(value, bool):
            kind, allowed = "bool", ["true", "false"]
        elif isinstance(value, TimePeriod):
            kind, allowed = "time", []
            value = f"{value.total_milliseconds}ms"
        elif isinstance(value, int):
            kind, allowed = "int", _range(validator) or []
        elif isinstance(value, float):
            kind, allowed = "float", _range(validator) or []
        else:
            choices = _extract(validator)
            enum = _enum_map(validator)
            kind, allowed = ("enum", choices) if choices else ("string", [])
        if name == "address" and kind == "int":
            value = f"0x{value:02X}"
        if _sensitive(validator, conf[name]):
            kind, allowed, enum, value = "secret", [], None, ""
        options.append({"path": path, "kind": kind, "value": str(value), "allowed": allowed, "var": var, "key": name,
                        "enum": enum, "outer": outer, "parent": parent,
                        "i2c_address": name == "address" and kind == "int" and "i2c_id" in keys})
    if output_var is not None:
        for option in options[first:]:
            if option.get("var") == var:
                option["output_var"] = output_var


def option_line(option: dict) -> str:
    return "\t".join((option["path"], option["kind"], _clean(option["value"]), _clean(",".join(option["allowed"])),
                      ("2" if option.get("basic") else "1") if option.get("editable") else "0"))


def package_options(jobs: list[tuple[str, Any, Any]]) -> list[dict]:
    confs = [conf for _name, _component, conf in jobs if isinstance(conf, dict)]
    pin_list = free_pins(confs)
    singles = _single_ids()
    options: list[dict] = []
    counts: dict[str, int] = {}
    for name, component, conf in jobs:
        option_schema = getattr(component.module, "PACKAGE_OPTION_SCHEMA", None)
        live = getattr(component.module, "PACKAGE_LIVE_OPTIONS", None)
        live = live(conf) if live is not None and isinstance(conf, dict) else ()
        first = len(options)
        if isinstance(conf, list) and option_schema is not None:
            for entry in conf:
                if not isinstance(entry, dict):
                    continue
                index = counts.get(name, 0)
                counts[name] = index + 1
                _walk(option_schema(entry), entry, f"{name}.{index}.", None, pin_list, options, singles=singles)
        elif isinstance(conf, dict):
            index = counts.get(name, 0)
            counts[name] = index + 1
            schema = component.config_schema
            if option_schema is not None and not isinstance(schema, (vol.Schema, vol.All)):
                schema = option_schema(conf)
            _walk(schema, conf, f"{name}.{index}.", None, pin_list, options, singles=singles)
        for option in options[first:]:
            if option["key"] in live:
                option["live"] = True
    return options
