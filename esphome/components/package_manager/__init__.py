import base64
import binascii
import logging
from pathlib import Path
import re

from esphome import automation
import esphome.codegen as cg
from esphome.components.esp32 import add_idf_component
from esphome.components.storage import request_storage_device, request_storage_worker
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.const import (
    CONF_API,
    CONF_FILE,
    CONF_ID,
    CONF_MQTT,
    CONF_NAME,
    CONF_NUMBER,
    CONF_ON_IDLE,
    CONF_ON_UPDATE,
    CONF_PACKAGES,
    CONF_SOURCE,
    CONF_TARGET,
    CONF_TEXT,
    CONF_URL,
    CONF_VALUE,
    CONF_VERSION,
)
from esphome.core import CORE
from esphome.helpers import cpp_string_escape
from esphome.coroutine import CoroPriority, coroutine_with_priority

from . import build

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["storage"]

LIB_BUILDER_NAME = "package_manager_lib_builder"
LIB_BUILDER_PATH = Path(__file__).parent / LIB_BUILDER_NAME


def AUTO_LOAD(config):
    loads = ["sha256", "json"]
    if config and config.get(CONF_PACKAGES):
        loads += build.entity_domains()
    if config and config.get(CONF_HTTP_REQUEST_ID):
        loads += ["noise", "binary_storage"]
    return loads


package_manager_ns = cg.esphome_ns.namespace("package_manager")
PackageManager = package_manager_ns.class_("PackageManager", cg.Component)
SettingsTarget = package_manager_ns.enum("SettingsTarget", is_class=True)

LoadAction = package_manager_ns.class_("LoadAction", automation.Action, cg.Parented.template(PackageManager))
InstallAction = package_manager_ns.class_("InstallAction", automation.Action, cg.Parented.template(PackageManager))
EnableAction = package_manager_ns.class_("EnableAction", automation.Action, cg.Parented.template(PackageManager))
RecoveryAction = package_manager_ns.class_("RecoveryAction", automation.Action, cg.Parented.template(PackageManager))
RunningCondition = package_manager_ns.class_(
    "RunningCondition", automation.Condition, cg.Parented.template(PackageManager)
)
InstalledChangeTrigger = package_manager_ns.class_("InstalledChangeTrigger", automation.Trigger.template())
InstalledChangePendingCondition = package_manager_ns.class_(
    "InstalledChangePendingCondition", automation.Condition, cg.Parented.template(PackageManager)
)
InstalledChangeSeenAction = package_manager_ns.class_(
    "InstalledChangeSeenAction", automation.Action, cg.Parented.template(PackageManager)
)
CONF_ON_INSTALLED_CHANGE = "on_installed_change"
CONF_ALL = "all"
BootSettledCondition = package_manager_ns.class_(
    "BootSettledCondition", automation.Condition, cg.Parented.template(PackageManager)
)
BootCompleteCondition = package_manager_ns.class_(
    "BootCompleteCondition", automation.Condition, cg.Parented.template(PackageManager)
)
FirstInstallCondition = package_manager_ns.class_(
    "FirstInstallCondition", automation.Condition, cg.Parented.template(PackageManager)
)
RestoreReadAction = package_manager_ns.class_(
    "RestoreReadAction", automation.Action, cg.Parented.template(PackageManager)
)
RestoreSeenAction = package_manager_ns.class_(
    "RestoreSeenAction", automation.Action, cg.Parented.template(PackageManager)
)
RemoveAction = package_manager_ns.class_("RemoveAction", automation.Action, cg.Parented.template(PackageManager))
CallAction = package_manager_ns.class_("CallAction", automation.Action)
CallCondition = package_manager_ns.class_("CallCondition", automation.Condition)
InstalledCondition = package_manager_ns.class_(
    "InstalledCondition", automation.Condition, cg.Parented.template(PackageManager)
)
RecordsAction = package_manager_ns.class_("RecordsAction", automation.Action, cg.Parented.template(PackageManager))
RecordReadAction = package_manager_ns.class_(
    "RecordReadAction", automation.Action, cg.Parented.template(PackageManager)
)
RecordSaveAction = package_manager_ns.class_(
    "RecordSaveAction", automation.Action, cg.Parented.template(PackageManager)
)
RecordRemoveAction = package_manager_ns.class_(
    "RecordRemoveAction", automation.Action, cg.Parented.template(PackageManager)
)
PackageReadAction = package_manager_ns.class_(
    "PackageReadAction", automation.Action, cg.Parented.template(PackageManager)
)
WatchAction = package_manager_ns.class_("WatchAction", automation.Action, cg.Parented.template(PackageManager))
OptionsReadAction = package_manager_ns.class_(
    "OptionsReadAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionsSaveAction = package_manager_ns.class_(
    "OptionsSaveAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionSectionsAction = package_manager_ns.class_(
    "OptionSectionsAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionPackagesAction = package_manager_ns.class_(
    "OptionPackagesAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionRowsAction = package_manager_ns.class_(
    "OptionRowsAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionChangeAction = package_manager_ns.class_(
    "OptionChangeAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionEntriesAction = package_manager_ns.class_(
    "OptionEntriesAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionEntryRemoveAction = package_manager_ns.class_(
    "OptionEntryRemoveAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionEntryAddAction = package_manager_ns.class_(
    "OptionEntryAddAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionsApplyAction = package_manager_ns.class_(
    "OptionsApplyAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionsResetAction = package_manager_ns.class_(
    "OptionsResetAction", automation.Action, cg.Parented.template(PackageManager)
)
StoresAction = package_manager_ns.class_("StoresAction", automation.Action, cg.Parented.template(PackageManager))
DownloadReadAction = package_manager_ns.class_(
    "DownloadReadAction", automation.Action, cg.Parented.template(PackageManager)
)
StoreDefaultAction = package_manager_ns.class_(
    "StoreDefaultAction", automation.Action, cg.Parented.template(PackageManager)
)
StoreForgetAction = package_manager_ns.class_(
    "StoreForgetAction", automation.Action, cg.Parented.template(PackageManager)
)
DownloadSetAction = package_manager_ns.class_(
    "DownloadSetAction", automation.Action, cg.Parented.template(PackageManager)
)
AutoRestoreSetAction = package_manager_ns.class_(
    "AutoRestoreSetAction", automation.Action, cg.Parented.template(PackageManager)
)
DiskPlacesAction = package_manager_ns.class_(
    "DiskPlacesAction", automation.Action, cg.Parented.template(PackageManager)
)
DiskPlanAction = package_manager_ns.class_(
    "DiskPlanAction", automation.Action, cg.Parented.template(PackageManager)
)
DiskCreateAction = package_manager_ns.class_(
    "DiskCreateAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionIsCondition = package_manager_ns.class_(
    "OptionIsCondition", automation.Condition, cg.Parented.template(PackageManager)
)
OptionsChangedAction = package_manager_ns.class_(
    "OptionsChangedAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionStepsAction = package_manager_ns.class_(
    "OptionStepsAction", automation.Action, cg.Parented.template(PackageManager)
)
OptionStepNextAction = package_manager_ns.class_(
    "OptionStepNextAction", automation.Action, cg.Parented.template(PackageManager)
)

http_request_ns = cg.esphome_ns.namespace("http_request")
HttpRequestComponent = http_request_ns.class_("HttpRequestComponent", cg.Component)

CONF_ABI = "abi"
CONF_DIRECTORY = "directory"
RAMDISK_MOUNT = "/ramdisk"
CONF_HTTP_REQUEST_ID = "http_request_id"
CONF_PUBLIC_KEY = "public_key"
CONF_REPOSITORIES = "repositories"
CONF_REQUIRED = "required"
REPO_MAX = 8


def _directory(value):
    value = cv.string_strict(value)
    if not value.startswith("/") or value.endswith("/") or len(value) > 63:
        raise cv.Invalid("directory must be a full path without a trailing '/', at most 63 characters")
    return value


PACKAGE_NAME = cv.All(cv.string_strict, cv.Length(min=1, max=23))
_BUILD_NAME = re.compile(r"^[a-z][a-z0-9_]{0,22}$")


def _build_name(value):
    value = cv.string_strict(value)
    if not _BUILD_NAME.match(value):
        raise cv.Invalid("a package name starts with a-z and has only a-z, 0-9 and _ (at most 23 characters)")
    return value


def _depend(value):
    if isinstance(value, dict):
        return cv.Schema({cv.Required(build.CONF_ANY): cv.All(cv.ensure_list(_build_name), cv.Length(min=2))})(value)
    return _build_name(value)


_FEATURE_ID = re.compile(r"^[a-z][a-z0-9_]{0,15}$")


def _feature_id(value):
    value = cv.string_strict(value)
    if not _FEATURE_ID.match(value):
        raise cv.Invalid("a feature id starts with a-z and has only a-z, 0-9 and _ (at most 16 characters)")
    return value


