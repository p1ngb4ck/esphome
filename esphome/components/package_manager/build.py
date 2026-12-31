from __future__ import annotations

from collections.abc import MutableMapping
import contextvars
import copy
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
from typing import Any

from esphome.const import CONF_AFTER, CONF_ANY, CONF_COMPONENTS, CONF_DEFAULT, CONF_FILE, CONF_ICON, CONF_PLATFORM
from esphome.config_helpers import defined_in as _config_defined_in, range_document as _config_range_document
from esphome.core import CORE, ID, EsphomeError, Lambda
from esphome.cpp_generator import MockObjClass
from esphome.cpp_types import EntityBase
from esphome.cpp_helpers import merge_slot_counts, pass_slot_counts

GLUE_DIR = "component_libs"
PASS_ENV = "ESPHOME_PACKAGE_PASS"
CORE_ENV = "ESPHOME_PACKAGE_CORE"
TOOLCHAIN_ENV = "ESPHOME_PACKAGE_TOOLCHAIN"
CONF_DEPENDS = "depends"
CONF_FEATURES = "features"
CONF_REQUIRES = "requires"
CONF_TITLE = "title"
CONF_SECTION = "section"
CONF_SETTINGS_SLOT = "settings_slot"
CONF_ON_DEMAND = "on_demand"
CONF_KEEP_IN_SAFE_MODE = "keep_in_safe_mode"
CONF_COREPACKAGE = "corepackage"
CONF_BASIC_OPTIONS = "basic_options"
SECTIONS = ("Apps", "Emulators", "Sensors", "Drivers", "Services", "Libraries", "Developer")
CONF_START = "start"
STARTS = ("driver", "api", "service", "ui")
CONF_CATEGORY = "category"
CONF_ICON_COLOR = "icon_color"
CONF_TILE_IMAGE = "tile_image"
CONF_CREDITS = "credits"
CATEGORIES = ("Tools", "Media", "Communication", "Games", "Office", "Smart home", "Developer", "System", "Other", "Home")
FEATURES_MAX = 992


def package_title(name: str, entry: dict[str, Any]) -> str:
    title = entry.get(CONF_TITLE) or name.replace("_", " ")
    return title[:1].upper() + title[1:]
CORE_SUFFIX = "__core"
EXTEND = {"api", "esphome", "lvgl"}
EXTEND_KEYS = {"api": ("actions",), "esphome": ("on_boot", "on_shutdown")}
LVGL_CONTENT_KEYS = ("style_definitions", "gradients", "msgboxes", "animations", "theme")
LOOKUP = {"script", "commands"}

_REGISTER_COMPONENT = re.compile(r"\bApp\.register_component_\(\s*(\w+)\s*(?:,\s*(\d+)\s*)?\);")
_REGISTER_ENTITY = re.compile(r"\bApp\.register_(\w+)\(\s*(\w+)\s*(,.*)?\);\s*$", re.S)
_CONFIGURE_ENTITY = re.compile(r"\b(\w+)->configure_entity_\((.*)\);\s*$", re.S)
_ENTITY_HASH = re.compile(
    r'(\s*(?:ESPHOME_PSTR\(\s*"(?:[^"\\]|\\.)*"\s*\)|"(?:[^"\\]|\\.)*"|[\w:]+)\s*,\s*)(\d+)(?:[uU][lL]?|[lL][uU]?)?(\s*,)',
    re.S,
)
_PACKED = re.compile(r"(,\s*)(\d+)(?:[uU][lL]?|[lL][uU]?)?(\s*\)\s*;\s*)$", re.S)
_TRAILING_COMMENT = re.compile(r";[ \t]*//[^\n]*$")
_ENTITY_TYPE = re.compile(r"ENTITY_(?:CONTROLLER_)?TYPE_\(\s*[^,]+,\s*(\w+)\s*,")
_ENTITY_BASE = re.compile(r"ENTITY_(?:CONTROLLER_)?TYPE_\(\s*(\w+::\w+)\s*,")
_ENTITY_COMPONENT = re.compile(r"ENTITY_(?:CONTROLLER_)?TYPE_\(\s*(\w+)::")
_CATEGORIES = (("device_classes", 0, 0), ("units", 1, 8), ("icons", 2, 16))
_INCLUDE = re.compile(r"^\s*(#include\b|using\s+namespace\b|using\s+[\w:]+\s*;|namespace\s+[\w:]+\s*\{\s*\}\s*$)")
_CORE_ONLY_INCLUDES = ("esphome/core/controller_dispatch.h",)
_USING_NAMESPACE = re.compile(r"^\s*using\s+namespace\s+(\w+)\s*;\s*$")
_LOCAL_NAMES = re.compile(
    r"(?:^[ \t]*|[;{(,]\s*)(?:const\s+)?(?:auto|[A-Za-z_][\w:]*(?:<[^;={}]*?>)?)\s*(?:const\s*)?(?:[*&]+\s*|(?<=\s))([A-Za-z_]\w*)\s*(?==(?!=)|[;{(\[,)])",
    re.M,
)
_LV_CREATE = re.compile(r"^\s*(\w+)\s*=\s*lv_\w+_create\((.*)\)\s*;\s*$", re.S)
_CREATES = re.compile(r"^\s*(?:new\b|[^()=]*=(?!=))")


def package_pass() -> bool:
    return PASS_ENV in os.environ


def core_has(domain: str) -> bool:
    if package_pass():
        return domain in CORE.data.get("package_manager_core_domains", ())
    return domain in CORE.config


KEY_FOREIGN_OWNED = "package_manager_foreign_owned"
KEY_PASS_NAME = "package_manager_pass_name"


def pass_name() -> str:
    return CORE.data.get(KEY_PASS_NAME, "") if package_pass() else ""


KEY_BASE_IMPORTS = "package_manager_base_imports"
KEY_BASE_MEMBERS = "package_manager_base_members"
KEY_BASE_KINDS = "package_manager_base_kinds"


def _use_id_types(conf: Any) -> dict[str, dict[str, Any]]:
    found: dict[str, dict[str, Any]] = {}
    seen: set[int] = set()
    stack = [conf]
    while stack:
        node = stack.pop()
        if isinstance(node, ID):
            if not node.is_declaration and node.type is not None:
                found.setdefault(node.id, {}).setdefault(str(node.type), node.type)
            continue
        if isinstance(node, Lambda):
            for used in node.requires_ids:
                found.setdefault(used.id, {}).setdefault("<lambda>", None)
            continue
        if not isinstance(node, (dict, list, tuple)) or id(node) in seen:
            continue
        seen.add(id(node))
        stack.extend(node.values() if isinstance(node, dict) else node)
    return found


def _base_import(declared: Any, types: list[Any]) -> str | None:
    if len(types) != 1 or not isinstance(declared, MockObjClass) or not isinstance(types[0], MockObjClass):
        return None
    kind = types[0]
    if kind.inherits_from(EntityBase) or any(kind.inherits_from(base) for base in _entity_bases()):
        return None
    return str(kind) if str(kind) != str(declared) and declared.inherits_from(kind) else None


def _declared_kind(text: str | None) -> str | None:
    from . import cpp

    decl = cpp.declaration(text) if text else None
    return re.sub(r"\s*\*\s*(const\s*)?$", "", decl.group("type").strip()) if decl is not None else None


_CPP_CLASSES: dict[str, bool] = {}


def _cpp_class(base: str) -> bool:
    if base not in _CPP_CLASSES:
        space, _, name = base.rpartition("::")
        folder = Path(__file__).resolve().parent.parent / space.rpartition("::")[2]
        pattern = re.compile(rf"^\s*class\s+{re.escape(name)}\b[^;]*$")
        found = False
        for header in sorted(folder.glob("*.h")) if space and folder.is_dir() else []:
            previous = ""
            for line in header.read_text(encoding="utf-8", errors="replace").splitlines():
                if pattern.match(line) and not previous.lstrip().startswith("template"):
                    found = True
                    break
                if line.strip():
                    previous = line
            if found:
                break
        _CPP_CLASSES[base] = found
    return _CPP_CLASSES[base]


def _declaring_document(declared: Any, path: list[Any]) -> str | None:
    if declared.is_manual:
        document = _range_document(declared.id)
        if document is not None:
            return document
    for depth in range(len(path) - 1, 0, -1):
        try:
            node = CORE.config.get_nested_item(path[:depth])
        except Exception:
            return None
        documents = _defined_in(node)
        if documents:
            return next(iter(documents)) if len(documents) == 1 else None
    return None


def _base_plan(core_items: set[str]) -> tuple[dict[str, str], dict[str, set[str]], dict[str, str]]:
    asked = _use_id_types(CORE.config)
    declared_types: dict[str, Any] = {}
    by_base: dict[str, set[str]] = {}
    documents: dict[str, str | None] = {}
    per_document: dict[tuple[str, str | None], int] = {}
    for declared, path in CORE.config.declare_ids:
        declared_types.setdefault(declared.id, declared.type)
        if not isinstance(declared.type, MockObjClass) or declared.id in documents:
            continue
        documents[declared.id] = _declaring_document(declared, path)
        parents = {str(parent) for parent in declared.type.parents} - {str(declared.type)}
        for parent in parents:
            per_document[(parent, documents[declared.id])] = per_document.get((parent, documents[declared.id]), 0) + 1
        if declared.id in asked:
            continue
        for parent in parents:
            by_base.setdefault(parent, set()).add(declared.id)

    def alone(item: str, base: str) -> bool:
        return documents.get(item) is not None and per_document.get((base, documents[item]), 0) == 1

    imports: dict[str, str] = {}
    members: dict[str, set[str]] = {}
    slots: dict[str, set[str]] = {}
    for item, types in asked.items():
        base = _base_import(declared_types.get(item), list(types.values()))
        if base is not None:
            slots.setdefault(base, set()).add(item)
    for item, types in asked.items():
        if item in core_items:
            continue
        base = _base_import(declared_types.get(item), list(types.values()))
        if base is None or len(slots.get(base, ())) != 1 or not alone(item, base):
            continue
        others = {
            other
            for other in by_base.get(base, set()) - {item}
            if alone(other, base) and documents[other] != documents[item]
        }
        if not others or not _cpp_class(base):
            continue
        imports[item] = base
        members.setdefault(base, set()).update(others | {item})
    kinds = {item: str(declared_types[item]) for item in set(imports).union(*members.values()) if item in declared_types}
    return imports, members, kinds


def _base_aliases(shared: dict[str, str]) -> list[tuple[str, str]]:
    members: dict[str, set[str]] = CORE.data.get(KEY_BASE_MEMBERS, {})
    kinds: dict[str, str] = CORE.data.get(KEY_BASE_KINDS, {})
    return [
        (item, base)
        for base in sorted(members)
        for item in sorted(shared)
        if item in members[base] and _declared_kind(shared[item]) == kinds.get(item)
    ]


def owner_pass(component: str) -> bool:
    if package_pass():
        return component not in CORE.data.get(KEY_FOREIGN_OWNED, ())
    return component not in CORE.data.get(KEY_PLACEMENT, {}).get("owners", {})


KEY_FILE_PACKAGES = "package_manager_file_packages"


def add_file_package(item: dict[str, Any]) -> None:
    items = CORE.data.setdefault(KEY_FILE_PACKAGES, [])
    if all(known["package"] != item["package"] for known in items):
        items.append(item)


def file_package_items(abi: int) -> list[dict[str, Any]]:
    return [
        {"ids": [], "options": [], "depends": [], **item, "kind": "file", "abi": abi}
        for item in CORE.data.get(KEY_FILE_PACKAGES, [])
    ]


def _entity_header() -> str:
    import esphome.core as esphome_core

    return (Path(esphome_core.__file__).parent / "entity_types.h").read_text(encoding="utf-8")


def entity_domains() -> list[str]:
    components = Path(__file__).resolve().parent.parent
    names = {name.rstrip("_") for name in _ENTITY_COMPONENT.findall(_entity_header())}
    return sorted(name for name in names if (components / name / "__init__.py").is_file())


def _entity_singulars() -> set[str]:
    return set(_ENTITY_TYPE.findall(_entity_header()))


def _entity_bases() -> set[str]:
    return set(_ENTITY_BASE.findall(_entity_header()))


def depend_names(depends: list[Any]) -> list[str]:
    names: list[str] = []
    for dep in depends:
        names += dep[CONF_ANY] if isinstance(dep, dict) else [dep]
    return names


def all_depends(entry: dict[str, Any]) -> list[str]:
    names = depend_names(entry[CONF_DEPENDS])
    for feature in entry.get(CONF_FEATURES, {}).values():
        names += depend_names(feature[CONF_DEPENDS])
    return names


def depends_back(packages: dict[str, Any], owner: str, dep: str) -> bool:
    return dep in packages and owner in depend_names(packages[dep][CONF_DEPENDS])


def dependencies(packages: dict[str, Any], name: str) -> list[str]:
    ordered: list[str] = []

    def visit(current: str) -> None:
        entry = packages[current]
        deps = depend_names(entry[CONF_DEPENDS])
        for feature in entry.get(CONF_FEATURES, {}).values():
            deps += [dep for dep in depend_names(feature[CONF_DEPENDS]) if not depends_back(packages, current, dep)]
        for dep in deps:
            if dep not in ordered:
                if dep in packages:
                    visit(dep)
                ordered.append(dep)

    visit(name)
    return ordered


def feature_libraries(entry: dict[str, Any]) -> set[str]:
    return {dep for dep in all_depends(entry) if dep.startswith(LIB_PREFIX)}


def required_dependencies(packages: dict[str, Any], name: str) -> list[str]:
    ordered: list[str] = []

    def visit(current: str) -> None:
        for dep in packages[current][CONF_DEPENDS]:
            if not isinstance(dep, dict) and dep not in ordered:
                visit(dep)
                ordered.append(dep)

    visit(name)
    return ordered


def optional_dependencies(packages: dict[str, Any], name: str) -> list[str]:
    required = set(required_dependencies(packages, name))
    return [dep for dep in dependencies(packages, name) if dep not in required]


def _depend_token(dep: Any) -> str:
    return "|".join(dep[CONF_ANY]) if isinstance(dep, dict) else dep


def control_depends(packages: dict[str, Any], name: str) -> list[str]:
    depends = packages[name][CONF_DEPENDS]
    groups = [_depend_token(dep) for dep in depends if isinstance(dep, dict)]
    return list(dict.fromkeys([*(dep for dep in depends if not isinstance(dep, dict)), *groups]))


def feature_text(entry: dict[str, Any]) -> str:
    return ";".join(
        f"{feature}={int(conf[CONF_DEFAULT])}={package_title(feature, conf)}="
        + ",".join(_depend_token(dep) for dep in conf[CONF_DEPENDS])
        + ("=" + ",".join(conf[CONF_REQUIRES]) if conf.get(CONF_REQUIRES) else "")
        for feature, conf in entry.get(CONF_FEATURES, {}).items()
    )


