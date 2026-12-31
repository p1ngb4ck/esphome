import functools

from esphome import automation, preferences
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import (
    CONF_DISABLED,
    CONF_ID,
    CONF_INCLUDES,
    CONF_NUM_ATTEMPTS,
    CONF_REBOOT_TIMEOUT,
    CONF_STORAGE,
    CONF_TIMEOUT,
    KEY_PAST_SAFE_MODE,
)
from esphome.core import CORE, ID, KEY_CODEGEN_SPLIT, CoroPriority, coroutine_with_priority
from esphome.cpp_generator import RawExpression
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import safe_set

CODEOWNERS = ["@paulmonigatti", "@jsuanet", "@kbx81"]
DOMAIN = "safe_mode"

CONF_BOOT_IS_GOOD_AFTER = "boot_is_good_after"
CONF_BOOT_IS_GOOD_ON_SHUTDOWN = "boot_is_good_on_shutdown"
CONF_ON_SAFE_MODE = "on_safe_mode"
CONF_ON_NORMAL_MODE = "on_normal_mode"
CONF_KEEP_COMPONENTS = "keep_components"
CONF_KEEP_IDS = "keep_ids"
CONF_CORE_COMPONENTS = "core_components"
CONF_CORE_IDS = "core_ids"
CONF_WAIT_FOR_USB = "wait_for_usb"
SAFE_LEVEL = "esphome::safe_mode::global_safe_level"
KEY_SAFE_SET = "safe_mode_safe_set"

safe_mode_ns = cg.esphome_ns.namespace("safe_mode")
SafeModeComponent = safe_mode_ns.class_("SafeModeComponent", cg.Component)


def _remove_id_if_disabled(value: ConfigType) -> ConfigType:
    value = value.copy()
    if value[CONF_DISABLED]:
        value.pop(CONF_ID)
    return value


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SafeModeComponent),
            cv.Optional(
                CONF_BOOT_IS_GOOD_AFTER, default="1min"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_BOOT_IS_GOOD_ON_SHUTDOWN, default=True): cv.boolean,
            cv.Optional(CONF_DISABLED, default=False): cv.boolean,
            cv.Optional(CONF_NUM_ATTEMPTS, default="10"): cv.positive_not_null_int,
            cv.Optional(
                CONF_REBOOT_TIMEOUT, default="5min"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_ON_SAFE_MODE): automation.validate_automation({}),
            cv.Optional(CONF_ON_NORMAL_MODE): automation.validate_automation({}),
            cv.Optional(CONF_CORE_COMPONENTS, default=[]): cv.ensure_list(cv.string_strict),
            cv.Optional(CONF_CORE_IDS, default=[]): cv.ensure_list(cv.string_strict),
            cv.Optional(CONF_KEEP_COMPONENTS, default=[]): cv.ensure_list(cv.string_strict),
            cv.Optional(CONF_KEEP_IDS, default=[]): cv.ensure_list(cv.string_strict),
            cv.Optional(CONF_INCLUDES, default=[]): cv.ensure_list(cv.file_),
            cv.Optional(CONF_WAIT_FOR_USB): cv.Schema(
                {
                    cv.Optional(
                        CONF_TIMEOUT, default="30s"
                    ): cv.positive_time_period_milliseconds,
                }
            ),
            **preferences.storage_schema(),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _remove_id_if_disabled,
)


def _split(config: ConfigType) -> bool:
    return not config[CONF_DISABLED] and bool(
        config[CONF_KEEP_COMPONENTS] or config[CONF_KEEP_IDS] or config[CONF_INCLUDES]
    )