def _feature_title(value):
    value = cv.All(cv.string_strict, cv.Length(min=1, max=47))(value)
    if not value.isascii() or any(char in value for char in ";=\n"):
        raise cv.Invalid("a feature title is ASCII without ';', '=' and line breaks")
    return value


FEATURE_SCHEMA = cv.Schema(
    {
        cv.Optional(build.CONF_TITLE): _feature_title,
        cv.Optional(build.CONF_DEPENDS, default=[]): cv.ensure_list(_depend),
        cv.Optional(build.CONF_REQUIRES, default=[]): cv.ensure_list(_feature_id),
        cv.Optional(build.CONF_DEFAULT, default=False): cv.boolean,
    }
)


def _feature_loop(features, start, current, seen):
    for other in features[current][build.CONF_REQUIRES]:
        if other == start:
            return True
        if other in features and other not in seen:
            seen.add(other)
            if _feature_loop(features, start, other, seen):
                return True
    return False


def _ascii_line(value):
    if not value.isascii() or "\n" in value or "\r" in value:
        raise cv.Invalid("credits are one line of ASCII text")
    return value


def _package_entry(value):
    if isinstance(value, dict):
        return cv.Schema(
            {
                cv.Required(CONF_FILE): cv.file_,
                cv.Optional(build.CONF_DEPENDS, default=[]): cv.ensure_list(_depend),
                cv.Optional(build.CONF_AFTER, default=[]): cv.ensure_list(_build_name),
                cv.Optional(build.CONF_FEATURES, default={}): cv.All(
                    cv.Schema({_feature_id: FEATURE_SCHEMA}), cv.Length(max=32)
                ),
                cv.Optional(build.CONF_TITLE): cv.All(cv.string_strict, cv.Length(min=1, max=63)),
                cv.Optional(build.CONF_SECTION): cv.one_of(*build.SECTIONS),
                cv.Optional(build.CONF_ON_DEMAND, default=False): cv.boolean,
                cv.Optional(build.CONF_KEEP_IN_SAFE_MODE, default=False): cv.boolean,
                cv.Optional(build.CONF_COREPACKAGE, default=False): cv.Any(cv.one_of("board", lower=True), cv.boolean),
                cv.Optional(build.CONF_ICON): cv.All(cv.string_strict, cv.Length(min=1, max=1)),
                cv.Optional(build.CONF_CATEGORY): cv.one_of(*build.CATEGORIES),
                cv.Optional(build.CONF_START): cv.one_of(*build.STARTS, lower=True),
                cv.Optional(build.CONF_ICON_COLOR): cv.hex_int_range(min=0, max=0xFFFFFF),
                cv.Optional(build.CONF_TILE_IMAGE): cv.file_,
                cv.Optional(build.CONF_CREDITS): cv.All(cv.string_strict, cv.Length(min=1, max=127), _ascii_line),
                cv.Optional(build.CONF_SETTINGS_SLOT): cv.ensure_list(cv.int_range(min=0)),
                cv.Optional(CONF_REQUIRED, default=False): cv.boolean,
                cv.Optional(build.CONF_COMPONENTS, default=[]): cv.ensure_list(_component_name),
                cv.Optional(build.CONF_BASIC_OPTIONS, default=[]): cv.ensure_list(cv.string_strict),
            }
        )(value)
    return {CONF_FILE: cv.file_(value), build.CONF_DEPENDS: [], CONF_REQUIRED: False}


_COMPONENT_NAME = re.compile(r"^[a-z][a-z0-9_]*$")


def _component_name(value):
    value = cv.string_strict(value)
    if not _COMPONENT_NAME.match(value):
        raise cv.Invalid("a component name starts with a-z and has only a-z, 0-9 and _")
    return value


def _validate_packages(config):
    owners: dict[str, str] = {}
    for name, entry in config[CONF_PACKAGES].items():
        for component in entry.get(build.CONF_COMPONENTS, []):
            path = [CONF_PACKAGES, name, build.CONF_COMPONENTS]
            if component in owners:
                raise cv.Invalid(
                    f"component '{component}' is named by '{owners[component]}' and by '{name}': one package owns it",
                    path=path,
                )
            if component in (CORE.raw_config or {}):
                raise cv.Invalid(
                    f"component '{component}' has a block in the configuration: the package whose document holds "
                    "that block owns it, 'components' is for a component without a block",
                    path=path,
                )
            owners[component] = name
    for name, entry in config[CONF_PACKAGES].items():
        libraries = build.feature_libraries(entry) - set(build.depend_names(entry[build.CONF_DEPENDS]))
        required = set(build.depend_names(entry[build.CONF_DEPENDS]))
        for dep in build.all_depends(entry):
            if dep in libraries:
                continue
            if dep not in required and dep not in config[CONF_PACKAGES] and dep != name:
                continue
            if dep not in config[CONF_PACKAGES] or dep == name:
                raise cv.Invalid(
                    f"'{name}' depends on '{dep}', which is not another package",
                    path=[CONF_PACKAGES, name, build.CONF_DEPENDS],
                )
        for other in entry.get(build.CONF_AFTER, []):
            if other not in config[CONF_PACKAGES] or other == name:
                raise cv.Invalid(
                    f"'{name}' starts after '{other}', which is not another package",
                    path=[CONF_PACKAGES, name, build.CONF_AFTER],
                )
        features = entry.get(build.CONF_FEATURES, {})
        for feature, conf in features.items():
            path = [CONF_PACKAGES, name, build.CONF_FEATURES, feature, build.CONF_REQUIRES]
            for other in conf[build.CONF_REQUIRES]:
                if other not in features or other == feature:
                    raise cv.Invalid(
                        f"feature '{feature}' of '{name}' requires '{other}', which is not another feature of it",
                        path=path,
                    )
                if conf[build.CONF_DEFAULT] and not features[other][build.CONF_DEFAULT]:
                    raise cv.Invalid(
                        f"feature '{feature}' of '{name}' is on by default, the feature '{other}' it requires is not",
                        path=path,
                    )
            if _feature_loop(features, feature, feature, set()):
                raise cv.Invalid(f"feature '{feature}' of '{name}' requires itself through other features", path=path)
        if len(build.feature_text(entry)) > build.FEATURES_MAX:
            raise cv.Invalid(
                f"the features of '{name}' are too long for the package index (at most {build.FEATURES_MAX} characters)",
                path=[CONF_PACKAGES, name, build.CONF_FEATURES],
            )
    return config


def _repo_url(value):
    value = cv.url(value).rstrip("/")
    if not value.startswith(("http://", "https://")) or len(value) > 127:
        raise cv.Invalid("a repository URL starts with http:// or https://, at most 127 characters")
    return value


def _public_key(value):
    value = cv.string_strict(value).strip()
    line = value.splitlines()[-1].strip() if value else ""
    try:
        raw = base64.b64decode(line, validate=True)
    except binascii.Error as err:
        raise cv.Invalid("public_key must be a usign / signify Ed25519 public key") from err
    if len(raw) != 42 or raw[:2] != b"Ed":
        raise cv.Invalid("public_key must be a usign / signify Ed25519 public key")
    return raw[2:].hex()


REPOSITORY_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NAME): cv.All(cv.string_strict, cv.Length(min=1, max=23)),
        cv.Required(CONF_URL): _repo_url,
        cv.Optional(CONF_PUBLIC_KEY): _public_key,
    }
)


def _validate_repositories(config):
    repos = config.get(CONF_REPOSITORIES, [])
    if repos and CONF_HTTP_REQUEST_ID not in config:
        raise cv.Invalid("repositories need http_request_id", path=[CONF_REPOSITORIES])
    names = [repo[CONF_NAME] for repo in repos]
    for index, name in enumerate(names):
        if name in names[:index]:
            raise cv.Invalid(f"repository '{name}' is listed twice", path=[CONF_REPOSITORIES, index])
    return config

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(PackageManager),
            cv.Optional(CONF_DIRECTORY): _directory,
            cv.Optional(CONF_HTTP_REQUEST_ID): cv.use_id(HttpRequestComponent),
            cv.Optional(CONF_PACKAGES, default={}): cv.Schema({_build_name: _package_entry}),
            cv.Optional(CONF_REPOSITORIES): cv.All(cv.ensure_list(REPOSITORY_SCHEMA), cv.Length(max=REPO_MAX)),
            cv.Optional(CONF_API): cv.boolean,
            cv.Optional(CONF_MQTT): cv.boolean,
            cv.Optional(CONF_ON_INSTALLED_CHANGE): automation.validate_automation(
                {cv.GenerateID(automation.CONF_TRIGGER_ID): cv.declare_id(InstalledChangeTrigger)}
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _validate_packages,
    _validate_repositories,
    cv.only_with_framework("esp-idf"),
)


def _mqtt_enabled(config):
    return config.get(CONF_MQTT, CONF_MQTT in CORE.config)