def _feature_plan(entry: dict[str, Any]) -> dict[str, Any] | None:
    features = entry.get(CONF_FEATURES, {})
    if not features:
        return None
    grouped = {member for dep in entry[CONF_DEPENDS] if isinstance(dep, dict) for member in dep[CONF_ANY]}
    return {
        "ids": list(features),
        "defaults": ",".join(feature for feature, conf in features.items() if conf[CONF_DEFAULT]),
        "requires": {
            feature: list(conf[CONF_REQUIRES]) for feature, conf in features.items() if conf.get(CONF_REQUIRES)
        },
        "depends": {
            feature: [
                member
                for dep in conf[CONF_DEPENDS]
                for member in (dep[CONF_ANY] if isinstance(dep, dict) else [dep])
                if member not in grouped
            ]
            for feature, conf in features.items()
        },
    }


PACKAGE_DOCUMENTS: set[str] = set()
_DOCUMENT_PARENTS: dict[str, str] = {}
_INCLUDE_LINE = re.compile(r"!include\s+([^\s{}\[\]#]+\.ya?ml)\s*(?:#.*)?$", re.M)


def register_documents(documents: list[Path]) -> None:
    for document in documents:
        parent = str(Path(document).resolve())
        stack = [Path(parent)]
        while stack:
            current = stack.pop()
            try:
                text = current.read_text(encoding="utf-8")
            except OSError:
                continue
            for match in _INCLUDE_LINE.finditer(text):
                child = str((current.parent / match.group(1)).resolve())
                if child != parent and child not in _DOCUMENT_PARENTS:
                    _DOCUMENT_PARENTS[child] = parent
                    stack.append(Path(child))


def _range_document(value: Any) -> str | None:
    document = _config_range_document(value)
    return _DOCUMENT_PARENTS.get(document, document) if document is not None else None


def _defined_in(node: Any) -> set[str]:
    return {_DOCUMENT_PARENTS.get(document, document) for document in _config_defined_in(node)}


def _mine(found: set[str], target: str) -> bool:
    return target in found and not (found & (PACKAGE_DOCUMENTS - {target}))


def _whole_domain(domain: str, target: str) -> bool:
    found = _defined_in(CORE.config.get(domain))
    return bool(found) and found <= {target}


def _base_owner(domain: str, target: str) -> bool:
    conf = CORE.config.get(domain)
    if not isinstance(conf, dict):
        return False
    extension = EXTEND_KEYS.get(domain, ())
    found = _defined_in({key: value for key, value in conf.items() if str(key) not in extension})
    return bool(found) and found <= {target}


def _owner(declared: Any, path: list[Any]) -> str | None:
    if declared.is_manual:
        document = _range_document(declared.id)
        if document is not None:
            return document
    for depth in range(len(path) - 1, 0, -1):
        if depth == 1 and path[0] in EXTEND:
            conf = CORE.config.get(path[0])
            if isinstance(conf, dict):
                extension = EXTEND_KEYS.get(path[0], ())
                found = _defined_in({key: value for key, value in conf.items() if str(key) not in extension})
                if len(found) == 1:
                    return next(iter(found))
            found = _defined_in(conf)
            if len(found) != 1:
                return None
        try:
            node = CORE.config.get_nested_item(path[:depth])
        except Exception:
            return None
        documents = _defined_in(node)
        if documents:
            mine = documents & PACKAGE_DOCUMENTS
            return next(iter(mine)) if len(mine) == 1 else None
    return None


def _owners() -> dict[str, set[str]]:
    owners: dict[str, set[str]] = {}
    for declared, path in CORE.config.declare_ids:
        document = _owner(declared, path)
        if document is not None:
            owners.setdefault(document, set()).add(declared.id)
    return owners


def _order(packages: dict[str, Any]) -> list[str]:
    order: list[str] = []
    for name in packages:
        for dep in [*dependencies(packages, name), name]:
            if dep in packages and dep not in order:
                order.append(dep)
    return order


LIB_PREFIX = "lib_"
DECLARED_LIBS_FILE = "lib_declared.txt"


def lib_package(component: str) -> str:
    return LIB_PREFIX + re.sub(r"\W", "_", component.split("/")[-1])[:19]


def _component_libs(component: str) -> list[dict[str, Any]]:
    from esphome import loader

    manifest = loader.get_component(component)
    libs = getattr(manifest.module, "PACKAGE_LIBS", None) if manifest is not None else None
    return libs() if libs is not None else []


def _declared_libs(components: list[str]) -> dict[str, dict[str, Any]]:
    in_core = {
        entry["lib"]
        for component in CORE.data.get(KEY_PLACEMENT, {}).get("core", [])
        for entry in _component_libs(component)
    }
    found: dict[str, dict[str, Any]] = {}
    for component in components:
        for entry in _component_libs(component):
            if entry["lib"] in in_core:
                continue
            name = lib_package(entry.get("package", entry["lib"]))
            if found.setdefault(name, entry) != entry:
                raise EsphomeError(f"package_manager: '{component}' declares the library package '{name}' differently")
    return found


def _declared_lib_item(name: str, entry: dict[str, Any]) -> dict[str, Any]:
    return {
        "package": name,
        "version": "0+" + hashlib.sha256(json.dumps(entry, sort_keys=True).encode()).hexdigest()[:8],
        **{key: value for key, value in entry.items() if key not in ("package", "stamp")},
        "declared": True,
        "components": [],
        "ids": [],
        "depends": [],
    }


def build_packages(packages: dict[str, Any]) -> list[dict[str, Any]]:
    from esphome.components.esp32.const import KEY_COMPONENTS, KEY_ESP32

    from . import exports

    base_components = set(CORE.data[KEY_ESP32].get(KEY_COMPONENTS, {}))
    libs = Path(CORE.relative_build_path(GLUE_DIR))
    for stale in [*libs.glob("*.item.json"), *libs.glob("*.exports.json")]:
        stale.unlink()
    ids = exports.core_ids()
    exports.manifest(ids)
    safe_set = CORE.data.get("safe_mode_safe_set")
    safe_names: set[str] = set()
    language = list(CORE.data.get("runtime_language", {}).get("keys", []))
    by_document = {str(Path(packages[name][CONF_FILE]).resolve()): name for name in packages}
    shared: dict[str, list[str]] = {}
    for component, documents in CORE.data.get(KEY_PLACEMENT, {}).get("users", {}).items():
        users = [by_document[document] for document in documents if document in by_document]
        if users:
            shared[component] = users
    platform_libs: dict[str, list[str]] = {}
    for component, documents in CORE.data.get(KEY_PLACEMENT, {}).get("platform_users", {}).items():
        users = [by_document[document] for document in documents if document in by_document]
        if users:
            platform_libs[component] = users
    libraries = {**shared, **platform_libs}
    current = {comp_package(component) for component in libraries}
    for folder in libs.glob("comp_*"):
        if folder.is_dir() and folder.suffix != ".obj" and folder.name not in current:
            shutil.rmtree(folder)
    comp_headers: dict[str, list[str]] = {}
    for component in libraries:
        comp_headers[component] = _comp_sources(component, shared, platform_libs, libs)
        (libs / f"{comp_package(component)}.exports.json").write_text("{}\n", encoding="utf-8")
    made = sorted(
        f"'{component}' ({item})"
        for item, component in CORE.data.get(KEY_PLACEMENT, {}).get("owned_ids", {}).items()
        if ID(item) in CORE.variables
    )
    if made:
        raise EsphomeError(
            "package_manager: the core made the object of a component that a package entry owns with 'components': "
            + ", ".join(made)
            + " (its to_code makes the object only where package_manager.build.owner_pass(<component>) is true)"
        )
    plan = [
        {
            "name": name,
            "owns": list(packages[name].get(CONF_COMPONENTS, [])),
            "document": str(Path(packages[name][CONF_FILE]).resolve()),
            "depends": [
                *(comp_package(component) for component, users in sorted(libraries.items()) if name in users),
                *(dep for dep in dependencies(packages, name) if dep in packages),
            ],
            "optional": optional_dependencies(packages, name),
            "control": control_depends(packages, name),
            "features": _feature_plan(packages[name]),
            "corepackage": packages[name].get(CONF_COREPACKAGE) or False,
            "components": sorted(component for component, users in shared.items() if name in users),
            "platforms": sorted(component for component, users in platform_libs.items() if name in users),
        }
        for name in _order(packages)
    ]
    _report(plan, libraries)
    payload = {"plan": plan, "language": language}
    if _pass_host is not None:
        _run_pass_host(payload)
    else:
        _run_pass(payload)
    package_texts = json.loads((libs / LANGUAGE_FILE).read_text(encoding="utf-8"))[len(language):]
    if package_texts:
        from esphome.components import runtime_language

        for text in package_texts:
            runtime_language.register_text(text)
    items = []
    declared_libs = _declared_libs(sorted(shared))
    lib_items: dict[str, dict[str, Any]] = {
        name: _declared_lib_item(name, entry) for name, entry in declared_libs.items()
    }
    replaced = {
        component for entry in declared_libs.values() for component in (entry["lib"], *entry.get("with", ()))
    }
    for entry in plan:
        name = entry["name"]
        item = json.loads((libs / f"{name}.item.json").read_text(encoding="utf-8"))
        properties = item.pop("properties")
        for file_item in item.pop("file_packages", []):
            add_file_package(file_item)
        if item.get("log_listeners") or item.get("logger_level_listeners"):
            from esphome.components import logger

            for _ in range(item.get("log_listeners", 0)):
                logger.request_log_listener()
            if item.get("logger_level_listeners"):
                logger.request_logger_level_listeners()
        item.pop("log_listeners", None)
        item.pop("logger_level_listeners", None)
        if item.get("storage_devices"):
            from esphome.components import storage

            for _ in range(item["storage_devices"]):
                storage.request_storage_device()
        item.pop("storage_devices", None)
        for key, value in item.pop("core_counts", {}).items():
            CORE.data[key] = True if value is True else CORE.data.get(key, 0) + value
        for define, slot_entry in item.pop("slot_counts", {}).items():
            merge_slot_counts(define, slot_entry)
        needed = sorted(
            component
            for component, spec in properties.get("idf_components", {}).items()
            if component not in base_components
            and not (
                "/" in component
                and spec.get("override_path")
                and not (spec.get("ref") or spec.get("repo") or spec.get("path"))
            )
        )
        for component in needed:
            if component in replaced:
                continue
            spec = properties["idf_components"][component]
            lib_items.setdefault(component, {
                "package": lib_package(component),
                "version": "0+" + hashlib.sha256(json.dumps([component, spec], sort_keys=True).encode()).hexdigest()[:8],
                "lib": component,
                "override_path": spec.get("override_path")
                or (spec.get("path") if not (spec.get("ref") or spec.get("repo")) else None),
                "components": [],
                "ids": [],
                "depends": [],
            })
        exports.apply_properties(properties)
        item.pop("language_keys")
        for platform, count in item.pop("platform_counts").items():
            CORE.platform_counts[platform] += count
        item["title"] = package_title(name, packages[name])
        if CONF_SECTION in packages[name]:
            item["section"] = packages[name][CONF_SECTION]
        if packages[name].get(CONF_ON_DEMAND):
            item["on_demand"] = True
        if CONF_START in packages[name]:
            item["start"] = packages[name][CONF_START]
        if CONF_ICON in packages[name]:
            item["icon"] = packages[name][CONF_ICON]
            color = packages[name].get(CONF_ICON_COLOR)
            item["tile"] = packages[name].get(CONF_CATEGORY, "Other") + "," + (f"{color:06X}" if color is not None else "")
            if CONF_TILE_IMAGE in packages[name]:
                item["tile_image"] = str(packages[name][CONF_TILE_IMAGE])
            look = (item["icon"] + item["tile"]).encode("utf-8")
            if "tile_image" in item:
                look += Path(item["tile_image"]).read_bytes()
            item["version"] = "0+" + hashlib.sha256(item["version"].encode("utf-8") + look).hexdigest()[:8]
        if CONF_SETTINGS_SLOT in packages[name]:
            item["settings_page"] = ",".join(str(slot) for slot in packages[name][CONF_SETTINGS_SLOT])
        if CONF_CREDITS in packages[name]:
            item["credits"] = packages[name][CONF_CREDITS]
        item["depends"] = [
            dep.replace("_", "-")
            for dep in [
                *(comp_package(c) for c in _direct_components(entry["components"])),
                *(comp_package(c) for c in entry["platforms"]),
                *entry["control"],
            ]
        ] + [lib_package(component).replace("_", "-") for component in needed
             if component not in replaced and lib_package(component) not in feature_libraries(packages[name])]
        missing = feature_libraries(packages[name]) - {lib_package(component) for component in needed}
        if missing:
            raise EsphomeError(
                f"package_manager: a feature of '{name}' depends on {', '.join(sorted(missing))}, which is no library "
                f"package of its pass (its IDF components make: "
                f"{', '.join(sorted(lib_package(component) for component in needed)) or 'none'})"
            )
        item["optional"] = entry["optional"]
        after = list(packages[name].get(CONF_AFTER, []))
        if any(line.split("\t")[3].endswith("*") for line in item.get("options", [])):
            after += [dep for dep in shared.get("io_expander", []) if dep not in after and dep != name]
        if after:
            item["after"] = after
        features = feature_text(packages[name])
        if features:
            item["features"] = features
        unkept_import = _unkept_import(item.get("ids", []), ids, safe_set) if safe_set is not None else None
        unsafe_dep = next((dep for dep in required_dependencies(packages, name) if dep not in safe_names), None)
        if safe_set is not None and unkept_import is None and unsafe_dep is None:
            item["safe"] = True
            safe_names.add(name)
        if packages[name].get(CONF_COREPACKAGE) is True:
            item["core"] = True
        elif packages[name].get(CONF_COREPACKAGE) == "board":
            item["board"] = True
        if packages[name].get(CONF_KEEP_IN_SAFE_MODE):
            if item.get("safe"):
                item["keep"] = True
            elif safe_set is not None:
                reason = (
                    f"it imports the core object '{unkept_import}', which safe mode does not start"
                    if unkept_import is not None
                    else f"the package it requires, '{unsafe_dep}', is not kept in safe mode"
                )
                raise EsphomeError(
                    f"package_manager: package '{name}' has keep_in_safe_mode, but {reason}: it would not be kept"
                )
        items.append(item)
    made_files = {file_item["package"] for file_item in CORE.data.get(KEY_FILE_PACKAGES, [])}
    for name, conf in packages.items():
        unknown = sorted(
            dep for dep in all_depends(conf)
            if dep not in packages and not dep.startswith(LIB_PREFIX) and dep not in made_files
        )
        if unknown:
            raise EsphomeError(
                f"package_manager: a feature of '{name}' depends on {', '.join(unknown)}, which is neither another "
                "package nor a file package a component makes"
            )
    comp_items = [
        _comp_item(component, users, shared, libs, platform_libs, comp_headers[component])
        for component, users in sorted(libraries.items())
    ]
    for comp_item, users in zip(comp_items, (users for _component, users in sorted(libraries.items()))):
        if all(packages[user].get(CONF_ON_DEMAND) for user in users):
            comp_item["on_demand"] = True
        hard = set().union(*(depend_names(packages[user][CONF_DEPENDS]) for user in users))
        comp_item["optional"] = sorted(set().union(*(feature_libraries(packages[user]) for user in users)) - hard)
    if safe_set is not None:
        for library_item in [*lib_items.values(), *comp_items]:
            library_item["safe"] = True
    items = [*lib_items.values(), *comp_items, *items]
    for platform in _entity_singulars():
        if platform != "singular" and not CORE.platform_counts[platform]:
            CORE.platform_counts[platform] = 1
    imported = {line.split()[0] for item in items for line in item.get("ids", [])}
    from esphome.components import storage

    logger_data = CORE.data.get("logger", {})
    abi = exports.emit(
        {name: text for name, text in ids.items() if name in imported},
        [
            f"storage_devices={storage.requested_storage_devices()}",
            f"log_listeners={logger_data.get('log_listeners', 0)}",
            f"logger_level_listeners={int(bool(logger_data.get('level_listeners', False)))}",
        ],
    )
    for item in items:
        item["abi"] = abi
    items += file_package_items(abi)
    write_manifest(libs, items)
    return items


