from esphome import automation
import esphome.codegen as cg
from esphome.components import display, runtime_image
from esphome.components.const import CONF_REQUEST_HEADERS
from esphome.components.http_request import CONF_HTTP_REQUEST_ID, HttpRequestComponent
from esphome.components.image import CONF_TRANSPARENCY, add_metadata
from esphome.components.runtime_image import IMAGE_FORMATS
import esphome.config_validation as cv
from esphome.const import (
    CONF_BUFFER_SIZE,
    CONF_DISPLAY_ID,
    CONF_FORMAT,
    CONF_ID,
    CONF_ON_ERROR,
    CONF_PATH,
    CONF_TYPE,
    CONF_URL,
)
from esphome.core import Lambda
from esphome.types import ConfigType

CODEOWNERS = ["@guillempages", "@clydebarrow"]


def AUTO_LOAD(config: ConfigType) -> list[str]:
    """runtime_image is always needed. http_request is only required for a network url: source;
    a local path: source needs storage instead and pulls in nothing http-related."""
    load = ["runtime_image"]
    if config and config.get(CONF_URL) is not None:
        load.append("http_request")
    else:
        load.append("storage")
    return load


CONF_ON_DOWNLOAD_FINISHED = "on_download_finished"
CONF_ON_DOWNLOAD_STARTED = "on_download_started"
CONF_ON_DOWNLOAD_PROGRESS = "on_download_progress"
CONF_UPDATE = "update"

online_image_ns = cg.esphome_ns.namespace("online_image")

OnlineImage = online_image_ns.class_(
    "OnlineImage", cg.PollingComponent, runtime_image.RuntimeImage
)

# Actions
SetUrlAction = online_image_ns.class_(
    "OnlineImageSetUrlAction", automation.Action, cg.Parented.template(OnlineImage)
)
ReleaseImageAction = online_image_ns.class_(
    "OnlineImageReleaseAction", automation.Action, cg.Parented.template(OnlineImage)
)


def _validate_local_path(value):
    """A local storage source is a POSIX path (/sdcard/img.png); file:// is accepted as an
    optional backward-compatible alias and left in place for the reader to strip."""
    value = cv.string_strict(value)
    if not value.startswith("file://") and not value.startswith("/"):
        raise cv.Invalid("path must be an absolute POSIX path (e.g. /sdcard/img.png)")
    return value


ONLINE_IMAGE_SCHEMA = (
    runtime_image.runtime_image_schema(OnlineImage)
    .extend(
        {
            # Source is exactly one of:
            #   url:  an http(s):// address, fetched via http_request
            #   path: a local storage path (POSIX; file:// accepted as an alias)
            cv.GenerateID(CONF_HTTP_REQUEST_ID): cv.use_id(HttpRequestComponent),
            cv.Optional(CONF_URL): cv.url,
            cv.Optional(CONF_PATH): _validate_local_path,
            cv.Optional(CONF_DISPLAY_ID): cv.use_id(display.DisplayClient),
            # AUTO (Content-Type detection) is online_image specific; not in the shared registry
            cv.Required(CONF_FORMAT): cv.one_of(*IMAGE_FORMATS, "AUTO", upper=True),
            cv.Optional(CONF_BUFFER_SIZE, default=65536): cv.int_range(256, 65536),
            cv.Optional(runtime_image.CONF_DOUBLE_BUFFER, default=False): cv.boolean,
            cv.Optional(CONF_REQUEST_HEADERS): cv.All(
                cv.Schema({cv.string: cv.templatable(cv.string)})
            ),
            cv.Optional(CONF_ON_DOWNLOAD_STARTED): automation.validate_automation({}),
            cv.Optional(CONF_ON_DOWNLOAD_FINISHED): automation.validate_automation({}),
            cv.Optional(CONF_ON_DOWNLOAD_PROGRESS): automation.validate_automation({}),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation({}),
        }
    )
    .extend(cv.polling_component_schema("never"))
)