def _final_validate(config):
    if config.get(CONF_API) and CONF_API not in fv.full_config.get():
        raise cv.Invalid("api: true needs the api component", path=[CONF_API])
    if config.get(CONF_MQTT) and CONF_MQTT not in fv.full_config.get():
        raise cv.Invalid("mqtt: true needs the mqtt component", path=[CONF_MQTT])
    full = fv.full_config.get()
    owners: dict[str, str] = {}
    for name, entry in config[CONF_PACKAGES].items():
        for component in entry.get(build.CONF_COMPONENTS, []):
            if component not in full:
                raise cv.Invalid(
                    f"component '{component}' of package '{name}' is not in the configuration: no component loads it",
                    path=[CONF_PACKAGES, name, build.CONF_COMPONENTS],
                )
            owners[component] = str(Path(entry[CONF_FILE]).resolve())
    if config[CONF_PACKAGES] and not build.package_pass():
        documents = [Path(entry[CONF_FILE]).resolve() for entry in config[CONF_PACKAGES].values()]
        build.register_documents(documents)
        full.add_validation_step(build.removal_step(documents, owners))
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


# Members of classes that the core and the packages share
CORE_CLASS_DEFINES = (
    "USE_ALARM_CONTROL_PANEL_PREFERENCES",
    "USE_BINARY_SENSOR_LONG_PRESS_TRIGGER",
    "USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER",
    "USE_CLIMATE_PREFERENCES",
    "USE_COVER_PREFERENCES",
    "USE_FAN_PREFERENCES",
    "USE_HTTP_REQUEST_ON_ERROR",
    "USE_HTTP_REQUEST_ON_RESPONSE",
    "USE_LIGHT_PREFERENCES",
    "USE_LVGL_NUMBER_PREFERENCES",
    "USE_LVGL_SELECT_PREFERENCES",
    "USE_SWITCH_PREFERENCES",
    "USE_TEMPLATE_DATETIME_PREFERENCES",
    "USE_TEMPLATE_DATETIME_SET_ACTION",
    "USE_TEMPLATE_DATE_PREFERENCES",
    "USE_TEMPLATE_DATE_SET_ACTION",
    "USE_TEMPLATE_NUMBER_PREFERENCES",
    "USE_TEMPLATE_NUMBER_SET_ACTION",
    "USE_TEMPLATE_TEXT_SET_ACTION",
    "USE_TEMPLATE_TIME_PREFERENCES",
    "USE_TEMPLATE_TIME_SET_ACTION",
    "USE_TOUCHSCREEN_RELEASE_TRIGGER",
    "USE_TOUCHSCREEN_TOUCH_TRIGGER",
    "USE_TOUCHSCREEN_UPDATE_TRIGGER",
    "USE_VALVE_PREFERENCES",
    "USE_WATER_HEATER_PREFERENCES",
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add_define("USE_PACKAGE_MANAGER")
    cg.add_define("USE_COMPONENT_ITERATOR_SERVICES")
    cg.add_define("USE_COMPONENT_ITERATOR_CAMERA")
    if not build.package_pass():
        from esphome import loader
        from esphome.components.esp32 import gpio as esp32_gpio

        cg.add_define("PACKAGE_MANAGER_CHIP_PINS", esp32_gpio.chip_pins())

        if config[CONF_PACKAGES]:
            cg.add_define("USE_ENTITY_DEVICE_CLASS")
            cg.add_define("USE_ENTITY_UNIT_OF_MEASUREMENT")
            cg.add_define("USE_ENTITY_ICON")
            for define in CORE_CLASS_DEFINES:
                cg.add_define(define)
        for domain in CORE.data.get(build.KEY_PLACEMENT, {}).get("users", {}):
            manifest = loader.get_component(domain)
            for define in getattr(manifest.module, "PACKAGE_CORE_DEFINES", ()) if manifest is not None else ():
                cg.add_define(define)
            for require in getattr(manifest.module, "PACKAGE_CORE_REQUIRES", ()) if manifest is not None else ():
                require()
            for source in getattr(manifest.module, "PACKAGE_CORE_SOURCES", ()) if manifest is not None else ():
                cg.add_global(cg.RawStatement((Path(manifest.module.__file__).parent / source).read_text(encoding="utf-8")))
    if CONF_DIRECTORY in config:
        cg.add(var.set_directory(config[CONF_DIRECTORY]))
    if CONF_HTTP_REQUEST_ID in config:
        cg.add_define("USE_PACKAGE_MANAGER_HTTP")
        from esphome.components.binary_storage import request_psram_disk

        request_psram_disk(RAMDISK_MOUNT)
        cg.add(var.set_http_request_parent(await cg.get_variable(config[CONF_HTTP_REQUEST_ID])))
        for repo in config.get(CONF_REPOSITORIES, []):
            cg.add(var.add_repository(repo[CONF_NAME], repo[CONF_URL], repo.get(CONF_PUBLIC_KEY, "")))
        if not build.package_pass():
            from esphome.components import network

            if await network.register_interface_listener(var):
                cg.add_define("USE_PACKAGE_MANAGER_NETWORK_RESTORE")
    required = [name for name, entry in config[CONF_PACKAGES].items() if entry[CONF_REQUIRED]]
    if required and not build.package_pass():
        cg.add(var.set_required(",".join(required)))
    request_storage_worker(task_safe=True)
    request_storage_device()
    add_idf_component(name=LIB_BUILDER_NAME, path=str(LIB_BUILDER_PATH.resolve()))
    if _mqtt_enabled(config) and not build.package_pass():
        cg.add_define("USE_PACKAGE_MANAGER_MQTT")
    CORE.add_job(_finish, config)
    if not build.package_pass():
        CORE.add_job(_coreinstall_parts, var)
        await package_triggers_to_code(var, config)


async def package_triggers_to_code(var, config):
    for conf in config.get(CONF_ON_INSTALLED_CHANGE, []):
        trigger = cg.new_Pvariable(conf[automation.CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)


@coroutine_with_priority(CoroPriority.FINAL)
async def _coreinstall_parts(var):
    from esphome.components import storage

    cg.add(cg.App.set_coreinstall(var, package_manager_ns.coreinstall_pending, package_manager_ns.coreinstall_resume,
                                  package_manager_ns.coreinstall_start))
    ids = [CORE.config[domain][CONF_ID] for domain in ("logger", "storage", "improv_serial") if domain in CORE.config]
    if "storage" in CORE.config and storage._get_data().worker_count > 0:
        ids.append(CORE.config["storage"][storage.CONF_WORKER_ID])
    for part in ids:
        cg.add(cg.App.add_coreinstall_part(await cg.get_variable(part)))
    if "storage_transfer_buffer" in CORE.component_ids:
        cg.add(cg.App.add_coreinstall_part(storage.storage_ns.global_transfer_buffer))


@coroutine_with_priority(CoroPriority.FINAL + 0.5)
async def _finish(config):
    manifest = Path(CORE.relative_build_path(build.GLUE_DIR, "manifest.json"))
    if config[CONF_PACKAGES]:
        for item in build.build_packages(config[CONF_PACKAGES]):
            if "version" in item:
                _LOGGER.info("package_manager: package '%s' %s built", item["package"], item["version"])
        return
    from . import exports

    files = build.file_package_items(exports.emit({}))
    if files:
        manifest.parent.mkdir(parents=True, exist_ok=True)
        build.write_manifest(manifest.parent, files)
    elif manifest.is_file():
        manifest.unlink()


PM_ACTION_SCHEMA = cv.Schema({cv.GenerateID(): cv.use_id(PackageManager)})
PM_NAME_SCHEMA = PM_ACTION_SCHEMA.extend({cv.Required(CONF_NAME): cv.templatable(PACKAGE_NAME)})


@automation.register_condition(
    "package_manager.running", RunningCondition, cv.maybe_simple_value(PM_NAME_SCHEMA, key=CONF_NAME)
)
async def running_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    return var


@automation.register_condition(
    "package_manager.installed_change_pending", InstalledChangePendingCondition, PM_ACTION_SCHEMA
)
async def installed_change_pending_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_condition("package_manager.boot_settled", BootSettledCondition, PM_ACTION_SCHEMA)
async def boot_settled_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_condition("package_manager.boot_complete", BootCompleteCondition, PM_ACTION_SCHEMA)
async def boot_complete_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_action(
    "package_manager.installed_change_seen", InstalledChangeSeenAction, PM_ACTION_SCHEMA, synchronous=True
)
async def installed_change_seen_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_action("package_manager.load", LoadAction, PM_ACTION_SCHEMA, synchronous=True)
async def load_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_action(
    "package_manager.install",
    InstallAction,
    PM_NAME_SCHEMA.extend(
        {
            cv.Required(CONF_SOURCE): cv.templatable(cv.string_strict),
            cv.Required(CONF_VERSION): cv.templatable(cv.All(cv.string_strict, cv.Length(max=15))),
            cv.Optional(CONF_ABI): cv.templatable(cv.int_range(min=1, max=0xFFFFFFFF)),
            cv.Optional(CONF_TARGET): cv.templatable(_directory),
        }
    ),
    synchronous=True,
)
async def install_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_source(await cg.templatable(config[CONF_SOURCE], args, cg.std_string)))
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_version(await cg.templatable(config[CONF_VERSION], args, cg.std_string)))
    if CONF_ABI in config:
        cg.add(var.set_abi(await cg.templatable(config[CONF_ABI], args, cg.uint32)))
    if CONF_TARGET in config:
        cg.add(var.set_target(await cg.templatable(config[CONF_TARGET], args, cg.std_string)))
    return var