def _unkept_import(lines: list[str], core: dict[str, Any], safe: Any) -> str | None:
    from esphome.components.safe_mode import safe_set

    for line in lines:
        name = line.split()[0]
        if name not in core:
            continue
        unit = safe.declares.get(name)
        if unit is None or not safe_set.is_safe(safe, unit):
            return name
    return None


def write_manifest(libs: Path, items: list[dict[str, Any]]) -> None:
    (libs / "manifest.json").write_text(json.dumps(items, indent=1) + "\n", encoding="utf-8")
    key = [{field: value for field, value in item.items() if field != "abi"} for item in items]
    _write_if_changed(libs / "manifest.key", (json.dumps(key, indent=1) + "\n").encode("utf-8"))
    names = sorted({
        component.replace("/", "__")
        for item in items
        if item.get("declared") and (item.get("link_options") or item.get("unforce"))
        for component in (item["lib"], *item.get("with", ()))
    })
    _write_if_changed(libs / DECLARED_LIBS_FILE, "".join(f"{name}\n" for name in names).encode("utf-8"))


def _filter_list(config: Any, path: list[Any], items: list[Any], owned) -> list[Any]:
    removed = [index for index, item in enumerate(items) if owned(item)]
    if not removed:
        return items
    gone = set(removed)
    size = len(path)
    declared = []
    for declared_id, id_path in config.declare_ids:
        if len(id_path) > size and list(id_path[:size]) == path and isinstance(id_path[size], int):
            index = id_path[size]
            if index in gone:
                continue
            shift = sum(1 for item in removed if item < index)
            if shift:
                id_path = [*id_path[:size], index - shift, *id_path[size + 1 :]]
        declared.append((declared_id, id_path))
    config.declare_ids[:] = declared
    return [item for index, item in enumerate(items) if index not in gone]


KEY_PLACEMENT = "package_manager_placement"
COMP_DEPS_FILE = "comp_deps.txt"


def comp_package(component: str) -> str:
    return "comp_" + component


def _all_resources(manifest: Any) -> list[Any]:
    import importlib.resources

    from esphome.const import SOURCE_FILE_EXTENSIONS
    from esphome.loader import FileResource

    return [
        FileResource(manifest.package, child.name)
        for child in importlib.resources.files(manifest.package).iterdir()
        if child.is_file() and Path(child.name).suffix in SOURCE_FILE_EXTENSIONS
    ]


def _copy_component(
    component: str, source_root: Path, headers_only: bool = False, kept: set[Path] | None = None
) -> list[str]:
    from esphome import loader

    placement = CORE.data.get(KEY_PLACEMENT, {})
    only = placement.get("platform_only", {}).get(component)
    if only is None:
        platforms = placement.get("platforms", {}).get(component, [])
        manifests = [loader.get_component(component), *(loader.get_platform(domain, component) for domain in platforms)]
        own: tuple[str, ...] = ()
    else:
        manifests = [loader.get_platform(domain, component) for domain in only]
        own = tuple(f".{component}.{domain}" for domain in only)
    headers: list[str] = []
    for manifest in manifests:
        core_sources = getattr(manifest.module, "PACKAGE_CORE_SOURCES", ()) if manifest is not None else ()
        include_only = getattr(manifest.module, "PACKAGE_INCLUDE_ONLY_HEADERS", ()) if manifest is not None else ()
        for resource in _all_resources(manifest) if manifest is not None else []:
            if own and not resource.package.endswith(own):
                continue
            if resource.resource in core_sources:
                continue
            target = Path(resource.package.replace(".", "/")) / resource.resource
            if headers_only and target.suffix not in (".h", ".hpp"):
                continue
            with resource.path() as source:
                _write_if_changed(source_root / target, Path(source).read_bytes())
            if kept is not None:
                kept.add(source_root / target)
            if target.suffix in (".h", ".hpp") and resource.resource not in include_only:
                headers.append(f'#include "{target.as_posix()}"')
    return headers


def _has_source_files(package: str) -> bool:
    import importlib.resources

    return any(
        child.is_file() and child.name.endswith((".c", ".cpp", ".h", ".hpp"))
        for child in importlib.resources.files(package).iterdir()
    )


def _platform_sources(domain: str, platform: str) -> bool:
    from esphome import loader

    manifest = loader.get_platform(domain, platform)
    return (
        manifest is not None
        and manifest.package.endswith(f".{platform}.{domain}")
        and _has_source_files(manifest.package)
    )


def _comp_sources(
    component: str, shared: dict[str, list[str]], platform_libs: dict[str, list[str]] | None, libs: Path
) -> list[str]:
    root = libs / comp_package(component)
    kept: set[Path] = set()
    headers = _copy_component(component, root / "src", kept=kept)
    for other in sorted((set(shared) | set(platform_libs or {})) - {component}):
        _copy_component(other, root / "src", headers_only=True, kept=kept)
    for stale in [path for path in (root / "src").rglob("*") if path.is_file() and path not in kept]:
        stale.unlink()
    return headers


def _comp_item(
    component: str,
    users: list[str],
    shared: dict[str, list[str]],
    libs: Path,
    platform_libs: dict[str, list[str]] | None,
    headers: list[str],
) -> dict[str, Any]:
    name = comp_package(component)
    root = libs / name
    loads = _component_deps(component)
    _write_if_changed(root / COMP_DEPS_FILE, "\n".join(sorted(comp_package(c) for c in loads if c in shared)).encode("utf-8"))
    include = root / "include"
    (include / "esphome" / "core").mkdir(parents=True, exist_ok=True)
    _drop_stale_include(include)
    _write_if_changed(
        include / "esphome" / "core" / "defines.h",
        "\n".join(
            [
                "#pragma once",
                *(
                    f'#include "{(libs / user / "include" / "esphome" / "core" / "defines.h").as_posix()}"'
                    for user in users
                ),
                "",
            ]
        ).encode("utf-8"),
    )
    core_header = Path(CORE.relative_src_path("esphome.h")).resolve().as_posix()
    _write_if_changed(
        include / "esphome.h",
        ("#pragma once\n" + f'#include "{core_header}"\n' + "\n".join(headers) + "\n").encode("utf-8"),
    )
    glue = libs / f"{name}.lib.cpp"
    tables_file = libs / f"{name}.tables.cpp"
    tables = tables_file.read_text(encoding="utf-8") if tables_file.is_file() else ""
    if tables:
        tables = "using namespace esphome;\n" + tables
    _write_if_changed(
        glue,
        "\n".join(
            [
                '#include "esphome.h"',
                '#include "esphome/components/package_manager/module_abi.h"',
                '__attribute__((visibility("hidden"))) void *__dso_handle = &__dso_handle;',
                tables,
                'extern "C" MODULE_EXPORT uint32_t module_init(const module_host_api_t *host) {',
                "  return host != nullptr && host->abi_version == ESPHOME_MODULE_ABI_VERSION ? ESPHOME_MODULE_ABI_VERSION : 0;",
                "}",
                'extern "C" MODULE_EXPORT uint32_t module_stop(void) { return 1; }',
                'extern "C" MODULE_EXPORT void module_deinit(void) {}',
                "",
            ]
        ).encode("utf-8"),
    )
    digest = hashlib.sha256()
    digest.update(tables.encode("utf-8"))
    for path in sorted((root / "src").rglob("*")):
        if path.is_file():
            digest.update(path.read_bytes())
    return {
        "package": name,
        "version": "0+" + digest.hexdigest()[:8],
        "title": (
            f"Platforms of {component}: "
            + ", ".join(CORE.data.get(KEY_PLACEMENT, {}).get("platform_only", {}).get(component, []))
            if component in (platform_libs or {})
            else f"Component {component}"
        ),
        "glue": str(glue),
        "include": str(include),
        "sources": str(root / "src"),
        "components": [component],
        "ids": [],
        "options": [],
        "depends": [
            comp_package(other).replace("_", "-")
            for other in _direct_components(sorted(other for other in loads if other in shared), component)
        ],
        "manager_api": False,
    }


def _report(plan: list[dict[str, Any]], shared: dict[str, list[str]]) -> None:
    import logging

    log = logging.getLogger(__name__)
    for entry in plan:
        log.info(
            "package_manager: package %s - components it uses: %s; depends: %s",
            entry["name"],
            ", ".join(entry["components"]) or "none",
            ", ".join(entry["depends"]) or "none",
        )
    for component, users in sorted(shared.items()):
        log.info("package_manager: component %s used by %s: package %s", component, ", ".join(users), comp_package(component))


def _component_loads(name: str, conf: Any) -> list[str]:
    import inspect

    from esphome import loader

    domain, _, platform = name.partition(".")
    manifest = loader.get_platform(domain, platform) if platform else loader.get_component(domain)
    if manifest is None:
        return []
    auto_load = manifest.auto_load
    if callable(auto_load):
        try:
            auto_load = auto_load(conf) if inspect.signature(auto_load).parameters else auto_load()
        except (KeyError, TypeError, AttributeError):
            auto_load = []
    return [*manifest.dependencies, *auto_load]


def _config_loads(component: str) -> tuple[str, ...]:
    from esphome import loader

    manifest = loader.get_component(component)
    return getattr(manifest.module, "PACKAGE_CONFIG_LOADS", ()) if manifest is not None else ()


def _closure(
    config: Any,
    roots: list[tuple[str, Any]],
    edges: dict[str, set[str]] | None = None,
    part: Any = None,
) -> set[str]:
    def conf_of(domain: str) -> Any:
        conf = config.get(domain)
        return part(conf) if part is not None else conf

    seen: set[str] = set()
    found: set[str] = set()
    stack = list(roots)
    while stack:
        name, conf = stack.pop()
        if name in seen:
            continue
        seen.add(name)
        if conf is None and "." not in name:
            conf = conf_of(name)
        domain, _, platform = name.partition(".")
        found.add(domain)
        if platform:
            found.add(platform)
            stack.append((platform, conf_of(platform)))
        loads = _component_loads(name, conf)
        if edges is not None:
            targets = edges.setdefault(platform or domain, set())
            config_loads = _config_loads(platform or domain)
            for load in loads:
                load_domain, _, load_platform = load.partition(".")
                if (load_platform or load_domain) not in config_loads:
                    targets.add(load_platform or load_domain)
        stack.extend((load, conf_of(load.partition(".")[0])) for load in loads)
    return found


def place_components(config: Any, targets: set[str], owners: dict[str, str] | None = None) -> dict[str, Any]:
    def owner_of(node: Any, domain: str = "") -> str | None:
        found = _defined_in(node)
        extension = EXTEND_KEYS.get(domain, ())
        if extension and isinstance(node, dict):
            found = _defined_in({key: value for key, value in node.items() if str(key) not in extension}) or found
        mine = found & targets
        return next(iter(mine)) if len(mine) == 1 and not (found - targets) else None

    roots: dict[str | None, list[tuple[str, Any]]] = {None: []}
    for domain, conf in config.items():
        if isinstance(conf, list):
            for entry in conf:
                part = roots.setdefault(owner_of(entry), [])
                part.append((domain, None))
                if isinstance(entry, dict) and CONF_PLATFORM in entry:
                    part.append((f"{domain}.{entry[CONF_PLATFORM]}", entry))
        elif _defined_in(conf):
            roots.setdefault(owner_of(conf, domain), []).append((domain, conf))
    owners = {component: document for component, document in (owners or {}).items() if component in config}
    for component, document in owners.items():
        roots.setdefault(document, []).append((component, config[component]))
    from esphome import loader

    for domain, conf in config.items():
        manifest = loader.get_component(domain)
        if manifest is None or not getattr(manifest.module, "PACKAGE_CORE_DEFINES", ()):
            continue
        if isinstance(conf, list) or not _defined_in(conf):
            roots[None].append((domain, None if isinstance(conf, list) else conf))

    def has_sources(component: str) -> bool:
        manifest = loader.get_component(component)
        return manifest is not None and _has_source_files(manifest.package)

    def packaged(node: Any) -> bool:
        found = _defined_in(node)
        return bool(found) and found <= targets

    def part_of(document: str | None) -> Any:
        def visible(node: Any) -> bool:
            return not packaged(node) or document in _defined_in(node)

        def part(conf: Any) -> Any:
            if isinstance(conf, list):
                return [entry for entry in conf if visible(entry)]
            return conf if visible(conf) else None

        return part

    edges: dict[str, set[str]] = {}
    core_roots = roots.pop(None)
    core_platforms = {name for name, _conf in core_roots if "." in name}
    core_needed = _closure(config, core_roots, edges, part_of(None))
    users: dict[str, list[str]] = {}
    for document, found in roots.items():
        for component in sorted(_closure(config, found, edges, part_of(document)) - core_needed):
            if has_sources(component):
                users.setdefault(component, []).append(document)
    platforms: dict[str, set[str]] = {}
    platform_only: dict[str, set[str]] = {}
    platform_users: dict[str, list[str]] = {}
    for document, found in roots.items():
        for name, _conf in found:
            domain, _, platform = name.partition(".")
            if platform in users:
                platforms.setdefault(platform, set()).add(domain)
            elif (
                platform
                and name not in core_platforms
                and not (isinstance(config.get(platform), dict) and _defined_in(config[platform]) & targets)
                and _platform_sources(domain, platform)
            ):
                platform_only.setdefault(platform, set()).add(domain)
                if document not in platform_users.setdefault(platform, []):
                    platform_users[platform].append(document)
    return {
        "core": sorted(core_needed),
        "users": users,
        "edges": {name: sorted(loads) for name, loads in edges.items()},
        "platforms": {name: sorted(domains) for name, domains in platforms.items()},
        "platform_only": {name: sorted(domains) for name, domains in platform_only.items()},
        "platform_users": platform_users,
        "owners": owners,
    }