def _compute(full_config, config: ConfigType) -> None:
    try:
        safe = safe_set.compute(
            full_config,
            config[CONF_CORE_COMPONENTS],
            config[CONF_KEEP_COMPONENTS],
            config[CONF_KEEP_IDS],
            {str(path.resolve()) for path in config[CONF_INCLUDES]},
            config[CONF_CORE_IDS],
        )
    except ValueError as err:
        raise cv.Invalid(f"{CONF_KEEP_IDS} / {CONF_CORE_IDS}: '{err}' is not declared in this configuration") from err
    CORE.data[KEY_SAFE_SET] = safe
    CORE.data[KEY_CODEGEN_SPLIT] = (
        functools.partial(safe_set.classify, safe),
        (None, f"{SAFE_LEVEL} == 3", f"{SAFE_LEVEL} == 2", f"{SAFE_LEVEL} >= 2"),
        {
            safe_set.CLASS_NORMAL: "esphome::safe_mode::normal_setup",
            safe_set.CLASS_RESCUE: "esphome::safe_mode::rescue_setup",
            safe_set.CLASS_RECOVERY: "esphome::safe_mode::recovery_setup",
        },
    )


@coroutine_with_priority(CoroPriority.FINAL + 1)
async def _safe_set_job(config: ConfigType) -> None:
    keep_ids = list(config[CONF_KEEP_IDS])
    core_ids = list(config[CONF_CORE_IDS])
    while True:
        try:
            _compute(CORE.config, {**config, CONF_KEEP_IDS: keep_ids, CONF_CORE_IDS: core_ids})
            return
        except cv.Invalid as err:
            missing = str(err).split("'")[1] if "'" in str(err) else ""
            if missing in keep_ids:
                keep_ids.remove(missing)
            elif missing in core_ids:
                core_ids.remove(missing)
            else:
                raise


def _final_validate(config: ConfigType) -> None:
    if not _split(config):
        return
    from esphome.config import ConfigValidationStep

    class SafeSetStep(ConfigValidationStep):
        priority = -35.0

        def run(self, result) -> None:
            if result.errors:
                return
            with result.catch_error([DOMAIN]):
                _compute(result, config)

    fv.full_config.get().add_validation_step(SafeSetStep())


FINAL_VALIDATE_SCHEMA = _final_validate


automation.register_apply_action(
    "safe_mode.enter",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(SafeModeComponent),
        }
    ),
    automation.ApplyCall("restart_in_safe_mode()"),
)


automation.register_apply_action(
    "safe_mode.leave",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(SafeModeComponent),
        }
    ),
    automation.ApplyCall("leave_safe_mode()"),
)


automation.register_apply_condition(
    "safe_mode.is_active",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(SafeModeComponent),
        }
    ),
    "is_active()",
)


automation.register_apply_action(
    "safe_mode.mark_successful",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(SafeModeComponent),
        }
    ),
    automation.ApplyCall("mark_successful()"),
)


_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(CONF_ON_SAFE_MODE, "add_on_safe_mode_callback"),
    automation.CallbackAutomation(CONF_ON_NORMAL_MODE, "add_on_normal_mode_callback"),
)
_request_safe_callback = cg.slot_counter("ESPHOME_SAFE_MODE_CALLBACK_COUNT")
_request_normal_callback = cg.slot_counter("ESPHOME_SAFE_MODE_NORMAL_CALLBACK_COUNT")
PACKAGE_CORE_DEFINES = ("USE_SAFE_MODE_CALLBACK",)


def request_normal_mode_callback() -> None:
    """Reserve a slot for one add_on_normal_mode_callback() of another component."""
    cg.add_define("USE_SAFE_MODE_CALLBACK")
    _request_safe_callback()
    _request_normal_callback()


async def package_triggers_to_code(var, config: ConfigType) -> None:
    cg.add_define("USE_SAFE_MODE_CALLBACK")
    for _ in range(max(1, len(config.get(CONF_ON_SAFE_MODE, [])))):
        _request_safe_callback()
    for _ in range(max(1, len(config.get(CONF_ON_NORMAL_MODE, [])))):
        _request_normal_callback()
    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)