async def _enable_action(config, action_id, template_arg, args, enabled):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_enabled(enabled))
    return var


@automation.register_action("package_manager.enable", EnableAction, PM_NAME_SCHEMA, synchronous=True)
async def enable_to_code(config, action_id, template_arg, args):
    return await _enable_action(config, action_id, template_arg, args, True)


@automation.register_action("package_manager.disable", EnableAction, PM_NAME_SCHEMA, synchronous=True)
async def disable_to_code(config, action_id, template_arg, args):
    return await _enable_action(config, action_id, template_arg, args, False)


async def _recovery_action(config, action_id, template_arg, args, recovery):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_recovery(recovery))
    return var


@automation.register_action("package_manager.recovery_enable", RecoveryAction, PM_NAME_SCHEMA, synchronous=True)
async def recovery_enable_to_code(config, action_id, template_arg, args):
    return await _recovery_action(config, action_id, template_arg, args, True)


@automation.register_action("package_manager.recovery_disable", RecoveryAction, PM_NAME_SCHEMA, synchronous=True)
async def recovery_disable_to_code(config, action_id, template_arg, args):
    return await _recovery_action(config, action_id, template_arg, args, False)


@automation.register_action("package_manager.remove", RemoveAction, PM_NAME_SCHEMA, synchronous=True)
async def remove_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    return var


@automation.register_action(
    "package_manager.call",
    CallAction,
    cv.Schema(
        {
            cv.Required(CONF_NAME): cv.All(cv.string_strict, cv.Length(min=1, max=63)),
            cv.Optional(CONF_TEXT): cv.templatable(cv.string),
            cv.Optional(CONF_NUMBER): cv.templatable(cv.int_range(min=-(2**31), max=2**31 - 1)),
            cv.Optional(CONF_ALL, default=False): cv.boolean,
        }
    ),
    synchronous=True,
)
async def call_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg, config[CONF_NAME])
    if config[CONF_ALL]:
        cg.add(var.set_all(True))
    if CONF_TEXT in config:
        cg.add(var.set_text(await cg.templatable(config[CONF_TEXT], args, cg.std_string)))
    if CONF_NUMBER in config:
        cg.add(var.set_number(await cg.templatable(config[CONF_NUMBER], args, cg.int_)))
    return var


@automation.register_condition(
    "package_manager.call",
    CallCondition,
    cv.maybe_simple_value(
        cv.Schema(
            {
                cv.Required(CONF_NAME): cv.All(cv.string_strict, cv.Length(min=1, max=63)),
                cv.Optional(CONF_TEXT): cv.templatable(cv.string),
                cv.Optional(CONF_NUMBER): cv.templatable(cv.int_range(min=-(2**31), max=2**31 - 1)),
            }
        ),
        key=CONF_NAME,
    ),
)
async def call_condition_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg, config[CONF_NAME])
    if CONF_TEXT in config:
        cg.add(var.set_text(await cg.templatable(config[CONF_TEXT], args, cg.std_string)))
    if CONF_NUMBER in config:
        cg.add(var.set_number(await cg.templatable(config[CONF_NUMBER], args, cg.int_)))
    return var


@automation.register_condition(
    "package_manager.feature",
    automation.LambdaCondition,
    cv.maybe_simple_value(
        cv.Schema({cv.Required(CONF_NAME): cv.All(cv.string_strict, cv.Length(min=1, max=31))}), key=CONF_NAME
    ),
)
async def feature_condition_to_code(config, condition_id, template_arg, args):
    from esphome.core import Lambda

    from . import build as package_build

    body = (
        f"return package_feature_({cpp_string_escape(config[CONF_NAME])});"
        if package_build.package_pass()
        else "return true;"
    )
    check = await cg.process_lambda(Lambda(body), args, return_type=cg.bool_)
    return cg.new_Pvariable(condition_id, template_arg, check)


@automation.register_condition(
    "package_manager.installed", InstalledCondition, cv.maybe_simple_value(PM_NAME_SCHEMA, key=CONF_NAME)
)
async def installed_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    return var


CONF_LIST = "list"
CONF_RECORD = "record"
CONF_REPLACE = "replace"
CONF_FIELDS = "fields"
CONF_FIELD = "field"
CONF_USED = "used"
CONF_KEEP = "keep"
CONF_OFFSET = "offset"
CONF_PATHS = "paths"
CONF_PATH = "path"
CONF_OPTIONS = "options"
CONF_ON_DONE = "on_done"
CONF_ON_READ = "on_read"
CONF_ON_SAVED = "on_saved"
CONF_ON_ERROR = "on_error"
CONF_ON_CHANGE = "on_change"

STRING_VECTOR = cg.std_vector.template(cg.std_string)
RecordRowTrigger = automation.Trigger.template(cg.std_string, STRING_VECTOR)
CONF_ROWS = "rows"
RECORD_NAME = cv.All(cv.string_strict, cv.Length(min=1, max=31))
FIELD_NAMES = cv.All(cv.ensure_list(RECORD_NAME), cv.Length(max=16))

PM_RECORD_SCHEMA = PM_ACTION_SCHEMA.extend(
    {
        cv.Required(CONF_NAME): cv.templatable(PACKAGE_NAME),
        cv.Required(CONF_LIST): cv.templatable(RECORD_NAME),
    }
)


async def _record_base(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_list(await cg.templatable(config[CONF_LIST], args, cg.std_string)))
    return var


def _names_vector(names):
    return cg.RawExpression("std::vector<const char *>{" + ", ".join(cpp_string_escape(name) for name in names) + "}")