def _component_deps(component: str) -> set[str]:
    edges = CORE.data.get(KEY_PLACEMENT, {}).get("edges", {})
    found: set[str] = set()
    stack = list(edges.get(component, []))
    while stack:
        name = stack.pop()
        if name in found or name == component:
            continue
        found.add(name)
        stack.extend(edges.get(name, []))
    return found


def _direct_components(components: list[str], owner: str | None = None) -> list[str]:
    reach = {component: _component_deps(component) for component in components}
    return [
        component
        for component in components
        if not any(
            component in reach[other] and other not in reach[component] and owner not in reach[other]
            for other in components
            if other != component
        )
    ]


def remove_package_nodes(config: Any, documents: list[Path], owners: dict[str, str] | None = None) -> None:
    targets = {str(document) for document in documents}

    def owned(node: Any) -> bool:
        found = _defined_in(node)
        return bool(found & targets)

    _bundle_files(config)
    placement = place_components(config, targets, owners)
    placement["owned_ids"] = {
        declared.id: path[0] for declared, path in config.declare_ids if path and path[0] in placement["owners"]
    }
    CORE.data[KEY_PLACEMENT] = placement
    before = {declared.id for declared, _path in config.declare_ids}
    _remove_nodes(config, owned, lambda document: document in targets)
    moved = set(placement["users"])
    for domain in [domain for domain in config if domain in moved and not _defined_in(config[domain])]:
        config.declare_ids[:] = [item for item in config.declare_ids if not item[1] or item[1][0] != domain]
        del config[domain]
    config.declare_ids[:] = [
        item for item in config.declare_ids if not item[1] or item[1][0] not in placement["owners"]
    ]
    CORE.loaded_integrations.difference_update(moved)
    CORE.loaded_platforms.difference_update(
        {platform for platform in CORE.loaded_platforms if platform.rpartition("/")[2] in moved}
    )
    removed = before - {declared.id for declared, _path in config.declare_ids}
    if "lvgl" in config:
        from esphome.components.lvgl.defines import get_lv_images_used

        images = get_lv_images_used()
        images.difference_update({image for image in images if image.id in removed})
    mqtt = config.get("mqtt")
    if isinstance(mqtt, dict) and mqtt.get("_publish"):
        mqtt["_publish"] = [entry for entry in mqtt["_publish"] if str(entry[0]) not in removed]
    references: list[str] = []
    stack: list[tuple[Any, list[Any]]] = [(config, [])]
    while stack:
        node, path = stack.pop()
        if isinstance(node, ID):
            if not node.is_declaration and node.id in removed:
                references.append(f"{node.id} at {'->'.join(str(part) for part in path)}")
        elif isinstance(node, dict):
            stack.extend((value, [*path, key]) for key, value in node.items())
        elif isinstance(node, (list, tuple)):
            stack.extend((value, [*path, index]) for index, value in enumerate(node))
    if references:
        raise EsphomeError(
            "package_manager: the core config names package objects (the core may not use them; it calls a package "
            "through package_manager.call / package_manager::call, the package answers with package_handler): "
            + "; ".join(sorted(references))
        )


def _bundle_files(config: Any) -> None:
    from esphome.bundle import _KNOWN_FILE_EXTENSIONS, _NON_PATH_PREFIXES, add_bundle_file

    stack: list[Any] = [config]
    while stack:
        node = stack.pop()
        if isinstance(node, dict):
            stack.extend(node.values())
        elif isinstance(node, (list, tuple)):
            stack.extend(node)
        elif isinstance(node, Path):
            if node.is_absolute() and node.is_file():
                add_bundle_file(node)
        elif isinstance(node, str) and "\n" not in node and not node.startswith(_NON_PATH_PREFIXES):
            path = Path(node)
            if path.suffix.lower() in _KNOWN_FILE_EXTENSIONS:
                resolved = path if path.is_absolute() else CORE.relative_config_path(path)
                if resolved.is_file():
                    add_bundle_file(resolved)


def _remove_nodes(config: Any, owned, owned_by) -> None:
    for domain in list(config):
        conf = config[domain]
        found = _defined_in(conf)
        if domain == "api" and isinstance(conf, dict) and found and all(owned_by(document) for document in found):
            config.declare_ids[:] = [item for item in config.declare_ids if not item[1] or item[1][0] != domain]
            del config[domain]
        elif domain == "api" and isinstance(conf, dict) and "actions" in conf:
            conf["actions"] = _filter_list(config, [domain, "actions"], conf["actions"], owned)
        elif domain == "esphome":
            for key in ("on_boot", "on_shutdown"):
                if key in conf:
                    conf[key] = _filter_list(config, [domain, key], conf[key], owned)
        elif domain == "lvgl" and isinstance(conf, list) and found and all(owned_by(document) for document in found):
            config.declare_ids[:] = [item for item in config.declare_ids if not item[1] or item[1][0] != domain]
            del config[domain]
        elif domain == "lvgl" and isinstance(conf, list):
            for index, entry in enumerate(conf):
                if "pages" in entry:
                    entry["pages"] = _filter_list(config, [domain, index, "pages"], entry["pages"], owned)
                top = entry.get("top_layer")
                if top and "widgets" in top:
                    top["widgets"] = _filter_list(
                        config, [domain, index, "top_layer", "widgets"], top["widgets"], owned
                    )
        elif isinstance(conf, list):
            config[domain] = _filter_list(config, [domain], conf, owned)
        elif owned(conf):
            config.declare_ids[:] = [item for item in config.declare_ids if not item[1] or item[1][0] != domain]
            del config[domain]
        elif isinstance(conf, dict) and _has_package_triggers(domain):
            for key in [key for key, value in conf.items() if str(key).startswith("on_") and isinstance(value, list)]:
                conf[key] = _filter_list(config, [domain, key], conf[key], owned)


def _has_package_triggers(domain: str) -> bool:
    from esphome import loader

    manifest = loader.get_component(domain)
    return manifest is not None and getattr(manifest.module, "package_triggers_to_code", None) is not None


def removal_step(documents: list[Path], owners: dict[str, str] | None = None) -> Any:
    from esphome.config import ConfigValidationStep

    class RemovePackagesStep(ConfigValidationStep):
        priority = -30.0

        def run(self, result: Any) -> None:
            _start_pass_host(result)
            remove_package_nodes(result, documents, owners)

    return RemovePackagesStep()


_pass_host: tuple[int, int, Any] | None = None
_progress_fd: int | None = None


def _progress(index: int, count: int, name: str) -> None:
    line = f"INFO package_manager: package pass {index} of {count}: {name}\n"
    if _progress_fd is not None:
        os.write(_progress_fd, line.encode("utf-8"))
    else:
        sys.stderr.write(line)
        sys.stderr.flush()


def _close_pass_host() -> None:
    global _pass_host
    if _pass_host is not None:
        os.close(_pass_host[1])
        _pass_host = None


def _start_pass_host(result: Any) -> None:
    global _pass_host, _progress_fd
    import traceback

    _close_pass_host()
    if result.errors or not hasattr(os, "fork"):
        return
    sys.stdout.flush()
    sys.stderr.flush()
    output = tempfile.TemporaryFile()
    release, trigger = os.pipe()
    pid = os.fork()
    if pid != 0:
        os.close(release)
        _pass_host = (pid, trigger, output)
        return
    os.close(trigger)
    received = bytearray()
    while chunk := os.read(release, 65536):
        received += chunk
    os.close(release)
    if not received:
        os._exit(0)
    _progress_fd = os.dup(2)
    os.dup2(output.fileno(), 1)
    os.dup2(output.fileno(), 2)
    os.environ.update({
        PASS_ENV: "1",
        CORE_ENV: str(Path(CORE.build_path).resolve()),
        TOOLCHAIN_ENV: str(CORE.toolchain or ""),
    })
    CORE.config = result
    try:
        result.run_validation_steps()
        if result.errors:
            print(*result.errors, sep="\n")
            rc = 2
        else:
            payload = json.loads(received.decode("utf-8"))
            rc = _pass_all(Path(os.environ[CORE_ENV]) / GLUE_DIR, payload["plan"], payload["language"])
    except BaseException:
        traceback.print_exc()
        rc = 1
    sys.stdout.flush()
    sys.stderr.flush()
    os._exit(rc)


def _run_pass_host(payload: dict[str, Any]) -> None:
    global _pass_host
    pid, trigger, output = _pass_host
    _pass_host = None
    data = json.dumps(payload).encode("utf-8")
    while data:
        data = data[os.write(trigger, data):]
    os.close(trigger)
    _, status = os.waitpid(pid, 0)
    if os.waitstatus_to_exitcode(status) != 0:
        output.seek(0)
        text = output.read().decode("utf-8", "replace")
        raise EsphomeError(f"package_manager: package pass failed:\n{text[-8000:]}")


def _run_pass(payload: dict[str, Any]) -> None:
    env = {
        **os.environ,
        PASS_ENV: "1",
        CORE_ENV: str(Path(CORE.build_path).resolve()),
        TOOLCHAIN_ENV: str(CORE.toolchain or ""),
    }
    args = [sys.executable, "-m", __name__, str(Path(CORE.config_path).resolve())]
    result = subprocess.run(
        args, env=env, input=json.dumps(payload), capture_output=True, text=True, check=False
    )
    if result.returncode != 0:
        raise EsphomeError(f"package_manager: package pass failed:\n{(result.stdout + result.stderr)[-8000:]}")


def _extend_part(domain: str, conf: Any, target: str) -> Any:
    def own(item: Any) -> bool:
        return _mine(_defined_in(item), target)

    if domain == "api":
        actions = [action for action in conf.get("actions", []) if own(action)]
        return {**conf, "actions": actions} if actions or _base_owner(domain, target) else None
    if domain == "esphome":
        parts = {key: [entry for entry in conf.get(key, []) if own(entry)] for key in ("on_boot", "on_shutdown")}
        return parts if any(parts.values()) else None
    configs = []
    for config in conf:
        ident = config.get("id")
        owner = ident is not None and _range_document(getattr(ident, "id", ident)) == target
        part = {}
        mine = owner
        for key, value in config.items():
            key = str(key)
            if key in ("pages", "top_layer", "bottom_layer", "widgets"):
                continue
            if key == "key_bindings" and isinstance(value, dict):
                actions = value.get("actions", [])
                if owner:
                    part[key] = {**value, "actions": [
                        action if own(action) else {k: v for k, v in action.items() if str(k) not in ("then", "trigger_id")}
                        for action in actions
                    ]}
                else:
                    behaviour = [action for action in actions if own(action) and "then" in action]
                    part[key] = {**value, "actions": behaviour}
                    mine = mine or bool(behaviour)
                continue
            if key not in LVGL_CONTENT_KEYS and not key.startswith("on_"):
                part[key] = value
            elif isinstance(value, list):
                entries = [entry for entry in value if own(entry)]
                if entries:
                    part[key] = entries
                    mine = True
            elif own(value):
                part[key] = value
                mine = True
        pages = [page for page in config.get("pages", []) if own(page)]
        screen = [widget for widget in config.get("widgets", []) if own(widget)]
        if pages or screen:
            mine = True
        part["pages"] = pages
        if screen:
            part["widgets"] = screen
        for layer in ("top_layer", "bottom_layer"):
            body = config.get(layer) or {}
            widgets = [widget for widget in body.get("widgets", []) if own(widget)]
            if widgets:
                part[layer] = {**body, "widgets": widgets}
                mine = True
        if mine:
            configs.append(part)
    return configs or None


def _select(
    target: str, core_domains: set[str], owns: set[str] | frozenset[str] = frozenset()
) -> tuple[set[str], dict[str, Any], list[tuple[str, Any, Any]]]:
    from esphome.config import iter_component_configs

    extend = {domain for domain in EXTEND if domain in CORE.config and not (domain not in core_domains and _whole_domain(domain, target))}
    domains = {
        domain
        for domain, conf in CORE.config.items()
        if domain not in core_domains and domain not in extend and (not _defined_in(conf) or _mine(_defined_in(conf), target))
    }
    parts = {domain: _extend_part(domain, CORE.config[domain], target) for domain in extend}
    for domain in LOOKUP:
        if isinstance(CORE.config.get(domain), list):
            parts[domain] = [entry for entry in CORE.config[domain] if _mine(_defined_in(entry), target)] or None
    jobs: list[tuple[str, Any, Any]] = []
    for name, component, conf in iter_component_configs(CORE.config):
        if component.to_code is None:
            continue
        domain = name.split(".")[0]
        if domain == "esphome":
            continue
        if name in parts:
            if parts[name] is not None:
                jobs.append((name, component, parts[name]))
            continue
        if domain in parts:
            continue
        spread = (
            name == domain
            and domain not in core_domains
            and isinstance(conf, list)
            and any(_mine(_defined_in(entry), target) for entry in conf)
        )
        if domain in domains or name in owns or spread or _mine(_defined_in(conf), target):
            jobs.append((name, component, conf))
    return domains, parts.get("esphome") or {}, jobs


async def _package_manager_mqtt(manager_id: Any) -> None:
    import esphome.codegen as cg

    cg.add_define("USE_PACKAGE_MANAGER_MQTT")
    var = await cg.get_variable(manager_id)
    cg.add(var.start_mqtt())


