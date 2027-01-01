from pathlib import Path

from esphome import automation
from esphome.components import esp32
import esphome.codegen as cg
from esphome.components.storage import request_storage_worker
import esphome.config_validation as cv
from esphome.const import CONF_CLIENT_CERTIFICATE, CONF_CLIENT_CERTIFICATE_KEY, CONF_ID, CONF_NAME, CONF_TRIGGER_ID
from esphome.core import CORE
from esphome.helpers import cpp_string_escape

CODEOWNERS = ["@p1ngb4ck"]
DOMAIN = "cert_store"

CONF_DIRECTORY = "directory"
CONF_RELAY = "relay"
CONF_HTTP_SOURCES = "http_sources"
CONF_CA = "ca"


def AUTO_LOAD(config=None) -> list[str]:
    if isinstance(config, dict) and (config.get(CONF_RELAY) or config.get(CONF_HTTP_SOURCES)):
        return ["json", "relay_link"]
    return ["json"]


cert_store_ns = cg.esphome_ns.namespace("cert_store")
CertStore = cert_store_ns.class_("CertStore", cg.Component)


def _storage_dir(value):
    value = cv.string_strict(value)
    if not value.startswith("/") or value.endswith("/"):
        raise cv.Invalid("a directory's storage path, as /sd/certs")
    return value


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CertStore),
            cv.Optional(CONF_DIRECTORY): _storage_dir,
            cv.Optional(CONF_RELAY, default=False): cv.boolean,
            cv.Optional(CONF_HTTP_SOURCES, default=[]): cv.All(cv.ensure_list(cv.url), cv.Length(max=4)),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_with_framework(cv.Framework.ESP_IDF),
)


def cert_option(value):
    value = cv.string_strict(value)
    if value.startswith("/"):
        return value
    if ("/" in value or "." in value) and not Path(CORE.relative_config_path(value)).is_file():
        raise cv.Invalid(f"certificate file '{value}' not found relative to the config")
    return value


TLS_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_CA): cert_option,
        cv.Optional(CONF_CLIENT_CERTIFICATE): cert_option,
        cv.Optional(CONF_CLIENT_CERTIFICATE_KEY): cert_option,
    }
)


def validate_tls(config):
    if (CONF_CLIENT_CERTIFICATE in config) != (CONF_CLIENT_CERTIFICATE_KEY in config):
        raise cv.Invalid(f"'{CONF_CLIENT_CERTIFICATE}' and '{CONF_CLIENT_CERTIFICATE_KEY}' go together")
    return config


def tls_keys_present(config) -> bool:
    return any(key in config for key in (CONF_CA, CONF_CLIENT_CERTIFICATE, CONF_CLIENT_CERTIFICATE_KEY))


def _ref(value):
    if value is None:
        return "cert_store::CertRef{}"
    if value.startswith("/"):
        return f"cert_store::CertRef{{cert_store::CertSource::STORAGE, {cpp_string_escape(value)}, {len(value)}}}"
    if "/" in value or "." in value:
        content = Path(CORE.relative_config_path(value)).read_text(encoding="utf-8")
        return (
            f"cert_store::CertRef{{cert_store::CertSource::EMBEDDED, {cpp_string_escape(content)}, "
            f"{len(content.encode('utf-8'))}}}"
        )
    return f"cert_store::CertRef{{cert_store::CertSource::NAMED, {cpp_string_escape(value)}, {len(value)}}}"


def tls_refs(config):
    return cg.RawExpression(
        "cert_store::TlsRefs{"
        + ", ".join(_ref(config.get(key)) for key in (CONF_CA, CONF_CLIENT_CERTIFICATE, CONF_CLIENT_CERTIFICATE_KEY))
        + "}"
    )


async def to_code(config):
    from esphome.components.package_manager import build as package_build

    if package_build.package_pass():
        var = cg.new_Pvariable(config[CONF_ID])
    else:
        var = cg.Pvariable(config[CONF_ID], cg.MockObj(str(CertStore), "::").create())
    await cg.register_component(var, config)
    request_storage_worker()
    cg.add_define("USE_CERT_STORE")
    esp32.require_full_certificate_bundle()
    if CONF_DIRECTORY in config:
        cg.add(var.set_directory(config[CONF_DIRECTORY]))
    if config[CONF_RELAY] or config[CONF_HTTP_SOURCES]:
        from esphome.components import relay_link

        cg.add_define("USE_CERT_STORE_LINK")
        cg.add(var.set_relay_link(await relay_link.get_relay_link()))
        cg.add(var.set_relay(config[CONF_RELAY]))
        for url in config[CONF_HTTP_SOURCES]:
            cg.add(var.add_http_source(url))


CONF_CURRENT = "current"
CONF_CERTIFICATE = "certificate"
CONF_KEY = "key"
CONF_ON_LIST = "on_list"
CONF_ON_DONE = "on_done"
CONF_ON_START = "on_start"
CONF_ON_INVALID = "on_invalid"
CONF_ON_ERROR = "on_error"