@automation.register_action(
    "package_manager.records",
    RecordsAction,
    PM_RECORD_SCHEMA.extend(
        {
            cv.Optional(CONF_FIELDS, default=[]): FIELD_NAMES,
            cv.Optional(CONF_OFFSET, default=0): cv.templatable(cv.int_range(min=0)),
            cv.Required(CONF_ROWS): cv.All(
                cv.ensure_list(
                    automation.validate_automation(
                        {cv.GenerateID(automation.CONF_TRIGGER_ID): cv.declare_id(RecordRowTrigger)}, single=True
                    )
                ),
                cv.Length(min=1, max=32),
            ),
            cv.Optional(CONF_ON_DONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def records_to_code(config, action_id, template_arg, args):
    var = await _record_base(config, action_id, template_arg, args)
    cg.add(var.set_fields(_names_vector(config[CONF_FIELDS])))
    cg.add(var.set_offset(await cg.templatable(config[CONF_OFFSET], args, cg.int_)))
    for conf in config[CONF_ROWS]:
        trigger = cg.new_Pvariable(conf[automation.CONF_TRIGGER_ID])
        await automation.build_automation(trigger, [(cg.std_string, "record"), (STRING_VECTOR, "values")], conf)
        cg.add(var.add_row(trigger))
    if conf := config.get(CONF_ON_DONE):
        await automation.build_automation(var.get_done_trigger(), [(cg.int_, "total"), (cg.int_, "shown")], conf)
    return var


@automation.register_action(
    "package_manager.record_read",
    RecordReadAction,
    PM_RECORD_SCHEMA.extend(
        {
            cv.Required(CONF_RECORD): cv.templatable(cv.string),
            cv.Required(CONF_FIELDS): FIELD_NAMES,
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def record_read_to_code(config, action_id, template_arg, args):
    var = await _record_base(config, action_id, template_arg, args)
    cg.add(var.set_record(await cg.templatable(config[CONF_RECORD], args, cg.std_string)))
    cg.add(var.set_fields(_names_vector(config[CONF_FIELDS])))
    await automation.build_automation(var.get_read_trigger(), [(STRING_VECTOR, "values")], config[CONF_ON_READ])
    return var


RECORD_FIELD_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_FIELD): RECORD_NAME,
        cv.Required(CONF_VALUE): cv.templatable(cv.string),
        cv.Optional(CONF_USED, default=True): cv.templatable(cv.boolean),
        cv.Optional(CONF_KEEP, default=False): cv.boolean,
        cv.Optional(CONF_REQUIRED, default=False): cv.templatable(cv.boolean),
    }
)


@automation.register_action(
    "package_manager.record_save",
    RecordSaveAction,
    PM_RECORD_SCHEMA.extend(
        {
            cv.Required(CONF_RECORD): cv.templatable(cv.string),
            cv.Optional(CONF_REPLACE): cv.templatable(cv.string),
            cv.Required(CONF_FIELDS): cv.All(cv.ensure_list(RECORD_FIELD_SCHEMA), cv.Length(min=1, max=16)),
            cv.Optional(CONF_ON_SAVED): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def record_save_to_code(config, action_id, template_arg, args):
    var = await _record_base(config, action_id, template_arg, args)
    cg.add(var.set_record(await cg.templatable(config[CONF_RECORD], args, cg.std_string)))
    if CONF_REPLACE in config:
        cg.add(var.set_replace(await cg.templatable(config[CONF_REPLACE], args, cg.std_string)))
    for field in config[CONF_FIELDS]:
        cg.add(
            var.add_field(
                field[CONF_FIELD],
                await cg.templatable(field[CONF_VALUE], args, cg.std_string),
                await cg.templatable(field[CONF_USED], args, cg.bool_),
                field[CONF_KEEP],
                await cg.templatable(field[CONF_REQUIRED], args, cg.bool_),
            )
        )
    if conf := config.get(CONF_ON_SAVED):
        await automation.build_automation(var.get_saved_trigger(), [], conf)
    if conf := config.get(CONF_ON_ERROR):
        await automation.build_automation(var.get_error_trigger(), [(cg.std_string, "error")], conf)
    return var


@automation.register_action(
    "package_manager.record_remove",
    RecordRemoveAction,
    PM_RECORD_SCHEMA.extend(
        {
            cv.Required(CONF_RECORD): cv.templatable(cv.string),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def record_remove_to_code(config, action_id, template_arg, args):
    var = await _record_base(config, action_id, template_arg, args)
    cg.add(var.set_record(await cg.templatable(config[CONF_RECORD], args, cg.std_string)))
    if conf := config.get(CONF_ON_ERROR):
        await automation.build_automation(var.get_error_trigger(), [(cg.std_string, "error")], conf)
    return var


@automation.register_action(
    "package_manager.package_read",
    PackageReadAction,
    PM_NAME_SCHEMA.extend({cv.Required(CONF_ON_READ): automation.validate_automation(single=True)}),
    synchronous=True,
)
async def package_read_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    await automation.build_automation(
        var.get_read_trigger(),
        [(cg.bool_, "installed"), (cg.bool_, "enabled"), (cg.bool_, "running")],
        config[CONF_ON_READ],
    )
    return var


@automation.register_action(
    "package_manager.watch",
    WatchAction,
    cv.All(
        PM_ACTION_SCHEMA.extend(
            {
                cv.Optional(CONF_ON_CHANGE): automation.validate_automation(single=True),
                cv.Optional("on_install_end"): automation.validate_automation(single=True),
                cv.Optional("on_progress"): automation.validate_automation(single=True),
            }
        ),
        cv.has_at_least_one_key(CONF_ON_CHANGE, "on_install_end", "on_progress"),
    ),
    synchronous=True,
)
async def watch_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    if conf := config.get(CONF_ON_CHANGE):
        cg.add(var.set_change(True))
        await automation.build_automation(var.get_change_trigger(), [], conf)
    if conf := config.get("on_install_end"):
        cg.add(var.set_install_end(True))
        await automation.build_automation(var.get_install_end_trigger(), [], conf)
    if conf := config.get("on_progress"):
        cg.add(var.set_progress(True))
        await automation.build_automation(var.get_progress_trigger(), [(cg.int_, "percent")], conf)
    return var


@automation.register_action(
    "package_manager.options_read",
    OptionsReadAction,
    PM_NAME_SCHEMA.extend(
        {
            cv.Required(CONF_PATHS): cv.All(cv.ensure_list(cv.string_strict), cv.Length(min=1, max=16)),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def options_read_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_paths(_names_vector(config[CONF_PATHS])))
    await automation.build_automation(var.get_read_trigger(), [(STRING_VECTOR, "values")], config[CONF_ON_READ])
    return var


ValueUsersAction = package_manager_ns.class_(
    "ValueUsersAction", automation.Action, cg.Parented.template(PackageManager)
)
CONF_RECORDS = "records"
CONF_PREFIX = "prefix"


def _text_fn(text):
    key = None
    if text and "runtime_language" in CORE.config:
        from esphome.components import runtime_language

        key = runtime_language.register_text(text)
    if key is None:
        return cg.RawExpression(f"[]() -> const char * {{ return {cpp_string_escape(text)}; }}")
    expression = runtime_language.text_expression(key)
    return cg.RawExpression(f"[]() -> const char * {{ return {expression}; }}")


@automation.register_action(
    "package_manager.value_users",
    ValueUsersAction,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Required(CONF_VALUE): cv.templatable(cv.string),
            cv.Optional(CONF_RECORDS, default=[]): cv.ensure_list(
                cv.Schema(
                    {
                        cv.Required(CONF_NAME): PACKAGE_NAME,
                        cv.Required(CONF_LIST): RECORD_NAME,
                        cv.Required(CONF_FIELD): RECORD_NAME,
                        cv.Optional(CONF_PREFIX, default=""): cv.string,
                    }
                )
            ),
            cv.Optional(CONF_OPTIONS, default=[]): cv.ensure_list(
                cv.Schema(
                    {
                        cv.Required(CONF_NAME): PACKAGE_NAME,
                        cv.Required(CONF_PATH): cv.string_strict,
                        cv.Required(CONF_TEXT): cv.string,
                    }
                )
            ),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def value_users_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_value(await cg.templatable(config[CONF_VALUE], args, cg.std_string)))
    for source in config[CONF_RECORDS]:
        cg.add(
            var.add_records(source[CONF_NAME], source[CONF_LIST], source[CONF_FIELD], _text_fn(source[CONF_PREFIX]))
        )
    for source in config[CONF_OPTIONS]:
        cg.add(var.add_option(source[CONF_NAME], source[CONF_PATH], source[CONF_TEXT]))
    await automation.build_automation(var.get_read_trigger(), [(cg.std_string, "users")], config[CONF_ON_READ])
    return var


@automation.register_action(
    "package_manager.options_save",
    OptionsSaveAction,
    PM_NAME_SCHEMA.extend(
        {
            cv.Required(CONF_OPTIONS): cv.All(
                cv.ensure_list(
                    cv.Schema(
                        {
                            cv.Required(CONF_PATH): cv.string_strict,
                            cv.Required(CONF_VALUE): cv.templatable(cv.string),
                        }
                    )
                ),
                cv.Length(min=1, max=16),
            ),
            cv.Optional(CONF_ON_SAVED): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def options_save_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    for option in config[CONF_OPTIONS]:
        cg.add(var.add_option(option[CONF_PATH], await cg.templatable(option[CONF_VALUE], args, cg.std_string)))
    if conf := config.get(CONF_ON_SAVED):
        await automation.build_automation(var.get_saved_trigger(), [], conf)
    if conf := config.get(CONF_ON_ERROR):
        await automation.build_automation(var.get_error_trigger(), [(cg.std_string, "error")], conf)
    return var


CONF_INDEX = "index"
CONF_EXCLUDE = "exclude"
CONF_INCLUDE = "include"
CONF_SECTION = "section"
CONF_EXPERT = "expert"
CONF_PAGE = "page"
CONF_STEP = "step"
CONF_TOGGLE = "toggle"
CONF_ENTRY = "entry"
CONF_ENABLE = "enable"
CONF_DEFAULTS = "defaults"
CONF_STORE = "store"
CONF_FOLDER = "folder"
CONF_ENABLED = "enabled"
CONF_ON_CHANGED = "on_changed"
CONF_ON_ADDED = "on_added"
CONF_ON_INVALID = "on_invalid"
ENTRY_TEXT_FIELDS = (
    "vid",
    "pid",
    "interface",
    "message_1",
    "message_2",
    "message_3",
    "request_type",
    "request",
    "request_value",
    "request_index",
    "data",
)
OptionSectionRowTrigger = automation.Trigger.template(cg.std_string)
OptionPackageRowTrigger = automation.Trigger.template(cg.std_string, cg.std_string, cg.bool_, cg.int_)
OPTION_ROW_ARGS = [
    (cg.int_, "index"),
    (cg.int_, "kind"),
    (cg.std_string, "title"),
    (cg.bool_, "measure"),
    (cg.std_string, "caption"),
    (cg.bool_, "editable"),
    (cg.std_string, "block"),
    (cg.bool_, "block_new"),
    (cg.std_string, "value"),
    (cg.std_string, "text"),
    (cg.bool_, "pending"),
    (cg.std_string, "choices"),
    (cg.int_, "selected"),
]
OptionRowTrigger = automation.Trigger.template(*[arg[0] for arg in OPTION_ROW_ARGS])
OPTION_ENTRY_ARGS = [
    (cg.int_, "entry"),
    (cg.std_string, "device"),
    (cg.int_, "kind"),
    (cg.int_, "number"),
    (cg.bool_, "need_response"),
    (cg.std_string, "detail"),
]
OptionEntryRowTrigger = automation.Trigger.template(*[arg[0] for arg in OPTION_ENTRY_ARGS])
STORE_ROW_ARGS = [
    (cg.int_, "store"),
    (cg.std_string, "path"),
    (cg.bool_, "available"),
    (cg.bool_, "is_default"),
    (cg.int_, "packages"),
    (cg.std_string, "info"),
    (cg.int_, "kind"),
]
StoreRowTrigger = automation.Trigger.template(*[arg[0] for arg in STORE_ROW_ARGS])


def _rows_schema(trigger_class):
    return cv.All(
        cv.ensure_list(
            automation.validate_automation(
                {cv.GenerateID(automation.CONF_TRIGGER_ID): cv.declare_id(trigger_class)}, single=True
            )
        ),
        cv.Length(min=1, max=32),
    )


async def _rows_to_code(var, rows, trigger_args):
    for conf in rows:
        trigger = cg.new_Pvariable(conf[automation.CONF_TRIGGER_ID])
        await automation.build_automation(trigger, trigger_args, conf)
        cg.add(var.add_row(trigger))


async def _parented(action_id, template_arg, config):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


@automation.register_action(
    "package_manager.option_sections",
    OptionSectionsAction,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Optional(CONF_EXCLUDE, default=[]): cv.ensure_list(cv.string_strict),
            cv.Optional(CONF_INCLUDE, default=[]): cv.ensure_list(cv.string_strict),
            cv.Optional(CONF_OFFSET, default=0): cv.templatable(cv.int_range(min=0)),
            cv.Required(CONF_ROWS): _rows_schema(OptionSectionRowTrigger),
            cv.Optional(CONF_ON_DONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def option_sections_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    cg.add(var.set_exclude(_names_vector(config[CONF_EXCLUDE])))
    cg.add(var.set_include(_names_vector(config[CONF_INCLUDE])))
    cg.add(var.set_offset(await cg.templatable(config[CONF_OFFSET], args, cg.int_)))
    await _rows_to_code(var, config[CONF_ROWS], [(cg.std_string, "section")])
    if conf := config.get(CONF_ON_DONE):
        await automation.build_automation(
            var.get_done_trigger(), [(cg.int_, "total"), (cg.int_, "shown"), (cg.int_, "offset")], conf
        )
    return var


@automation.register_action(
    "package_manager.option_packages",
    OptionPackagesAction,
    cv.All(
        PM_ACTION_SCHEMA.extend(
            {
                cv.Optional(CONF_SECTION): cv.templatable(cv.string),
                cv.Optional(CONF_NAME): cv.templatable(cv.string),
                cv.Optional(CONF_OFFSET, default=0): cv.templatable(cv.int_range(min=0)),
                cv.Optional("install"): cv.templatable(cv.boolean),
                cv.Required(CONF_ROWS): _rows_schema(OptionPackageRowTrigger),
                cv.Optional(CONF_ON_DONE): automation.validate_automation(single=True),
            }
        ),
        cv.has_at_least_one_key(CONF_SECTION, CONF_NAME),
    ),
    synchronous=True,
)
async def option_packages_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    if CONF_SECTION in config:
        cg.add(var.set_section(await cg.templatable(config[CONF_SECTION], args, cg.std_string)))
    if CONF_NAME in config:
        cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_offset(await cg.templatable(config[CONF_OFFSET], args, cg.int_)))
    if "install" in config:
        cg.add(var.set_install(await cg.templatable(config["install"], args, cg.bool_)))
    await _rows_to_code(
        var,
        config[CONF_ROWS],
        [(cg.std_string, "name"), (cg.std_string, "title"), (cg.bool_, "running"), (cg.int_, "options")],
    )
    if conf := config.get(CONF_ON_DONE):
        await automation.build_automation(
            var.get_done_trigger(), [(cg.int_, "total"), (cg.int_, "shown"), (cg.int_, "offset")], conf
        )
    return var


@automation.register_action(
    "package_manager.option_rows",
    OptionRowsAction,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Required(CONF_NAME): cv.templatable(cv.string),
            cv.Optional(CONF_EXPERT, default=True): cv.templatable(cv.boolean),
            cv.Optional(CONF_PAGE, default=0): cv.templatable(cv.int_range(min=0)),
            cv.Required(CONF_ROWS): _rows_schema(OptionRowTrigger),
            cv.Optional(CONF_ON_DONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def option_rows_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_expert(await cg.templatable(config[CONF_EXPERT], args, cg.bool_)))
    cg.add(var.set_page(await cg.templatable(config[CONF_PAGE], args, cg.int_)))
    await _rows_to_code(var, config[CONF_ROWS], OPTION_ROW_ARGS)
    if conf := config.get(CONF_ON_DONE):
        await automation.build_automation(
            var.get_done_trigger(),
            [
                (cg.int_, "listed"),
                (cg.int_, "shown"),
                (cg.int_, "changed"),
                (cg.int_, "count"),
                (cg.int_, "pages"),
                (cg.std_string, "error"),
                (cg.int_, "page"),
                (cg.int_, "list_index"),
                (cg.int_, "list_kind"),
            ],
            conf,
        )
    return var


PM_OPTION_SCHEMA = PM_ACTION_SCHEMA.extend(
    {
        cv.Required(CONF_NAME): cv.templatable(cv.string),
        cv.Required(CONF_INDEX): cv.templatable(cv.int_range(min=0)),
    }
)


async def _option_base(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_index(await cg.templatable(config[CONF_INDEX], args, cg.int_)))
    return var


@automation.register_action(
    "package_manager.option_change",
    OptionChangeAction,
    cv.All(
        PM_OPTION_SCHEMA.extend(
            {
                cv.Optional(CONF_VALUE): cv.templatable(cv.string),
                cv.Optional(CONF_STEP): cv.templatable(cv.int_),
                cv.Optional(CONF_TOGGLE): cv.boolean,
                cv.Optional(CONF_ON_CHANGED): automation.validate_automation(single=True),
            }
        ),
        cv.has_exactly_one_key(CONF_VALUE, CONF_STEP, CONF_TOGGLE),
    ),
    synchronous=True,
)
async def option_change_to_code(config, action_id, template_arg, args):
    var = await _option_base(config, action_id, template_arg, args)
    if CONF_VALUE in config:
        cg.add(var.set_value(await cg.templatable(config[CONF_VALUE], args, cg.std_string)))
    if CONF_STEP in config:
        cg.add(var.set_step(await cg.templatable(config[CONF_STEP], args, cg.int_)))
    if config.get(CONF_TOGGLE):
        cg.add(var.set_toggle(True))
    if conf := config.get(CONF_ON_CHANGED):
        await automation.build_automation(var.get_changed_trigger(), [], conf)
    return var


@automation.register_action(
    "package_manager.option_entries",
    OptionEntriesAction,
    PM_OPTION_SCHEMA.extend(
        {
            cv.Optional(CONF_OFFSET, default=0): cv.templatable(cv.int_range(min=0)),
            cv.Required(CONF_ROWS): _rows_schema(OptionEntryRowTrigger),
            cv.Optional(CONF_ON_DONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def option_entries_to_code(config, action_id, template_arg, args):
    var = await _option_base(config, action_id, template_arg, args)
    cg.add(var.set_offset(await cg.templatable(config[CONF_OFFSET], args, cg.int_)))
    await _rows_to_code(var, config[CONF_ROWS], OPTION_ENTRY_ARGS)
    if conf := config.get(CONF_ON_DONE):
        await automation.build_automation(
            var.get_done_trigger(), [(cg.int_, "total"), (cg.int_, "shown"), (cg.int_, "offset")], conf
        )
    return var


@automation.register_action(
    "package_manager.option_entry_remove",
    OptionEntryRemoveAction,
    PM_OPTION_SCHEMA.extend(
        {
            cv.Required(CONF_ENTRY): cv.templatable(cv.int_range(min=0)),
            cv.Optional(CONF_ON_CHANGED): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def option_entry_remove_to_code(config, action_id, template_arg, args):
    var = await _option_base(config, action_id, template_arg, args)
    cg.add(var.set_entry(await cg.templatable(config[CONF_ENTRY], args, cg.int_)))
    if conf := config.get(CONF_ON_CHANGED):
        await automation.build_automation(var.get_changed_trigger(), [], conf)
    return var


@automation.register_action(
    "package_manager.option_entry_add",
    OptionEntryAddAction,
    PM_OPTION_SCHEMA.extend(
        {
            **{cv.Optional(key): cv.templatable(cv.string) for key in ENTRY_TEXT_FIELDS},
            cv.Optional("kind"): cv.templatable(cv.int_range(min=0, max=2)),
            cv.Optional("method"): cv.templatable(cv.int_range(min=0, max=2)),
            cv.Optional("need_response"): cv.templatable(cv.boolean),
            cv.Optional(CONF_ON_ADDED): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_INVALID): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def option_entry_add_to_code(config, action_id, template_arg, args):
    var = await _option_base(config, action_id, template_arg, args)
    for key in ENTRY_TEXT_FIELDS:
        if key in config:
            cg.add(getattr(var, f"set_{key}")(await cg.templatable(config[key], args, cg.std_string)))
    for key in ("kind", "method"):
        if key in config:
            cg.add(getattr(var, f"set_{key}")(await cg.templatable(config[key], args, cg.int_)))
    if "need_response" in config:
        cg.add(var.set_need_response(await cg.templatable(config["need_response"], args, cg.bool_)))
    if conf := config.get(CONF_ON_ADDED):
        await automation.build_automation(var.get_added_trigger(), [], conf)
    if conf := config.get(CONF_ON_INVALID):
        await automation.build_automation(var.get_invalid_trigger(), [], conf)
    return var


@automation.register_action(
    "package_manager.options_apply",
    OptionsApplyAction,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Required(CONF_NAME): cv.templatable(cv.string),
            cv.Optional(CONF_ENABLE, default=False): cv.boolean,
            cv.Optional(CONF_ON_DONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def options_apply_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_enable(config[CONF_ENABLE]))
    if conf := config.get(CONF_ON_DONE):
        await automation.build_automation(var.get_done_trigger(), [], conf)
    return var


@automation.register_action(
    "package_manager.options_reset",
    OptionsResetAction,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Optional(CONF_NAME): cv.templatable(cv.string),
            cv.Optional(CONF_DEFAULTS, default=False): cv.boolean,
            cv.Optional(CONF_ON_DONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def options_reset_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    if CONF_NAME in config:
        cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_defaults(config[CONF_DEFAULTS]))
    if conf := config.get(CONF_ON_DONE):
        await automation.build_automation(var.get_done_trigger(), [], conf)
    return var


@automation.register_action(
    "package_manager.stores",
    StoresAction,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Optional(CONF_STORE): cv.templatable(cv.int_),
            cv.Required(CONF_ROWS): _rows_schema(StoreRowTrigger),
            cv.Optional(CONF_ON_DONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def stores_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    if CONF_STORE in config:
        cg.add(var.set_store(await cg.templatable(config[CONF_STORE], args, cg.int_)))
    await _rows_to_code(var, config[CONF_ROWS], STORE_ROW_ARGS)
    if conf := config.get(CONF_ON_DONE):
        await automation.build_automation(var.get_done_trigger(), [(cg.int_, "total"), (cg.int_, "shown")], conf)
    return var


@automation.register_action(
    "package_manager.download_read",
    DownloadReadAction,
    PM_ACTION_SCHEMA.extend({cv.Required(CONF_ON_READ): automation.validate_automation(single=True)}),
    synchronous=True,
)
async def download_read_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.bool_, "folder"),
            (cg.bool_, "keep"),
            (cg.std_string, "path"),
            (cg.bool_, "auto_restore"),
            (cg.std_string, "error"),
        ],
        config[CONF_ON_READ],
    )
    return var


CONF_ON_FIRST_INSTALL = "on_first_install"


@automation.register_condition("package_manager.first_install", FirstInstallCondition, PM_ACTION_SCHEMA)
async def first_install_to_code(config, condition_id, template_arg, args):
    return await _parented(condition_id, template_arg, config)


@automation.register_action(
    "package_manager.restore_read",
    RestoreReadAction,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Optional(CONF_ON_UPDATE): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_FIRST_INSTALL): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_IDLE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def restore_read_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    progress = [
        (cg.bool_, "loading"),
        (cg.bool_, "starting"),
        (cg.int_, "done"),
        (cg.int_, "total"),
        (cg.std_string, "name"),
    ]
    if conf := config.get(CONF_ON_UPDATE):
        await automation.build_automation(var.get_update_trigger(), progress, conf)
    if conf := config.get(CONF_ON_FIRST_INSTALL):
        await automation.build_automation(
            var.get_first_install_trigger(), [(cg.bool_, "active"), *progress], conf
        )
    if conf := config.get(CONF_ON_IDLE):
        await automation.build_automation(var.get_idle_trigger(), [], conf)
    return var


@automation.register_action(
    "package_manager.restore_seen", RestoreSeenAction, PM_ACTION_SCHEMA, synchronous=True
)
async def restore_seen_to_code(config, action_id, template_arg, args):
    return await _parented(action_id, template_arg, config)


PM_STORE_SCHEMA = cv.maybe_simple_value(
    PM_ACTION_SCHEMA.extend({cv.Required(CONF_STORE): cv.templatable(cv.int_range(min=0, max=3))}), key=CONF_STORE
)


@automation.register_action("package_manager.store_default", StoreDefaultAction, PM_STORE_SCHEMA, synchronous=True)
async def store_default_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    cg.add(var.set_store(await cg.templatable(config[CONF_STORE], args, cg.int_)))
    return var


@automation.register_action("package_manager.store_forget", StoreForgetAction, PM_STORE_SCHEMA, synchronous=True)
async def store_forget_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    cg.add(var.set_store(await cg.templatable(config[CONF_STORE], args, cg.int_)))
    return var


@automation.register_action(
    "package_manager.download_set",
    DownloadSetAction,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Optional(CONF_FOLDER): cv.templatable(cv.boolean),
            cv.Optional("keep"): cv.templatable(cv.boolean),
        }
    ),
    synchronous=True,
)
async def download_set_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    if CONF_FOLDER in config:
        cg.add(var.set_folder(await cg.templatable(config[CONF_FOLDER], args, cg.bool_)))
    if "keep" in config:
        cg.add(var.set_keep(await cg.templatable(config["keep"], args, cg.bool_)))
    return var


@automation.register_action(
    "package_manager.auto_restore_set",
    AutoRestoreSetAction,
    cv.maybe_simple_value(
        PM_ACTION_SCHEMA.extend({cv.Required(CONF_ENABLED): cv.templatable(cv.boolean)}), key=CONF_ENABLED
    ),
    synchronous=True,
)
async def auto_restore_set_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    cg.add(var.set_enabled(await cg.templatable(config[CONF_ENABLED], args, cg.bool_)))
    return var


CONF_STORAGE = "storage"
CONF_SIZE_MB = "size_mb"
CONF_AS_DEFAULT = "as_default"
CONF_ON_PLAN = "on_plan"
CONF_ON_CREATED = "on_created"


@automation.register_action(
    "package_manager.disk_places",
    DiskPlacesAction,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Optional(CONF_FOLDER): cv.templatable(cv.string),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def disk_places_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    if CONF_FOLDER in config:
        cg.add(var.set_folder(await cg.templatable(config[CONF_FOLDER], args, cg.std_string)))
    await automation.build_automation(
        var.get_read_trigger(),
        [(cg.std_string, "options"), (cg.int_, "chosen"), (cg.int_, "count")],
        config[CONF_ON_READ],
    )
    return var


DISK_TARGET_SCHEMA = {
    cv.Required(CONF_STORAGE): cv.templatable(cv.int_),
    cv.Required(CONF_FILE): cv.templatable(cv.string),
    cv.Required(CONF_SIZE_MB): cv.templatable(cv.int_),
    cv.Optional(CONF_AS_DEFAULT, default=False): cv.templatable(cv.boolean),
}


@automation.register_action(
    "package_manager.disk_plan",
    DiskPlanAction,
    PM_ACTION_SCHEMA.extend(
        {
            **DISK_TARGET_SCHEMA,
            cv.Optional(CONF_STEP, default=0): cv.templatable(cv.int_range(min=-1, max=1)),
            cv.Required(CONF_ON_PLAN): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def disk_plan_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    cg.add(var.set_storage(await cg.templatable(config[CONF_STORAGE], args, cg.int_)))
    cg.add(var.set_file(await cg.templatable(config[CONF_FILE], args, cg.std_string)))
    cg.add(var.set_size_mb(await cg.templatable(config[CONF_SIZE_MB], args, cg.int_)))
    cg.add(var.set_as_default(await cg.templatable(config[CONF_AS_DEFAULT], args, cg.bool_)))
    cg.add(var.set_step(await cg.templatable(config[CONF_STEP], args, cg.int_)))
    await automation.build_automation(
        var.get_plan_trigger(),
        [
            (cg.int_, "size_mb"),
            (cg.std_string, "size_text"),
            (cg.std_string, "note"),
            (cg.std_string, "summary"),
            (cg.bool_, "mounted"),
            (cg.bool_, "fits"),
        ],
        config[CONF_ON_PLAN],
    )
    if conf := config.get(CONF_ON_ERROR):
        await automation.build_automation(var.get_error_trigger(), [(cg.std_string, "error")], conf)
    return var


@automation.register_action(
    "package_manager.disk_create",
    DiskCreateAction,
    PM_ACTION_SCHEMA.extend(
        {
            **DISK_TARGET_SCHEMA,
            cv.Optional(CONF_ON_CREATED): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def disk_create_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    cg.add(var.set_storage(await cg.templatable(config[CONF_STORAGE], args, cg.int_)))
    cg.add(var.set_file(await cg.templatable(config[CONF_FILE], args, cg.std_string)))
    cg.add(var.set_size_mb(await cg.templatable(config[CONF_SIZE_MB], args, cg.int_)))
    cg.add(var.set_as_default(await cg.templatable(config[CONF_AS_DEFAULT], args, cg.bool_)))
    if conf := config.get(CONF_ON_CREATED):
        await automation.build_automation(var.get_created_trigger(), [], conf)
    if conf := config.get(CONF_ON_ERROR):
        await automation.build_automation(var.get_error_trigger(), [(cg.std_string, "error")], conf)
    return var


@automation.register_action(
    "package_manager.options_changed",
    OptionsChangedAction,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Optional(CONF_NAME): cv.templatable(cv.string),
            cv.Optional(CONF_SECTION): cv.templatable(cv.string),
            cv.Required(CONF_ON_CHANGED): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def options_changed_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    if CONF_NAME in config:
        cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    if CONF_SECTION in config:
        cg.add(var.set_section(await cg.templatable(config[CONF_SECTION], args, cg.std_string)))
    await automation.build_automation(var.get_changed_trigger(), [], config[CONF_ON_CHANGED])
    return var


@automation.register_condition(
    "package_manager.option_is",
    OptionIsCondition,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Required(CONF_NAME): cv.templatable(cv.string),
            cv.Required(CONF_PATH): cv.templatable(cv.string),
            cv.Required(CONF_VALUE): cv.templatable(cv.string),
        }
    ),
)
async def option_is_to_code(config, condition_id, template_arg, args):
    var = await _parented(condition_id, template_arg, config)
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_path(await cg.templatable(config[CONF_PATH], args, cg.std_string)))
    cg.add(var.set_value(await cg.templatable(config[CONF_VALUE], args, cg.std_string)))
    return var


CONF_SHOWN = "shown"
CONF_APPLY = "apply"
CONF_ON_STEP = "on_step"
STEP_ARGS = [(cg.std_string, "name"), (cg.std_string, "title")]


@automation.register_action(
    "package_manager.option_steps",
    OptionStepsAction,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Optional(CONF_SHOWN, default=False): cv.templatable(cv.boolean),
            cv.Optional(CONF_EXPERT, default=False): cv.templatable(cv.boolean),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_STEP): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_DONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def option_steps_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    cg.add(var.set_shown(await cg.templatable(config[CONF_SHOWN], args, cg.bool_)))
    cg.add(var.set_expert(await cg.templatable(config[CONF_EXPERT], args, cg.bool_)))
    if conf := config.get(CONF_ON_ERROR):
        await automation.build_automation(var.get_error_trigger(), [(cg.std_string, "error")], conf)
    if conf := config.get(CONF_ON_STEP):
        await automation.build_automation(var.get_step_trigger(), STEP_ARGS, conf)
    if conf := config.get(CONF_ON_DONE):
        await automation.build_automation(var.get_done_trigger(), [], conf)
    return var


@automation.register_action(
    "package_manager.option_step_next",
    OptionStepNextAction,
    PM_ACTION_SCHEMA.extend(
        {
            cv.Required(CONF_APPLY): cv.templatable(cv.boolean),
            cv.Optional(CONF_EXPERT, default=False): cv.templatable(cv.boolean),
            cv.Optional(CONF_ON_STEP): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_DONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def option_step_next_to_code(config, action_id, template_arg, args):
    var = await _parented(action_id, template_arg, config)
    cg.add(var.set_apply(await cg.templatable(config[CONF_APPLY], args, cg.bool_)))
    cg.add(var.set_expert(await cg.templatable(config[CONF_EXPERT], args, cg.bool_)))
    if conf := config.get(CONF_ON_STEP):
        await automation.build_automation(var.get_step_trigger(), STEP_ARGS, conf)
    if conf := config.get(CONF_ON_DONE):
        await automation.build_automation(var.get_done_trigger(), [], conf)
    return var


CONF_BUS = "bus"
CONF_BUSES = "buses"
CONF_ON_EXPANDER = "on_expander"
CONF_ON_PIN = "on_pin"
CONF_ROW = "row"

PinHubsReadAction = package_manager_ns.class_(
    "PinHubsReadAction", automation.Action, cg.Parented.template(PackageManager)
)
PinHubWiringReadAction = package_manager_ns.class_(
    "PinHubWiringReadAction", automation.Action, cg.Parented.template(PackageManager)
)
PinHubWiringSaveAction = package_manager_ns.class_(
    "PinHubWiringSaveAction", automation.Action, cg.Parented.template(PackageManager)
)

PIN_HUB_BUSES_SCHEMA = PM_ACTION_SCHEMA.extend(
    {cv.Required(CONF_BUSES): cv.Schema({cv.string_strict: cv.string_strict})}
)
PIN_HUB_ROW_SCHEMA = PIN_HUB_BUSES_SCHEMA.extend({cv.Required(CONF_ROW): cv.templatable(cv.int_range(min=-1))})


async def _pin_hub_action(action_id, template_arg, config):
    var = await _parented(action_id, template_arg, config)
    for bus, label in config[CONF_BUSES].items():
        cg.add(var.add_bus(bus, label))
    return var


@automation.register_action(
    "package_manager.pin_hubs_read",
    PinHubsReadAction,
    PIN_HUB_ROW_SCHEMA.extend(
        {
            cv.Required(CONF_NAME): cv.templatable(cv.string),
            cv.Required(CONF_ON_EXPANDER): automation.validate_automation(single=True),
            cv.Required(CONF_ON_PIN): automation.validate_automation(single=True),
            cv.Required(CONF_ON_DONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def pin_hubs_read_to_code(config, action_id, template_arg, args):
    var = await _pin_hub_action(action_id, template_arg, config)
    cg.add(var.set_row(await cg.templatable(config[CONF_ROW], args, cg.int_)))
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    await automation.build_automation(
        var.get_expander_trigger(),
        [
            (cg.std_string, "title"),
            (cg.std_string, "detail"),
            (cg.bool_, "board"),
            (cg.bool_, "editable"),
            (cg.bool_, "chosen"),
        ],
        config[CONF_ON_EXPANDER],
    )
    await automation.build_automation(
        var.get_pin_trigger(),
        [(cg.int_, "pin"), (cg.std_string, "user"), (cg.bool_, "fixed")],
        config[CONF_ON_PIN],
    )
    await automation.build_automation(
        var.get_done_trigger(),
        [(cg.int_, "count"), (cg.std_string, "name"), (cg.std_string, "title"), (cg.bool_, "board")],
        config[CONF_ON_DONE],
    )
    return var


@automation.register_action(
    "package_manager.pin_hub_wiring_read",
    PinHubWiringReadAction,
    PIN_HUB_ROW_SCHEMA.extend({cv.Required(CONF_ON_READ): automation.validate_automation(single=True)}),
    synchronous=True,
)
async def pin_hub_wiring_read_to_code(config, action_id, template_arg, args):
    var = await _pin_hub_action(action_id, template_arg, config)
    cg.add(var.set_row(await cg.templatable(config[CONF_ROW], args, cg.int_)))
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.std_string, "name"),
            (cg.std_string, "title"),
            (cg.bool_, "spi"),
            (cg.std_string, "buses"),
            (cg.int_, "bus"),
            (cg.std_string, "values"),
            (cg.int_, "value"),
        ],
        config[CONF_ON_READ],
    )
    return var


@automation.register_action(
    "package_manager.pin_hub_wiring_save",
    PinHubWiringSaveAction,
    PIN_HUB_BUSES_SCHEMA.extend(
        {
            cv.Required(CONF_NAME): cv.templatable(PACKAGE_NAME),
            cv.Required(CONF_BUS): cv.templatable(cv.string),
            cv.Required(CONF_VALUE): cv.templatable(cv.string),
            cv.Optional(CONF_ON_SAVED): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def pin_hub_wiring_save_to_code(config, action_id, template_arg, args):
    var = await _pin_hub_action(action_id, template_arg, config)
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_bus(await cg.templatable(config[CONF_BUS], args, cg.std_string)))
    cg.add(var.set_value(await cg.templatable(config[CONF_VALUE], args, cg.std_string)))
    if conf := config.get(CONF_ON_SAVED):
        await automation.build_automation(var.get_saved_trigger(), [], conf)
    if conf := config.get(CONF_ON_ERROR):
        await automation.build_automation(var.get_error_trigger(), [(cg.std_string, "error")], conf)
    return var