def _core_trigger_parts(target: str, core_domains: set[str]) -> list[tuple[Any, Any, dict[str, Any]]]:
    from esphome import loader

    parts = []
    for domain in sorted(core_domains):
        conf = CORE.config.get(domain)
        if conf is None:
            continue
        for entry in conf if isinstance(conf, list) else [conf]:
            if not isinstance(entry, dict) or entry.get("id") is None:
                continue
            if _mine(_defined_in(entry), target):
                continue
            platform = entry.get("platform")
            manifests = [loader.get_platform(domain, str(platform))] if platform is not None else []
            manifests.append(loader.get_component(domain))
            hook = next(
                (
                    found
                    for found in (
                        getattr(manifest.module, "package_triggers_to_code", None)
                        for manifest in manifests
                        if manifest is not None
                    )
                    if found is not None
                ),
                None,
            )
            if hook is None:
                continue
            own = {}
            for key, value in entry.items():
                if not str(key).startswith("on_"):
                    continue
                if isinstance(value, list):
                    items = [item for item in value if _mine(_defined_in(item), target)]
                    if items:
                        own[str(key)] = items
                elif isinstance(value, dict) and _mine(_defined_in(value), target):
                    own[str(key)] = value
            if own:
                parts.append((hook, entry["id"], own))
    return parts


def _core_counts() -> dict[str, Any]:
    from esphome import loader

    found: dict[str, Any] = {}
    for domain in sorted(CORE.loaded_integrations):
        manifest = loader.get_component(domain)
        for key in getattr(manifest.module, "PACKAGE_CORE_COUNTS", ()) if manifest is not None else ():
            value = CORE.data.get(key)
            if value:
                found[key] = True if isinstance(value, bool) else value
    return found


async def _core_triggers_to_code(parts: list[tuple[Any, Any, dict[str, Any]]]) -> None:
    import esphome.codegen as cg

    for hook, ident, conf in parts:
        await hook(await cg.get_variable(ident), conf)


async def _triggers_to_code(parts: dict[str, Any]) -> None:
    from esphome import automation
    from esphome.core import CORE
    from esphome.core.config import ShutdownCallback, StartupCallback

    for key, component_class in (("on_boot", StartupCallback), ("on_shutdown", ShutdownCallback)):
        for conf in parts.get(key, []):
            with CORE.codegen_unit(automation.automation_unit(conf)):
                await automation.build_component_automation(conf, component_class, conf.get("priority"))


async def _publish_to_code(client_id: Any, entries: list[tuple[Any, Any]]) -> None:
    import esphome.codegen as cg

    client = await cg.get_variable(client_id)
    for entity_id, mqtt_id in entries:
        entity = await cg.get_variable(entity_id)
        component = await cg.get_variable(mqtt_id)
        cg.add(client.add_publish_entry(entity, component))


def _remap_packed(packed: int, core_pools: dict[str, list[str]], strings: list[tuple[int, str]]) -> str:
    from esphome.core.entity_helpers import _get_pool

    pool = _get_pool()
    expression = str(packed & ~0xFFFFFF)
    for attr, category, shift in _CATEGORIES:
        index = (packed >> shift) & 0xFF
        if index == 0:
            continue
        reverse = {value: text for text, value in getattr(pool, attr).items()}
        text = reverse.get(index)
        if text is None:
            continue
        core_list = core_pools.get(attr, [])
        if text in core_list:
            expression += f" | ({core_list.index(text) + 1}u << {shift})"
            continue
        slot = len(strings)
        strings.append((category, text))
        expression += f" | (uint32_t(package_strings_[{slot}]) << {shift})"
    return expression


def _entity(text: str, core_pools, strings, entities: list[tuple[str, str]], singulars: set[str]) -> tuple[str, str | None]:
    register = _REGISTER_ENTITY.search(text)
    if register is not None and register.group(1) not in singulars:
        register = None
    configure = _CONFIGURE_ENTITY.search(text)
    if register is not None:
        entities.append((register.group(1), register.group(2)))
    if register is not None and register.group(3):
        start = register.start(3) + 1
        target = register.group(2)
    elif configure is not None:
        start = configure.start(2)
        target = configure.group(1)
    else:
        return text, None
    hashed = _ENTITY_HASH.match(text, start)
    if hashed is not None:
        text = text[: hashed.start(2)] + "0" + text[hashed.end(2) :]
    packed = _PACKED.search(text)
    if packed is not None:
        remapped = _remap_packed(int(packed.group(2)), core_pools, strings)
        text = text[: packed.start()] + packed.group(1) + remapped + packed.group(3)
    if register is None:
        text = _CONFIGURE_ENTITY.sub(lambda found: f"package_configure_entity_({found.group(1)}, {found.group(2)});", text)
    return text, target


def _write_if_changed(path: Path, data: bytes) -> None:
    if path.is_file() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def _drop_stale_include(include: Path) -> None:
    stale = include / "esphome" / "components"
    if stale.is_dir():
        shutil.rmtree(stale)


def _drop_stale_sources(source_root: Path, kept: set[Path]) -> None:
    if source_root.exists():
        for stale in [path for path in source_root.rglob("*") if path.is_file() and path not in kept]:
            stale.unlink()


def _include_only_headers() -> set[str]:
    from esphome.config import iter_components

    found: set[str] = set()
    for _, component in iter_components(CORE.config):
        package = component.module.__name__.replace(".", "/")
        found.update(f"{package}/{header}" for header in getattr(component.module, "PACKAGE_INCLUDE_ONLY_HEADERS", ()))
    return found


def _copy_sources(name: str, domains: set[str], libs: Path, kept: set[Path]) -> list[str]:
    from esphome.config import iter_components

    source_root = libs / name / "src"
    headers: list[str] = []
    for component_name, component in iter_components(CORE.config):
        if component_name.split(".")[0] not in domains and component_name.split(".")[-1] not in domains:
            continue
        core_sources = getattr(component.module, "PACKAGE_CORE_SOURCES", ())
        include_only = getattr(component.module, "PACKAGE_INCLUDE_ONLY_HEADERS", ())
        for resource in _all_resources(component):
            if resource.resource in core_sources:
                continue
            target = Path(resource.package.replace(".", "/")) / resource.resource
            destination = source_root / target
            with resource.path() as source:
                _write_if_changed(destination, Path(source).read_bytes())
            kept.add(destination)
            if target.suffix in (".h", ".hpp") and resource.resource not in include_only:
                headers.append(f'#include "{target.as_posix()}"')
    if CORE.data.get("package_manager_mqtt_in_package"):
        own = Path(__file__).parent
        sources = [own / "mqtt_link.cpp"]
        for source in sources:
            destination = source_root / "esphome" / "components" / "package_manager" / source.name
            _write_if_changed(destination, source.read_bytes())
            kept.add(destination)
    return headers


SETTER_ALIASES = {"address": ("i2c_address",), "i2c_id": ("i2c_bus",), "spi_id": ("spi_parent",),
                  "uart_id": ("uart_parent",), "broker": ("broker_address",), "port": ("broker_port",),
                  "cs_pin": ("cs_pin_number",), "pin": ("pin_number",), "power_pin": ("power_pin_number",),
                  "file_system": ("requested_file_system",), "i2s_lrclk_pin": ("lrclk_pin",),
                  "i2s_bclk_pin": ("bclk_pin",), "i2s_mclk_pin": ("mclk_pin",), "i2s_dout_pin": ("dout_pin",),
                  "i2s_din_pin": ("din_pin",), "deviceaddress": ("device_address",)}
SETTER_LITERALS = {"bool": r"(?:true|false)\)", "int": r"-?\d", "float": r"-?[\d.]", "time": r"\d", "string": r'"',
                   "secret": r'"'}
OPTION_TEXT_KINDS = ("string", "secret", "usb_list", "usb_modeswitch")


def _usb_blacklist_body(var: str) -> str:
    return (
        "static uint16_t pairs[32]; static uint32_t words[32]; uint8_t np = 0, ni = 0; const char *p = s; "
        "while (*p != '\\0') { char *e = nullptr; const uint32_t vid = std::strtoul(p, &e, 16); if (e == p || *e != ':') break; "
        "const char *q = e + 1; const uint32_t pid = std::strtoul(q, &e, 16); if (e == q) break; uint32_t n = 0; "
        "if (*e == ':') { const char *r = e + 1; n = std::strtoul(r, &e, 10); if (e == r || n > 32) break; } "
        "const uint32_t key = (vid << 16) | (pid & 0xFFFF); "
        "if (n == 0) { if (np < 16) { pairs[np * 2] = vid; pairs[np * 2 + 1] = pid; np++; } } "
        "else { uint8_t at = 0; while (at < ni && words[at * 2] != key) at++; "
        "if (at == ni && ni < 16) { words[ni * 2] = key; words[ni * 2 + 1] = 0; ni++; } "
        "if (at < ni) words[at * 2 + 1] |= 1u << (n - 1); } "
        "if (*e != ',') break; p = e + 1; } "
        f"{var}->set_blacklist(np != 0 ? pairs : nullptr, np); {var}->set_interface_blacklist(ni != 0 ? words : nullptr, ni);"
    )


def _usb_whitelist_body(var: str) -> str:
    return (
        "static uint32_t words[32]; uint8_t nw = 0; const char *p = s; "
        "while (*p != '\\0') { char *e = nullptr; const uint32_t vid = std::strtoul(p, &e, 16); if (e == p || *e != ':') break; "
        "const char *q = e + 1; const uint32_t pid = std::strtoul(q, &e, 16); if (e == q) break; uint32_t n = 0; "
        "if (*e == ':') { const char *r = e + 1; n = std::strtoul(r, &e, 10); if (e == r || n > 32) break; } "
        "const uint32_t key = (vid << 16) | (pid & 0xFFFF); uint8_t at = 0; while (at < nw && words[at * 2] != key) at++; "
        "if (at == nw && nw < 16) { words[nw * 2] = key; words[nw * 2 + 1] = 0; nw++; } "
        "if (at < nw) words[at * 2 + 1] |= n == 0 ? 0xFFFFFFFFu : 1u << (n - 1); "
        "if (*e != ',') break; p = e + 1; } "
        f"{var}->set_whitelist(nw != 0 ? words : nullptr, nw);"
    )


def _option_value(option: dict) -> str | None:
    kind = option["kind"]
    if kind in OPTION_TEXT_KINDS:
        return "s"
    if kind == "bool":
        return 'std::strcmp(v, "true") == 0'
    if kind == "int":
        return "std::strtol(v, nullptr, 0)"
    if kind == "float":
        return "std::strtof(v, nullptr)"
    if kind == "time":
        return "esphome::package_manager::option_ms(v)"
    if kind == "pin":
        return "static_cast<gpio_num_t>(v[0] == '-' ? -1 : std::atoi(v[0] == 'G' ? v + 4 : v))"
    return None


def _setter(option: dict, main_texts: list[str]) -> str | None:
    var = option.get("var")
    keys = (option["key"], *SETTER_ALIASES.get(option["key"], ()))
    candidates = [f"{var}->set_{key}(" for key in keys] if var else []
    if option.get("output_var"):
        candidates += [f"{option['output_var']}->set_{key}(" for key in keys]
    if option.get("outer") and option.get("parent"):
        candidates += [f"{option['outer']}->set_{option['parent']}_{key}(" for key in keys]
    literal = SETTER_LITERALS.get(option["kind"], "")
    found = next((c for c in candidates if any(re.search(re.escape(c) + literal, text) for text in main_texts)), None)
    if found is None and option.get("pin_inverted") and var:
        internal = re.escape(f"{var}->set_pin(") + r"(?:::)?GPIO_NUM_\d"
        if any(re.search(internal, text) for text in main_texts):
            found = f"{var}->set_inverted("
    return found


def _hub_pin_body(option: dict, index: int, body: str, main_texts: list[str], paths: set[str]) -> str:
    var = option.get("var")
    if not option.get("any_pin") or not var:
        return body
    pin = f"package_hub_pin_{index}_"
    if option["key"] == "pin":
        owner = next((m.group(1) for text in main_texts
                      for m in [re.search(rf"\b(\w+->set_\w+\()\s*{re.escape(var)}\s*\)", text)] if m), None)
        source, before = var, ""
    else:
        owner = f"{var}->set_{option['key']}("
        source = f"&package_hub_from_{index}_"
        before = (f"static esphome::InternalGPIOPin package_hub_from_{index}_; "
                  f"package_hub_from_{index}_.set_flags(esphome::gpio::FLAG_OUTPUT); ")
        inverted = f"{option['path']}_inverted"
        if inverted in paths:
            before += (f'char i[8]; package_hub_from_{index}_.set_inverted(host->setting_get(host->ctx, '
                       f'"{_value_key(inverted)}", i, sizeof(i)) > 0 && std::strcmp(i, "true") == 0); ')
    if owner is None:
        return body
    option["allowed"] = [*option["allowed"], "*"]
    return (f"{before}static esphome::package_manager::HubPin {pin}; "
            f"if ({pin}.take(v, {source})) {owner}&{pin}); "
            f"else if (std::strchr(v, ':') == nullptr) {{ {body} }}")


def _value_key(path: str) -> str:
    value = 2166136261
    for byte in path.encode("utf-8"):
        value = (value * 16777619) & 0xFFFFFFFF
        value ^= byte
    return f"v{value:08x}"