CONF_ROWS = "rows"
CertRowTrigger = automation.Trigger.template(cg.std_string)
ListAction = cert_store_ns.class_("ListAction", automation.Action, cg.Parented.template(CertStore))
ChoiceAction = cert_store_ns.class_("ChoiceAction", automation.Action)
CONF_OFFSET = "offset"
CONF_FIRST = "first"
CONF_LAST = "last"
CONF_INDEX = "index"
CONF_COUNT = "count"
CONF_ON_NONE = "on_none"
CONF_ON_NAME = "on_name"
CONF_ON_ADD = "on_add"
ImportAction = cert_store_ns.class_("ImportAction", automation.Action, cg.Parented.template(CertStore))
ValidNameCondition = cert_store_ns.class_("ValidNameCondition", automation.Condition)


@automation.register_action(
    "cert_store.list",
    ListAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(CertStore),
            cv.Optional(CONF_CURRENT): cv.templatable(cv.string),
            cv.Optional(CONF_OFFSET, default=0): cv.templatable(cv.int_range(min=0)),
            cv.Optional(CONF_FIRST): cv.string_strict,
            cv.Optional(CONF_LAST): cv.string_strict,
            cv.Optional(CONF_ROWS, default=[]): cv.All(
                cv.ensure_list(
                    automation.validate_automation(
                        {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(CertRowTrigger)}, single=True
                    )
                ),
                cv.Length(max=32),
            ),
            cv.Required(CONF_ON_LIST): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
        }
    ),
    synchronous=False,
)
async def list_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    if CONF_CURRENT in config:
        cg.add(var.set_current(await cg.templatable(config[CONF_CURRENT], args, cg.std_string)))
    cg.add(var.set_offset(await cg.templatable(config[CONF_OFFSET], args, cg.int_)))
    if CONF_FIRST in config:
        cg.add(var.set_first(_text_fn(config[CONF_FIRST])))
    if CONF_LAST in config:
        cg.add(var.set_last(_text_fn(config[CONF_LAST])))
    for conf in config[CONF_ROWS]:
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID])
        await automation.build_automation(trigger, [(cg.std_string, "name")], conf)
        cg.add(var.add_row(trigger))
    await automation.build_automation(
        var.get_list_trigger(),
        [(cg.std_string, "names"), (cg.int_, "count"), (cg.int_, "selected")],
        config[CONF_ON_LIST],
    )
    if conf := config.get(CONF_ON_ERROR):
        await automation.build_automation(var.get_error_trigger(), [(cg.std_string, "error")], conf)
    return var


def _text_fn(text):
    key = None
    if "runtime_language" in CORE.config:
        from esphome.components import runtime_language

        key = runtime_language.register_text(text)
    if key is None:
        return cg.RawExpression(f"[]() -> const char * {{ return {cpp_string_escape(text)}; }}")
    expression = runtime_language.text_expression(key)
    return cg.RawExpression(f"[]() -> const char * {{ return {expression}; }}")


@automation.register_action(
    "cert_store.choice",
    ChoiceAction,
    cv.Schema(
        {
            cv.Required(CONF_INDEX): cv.templatable(cv.int_),
            cv.Required(CONF_COUNT): cv.templatable(cv.int_),
            cv.Required(CONF_NAME): cv.templatable(cv.string),
            cv.Optional(CONF_ON_NONE): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_NAME): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_ADD): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def choice_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_index(await cg.templatable(config[CONF_INDEX], args, cg.int_)))
    cg.add(var.set_count(await cg.templatable(config[CONF_COUNT], args, cg.int_)))
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    if conf := config.get(CONF_ON_NONE):
        await automation.build_automation(var.get_none_trigger(), [], conf)
    if conf := config.get(CONF_ON_NAME):
        await automation.build_automation(var.get_name_trigger(), [(cg.std_string, "name")], conf)
    if conf := config.get(CONF_ON_ADD):
        await automation.build_automation(var.get_add_trigger(), [], conf)
    return var


@automation.register_action(
    "cert_store.import",
    ImportAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(CertStore),
            cv.Required(CONF_NAME): cv.templatable(cv.string),
            cv.Required(CONF_CERTIFICATE): cv.templatable(cv.string),
            cv.Optional(CONF_KEY): cv.templatable(cv.string),
            cv.Optional(CONF_ON_START): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_INVALID): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_DONE): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
        }
    ),
    synchronous=False,
)
async def import_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    cg.add(var.set_certificate(await cg.templatable(config[CONF_CERTIFICATE], args, cg.std_string)))
    if CONF_KEY in config:
        cg.add(var.set_key(await cg.templatable(config[CONF_KEY], args, cg.std_string)))
    if conf := config.get(CONF_ON_START):
        await automation.build_automation(var.get_start_trigger(), [], conf)
    if conf := config.get(CONF_ON_INVALID):
        await automation.build_automation(var.get_invalid_trigger(), [], conf)
    if conf := config.get(CONF_ON_DONE):
        await automation.build_automation(var.get_done_trigger(), [], conf)
    if conf := config.get(CONF_ON_ERROR):
        await automation.build_automation(var.get_error_trigger(), [(cg.std_string, "error")], conf)
    return var


@automation.register_condition(
    "cert_store.valid_name",
    ValidNameCondition,
    cv.maybe_simple_value({cv.Required(CONF_NAME): cv.templatable(cv.string)}, key=CONF_NAME),
)
async def valid_name_to_code(config, condition_id, template_arg, args):
    var = cg.new_Pvariable(condition_id, template_arg)
    cg.add(var.set_name(await cg.templatable(config[CONF_NAME], args, cg.std_string)))
    return var