async def _default_pages(config: ConfigType):
    lvgl = CORE.config.get("lvgl")
    lvgl = lvgl[0] if isinstance(lvgl, list) and lvgl else lvgl
    safe = CORE.data.get(KEY_SAFE_SET)
    if not _split(config) or not isinstance(lvgl, dict) or safe is None:
        return None
    pages = lvgl.get("pages") or []
    safe_page = next((p for p in pages if safe.in_include(p)), None)
    normal_page = next((p for p in pages if not safe.in_include(p)), None)
    if safe_page is None or normal_page is None:
        return None
    return (
        await cg.get_variable(lvgl[CONF_ID]),
        await cg.get_variable(safe_page[CONF_ID]),
        await cg.get_variable(normal_page[CONF_ID]),
    )


async def _normal_only_stop(var) -> None:
    safe = CORE.data.get(KEY_SAFE_SET)
    if safe is None:
        return
    if "ota" in CORE.config:
        from esphome.components.ota import request_ota_state_listeners

        request_ota_state_listeners()
        cg.add_define("USE_SAFE_MODE_OTA_SWITCH")
    stops = []
    for unit, value in safe.units.items():
        if safe_set.classify(safe, unit) != safe_set.CLASS_NORMAL or not isinstance(value, dict):
            continue
        ident = value.get(CONF_ID)
        if (
            isinstance(ident, ID)
            and ident.is_declaration
            and ident.type is not None
            and ident.type.inherits_from(cg.Component)
        ):
            stops.append((unit, ident))
    if not stops:
        return
    cg.add(var.init_normal_only(len(stops)))
    for unit, ident in stops:
        component = await cg.get_variable(ident)
        with CORE.codegen_unit(unit):
            cg.add(var.add_normal_only(component))


@coroutine_with_priority(CoroPriority.APPLICATION)
async def to_code(config: ConfigType) -> None:
    if _split(config):
        CORE.add_job(_safe_set_job, config)
    if not config[CONF_DISABLED]:
        var = await cg.new_component(config)

        if config[CONF_BOOT_IS_GOOD_ON_SHUTDOWN]:
            cg.add_define("USE_SAFE_MODE_BOOT_IS_GOOD_ON_SHUTDOWN")

        pages = await _default_pages(config)
        on_safe_mode = config.get(CONF_ON_SAFE_MODE, [])
        on_normal_mode = config.get(CONF_ON_NORMAL_MODE, [])
        if on_safe_mode or on_normal_mode or pages:
            extra = 1 if pages else 0
            cg.add_define("USE_SAFE_MODE_CALLBACK")
            for _ in range(max(1, len(on_safe_mode) + extra)):
                _request_safe_callback()
            for _ in range(max(1, len(on_normal_mode) + extra)):
                _request_normal_callback()
            await automation.build_callback_automations(
                var, config, _CALLBACK_AUTOMATIONS
            )
            if pages:
                lvgl, safe_page, normal_page = pages
                for method, page in (("add_on_safe_mode_callback", safe_page), ("add_on_normal_mode_callback", normal_page)):
                    cg.add(
                        getattr(var, method)(
                            RawExpression(
                                f"[]() {{ if (!{lvgl}->is_paused()) {lvgl}->show_page({page}->index, "
                                f"LV_SCREEN_LOAD_ANIM_NONE, 0); }}"
                            )
                        )
                    )

        condition = var.should_enter_safe_mode(
            config[CONF_NUM_ATTEMPTS],
            config[CONF_REBOOT_TIMEOUT],
            config[CONF_BOOT_IS_GOOD_AFTER],
            preferences.is_in_flash(config[CONF_STORAGE]),
        )
        if _split(config):
            cg.add_define("USE_SAFE_MODE_SPLIT")
            cg.add(condition)
            await _normal_only_stop(var)
            if (wait := config.get(CONF_WAIT_FOR_USB)) is not None:
                cg.add_define("USE_SAFE_MODE_WAIT_USB")
                cg.add(var.set_wait_timeout(wait[CONF_TIMEOUT]))
        else:
            cg.add(RawExpression(f"if ({condition}) return"))

    CORE.data[DOMAIN] = {}
    CORE.data[DOMAIN][KEY_PAST_SAFE_MODE] = True