def _option_apply(options: list[dict], main_texts: list[str], external: dict[str, str]) -> tuple[
        list[str], list[str], dict[str, tuple[int, str]], list[str], list[str]]:
    from . import exports
    from .options import option_line

    lines: list[str] = []
    code: list[str] = []
    live: list[str] = []
    pins: list[str] = []
    names: dict[str, tuple[int, str]] = {}
    hashes: dict[str, int] = {}
    must_pins: set[str] = set()
    paths = {item["path"] for item in options}
    fram_prefixes = {item["path"][: -len("type")] for item in options
                     if item.get("typed") and item["key"] == "type" and item["path"].startswith("binary_storage.")
                     and str(item["value"]).upper() in ("FRAM", "I2C_FRAM")}
    for option in options:
        var = option.get("var")
        index = len(lines)
        body = None
        if option["kind"] == "usb_modeswitch":
            if var:
                body = f"{var}->set_mode_switches(s);"
        elif option.get("usb_quirks"):
            if var:
                body = f"{var}->set_device_quirks(s);"
        elif option.get("usb_list"):
            if var:
                body = _usb_whitelist_body(var) if option["key"] == "whitelist" else _usb_blacklist_body(var)
        elif option["kind"] == "ref":
            target = option["value"]
            if target in external and target not in CORE.data.get(KEY_BASE_IMPORTS, {}):
                wanted = hashes.setdefault(target, exports.type_hash(external[target]))
                option["allowed"] = sorted(
                    item for item, text in external.items() if hashes.setdefault(item, exports.type_hash(text)) == wanted
                )
                prefix = next(
                    (text[: text.index(f"({target})") + 1] for text in main_texts
                     if var and f"{var}->set_" in text and f"({target})" in text),
                    None,
                )
                if prefix is not None:
                    body = (f"auto *found = reinterpret_cast<decltype({target}{CORE_SUFFIX})>("
                            f"package_manager_query_id(v, {wanted}u)); if (found != nullptr) {prefix.strip()}(*found));")
        elif option["key"] == "enabled" and option.get("outer") and option.get("parent"):
            prefix = f"{option['outer']}->set_{option['parent']}_sensor("
            if not any(f"{prefix}{var})" in text for text in main_texts):
                continue
            body = f'if (std::strcmp(v, "false") == 0) {prefix}nullptr);'
        elif option["key"] == "name" and option["kind"] == "string":
            if any(re.search(rf"\bApp\.register_\w+\(\s*{re.escape(var or '')}\s*,", text) for text in main_texts):
                names[var] = (index, _value_key(option["path"]))
                body = ""
        else:
            setter = _setter(option, main_texts)
            if setter is not None and option.get("typed"):
                found = next((m.group(1) for text in main_texts
                              for m in [re.search(re.escape(setter) + r"([\w:]+)\)", text)] if m), None)
                if found is not None and found.endswith(option["value"]):
                    stem = found[: len(found) - len(option["value"])]
                    body = " ".join(
                        f'{"if" if i == 0 else "else if"} (std::strcmp(v, "{choice}") == 0) {setter}{stem}{choice});'
                        for i, choice in enumerate(option["allowed"])
                    )
            elif setter is not None and option["kind"] == "enum" and option.get("enum"):
                usable = {key: value for key, value in option["enum"].items()
                          if str(value) != str(key) or "::" in str(value) or re.fullmatch(r"-?[\d.]+", str(value))}
                option["allowed"] = [item for item in option["allowed"] if item in usable]
                body = " ".join(
                    f'{"if" if i == 0 else "else if"} (std::strcmp(v, "{key}") == 0) {setter}{value});'
                    for i, (key, value) in enumerate(usable.items())
                ) or None
            elif setter is not None and _option_value(option) is not None:
                body = f"{setter}{_option_value(option)});"
                if option["kind"] == "pin":
                    body = _hub_pin_body(option, index, body, main_texts, paths)
        if body is None and option.get("unset"):
            continue
        option["editable"] = body is not None
        key = _value_key(option["path"])
        if body and option["kind"] in OPTION_TEXT_KINDS:
            code.append(f'  {{ static char s[256]; if (host->setting_get(host->ctx, "{key}", s, sizeof(s)) > 0) '
                        f'{{ {body} }} }}')
        elif body:
            code.append(f'  if (host->setting_get(host->ctx, "{key}", v, sizeof(v)) > 0) {{ {body} }}')
        if body and option["kind"] == "usb_modeswitch":
            live.append(f'  if (std::strcmp(key, "{key}") == 0) {{ static char s[256]; '
                        f'if (package_host_->setting_get(package_host_->ctx, "{key}", s, sizeof(s)) <= 0) return 0; '
                        f'{body} return 1; }}')
        elif body and option.get("live") and option["kind"] not in OPTION_TEXT_KINDS:
            now = body.replace("if (found != nullptr) ", "if (found == nullptr) return 0; ")
            live.append(f'  if (std::strcmp(key, "{key}") == 0) {{ char v[256]; '
                        f'if (package_host_->setting_get(package_host_->ctx, "{key}", v, sizeof(v)) <= 0) return 0; '
                        f'{now} return 1; }}')
        if body and ((option.get("basic") and option.get("i2c_address") and option["value"] not in ("-", "?"))
                     or (option.get("basic") and option["key"] == "addressing_bits"
                         and option["path"][: -len("addressing_bits")] in fram_prefixes
                         and option["value"] not in ("-", "?"))
                     or (option.get("pin_inverted") and option["path"][: -len(".inverted")] in must_pins)):
            option["must_set"] = True
            option["value"] = "?"
            pins.append(f'  ok = ((host->setting_get != nullptr && host->setting_get(host->ctx, "{key}", v, sizeof(v)) > 0) '
                        f'|| esphome::package_manager::pin_claim({json.dumps(option["path"])}, nullptr, false)) && ok;')
        if body and option["kind"] == "pin":
            if option.get("basic") and option["value"] not in ("-", "?"):
                option["must_set"] = True
                option["value"] = "?"
            if option.get("must_set"):
                must_pins.add(option["path"])
            fallback = "nullptr" if option.get("must_set") else json.dumps(option["value"])
            pins.append(f'  ok = esphome::package_manager::pin_claim({json.dumps(option["path"])}, '
                        f'host->setting_get != nullptr && host->setting_get(host->ctx, "{key}", v, sizeof(v)) > 0 '
                        f'? v : {fallback}, {"true" if option.get("shared") and not option.get("must_set") else "false"}) && ok;')
        elif option["kind"] == "pin" and ":" in option["value"]:
            pins.append(f'  ok = esphome::package_manager::pin_claim({json.dumps(option["path"])}, '
                        f'{json.dumps(option["value"])}, true) && ok;')
        elif option["kind"] == "pin" and option["value"] not in ("-", "?"):
            pins.append(f'  esphome::package_manager::pin_claim({json.dumps(option["path"])}, '
                        f'{json.dumps(option["value"])}, true);')
        lines.append(option_line(option))
    return lines, code, names, live, pins


def _optional_guard(text: str, optional: set[str], feature_ids: dict[str, list[str]]) -> str:
    from . import cpp

    if not optional or _CREATES.match(text):
        return ""
    names = sorted(cpp.identifiers(cpp.outside_braces(text)) & optional)
    selected = [
        "(" + " || ".join(f"package_feature_({json.dumps(feature)})" for feature in feature_ids[item]) + ")"
        for item in names
        if feature_ids.get(item)
    ]
    return " && ".join([*selected, *(f"(*{item}{CORE_SUFFIX}) != nullptr" for item in names)])


def _feature_code(features: dict[str, Any] | None) -> tuple[list[str], list[str]]:
    if features is None:
        return ["[[maybe_unused]] static bool package_feature_(const char *id) { return false; }"], []
    size = len(",".join(features["ids"])) + 1
    code = [
        f"static char package_features_[{size}];",
        "[[maybe_unused]] static bool package_feature_listed_(const char *id) {",
        "  const size_t len = std::strlen(id);",
        "  for (const char *p = package_features_; *p != '\\0';) {",
        "    const char *end = p;",
        "    while (*end != '\\0' && *end != ',')",
        "      end++;",
        "    if (static_cast<size_t>(end - p) == len && std::strncmp(p, id, len) == 0)",
        "      return true;",
        "    p = *end == ',' ? end + 1 : end;",
        "  }",
        "  return false;",
        "}",
        "[[maybe_unused]] static bool package_feature_(const char *id) {",
        "  if (!package_feature_listed_(id))",
        "    return false;",
        *(
            f"  if (std::strcmp(id, {json.dumps(feature)}) == 0)\n    return "
            + " && ".join(f"package_feature_({json.dumps(other)})" for other in needed)
            + ";"
            for feature, needed in features.get("requires", {}).items()
        ),
        "  return true;",
        "}",
        "static void package_features_load_(const module_host_api_t *host) {",
        "  char selection[256];",
        f"  const char *text = {json.dumps(features['defaults'])};",
        '  if (host->setting_get != nullptr && host->setting_get(host->ctx, ".sel", selection, sizeof(selection)) >= 0)',
        "    text = selection;",
        "  size_t i = 0;",
        "  for (; text[i] != '\\0' && text[i] != ';' && i + 1 < sizeof(package_features_); i++)",
        "    package_features_[i] = text[i];",
        "  package_features_[i] = '\\0';",
        "}",
    ]
    return code, ["  package_features_load_(host);"]