def _validate_source(config: ConfigType) -> ConfigType:
    has_url = config.get(CONF_URL) is not None
    has_path = config.get(CONF_PATH) is not None
    if has_url and has_path:
        raise cv.Invalid(
            "Specify at most one image source: 'url' (an http(s):// address) or "
            "'path' (a local storage path); without one the source is set by "
            "online_image.set_url."
        )
    # A local path never uses http_request; drop the auto-generated id so the component
    # neither parents nor auto-loads http_request.
    if not has_url:
        config.pop(CONF_HTTP_REQUEST_ID, None)
    return config


# Shared schema used by both the (deprecated) top-level `online_image:` key and
# the `image:` `platform: online_image` entry.
ONLINE_IMAGE_CONFIG_SCHEMA = cv.All(
    ONLINE_IMAGE_SCHEMA,
    _validate_source,
    cv.require_framework_version(
        esp32_arduino=cv.Version(0, 0, 0),
        esp_idf=cv.Version(4, 0, 0),
        rp2_arduino=cv.Version(0, 0, 0),
        host=cv.Version(0, 0, 0),
    ),
    runtime_image.validate_runtime_image_settings,
)


SET_URL_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(OnlineImage),
        cv.Required(CONF_URL): cv.templatable(cv.url),
        cv.Optional(CONF_UPDATE, default=True): cv.templatable(bool),
    }
)

RELEASE_IMAGE_SCHEMA = automation.maybe_simple_id(
    {
        cv.GenerateID(): cv.use_id(OnlineImage),
    }
)


automation.register_apply_action(
    "online_image.set_url",
    SET_URL_SCHEMA,
    automation.ApplyField(CONF_URL, "set_url", cg.std_string),
    automation.ApplyField(CONF_UPDATE, "update_if", cg.bool_),
)

automation.register_apply_action(
    "online_image.release",
    RELEASE_IMAGE_SCHEMA,
    automation.ApplyCall("release()"),
)


_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(
        CONF_ON_DOWNLOAD_STARTED, "add_on_download_started_callback"
    ),
    automation.CallbackAutomation(
        CONF_ON_DOWNLOAD_FINISHED, "add_on_finished_callback", [(bool, "cached")]
    ),
    automation.CallbackAutomation(
        CONF_ON_DOWNLOAD_PROGRESS,
        "add_on_progress_callback",
        [(float, "progress"), (cg.size_t, "bytes_read")],
    ),
    automation.CallbackAutomation(CONF_ON_ERROR, "add_on_error_callback"),
)


async def setup_online_image(config: ConfigType) -> None:
    # Use the enhanced helper function to get all runtime image parameters
    settings = await runtime_image.process_runtime_image_config(config)
    add_metadata(
        config[CONF_ID],
        settings.width,
        settings.height,
        config[CONF_TYPE],
        config[CONF_TRANSPARENCY],
    )

    source = config[CONF_URL] if CONF_URL in config else config.get(CONF_PATH, "")
    var = await cg.new_component(
        config,
        source,
        settings.width,
        settings.height,
        settings.format_enum,
        settings.image_type_enum,
        settings.transparent,
        settings.placeholder or cg.nullptr,
        config[CONF_BUFFER_SIZE],
        settings.byte_order_big_endian,
    )
    if CONF_HTTP_REQUEST_ID in config:
        cg.add_define("USE_ONLINE_IMAGE_HTTP")
        await cg.register_parented(var, config[CONF_HTTP_REQUEST_ID])
    if settings.double_buffer:
        cg.add(var.set_double_buffer(True))
    if CONF_DISPLAY_ID in config:
        cg.add(var.set_display_client(await cg.get_variable(config[CONF_DISPLAY_ID])))

    for key, value in config.get(CONF_REQUEST_HEADERS, {}).items():
        if isinstance(value, Lambda):
            template_ = await cg.templatable(value, [], cg.std_string)
            cg.add(var.add_request_header(key, template_))
        else:
            cg.add(var.add_request_header(key, value))

    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)


CONFIG_SCHEMA = ONLINE_IMAGE_CONFIG_SCHEMA

to_code = setup_online_image