def _write_package(name: str, target: str, owned: set[str], external: dict[str, str], core: dict[str, Any],
                   domains: set[str], depends: list[str], language_keys: list[str],
                   components: list[str] | None = None, optional_ids: set[str] | None = None,
                   features: dict[str, Any] | None = None, feature_ids: dict[str, list[str]] | None = None,
                   corepackage: bool = False) -> None:
    from esphome.cpp_generator import ExternProgmemAssignmentExpression, LineComment

    from . import cpp, exports

    libs = Path(os.environ[CORE_ENV]) / GLUE_DIR
    tables: dict[str, list[str]] = {}
    moved = set()
    for statement in CORE.global_statements:
        expression = getattr(statement, "expression", statement)
        if not isinstance(expression, ExternProgmemAssignmentExpression):
            continue
        owner = next((c for c in components or [] if str(expression.name).startswith(f"esphome::{c}::")), None)
        if owner is not None:
            tables.setdefault(owner, []).append(str(statement))
            moved.add(id(statement))
    for component, texts in tables.items():
        _write_if_changed(libs / f"{comp_package(component)}.tables.cpp", ("\n".join(texts) + "\n").encode("utf-8"))
    global_texts = [
        str(statement)
        for statement in CORE.global_statements
        if not isinstance(statement, LineComment) and id(statement) not in moved
    ]
    main_texts = [
        _TRAILING_COMMENT.sub(";", str(statement))
        for statement in CORE.main_statements
        if not isinstance(statement, LineComment)
    ]
    head = []
    for text in global_texts:
        if not _INCLUDE.match(text) or "\n" in text.strip() or any(i in text for i in _CORE_ONLY_INCLUDES):
            continue
        used = _USING_NAMESPACE.match(text)
        if used and used.group(1) in CORE.loaded_integrations:
            declaration = f"namespace esphome::{used.group(1)} {{}}"
            if declaration not in head:
                head.append(declaration)
        head.append(text)
    definitions = [text for text in global_texts if not _INCLUDE.match(text)]
    definitions += [
        str(statement)
        for statement in CORE.global_statements_after_includes
        if not isinstance(statement, LineComment)
    ]
    declared: dict[str, str] = {}
    for text in definitions:
        decl = cpp.declaration(text)
        if decl is not None:
            declared.setdefault(decl.group("name"), text)
    used: set[str] = set()
    for text in [*definitions, *main_texts]:
        used |= cpp.identifiers(text)
    imports = sorted(item for item in used if item in external and item not in declared)
    shared = {item: declared[item] for item in sorted(owned) if item in declared}
    replace = {item: f"(*{item}{CORE_SUFFIX})" for item in imports}

    def rename(text: str) -> str:
        local = set(_LOCAL_NAMES.findall(text))
        return cpp.replace_identifiers(text, lambda found: None if found in local else replace.get(found))

    base_imports = {item: base for item, base in CORE.data.get(KEY_BASE_IMPORTS, {}).items() if item in imports}
    imported = {
        item: f"static {base} *{item};" if (base := base_imports.get(item)) else external[item] for item in imports
    }
    pointers = [cpp.pointer_declaration(imported[item], item, f"{item}{CORE_SUFFIX}") for item in imports]
    if None in pointers:
        bad = [imports[i] for i, value in enumerate(pointers) if value is None]
        raise EsphomeError(f"package_manager: package '{name}' cannot import {', '.join(bad)}")
    optional_imports = {item for item in imports if item in (optional_ids or set())}
    null_objects = [cpp.null_declaration(imported[item], item, f"{item}__none") for item in sorted(optional_imports)]
    if None in null_objects:
        bad = [item for item, value in zip(sorted(optional_imports), null_objects) if value is None]
        raise EsphomeError(
            f"package_manager: package '{name}' cannot import {', '.join(bad)} optionally: not a pointer to an object"
        )
    singulars = _entity_singulars()
    pool = CORE.data.get("component_source_pool")
    source_names = {index: source for source, index in pool.sources.items()} if pool is not None else {}
    strings: list[tuple[int, str]] = []
    entities: list[tuple[str, str]] = []
    widgets: list[str] = []
    sourced: list[str] = []
    construct: list[str] = []
    components = 0
    for text in main_texts:
        component = _REGISTER_COMPONENT.search(text)
        if component is not None:
            source = source_names.get(int(component.group(2) or 0))
            if source is not None:
                construct.append(f"  esphome::component_source_add({rename(component.group(1))}, {json.dumps(source)});")
                sourced.append(component.group(1))
            if corepackage == "board":
                construct.append(
                    f"  if (App.core_package_starting()) App.register_core_component({component.group(1)}, "
                    f"esphome::HasLoopOverride<std::remove_pointer_t<decltype({component.group(1)})>>::value); "
                    f"else package_add_component_({component.group(1)});"
                )
                components += 1
            elif corepackage:
                construct.append(
                    f"  App.register_core_component({component.group(1)}, esphome::HasLoopOverride<"
                    f"std::remove_pointer_t<decltype({component.group(1)})>>::value);"
                )
            else:
                construct.append(f"  package_add_component_({component.group(1)});")
                components += 1
            continue
        created = _LV_CREATE.match(text)
        if created is not None and not (cpp.identifiers(created.group(2)) & set(declared)):
            deleter = "lv_group_delete" if re.match(r"\s*\w+\s*=\s*lv_group_create\(", text) else "lv_obj_delete"
            widgets.append(f"{deleter}({created.group(1)})")
        text, entity = _entity(text, core["pools"], strings, entities, singulars)
        guard = _optional_guard(text, optional_imports, feature_ids or {})
        construct.append(f"  if ({guard}) {{ {rename(text).strip()} }}" if guard else rename(text))
        if entity is not None:
            construct.append(
                f"  if (!esphome::package_manager::entity_key_free({rename(entity)}))\n    package_failed_ = true;"
            )
    objects = []
    for text in main_texts:
        placed = re.match(r"^\s*new\s*\(\s*(\w+)\s*\)", text)
        if placed is None or placed.group(1) not in declared:
            continue
        decl = cpp.declaration(declared[placed.group(1)])
        kind = re.sub(r"\s*\*\s*(const\s*)?$", "", decl.group("type").strip()) if decl is not None else ""
        if kind:
            objects.append((placed.group(1), kind))
    imports_code = "\n".join(
        f"  {item}{CORE_SUFFIX} = reinterpret_cast<decltype({item}{CORE_SUFFIX})>("
        f'package_manager_query_id("{base_imports.get(item, item)}", {exports.type_hash(imported[item])}u));\n'
        f"  if ({item}{CORE_SUFFIX} == nullptr)\n"
        + (
            f"    {item}{CORE_SUFFIX} = &{item}__none;\n"
            f"  else\n"
            f"    package_import_noted_((void **) (&{item}{CORE_SUFFIX}), (void *) (&{item}__none));"
            if item in optional_imports
            else "    return false;"
        )
        for item in imports
    )
    import_noted = (
        [
            "static void package_import_noted_(void **slot, void *none) {",
            "  esphome::note_registration([](void *s, void *n, void *) { *static_cast<void **>(s) = n; }, slot, none,",
            "                             *slot);",
            "  esphome::note_registration([](void *s, void *, void *) { esphome::note_registration_target_gone(s); }, slot,",
            "                             none, nullptr);",
            "}",
        ]
        if optional_imports
        else []
    )
    strings_code = "\n".join(
        f"  package_strings_[{slot}] = esphome::entity_string_add({category}, {json.dumps(text)});"
        for slot, (category, text) in enumerate(strings)
    )
    release_code = "\n".join(
        [f"  esphome::component_source_release({rename(var)});" for var in reversed(sourced)]
        + [
            f"  esphome::entity_string_release({category}, package_strings_[{slot}]);"
            for slot, (category, _text) in enumerate(strings)
        ]
    )
    unregister_code = "\n".join(f"  App.unregister_{singular}({rename(var)});" for singular, var in reversed(entities))
    destroy_code = "\n".join(
        f"  std::destroy_at(reinterpret_cast<{kind} *>({var}));" for var, kind in reversed(objects)
    )
    aliases = _base_aliases(shared)
    id_rows = sorted(
        [(item, f"&{item}", exports.type_hash(text)) for item, text in shared.items()]
        + [(base, f"&{item}__as{index}", exports.type_hash(f"static {base} *{item};"))
           for index, (item, base) in enumerate(aliases)]
    )
    alias_pointers = [f"static {base} *{item}__as{index} = nullptr;" for index, (item, base) in enumerate(aliases)]
    construct += [f"  {item}__as{index} = {item};" for index, (item, _base) in enumerate(aliases)]
    ids_table = (
        [
            *alias_pointers,
            "static const esphome::package_manager::IdEntry package_ids_[] = {",
            *(f'    {{"{name_}", (void *) {address}, {hashed}u}},' for name_, address, hashed in id_rows),
            "};",
        ]
        if id_rows
        else ["static const esphome::package_manager::IdEntry *const package_ids_ = nullptr;"]
    )
    option_lines, option_code, option_names, option_live, option_pins = _option_apply(
        CORE.data.get("package_manager_option_list", []), main_texts, external
    )
    option_code = [rename(text) for text in option_code]
    option_live = [rename(text) for text in option_live]
    for i, text in enumerate(construct):
        for var, (index, key) in option_names.items():
            register = re.search(rf"\bApp\.register_\w+\(\s*{re.escape(var)}\s*,\s*", text)
            literal = register and re.match(r'ESPHOME_PSTR\(\s*"(?:[^"\\]|\\.)*"\s*\)|"(?:[^"\\]|\\.)*"',
                                            text[register.end():])
            if literal:
                end = register.end() + literal.end()
                construct[i] = (
                    text[: register.end()]
                    + f'package_text_("{key}", package_name_{index}_, sizeof(package_name_{index}_), '
                    + text[register.end():end] + ")" + text[end:]
                )
                break
    name_buffers = [f"static char package_name_{index}_[64];" for index, _key in option_names.values()]
    feature_code, feature_init = _feature_code(features)
    glue = "\n".join(
        [
            '#include "esphome.h"',
            "#include <memory>",
            "using namespace esphome;",
            *dict.fromkeys([*core.get("head", []), *head]),
            '#include "esphome/components/package_manager/ids.h"',
            '#include "esphome/components/package_manager/module_abi.h"',
            '#include "esphome/components/package_manager/options.h"',
            '#include "esphome/components/package_manager/pin_hub.h"',
            "",
            '__attribute__((visibility("hidden"))) void *__dso_handle = &__dso_handle;',
            *pointers,
            *null_objects,
            *feature_code,
            "",
            *(rename(text) for text in definitions),
            "",
            f"static esphome::Component *package_components_[{max(1, components)}];",
            "static size_t package_component_count_ = 0;",
            f"static uint8_t package_strings_[{max(1, len(strings))}];",
            *ids_table,
            "static void package_add_component_(esphome::Component *component) {",
            "  package_components_[package_component_count_++] = component;",
            "}",
            "static const module_host_api_t *package_host_ = nullptr;",
            *name_buffers,
            "[[maybe_unused]] static const char *package_text_(const char *key, char *buf, size_t len, const char *fallback) {",
            "  if (package_host_ != nullptr && package_host_->setting_get != nullptr &&",
            "      package_host_->setting_get(package_host_->ctx, key, buf, len) > 0)",
            "    return buf;",
            "  return fallback;",
            "}",
            *import_noted,
            "static bool package_import_() {",
            imports_code,
            "  return true;",
            "}",
            "static bool package_failed_ = false;",
            "static bool package_construct_() {",
            strings_code,
            *construct,
            "  return !package_failed_;",
            "}",
            "static void package_undo_() {",
            "  esphome::package_manager::unregister_ids(package_ids_);",
            unregister_code,
            *(f"  {widget};" for widget in reversed(widgets)),
            release_code,
            destroy_code,
            "  package_component_count_ = 0;",
            "}",
            "static void package_options_(const module_host_api_t *host) {",
            "  if (host->setting_get == nullptr)",
            "    return;",
            "  char v[256];",
            *option_code,
            "}",
            "static bool package_pins_([[maybe_unused]] const module_host_api_t *host) {",
            "  bool ok = esphome::package_manager::pin_claim(nullptr, nullptr, false);",
            *(["  char v[256];"] if option_pins else []),
            *option_pins,
            "  return ok;",
            "}",
            'extern "C" MODULE_EXPORT uint32_t module_option(const char *key) {',
            "  if (package_host_ == nullptr || package_host_->setting_get == nullptr)",
            "    return 0;",
            *option_live,
            "  return 0;",
            "}",
            'extern "C" MODULE_EXPORT uint32_t module_init(const module_host_api_t *host) {',
            "  if (host == nullptr || host->abi_version != ESPHOME_MODULE_ABI_VERSION || !package_import_())",
            "    return 0;",
            "  package_host_ = host;",
            *feature_init,
            "  if (!package_pins_(host))",
            "    return 0;",
            "  if (!package_construct_()) {",
            "    package_undo_();",
            "    return 0;",
            "  }",
            "  package_options_(host);",
            f"  if (!esphome::package_manager::register_ids(package_ids_, package_ids_, {len(id_rows)})) {{",
            "    package_undo_();",
            "    return 0;",
            "  }",
            "  for (size_t i = 1; i < package_component_count_; i++) {",
            "    esphome::Component *component = package_components_[i];",
            "    size_t j = i;",
            "    for (; j > 0 && package_components_[j - 1]->get_actual_setup_priority() <",
            "                       component->get_actual_setup_priority();",
            "         j--)",
            "      package_components_[j] = package_components_[j - 1];",
            "    package_components_[j] = component;",
            "  }",
            "  return ESPHOME_MODULE_ABI_VERSION;",
            "}",
            "static bool package_ready_ = false;",
            'extern "C" MODULE_EXPORT void module_loop(void) {',
            "  size_t i = 0;",
            "  for (; i < package_component_count_; i++) {",
            "    package_components_[i]->enable_pending_loop();",
            "    package_components_[i]->call();",
            "    if (!package_components_[i]->can_proceed() && !package_components_[i]->is_failed())",
            "      break;",
            "  }",
            "  if (i == package_component_count_)",
            "    package_ready_ = true;",
            "}",
            'extern "C" MODULE_EXPORT uint32_t module_ready(void) { return package_ready_ ? 1 : 0; }',
            'extern "C" MODULE_EXPORT uint32_t module_components(void ***list) {',
            "  *list = reinterpret_cast<void **>(package_components_);",
            "  return static_cast<uint32_t>(package_component_count_);",
            "}",
            "static bool package_shut_down_ = false;",
            'extern "C" MODULE_EXPORT uint32_t module_stop(void) {',
            "  if (!package_shut_down_) {",
            "    for (size_t i = package_component_count_; i > 0; i--)",
            "      package_components_[i - 1]->on_shutdown();",
            "    package_shut_down_ = true;",
            "  }",
            "  for (size_t i = package_component_count_; i > 0; i--) {",
            "    if (!package_components_[i - 1]->teardown())",
            "      return 0;",
            "  }",
            "  for (size_t i = 0; i < package_component_count_; i++)",
            "    App.scheduler.cancel_component(package_components_[i]);",
            "  package_shut_down_ = false;",
            "  return 1;",
            "}",
            'extern "C" MODULE_EXPORT void module_deinit(void) {',
            "  package_undo_();",
            "  package_ready_ = false;",
            "}",
            "",
        ]
    )
    _write_if_changed(libs / f"{name}.lib.cpp", glue.encode("utf-8"))
    kept: set[Path] = set()
    headers = _copy_sources(name, domains, libs, kept)
    allowed = {dep for dep in depends if dep.startswith("comp_")}
    for dep in depends:
        if (libs / dep / COMP_DEPS_FILE).is_file():
            allowed |= set((libs / dep / COMP_DEPS_FILE).read_text(encoding="utf-8").split())
    _write_if_changed(libs / name / COMP_DEPS_FILE, "\n".join(sorted(allowed)).encode("utf-8"))
    copied: set[Path] = set()
    include_only = _include_only_headers()
    for dep in depends:
        dep_root = libs / dep / "src"
        for header in dep_root.rglob("*"):
            if header.suffix in (".h", ".hpp"):
                destination = libs / name / "src" / header.relative_to(dep_root)
                if destination not in copied:
                    _write_if_changed(destination, header.read_bytes())
                    copied.add(destination)
                kept.add(destination)
                if header.relative_to(dep_root).as_posix() in include_only:
                    continue
                parts = header.relative_to(dep_root).parts
                other = comp_package(parts[2]) if len(parts) > 3 and parts[:2] == ("esphome", "components") else None
                if other is None or other in allowed or not (libs / other).is_dir():
                    headers.append(f'#include "{header.relative_to(dep_root).as_posix()}"')
    _drop_stale_sources(libs / name / "src", kept)
    include = libs / name / "include"
    (include / "esphome" / "core").mkdir(parents=True, exist_ok=True)
    _drop_stale_include(include)
    core_defines = set(core["defines"])
    core_defines_h = (Path(os.environ[CORE_ENV]) / "src" / "esphome" / "core" / "defines.h").as_posix()
    extra = []
    for line in exports.define_lines():
        if line in core_defines:
            continue
        macro = line.split()[1].split("(")[0]
        extra += [f"#ifndef {macro}", line, "#endif"]
    _write_if_changed(
        include / "esphome" / "core" / "defines.h",
        "\n".join(
            [
                "#pragma once",
                f'#include "{core_defines_h}"',
                *(
                    f'#include "{(libs / dep / "include" / "esphome" / "core" / "defines.h").as_posix()}"'
                    for dep in depends
                    if dep.startswith("comp_")
                    or (libs / dep / "include" / "esphome" / "core" / "defines.h").is_file()
                ),
                *extra,
                "",
            ]
        ).encode("utf-8"),
    )
    core_header = (Path(os.environ[CORE_ENV]) / "src" / "esphome.h").as_posix()
    _write_if_changed(
        include / "esphome.h",
        ("#pragma once\n" + f'#include "{core_header}"\n' + "\n".join(dict.fromkeys(headers)) + "\n").encode("utf-8"),
    )
    (libs / f"{name}.exports.json").write_text(json.dumps(shared, indent=1) + "\n", encoding="utf-8")
    from esphome.components import storage

    item = {
        "package": name,
        "version": "0+" + hashlib.sha256(Path(target).read_bytes()).hexdigest()[:8],
        "glue": str(libs / f"{name}.lib.cpp"),
        "include": str(include),
        "sources": str(libs / name / "src"),
        "components": sorted(domains),
        "ids": [f"{base_imports.get(item, item)} {exports.type_hash(imported[item])}" for item in imports],
        "optional_ids": sorted(base_imports.get(item, item) for item in optional_imports),
        "properties": exports.properties(),
        "language_keys": list(language_keys),
        "platform_counts": dict(CORE.platform_counts),
        "file_packages": CORE.data.get(KEY_FILE_PACKAGES, []),
        "log_listeners": CORE.data.get("logger", {}).get("log_listeners", 0),
        "logger_level_listeners": bool(CORE.data.get("logger", {}).get("level_listeners", False)),
        "storage_devices": storage.requested_storage_devices(),
        "core_counts": _core_counts(),
        "slot_counts": pass_slot_counts(),
        "options": option_lines,
        "manager_api": bool(CORE.data.get("package_manager_mqtt_in_package")),
    }
    (libs / f"{name}.item.json").write_text(json.dumps(item, indent=1) + "\n", encoding="utf-8")


def _pass_main(pass_yaml: str) -> int:
    import logging

    from esphome.config import read_config
    from esphome.const import Toolchain

    logging.basicConfig(level=logging.INFO, format="%(levelname)s %(message)s")
    payload = json.loads(sys.stdin.read())
    libs = Path(os.environ[CORE_ENV]) / GLUE_DIR
    CORE.config_path = Path(pass_yaml)
    if os.environ.get(TOOLCHAIN_ENV):
        CORE.toolchain = Toolchain(os.environ[TOOLCHAIN_ENV])
    config = read_config({}, skip_external_update=True)
    if config is None:
        return 2
    CORE.config = config
    return _pass_all(libs, payload["plan"], payload["language"])


LANGUAGE_FILE = "language_keys.json"
_OWNER: contextvars.ContextVar[Any] = contextvars.ContextVar("package_manager_owner", default=None)
_SWAPPED = (
    "data", "build_path", "variables", "main_statements", "main_units", "global_statements",
    "global_statements_after_includes", "platformio_libraries", "build_flags", "cmake_args", "cxx_build_flags",
    "build_unflags", "cpp_standard", "defines", "platformio_options", "component_ids", "platform_counts", "unique_ids",
)


def _swapped(name: str) -> property:
    def get(self: Any) -> Any:
        package = _OWNER.get()
        return self.__dict__[name] if package is None else package.state[name]

    def put(self: Any, value: Any) -> None:
        package = _OWNER.get()
        if package is None:
            self.__dict__[name] = value
        else:
            package.state[name] = value

    return property(get, put)


class _Variables(dict):
    def __init__(self, own: dict[Any, Any], deps: list[tuple[set[str], dict[Any, Any]]]) -> None:
        super().__init__(own)
        self.deps = deps

    def _dep(self, key: Any) -> dict[Any, Any] | None:
        name = getattr(key, "id", key)
        for owned, variables in self.deps:
            if name in owned and dict.__contains__(variables, key):
                return variables
        return None

    def __contains__(self, key: Any) -> bool:
        return dict.__contains__(self, key) or self._dep(key) is not None

    def __getitem__(self, key: Any) -> Any:
        if dict.__contains__(self, key):
            return dict.__getitem__(self, key)
        variables = self._dep(key)
        if variables is None:
            raise KeyError(key)
        return dict.__getitem__(variables, key)

    def get(self, key: Any, default: Any = None) -> Any:
        return self[key] if key in self else default

    def items(self) -> list[tuple[Any, Any]]:
        found = list(dict.items(self))
        for owned, variables in self.deps:
            found += [
                (key, value)
                for key, value in dict.items(variables)
                if getattr(key, "id", key) in owned and not dict.__contains__(self, key)
            ]
        return found

    def keys(self) -> list[Any]:
        return [key for key, _value in self.items()]

    def values(self) -> list[Any]:
        return [value for _key, value in self.items()]

    def __iter__(self) -> Any:
        return iter(self.keys())

    def __len__(self) -> int:
        return len(self.items())


class _Keys(list):
    def append(self, text: Any) -> None:
        super().append(text)
        package = _OWNER.get()
        if package is not None:
            package.language.append(text)


class _Package:
    def __init__(self, entry: dict[str, Any], target: str, owned: set[str], state: dict[str, Any]) -> None:
        self.entry = entry
        self.name = entry["name"]
        self.target = target
        self.owned = owned
        self.state = state
        self.language: list[str] = []
        self.waited: set[Any] = set()
        self.jobs: list[tuple[str, Any, Any]] = []
        self.domains: set[str] = set()


class _Memo(dict):
    def __init__(self, base: dict[Any, Any]) -> None:
        super().__init__()
        self.base = base

    def get(self, key: Any, default: Any = None) -> Any:
        if dict.__contains__(self, key):
            return dict.__getitem__(self, key)
        return self.base.get(key, default)

    def __contains__(self, key: Any) -> bool:
        return dict.__contains__(self, key) or key in self.base

    def __getitem__(self, key: Any) -> Any:
        if dict.__contains__(self, key):
            return dict.__getitem__(self, key)
        return self.base[key]


class _Data(MutableMapping):
    def __init__(self, base: dict[Any, Any], shared: dict[int, Any]) -> None:
        self.base = base
        self.memo = _Memo(shared)
        self.own: dict[Any, Any] = {}
        self.gone: set[Any] = set()

    def _in_base(self, key: Any) -> bool:
        return key in self.base and key not in self.gone

    def __getitem__(self, key: Any) -> Any:
        if key not in self.own:
            if not self._in_base(key):
                raise KeyError(key)
            self.own[key] = _copied(key, self.base[key], self.memo)
        return self.own[key]

    def __setitem__(self, key: Any, value: Any) -> None:
        self.own[key] = value
        self.gone.discard(key)

    def __delitem__(self, key: Any) -> None:
        if key not in self.own and not self._in_base(key):
            raise KeyError(key)
        self.own.pop(key, None)
        self.gone.add(key)

    def __contains__(self, key: Any) -> bool:
        return key in self.own or self._in_base(key)

    def __iter__(self) -> Any:
        return iter([*self.own, *(key for key in self.base if key not in self.own and key not in self.gone)])

    def __len__(self) -> int:
        return sum(1 for _key in self)


def _package_state(base: dict[str, Any], shared: dict[int, Any], variables: _Variables) -> dict[str, Any]:
    state = {}
    for name in _SWAPPED:
        value = base[name]
        if name == "variables":
            value = variables
        elif name == "data":
            value = _Data(value, shared)
        elif name in ("platformio_libraries", "unique_ids"):
            value = copy.deepcopy(value)
        elif isinstance(value, (list, set, dict)):
            value = copy.copy(value)
        state[name] = value
    return state


def _containers(value: Any, memo: dict[int, Any]) -> Any:
    if id(value) in memo:
        return memo[id(value)]
    if isinstance(value, dict):
        result = copy.copy(value)
        memo[id(value)] = result
        for key in list(result):
            result[key] = _containers(result[key], memo)
    elif isinstance(value, list):
        result = copy.copy(value)
        memo[id(value)] = result
        result[:] = [_containers(item, memo) for item in result]
    elif isinstance(value, (set, frozenset, tuple)):
        result = type(value)(_containers(item, memo) for item in value)
        memo[id(value)] = result
    else:
        return value
    return result


def _copied(key: Any, value: Any, memo: dict[int, Any]) -> Any:
    attempt = _Memo(memo)
    try:
        result = copy.deepcopy(value, attempt)
    except RecursionError:
        attempt = _Memo(memo)
        result = _containers(value, attempt)
    except Exception as error:
        raise EsphomeError(f"package_manager: CORE.data['{key}'] cannot be copied per package: {error}") from error
    dict.update(memo, attempt)
    return result


def _pass_all(libs: Path, plan: list[dict[str, Any]], language: list[str]) -> int:
    import logging

    core = json.loads((libs / "core.json").read_text(encoding="utf-8"))
    PACKAGE_DOCUMENTS.update(
        str(Path(entry[CONF_FILE]).resolve())
        for entry in (CORE.config.get("package_manager") or {}).get("packages", {}).values()
    )
    register_documents([Path(document) for document in PACKAGE_DOCUMENTS])
    table = {"keys": _Keys(language), "index": {text: i for i, text in enumerate(language)}}
    CORE.data["runtime_language"] = table
    base_plan = _base_plan(set(core["ids"]))
    owners = _owners()
    base = {name: CORE.__dict__[name] for name in _SWAPPED}
    shared = {id(table): table}
    nodes: list[Any] = [CORE.config]
    while nodes:
        node = nodes.pop()
        if id(node) in shared:
            continue
        shared[id(node)] = node
        if isinstance(node, dict):
            nodes.extend(node.keys())
            nodes.extend(node.values())
        elif isinstance(node, (list, tuple, set, frozenset)):
            nodes.extend(node)
    CORE.__class__ = type("PackageCore", (type(CORE),), {name: _swapped(name) for name in _SWAPPED})
    for attribute in ("_get_variable_generator", "_get_variable_with_full_id_generator"):

        def tracking(id_, original=getattr(CORE, attribute)):
            package = _OWNER.get()
            if package is not None:
                package.waited.add(id_)
            return original(id_)

        setattr(CORE, attribute, tracking)
    packages: dict[str, _Package] = {}
    for entry in plan:
        package = _prepare(entry, plan, core, base, shared, packages, base_plan, libs, owners)
        if package is None:
            return 3
        packages[package.name] = package
    CORE.event_loop.max_steps *= max(1, len(packages))
    try:
        CORE.flush_tasks()
    except EsphomeError:
        for package in packages.values():
            dep_owned = set().union(*(packages[dep].owned for dep in package.entry["depends"] if dep in packages))
            for item in sorted({item.id for item in package.waited if item not in package.state["variables"]}):
                reason = "owned by the package, never created" if item in package.owned else (
                    "declared in the core without an exported declaration"
                    if item not in core["ids"] and item not in dep_owned
                    else "external"
                )
                logging.error("package '%s': id '%s' never resolved (%s)", package.name, item, reason)
        raise
    rc = 0
    for number, package in enumerate(packages.values(), 1):
        _progress(number, len(packages), package.name)
        token = _OWNER.set(package)
        try:
            rc = _finish(package, plan, core, base_plan, libs)
        finally:
            _OWNER.reset(token)
        if rc:
            return rc
    (libs / LANGUAGE_FILE).write_text(json.dumps(list(table["keys"])), encoding="utf-8")
    return rc


def _prepare(entry: dict[str, Any], plan: list[dict[str, Any]], core: dict[str, Any], base: dict[str, Any],
             shared: dict[int, Any], packages: dict[str, _Package], base_plan: tuple[Any, Any, Any],
             libs: Path, owners: dict[str, set[str]]) -> _Package | None:
    import logging

    from esphome import yaml_util
    from esphome.__main__ import _wrap_to_code
    from esphome.const import CONF_SAFE_MODE, KEY_PAST_SAFE_MODE
    from esphome.cpp_generator import MockObj

    from . import cpp

    name = entry["name"]
    core_ids: dict[str, str] = core["ids"]
    core_domains = set(core["domains"])
    target = str(Path(entry["document"]).resolve())
    owns = set(entry.get("owns", []))
    owned = owners.get(target, set()) | {
        declared.id for declared, path in CORE.config.declare_ids if path and path[0] in owns
    }
    deps = [packages[dep] for dep in entry["depends"] if dep in packages]
    variables = _Variables(base["variables"], [(dep.owned, dep.state["variables"]) for dep in deps])
    package = _Package(entry, target, owned, _package_state(base, shared, variables))
    token = _OWNER.set(package)
    try:
        mqtt = CORE.config.get("mqtt") or {}
        CORE.data["package_manager_core_domains"] = core_domains
        CORE.data[KEY_PASS_NAME] = name
        CORE.data.setdefault(CONF_SAFE_MODE, {})[KEY_PAST_SAFE_MODE] = True
        publish = [item for item in mqtt.get("_publish", []) if item[0].id in owned and "mqtt" in core_domains]
        CORE.data["package_manager_owned"] = {ID(item) for item in owned}
        domains, triggers, jobs = _select(target, core_domains, owns)
        foreign = {component for other in plan for component in other["components"]} - set(entry.get("components", []))
        foreign_owned = {component for other in plan for component in other.get("owns", [])} - owns
        CORE.data[KEY_FOREIGN_OWNED] = foreign_owned
        domains -= foreign
        jobs = [
            job
            for job in jobs
            if job[0] in EXTEND
            or (
                job[0] not in foreign_owned
                and job[0].split(".")[0] not in foreign
                and job[0].split(".")[-1] not in foreign
            )
        ]
        if not owned and not jobs and not triggers:
            logging.error("package '%s' declares nothing (%s)", name, target)
            return None
        manager = CORE.config.get("package_manager") or {}
        if (
            "mqtt" in domains
            and _whole_domain("mqtt", target)
            and "package_manager" in core_domains
            and manager.get("mqtt", True)
        ):
            CORE.data["package_manager_mqtt_in_package"] = True
            CORE.add_job(_package_manager_mqtt, manager["id"])
        base_imports, CORE.data[KEY_BASE_MEMBERS], CORE.data[KEY_BASE_KINDS] = base_plan
        dep_owned = set().union(*(dep.owned for dep in deps))
        pending = {item: base_class for item, base_class in base_imports.items() if item not in core_ids}
        base_domains = {
            base_class.split("::")[-2]
            for item, base_class in pending.items()
            if "::" in base_class and item not in dep_owned
        }
        if base_domains - core_domains:
            from esphome.config import iter_component_configs

            present = {job[0] for job in jobs}
            jobs += [
                (job_name, component, conf)
                for job_name, component, conf in iter_component_configs(CORE.config)
                if job_name in base_domains - core_domains and job_name not in present and component.to_code is not None
            ]
        CORE.build_path = libs / name / "pass"
        for declared, _path in CORE.config.declare_ids:
            if declared.id in owned:
                continue
            if declared.id in core_ids:
                text = core_ids[declared.id]
            elif declared.id in pending:
                text = f"static {pending[declared.id]} *{declared.id};"
            else:
                continue
            decl = cpp.declaration(text)
            pointer = decl is not None and decl.group("type").replace("const", "").strip().endswith("*")
            CORE.register_variable(declared, MockObj(declared.id, "->" if pointer else "."))
        if "lvgl" in CORE.loaded_integrations:
            from esphome.components.lvgl.types import lvgl_ns
            from esphome.cpp_generator import add_global

            add_global(lvgl_ns.using)
        if triggers:
            CORE.add_job(_triggers_to_code, triggers)
        core_triggers = _core_trigger_parts(target, core_domains)
        if core_triggers:
            CORE.add_job(_core_triggers_to_code, core_triggers)
        if publish:
            CORE.add_job(_publish_to_code, mqtt["id"], publish)
        for job_name, component, conf in jobs:
            CORE.add_job(_wrap_to_code(job_name, component, yaml_util), conf)
        package.jobs = jobs
        package.domains = domains
        return package
    finally:
        _OWNER.reset(token)


def _finish(package: _Package, plan: list[dict[str, Any]], core: dict[str, Any], base_plan: tuple[Any, Any, Any],
            libs: Path) -> int:
    import logging

    entry = package.entry
    name = package.name
    depends = entry["depends"]
    optional = entry.get("optional", [])
    features = entry.get("features")
    components = entry.get("components", [])
    external: dict[str, str] = dict(core["ids"])
    certain = set(external)
    feature_depends = (features or {}).get("depends") or {}
    feature_ids: dict[str, list[str]] = {}
    for dep in depends:
        exported = json.loads((libs / f"{dep}.exports.json").read_text(encoding="utf-8"))
        external.update(exported)
        if dep not in (optional or []):
            certain.update(exported)
            continue
        for feature, members in feature_depends.items():
            if dep in members:
                for item in exported:
                    feature_ids.setdefault(item, []).append(feature)
    optional_ids = set(external) - certain
    feature_ids = {item: named for item, named in feature_ids.items() if item in optional_ids}
    base_imports = base_plan[0]
    CORE.data[KEY_BASE_IMPORTS] = {
        item: base
        for item, base in base_imports.items()
        if item not in external or _declared_kind(external[item]) == CORE.data[KEY_BASE_KINDS].get(item)
    }
    for item, base in CORE.data[KEY_BASE_IMPORTS].items():
        if item in external:
            continue
        external[item] = f"static {base} *{item};"
        optional_ids.add(item)
        homes = {
            _declaring_document(declared, path)
            for declared, path in CORE.config.declare_ids
            if declared.id in CORE.data[KEY_BASE_MEMBERS].get(base, ())
        }
        common: set[str] | None = None
        for other in plan:
            if other["document"] in homes:
                common = set(other["depends"]) if common is None else common & set(other["depends"])
        named = [feature for feature, members in feature_depends.items() if common and common & set(members)]
        if named:
            feature_ids[item] = named
    from .options import package_options

    manager = CORE.config.get("package_manager") or {}
    basic = set((manager.get("packages") or {}).get(name, {}).get(CONF_BASIC_OPTIONS, []))
    option_list = [option for option in package_options(package.jobs)
                   if not option.get("pin_inverted") or option["path"] in basic]
    for option in option_list:
        option["basic"] = option["path"] in basic
        if "io_expander" in components:
            option["any_pin"] = False
    unknown = sorted(basic - {option["path"] for option in option_list})
    CORE.data["package_manager_option_list"] = option_list
    platform_parts = list(entry.get("platforms", []))
    _write_package(name, package.target, package.owned, external, core, package.domains - set(components), depends,
                   package.language, [*components, *platform_parts], optional_ids, features, feature_ids,
                   entry.get("corepackage", False))
    fixed = sorted(option["path"] for option in option_list if option["basic"] and not option.get("editable"))
    if unknown:
        logging.error("package '%s': basic_options without such an option: %s", name, ", ".join(unknown))
    if fixed:
        logging.error("package '%s': basic_options that cannot be changed on the device: %s", name, ", ".join(fixed))
    return 1 if unknown or fixed else 0


if __name__ == "__main__":
    sys.exit(_pass_main(sys.argv[1]))
