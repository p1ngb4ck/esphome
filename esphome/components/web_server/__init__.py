from __future__ import annotations

import base64
import gzip
import logging
from pathlib import Path
import re
from typing import Any

import esphome.codegen as cg
from esphome.components import cert_store, storage, web_server_base, web_server_idf
from esphome.components.json import enable_arena
from esphome.components.web_server_base import (
    CONF_WEB_SERVER_BASE_ID,
    MAX_ORIGIN_LENGTH,
)
import esphome.config_validation as cv

# Re-exported so entity components and external components keep importing
# these from web_server; defined outside this package so entity base
# schemas do not need to import it.
from esphome.const import (  # noqa: F401
    CONF_AP,
    CONF_AUTH,
    CONF_COMPRESSION,
    CONF_CSS_INCLUDE,
    CONF_CSS_URL,
    CONF_ENABLE_PRIVATE_NETWORK_ACCESS,
    CONF_ID,
    CONF_INCLUDE_INTERNAL,
    CONF_JS_INCLUDE,
    CONF_JS_URL,
    CONF_LOCAL,
    CONF_LOG,
    CONF_MANUAL_IP,
    CONF_NAME,
    CONF_NETWORKS,
    CONF_OTA,
    CONF_PASSWORD,
    CONF_PORT,
    CONF_SORTING_GROUP_ID,
    CONF_SORTING_WEIGHT,
    CONF_STATIC_IP,
    CONF_TYPE,
    CONF_USERNAME,
    CONF_VERSION,
    CONF_WEB_SERVER,
    CONF_WEB_SERVER_ID,
    CONF_WIFI,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_LN882X,
    PLATFORM_RP2,
    PLATFORM_RTL87XX,
)
from esphome.core import CORE, ID, CoroPriority, coroutine_with_priority
from esphome.core.entity_helpers import WEBSERVER_SORTING_SCHEMA  # noqa: F401
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)


DOMAIN = "web_server"
PACKAGE_CORE_DEFINES = ("USE_JSON_ARENA",)

ADDITIONS = (
    "web_file_api",
    "web_file_browser",
    "web_packages",
    "web_publishing",
    "web_settings",
)

AUTH_TYPE_BASIC = "basic"
AUTH_TYPE_DIGEST = "digest"

CONF_SORTING_GROUPS = "sorting_groups"
CONF_ALLOWED_ORIGINS = "allowed_origins"

# Not yet in esphome/const.py
CONF_FILE_API = "file_api"

FILE_API_DEFAULTS = {
    "max_dir_entries": 64,
    "enable_list": True,
    "enable_read": True,
    "enable_write": True,
    "enable_delete": True,
    "enable_mount": True,
    "enable_unmount": True,
    "enable_format": False,
}
CONF_FILE_BROWSER = "file_browser"
CONF_ACTIONS_AS_ICONS = "actions_as_icons"
CONF_CHANGE_POLL_INTERVAL = "change_poll_interval"
CONF_VARIANT = "variant"
CONF_ASSET_SOURCE = "asset_source"
CONF_ASSET_PATH = "asset_path"
CONF_TEXT_FILE_FORMATS = "text_file_formats"
CONF_PUBLISH_ALL_ENTITIES = "publish_all_entities"
CONF_TLS_CERTIFICATE = "tls_certificate"
CONF_TLS_PORT = "tls_port"
CONF_TLS_MAX_SESSIONS = "tls_max_sessions"
CONF_CERT_STORE_ID = "cert_store_id"
TLS_SESSIONS_MAX = 4

BROWSER_SIMPLE = "simple"
BROWSER_ADVANCED = "advanced"
ASSETS_FLASH = "flash"
ASSETS_STORAGE = "storage"

CONF_MAX_DIR_ENTRIES = "max_dir_entries"
CONF_STORAGE_ID = "storage_id"
# file_api per-operation access options. Each gates a group of endpoints server-side (a
# disallowed call is rejected with 403) and is advertised to the browser so it never renders a
# button that could only fail. All default to True (no behaviour change for existing configs).
CONF_ENABLE_LIST = "enable_list"  # /files/list, /files/stat
CONF_ENABLE_READ = "enable_read"  # /files/download, /files/copy (copy is a read)
CONF_ENABLE_WRITE = "enable_write"  # /files/upload, /files/mkdir (shared with raw_api)
CONF_ENABLE_DELETE = "enable_delete"  # /files/delete, /files/move (move deletes source)
CONF_ENABLE_MOUNT = "enable_mount"  # /files/mount
CONF_ENABLE_UNMOUNT = "enable_unmount"  # /files/unmount
CONF_ENABLE_FORMAT = "enable_format"  # /files/format (destructive; default off)
CONF_RAW_API = "raw_api"
CONF_DEVICE_ID = "device_id"

# Schema default that also matches the C++ initializer in web_server_base.h; codegen
# skips the setter when the config equals it.
DEFAULT_PORT = 80


def AUTO_LOAD() -> list[str]:
    # No config parameter: a dynamic auto-load would satisfy ota.web_server's dependency too late
    auto_load = ["json", "web_server_base", "api_core"]
    raw = CORE.raw_config or {}
    # The AP mode DNS server needs socket; CORE.raw_config already has a wifi block from a package
    wifi = raw.get(CONF_WIFI)
    if (
        CORE.is_esp32
        and wifi is not None
        and (not isinstance(wifi, dict) or CONF_AP in wifi)
    ):
        auto_load.append("socket")
    # storage only for the optional file_api:, file_browser: and raw_api: blocks
    web_server = raw.get(DOMAIN)
    if isinstance(web_server, dict) and any(
        key in web_server for key in (CONF_FILE_API, CONF_FILE_BROWSER, CONF_RAW_API)
    ):
        auto_load.append("storage")
    return auto_load + _legacy_additions(raw)


def _legacy_additions(raw: dict[str, Any]) -> list[str]:
    web_server = raw.get(DOMAIN)
    if not isinstance(web_server, dict):
        web_server = {}
    version_3 = str(web_server.get(CONF_VERSION, 2)) == "3"
    wanted = []
    if CONF_FILE_API in web_server or CONF_FILE_BROWSER in web_server:
        wanted.append("web_file_api")
    if CONF_FILE_BROWSER in web_server:
        wanted.append("web_file_browser")
    if version_3 and "package_manager" in raw:
        wanted.append("web_packages")
    if version_3 and CORE.is_esp32:
        wanted.append("web_publishing")
    return [name for name in wanted if name not in raw]


def own_key(domain: str) -> bool:
    return domain in (CORE.raw_config or {})


web_server_ns = cg.esphome_ns.namespace("web_server")
WebServer = web_server_ns.class_("WebServer", cg.Component)

WebServerRawApi = web_server_ns.class_("WebServerRawApi", cg.Component)
WebServerCommandApi = web_server_ns.class_("WebServerCommandApi", cg.Component)
WebScriptTab = web_server_ns.class_("WebScriptTab", cg.Component)

sorting_groups = {}


# js_url filled in for each version when the config leaves it out; css_url defaults to "".
DEFAULT_JS_URLS = {
    2: "https://oi.esphome.io/v2/www.js",
    3: "https://oi.esphome.io/v3/www.js",
}


def default_url(config: ConfigType) -> ConfigType:
    config = config.copy()
    config.setdefault(CONF_CSS_URL, "")
    config.setdefault(CONF_JS_URL, DEFAULT_JS_URLS[config[CONF_VERSION]])
    return config


def validate_version_removed(value: int) -> int:
    if value == 1:
        raise cv.Invalid(
            "Version 1 of 'web_server' was removed in 2027.1.0. "
            "Use version 2 (the default) or version 3."
        )
    return value


def validate_auth_type_deprecated(auth: ConfigType) -> ConfigType:
    # Remove before 2027.1.0: the default auth scheme changes from basic to digest.
    if CONF_TYPE not in auth:
        _LOGGER.warning(
            "The 'web_server' 'auth' scheme currently defaults to 'basic', which sends the "
            "password over the network in an easily reversible form. The default will change "
            "to 'digest' in ESPHome 2027.1.0. To keep using basic authentication, set "
            "'type: basic' under 'auth:' explicitly; otherwise set 'type: digest' now to "
            "adopt the more secure scheme."
        )
    return auth


def _validate_auth_credentials(auth: ConfigType) -> ConfigType:
    username = auth[CONF_USERNAME]
    password = auth[CONF_PASSWORD]
    if CORE.is_esp32 and not username and not password:
        return auth
    for key, value in ((CONF_USERNAME, username), (CONF_PASSWORD, password)):
        if not value:
            raise cv.Invalid("length of value must be at least 1", path=[key])
    return auth


def validate_ota(config: ConfigType) -> ConfigType:
    # The OTA option only accepts False to explicitly disable OTA for web_server
    # IMPORTANT: Setting ota: false ONLY affects the web_server component
    # The captive_portal component will still be able to perform OTA updates
    if CONF_OTA in config and config[CONF_OTA] is not False:
        raise cv.Invalid(
            f"The '{CONF_OTA}' option in 'web_server' only accepts 'false' to disable OTA. "
            f"To enable OTA, please use the new OTA platform structure instead:\n\n"
            f"ota:\n"
            f"  - platform: web_server\n\n"
            f"See https://esphome.io/components/ota for more information."
        )
    return config


# An Origin header is always "scheme://host[:port]" with no path or trailing slash.
_ORIGIN_RE = re.compile(r"^[a-zA-Z][a-zA-Z0-9+.-]*://[^/\s]+$")


def validate_origin(value: Any) -> str:
    # "*" is the wildcard that allows any origin.
    if value == "*":
        return value
    value = cv.string_strict(value)
    if not _ORIGIN_RE.match(value):
        raise cv.Invalid(
            f"'{value}' is not a valid origin. An origin must be 'scheme://host[:port]' with no "
            f"path or trailing slash (e.g. 'https://example.com'), or '*' to allow any origin."
        )
    if len(value) > MAX_ORIGIN_LENGTH:
        raise cv.Invalid(
            f"'{value}' is too long; an allowed origin can have at most "
            f"{MAX_ORIGIN_LENGTH} characters."
        )
    # Browsers send the scheme and host lowercased in the Origin header, so normalize to match.
    return value.lower()


def validate_private_network_access(config: ConfigType) -> ConfigType:
    # PNA preflights are always cross-origin, so they can only be authorized against the
    # allowed_origins list. Enabling PNA without any origins would deny every PNA request.
    if (
        config[CONF_ENABLE_PRIVATE_NETWORK_ACCESS]
        and config.get(CONF_ALLOWED_ORIGINS) is None
    ):
        raise cv.Invalid(
            f"'{CONF_ALLOWED_ORIGINS}' must be set when "
            f"'{CONF_ENABLE_PRIVATE_NETWORK_ACCESS}' is enabled. List each origin that is "
            f"allowed to reach the device (e.g. 'https://example.com'). '*' allows any origin "
            f"but is not recommended.",
            path=[CONF_ENABLE_PRIVATE_NETWORK_ACCESS],
        )
    return config


def _validate_no_sorting_component(
    sorting_component: str,
    webserver_version: int,
    config: ConfigType,
    path: list[str] | None = None,
) -> None:
    if path is None:
        path = []
    if CONF_WEB_SERVER in config and sorting_component in config[CONF_WEB_SERVER]:
        raise cv.FinalExternalInvalid(
            f"{sorting_component} on entities is not supported in web_server version {webserver_version}",
            path=path + [sorting_component],
        )
    for p, value in config.items():
        if isinstance(value, dict):
            _validate_no_sorting_component(
                sorting_component, webserver_version, value, path + [p]
            )
        elif isinstance(value, list):
            for i, item in enumerate(value):
                if isinstance(item, dict):
                    _validate_no_sorting_component(
                        sorting_component, webserver_version, item, path + [p, i]
                    )


def _final_validate_sorting(config: ConfigType) -> None:
    if (webserver_version := config.get(CONF_VERSION)) != 3:
        _validate_no_sorting_component(
            CONF_SORTING_WEIGHT, webserver_version, fv.full_config.get()
        )
        _validate_no_sorting_component(
            CONF_SORTING_GROUP_ID, webserver_version, fv.full_config.get()
        )


def _consume_web_server_sockets(config: ConfigType) -> ConfigType:
    """Register socket needs for web_server component."""
    # Web server needs typically 5 concurrent client connections
    # (browser opens connections for page resources, SSE event stream, and POST
    # requests for entity control which may linger before closing)
    web_server_base.add_httpd_clients(5, DOMAIN)
    if CORE.is_esp32 and config.get(CONF_CERT_STORE_ID) is not None:
        from esphome.components import socket

        socket.consume_sockets(1, "web_server_tls", socket.SocketType.TCP_LISTEN)(config)
        socket.consume_sockets(2, "web_server_tls", socket.SocketType.UDP)(config)
        socket.consume_sockets(TLS_SESSIONS_MAX, "web_server_tls")(config)
    # No event streams with set_ssl_credentials(); the cert_store server has them
    web_server_idf.require_plain_http(DOMAIN)
    return config


def _cert_name(value):
    value = cv.string_strict(value)
    if value and not all(c.isalnum() or c in "_-" for c in value):
        raise cv.Invalid("a certificate name of the certificate store: letters, digits, '_' and '-'")
    return value


sorting_group = {
    cv.Required(CONF_ID): cv.declare_id(cg.int_),
    cv.Required(CONF_NAME): cv.string,
    cv.Optional(CONF_SORTING_WEIGHT): cv.float_,
}

def _text_file_format(value):
    value = cv.string(value).strip().lower()
    return value if value.startswith(".") else "." + value


def _validate_file_browser(config):
    # text_file_formats decides which files the advanced widget treats as text (its editor
    # and the "monitor" tail button). It has no effect on the simple browser, so it is
    # advanced-only.
    if config[CONF_VARIANT] == BROWSER_ADVANCED:
        config.setdefault(CONF_TEXT_FILE_FORMATS, [".txt", ".log"])
    elif CONF_TEXT_FILE_FORMATS in config:
        raise cv.Invalid(
            f"'{CONF_TEXT_FILE_FORMATS}' only applies to '{CONF_VARIANT}: {BROWSER_ADVANCED}'",
            path=[CONF_TEXT_FILE_FORMATS],
        )
    return config


def _validate_file_api(config):
    """file_api/file_browser are ESP-IDF + web_server version 3 only: the REST handlers use
    the IDF httpd backend directly (chunked responses, multipart upload), and the browser
    module hooks into the v3 page."""
    if CONF_FILE_API not in config and CONF_FILE_BROWSER not in config:
        return config
    if CORE.target_framework != "esp-idf":
        raise cv.Invalid("file_api/file_browser require the esp-idf framework")
    if config[CONF_VERSION] != 3:
        raise cv.Invalid("file_api/file_browser require web_server version: 3")
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(WebServer),
            cv.Optional(CONF_PORT, default=DEFAULT_PORT): cv.port,
            cv.Optional(CONF_VERSION, default=2): cv.All(
                cv.int_, validate_version_removed, cv.one_of(2, 3)
            ),
            cv.Optional(CONF_CSS_URL): cv.string,
            cv.Optional(CONF_CSS_INCLUDE): cv.file_,
            cv.Optional(CONF_JS_URL): cv.string,
            cv.Optional(CONF_JS_INCLUDE): cv.file_,
            cv.Optional(CONF_ENABLE_PRIVATE_NETWORK_ACCESS, default=False): cv.boolean,
            cv.Optional(CONF_ALLOWED_ORIGINS): cv.All(
                cv.ensure_list(validate_origin), cv.Length(min=1)
            ),
            cv.Optional(CONF_AUTH): cv.All(
                cv.Schema(
                    {
                        cv.Optional(CONF_USERNAME, default=""): cv.string_strict,
                        cv.Optional(CONF_PASSWORD, default=""): cv.sensitive(
                            cv.string_strict
                        ),
                        cv.Optional(CONF_TYPE): cv.one_of(
                            AUTH_TYPE_BASIC, AUTH_TYPE_DIGEST, lower=True
                        ),
                    }
                ),
                validate_auth_type_deprecated,
                _validate_auth_credentials,
            ),
            cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(
                web_server_base.WebServerBase
            ),
            cv.Optional(CONF_INCLUDE_INTERNAL, default=False): cv.boolean,
            cv.Optional(CONF_OTA): cv.boolean,
            cv.Optional(CONF_LOG, default=True): cv.boolean,
            cv.Optional(CONF_PUBLISH_ALL_ENTITIES, default=True): cv.boolean,
            cv.Optional(CONF_TLS_CERTIFICATE, default=""): cv.All(_cert_name, cv.Length(max=31)),
            cv.Optional(CONF_TLS_PORT, default=443): cv.port,
            cv.Optional(CONF_TLS_MAX_SESSIONS, default=TLS_SESSIONS_MAX): cv.int_range(
                min=1, max=TLS_SESSIONS_MAX
            ),
            cv.OnlyWith(CONF_CERT_STORE_ID, "cert_store"): cv.use_id(cert_store.CertStore),
            cv.Optional(CONF_LOCAL): cv.boolean,
            cv.Optional(CONF_COMPRESSION, default="gzip"): cv.one_of("gzip", "br"),
            cv.Optional(CONF_SORTING_GROUPS): cv.ensure_list(sorting_group),
            # Optional compile-time opt-in blocks. Presence alone drives AUTO_LOAD() above
            # to pull in storage; absence costs nothing (zero-cost gating via defines).
            # ESP-IDF + web_server version 3 only — enforced in _validate_file_api below.
            # Address-based counterpart to file_api for raw media. Reading is what a
            # browser needs; writing and erasing are opt-in because neither is undoable.
            cv.Optional(CONF_RAW_API): cv.Schema(
                {
                    cv.Optional(CONF_DEVICE_ID): cv.use_id(storage.RawStorage),
                    # One flag: erase is a technical necessity of some media (NOR flash
                    # erases before it writes), not a feature of its own — a device you may
                    # write is a device you may erase.
                    cv.Optional(CONF_ENABLE_WRITE, default=True): cv.boolean,
                }
            ),
            cv.Optional(CONF_FILE_API): (FILE_API_SCHEMA := cv.Schema(
                {
                    cv.Optional(CONF_STORAGE_ID): cv.use_id(storage.PathStorage),
                    cv.Optional(CONF_MAX_DIR_ENTRIES, default=64): cv.int_range(
                        min=1, max=1024
                    ),
                    # Per-operation access. Each defaults to True (no change for existing
                    # configs); set to False to have the API reject that group with 403 and
                    # the browser hide the corresponding buttons.
                    cv.Optional(CONF_ENABLE_LIST, default=True): cv.boolean,
                    cv.Optional(CONF_ENABLE_READ, default=True): cv.boolean,
                    cv.Optional(CONF_ENABLE_WRITE, default=True): cv.boolean,
                    cv.Optional(CONF_ENABLE_DELETE, default=True): cv.boolean,
                    cv.Optional(CONF_ENABLE_MOUNT, default=True): cv.boolean,
                    cv.Optional(CONF_ENABLE_UNMOUNT, default=True): cv.boolean,
                    cv.Optional(CONF_ENABLE_FORMAT, default=False): cv.boolean,
                }
            )),
            # The browser is a module INSIDE the existing v3 page (a card next to <esp-app>),
            # not a separate page; it implies file_api (defaults applied when absent).
            cv.Optional(CONF_FILE_BROWSER): cv.All(
                lambda value: {} if value is None else value,
                FILE_BROWSER_SCHEMA := cv.Schema(
                    {
                        # Compile-time choice: the embedded browser JS contains exactly one
                        # action-button variant — flat uppercase v3 text buttons (default)
                        # or icons. Type/medium icons are identification, not actions, and
                        # ship in both variants.
                        cv.Optional(CONF_ACTIONS_AS_ICONS, default=False): cv.boolean,
                        # How often the browser polls /files/changes to auto-refresh
                        # directories that changed behind its back (other clients, plain
                        # API calls). 0s disables the poll.
                        cv.Optional(
                            CONF_CHANGE_POLL_INTERVAL, default="5s"
                        ): cv.positive_time_period_milliseconds,
                        # simple   the browser embedded in this component, ~13 kB
                        # advanced the vendored js-fileexplorer widget with an image
                        #          preview, a plain-textarea editor and a tail -f style
                        #          follower, ~60 kB. Needs psram either way; see
                        #          _final_validate_file_explorer().
                        cv.Optional(CONF_VARIANT, default=BROWSER_SIMPLE): cv.one_of(
                            BROWSER_SIMPLE, BROWSER_ADVANCED, lower=True
                        ),
                        # Where the widget's assets come from before they are copied into
                        # PSRAM. flash compiles them in (~56 kB) and they are there from the
                        # first boot; storage reads them off the medium instead, costs no
                        # flash, and answers 503 until that storage is mounted. The adapter
                        # is compiled in either way. With storage the widget files are not
                        # needed in the repository at all.
                        cv.Optional(CONF_ASSET_SOURCE, default=ASSETS_FLASH): cv.one_of(
                            ASSETS_FLASH, ASSETS_STORAGE, lower=True
                        ),
                        # Directory the widget files are read from with
                        # asset_source: storage. The widget files live on the medium RAW
                        # (no gzip, no .gz suffix) and are served as-is; flash compresses.
                        cv.Optional(
                            CONF_ASSET_PATH, default="/sdcard/file-explorer"
                        ): cv.string_strict,
                        # Which files the advanced widget opens in its text editor and
                        # offers the "monitor" (tail) button for. advanced-only; the
                        # default is applied in _validate_file_browser().
                        cv.Optional(CONF_TEXT_FILE_FORMATS): cv.ensure_list(
                            _text_file_format
                        ),
                    }
                ),
                _validate_file_browser,
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(
        [
            PLATFORM_ESP32,
            PLATFORM_ESP8266,
            PLATFORM_BK72XX,
            PLATFORM_LN882X,
            PLATFORM_RP2,
            PLATFORM_RTL87XX,
        ]
    ),
    default_url,
    cv.only_when(CONF_SORTING_GROUPS, CONF_VERSION, 3),
    validate_ota,
    validate_private_network_access,
    _consume_web_server_sockets,
    _validate_file_api,
)


def add_sorting_groups(web_server_var: MockObj, config: list[ConfigType]) -> None:
    for group in config:
        sorting_groups[group[CONF_ID]] = group[CONF_NAME]
        group_sorting_weight = group.get(CONF_SORTING_WEIGHT, 50)
        cg.add(
            web_server_var.add_sorting_group(
                hash(group[CONF_ID]), group[CONF_NAME], group_sorting_weight
            )
        )


async def add_entity_config(entity: MockObj, config: ConfigType) -> None:
    web_server = await cg.get_variable(config[CONF_WEB_SERVER_ID])
    sorting_weight = config.get(CONF_SORTING_WEIGHT, 50)
    sorting_group_hash = hash(config.get(CONF_SORTING_GROUP_ID))

    cg.add_define("USE_WEBSERVER_SORTING")
    cg.add(
        web_server.add_entity_config(
            entity,
            sorting_weight,
            sorting_group_hash,
        )
    )


def wifi_is_ap_only(wifi_config: ConfigType | None) -> bool:
    """AP only: an access point and no network to join, so the device is only ever reached
    through its own AP."""
    return (
        wifi_config is not None
        and CONF_AP in wifi_config
        and not wifi_config.get(CONF_NETWORKS)
    )


def custom_frontend(config: ConfigType) -> bool:
    """The config loads its own interface: a URL other than the default. Includes alone
    still depend on the default hosted script, so they do not count."""
    js_url = DEFAULT_JS_URLS[config[CONF_VERSION]]
    return (
        config.get(CONF_CSS_URL, "") != "" or config.get(CONF_JS_URL, js_url) != js_url
    )


def loads_remote_assets(config: ConfigType) -> bool:
    """The hosted page fetches a URL from another host; empty, relative and data URLs
    are served by the device or inline."""
    js_url = DEFAULT_JS_URLS[config[CONF_VERSION]]
    return any(
        url.lower().startswith(("http://", "https://", "//"))
        for url in (config.get(CONF_CSS_URL, ""), config.get(CONF_JS_URL, js_url))
    )


def serve_local(config: ConfigType, wifi_config: ConfigType | None) -> bool:
    """Embed the interface for AP only WiFi, which has no internet for the hosted page,
    unless ``local:`` is set or the config brings its own interface."""
    if (local := config.get(CONF_LOCAL)) is not None:
        return local
    return wifi_is_ap_only(wifi_config) and not custom_frontend(config)


def _captive_portal_configured(full_config: ConfigType) -> bool:
    # Imported here: captive_portal pulls in wifi, which sensor (through web_server) must not
    from esphome.components.captive_portal import DOMAIN as CAPTIVE_PORTAL_DOMAIN

    return CAPTIVE_PORTAL_DOMAIN in full_config


def serve_captive(config: ConfigType, full_config: ConfigType) -> bool:
    """Serve the embedded interface as a captive portal while the AP is up, unless captive_portal
    owns that role. Port 80 only: the OS probes and the DHCP portal URI never use another port."""
    wifi_config = full_config.get(CONF_WIFI)
    return (
        not _captive_portal_configured(full_config)
        and config[CONF_PORT] == 80
        and wifi_config is not None
        and CONF_AP in wifi_config
        and serve_local(config, wifi_config)
    )


def _final_validate_ap_mode(config: ConfigType) -> None:
    full_config = fv.full_config.get()
    wifi_config = full_config.get(CONF_WIFI)
    captive = serve_captive(config, full_config)
    local = serve_local(config, wifi_config)
    ap_only = wifi_is_ap_only(wifi_config)
    if captive:
        web_server_base.consume_captive_dns_sockets(config, DOMAIN)
    # Surface behavior that the config does not spell out.
    if local and CONF_LOCAL not in config:
        _LOGGER.info(
            "WiFi is AP only: embedding the web interface in the firmware "
            "(local: true, roughly 13 KB of flash for version 2, 78 KB for version 3)%s. "
            "Set 'local: false' to load it from the internet instead.",
            " and serving it as a captive portal on the access point"
            if captive
            else "",
        )
    elif captive:
        _LOGGER.info(
            "web_server will act as a captive portal while the %saccess point is active.",
            "" if ap_only else "fallback ",
        )
    # An embedded interface on an AP (AP only, or a fallback with local: true) that is not
    # on port 80 cannot be a captive portal; say so, unless captive_portal has that role.
    if (
        local
        and config[CONF_PORT] != 80
        and wifi_config is not None
        and CONF_AP in wifi_config
        and not _captive_portal_configured(full_config)
    ):
        ap_ip = "192.168.4.1"
        if (manual_ip := wifi_config[CONF_AP].get(CONF_MANUAL_IP)) is not None:
            ap_ip = str(manual_ip[CONF_STATIC_IP])
        _LOGGER.warning(
            "web_server uses port %d, so the interface cannot open automatically on the "
            "%saccess point (captive portal detection only works on port 80); open "
            "http://%s:%d/ manually, or remove 'port:' to use 80.",
            config[CONF_PORT],
            "" if ap_only else "fallback ",
            ap_ip,
            config[CONF_PORT],
        )
    if ap_only and not local and not loads_remote_assets(config):
        if CONF_LOCAL not in config and custom_frontend(config):
            _LOGGER.info(
                "WiFi is AP only but a custom js_url/css_url is set, so the built-in web "
                "interface is not embedded; the device serves the custom one. Set "
                "'local: true' to embed the built-in interface instead."
            )
    elif ap_only and not local:
        # Only local: true embeds once custom URLs are set, whatever else is changed.
        local_true = (
            "'local: true' (which replaces the custom js_url/css_url with the "
            "built-in interface)"
        )
        if custom_frontend(config):
            hint = f"Set {local_true}"
        else:
            hint = "Remove 'local: false'"
        _LOGGER.warning(
            "WiFi is AP only and the web_server interface is loaded from the internet, "
            "which browsers on the access point usually cannot reach; the page stays "
            "blank. %s so the interface is embedded in the firmware.",
            hint,
        )


def _final_validate(config: ConfigType) -> None:
    # Called one after the other rather than via cv.All: these return None.
    _final_validate_sorting(config)
    _final_validate_ap_mode(config)


FINAL_VALIDATE_SCHEMA = _final_validate


ENTITY_TABLE_WRAP_SCRIPT = (
    "<script>customElements.whenDefined('esp-entity-table').then(()=>{"
    "const s=new CSSStyleSheet();"
    "s.replaceSync('.entity-row>:nth-child(3){min-width:0;overflow-wrap:anywhere}');"
    "customElements.get('esp-entity-table').elementStyles.push(s);"
    "const a=document.querySelector('esp-app');"
    "(a&&a.shadowRoot?a.shadowRoot.querySelectorAll('esp-entity-table'):[]).forEach(t=>{"
    "if(t.shadowRoot)t.shadowRoot.adoptedStyleSheets=[...t.shadowRoot.adoptedStyleSheets,s];});"
    "})</script>"
)


def build_index_html(config: ConfigType) -> str:
    html = "<!DOCTYPE html><html><head><meta charset=UTF-8><link rel=icon href=data:>"
    css_include = config.get(CONF_CSS_INCLUDE)
    js_include = config.get(CONF_JS_INCLUDE)
    if css_include:
        html += "<link rel=stylesheet href=/0.css>"
    if config[CONF_CSS_URL]:
        html += f'<link rel=stylesheet href="{config[CONF_CSS_URL]}">'
    html += "</head><body>"
    if js_include:
        html += "<script type=module src=/0.js></script>"
    html += "<esp-app></esp-app>"
    if config[CONF_VERSION] == 3:
        html += ENTITY_TABLE_WRAP_SCRIPT
    if _tabs(config):
        html += "<script src=/tabs.js></script>"
    if config[CONF_JS_URL]:
        html += f'<script src="{config[CONF_JS_URL]}"></script>'
    html += "</body></html>"
    return html


def _tabs(config: ConfigType) -> bool:
    return config[CONF_VERSION] == 3 and CORE.is_esp32


def addition_config(config: ConfigType, domain: str, key: str) -> ConfigType | None:
    if own_key(domain):
        return config
    return CORE.config[DOMAIN].get(key)


def final_validate_addition(domain: str, key: str | None = None) -> None:
    web_server = fv.full_config.get().get(DOMAIN)
    if web_server is None or web_server[CONF_VERSION] != 3 or not CORE.is_esp32:
        raise cv.Invalid(f"'{domain}' needs 'web_server' with 'version: 3' on ESP32")
    if key is not None and own_key(domain) and key in web_server:
        raise cv.Invalid(
            f"'{domain}:' and 'web_server: {key}:' configure the same thing; keep one of them"
        )


def tab_schema(class_: Any = WebScriptTab) -> cv.Schema:
    return cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(class_),
            cv.GenerateID(CONF_WEB_SERVER_ID): cv.use_id(WebServer),
        }
    ).extend(cv.COMPONENT_SCHEMA)


def tab_script(tab_id: str, script: str) -> tuple[MockObj, int]:
    data = gzip.compress(script.encode("utf-8"), mtime=0)
    name = f"ESPHOME_WEBSERVER_TAB_{tab_id.upper()}_JS"
    return cg.extern_progmem_array(name, cg.uint8, list(data)), len(data)


async def new_script_tab(
    config: ConfigType, tab_id: str, title: str, order: int, script: str
) -> MockObj:
    server = await cg.get_variable(config[CONF_WEB_SERVER_ID])
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_web_server(server))
    cg.add(var.set_tab(tab_id, title, f"/tab/{tab_id}.js", order))
    data, size = tab_script(tab_id, script)
    cg.add(var.set_script(data, size))
    return var


def add_resource_as_progmem(
    resource_name: str, content: str, compress: bool = True
) -> tuple[MockObj, int]:
    """Add a resource to progmem."""
    content_encoded = content.encode("utf-8")
    if compress:
        content_encoded = gzip.compress(content_encoded, mtime=0)
    data = cg.extern_progmem_array(
        f"ESPHOME_WEBSERVER_{resource_name}", cg.uint8, list(content_encoded)
    )
    cg.add_global(
        cg.RawExpression(
            f"constexpr size_t ESPHOME_WEBSERVER_{resource_name}_SIZE = {len(content_encoded)}"
        )
    )
    return data, len(content_encoded)


@coroutine_with_priority(CoroPriority.WEB)
async def to_code(config: ConfigType) -> None:
    paren = await cg.get_variable(config[CONF_WEB_SERVER_BASE_ID])

    var = await cg.new_component(config, paren)

    from esphome.components.package_manager.build import package_pass

    if package_pass():
        cg.add(cg.MockObj("esphome::ControllerRegistry", "::").add_runtime_controller(var))
        cg.add_define("USE_WEBSERVER_MDNS_RUNTIME")
    else:
        CORE.register_controller(var)
    if package_pass() or not config[CONF_PUBLISH_ALL_ENTITIES]:
        cg.add(var.set_publish_all_entities(config[CONF_PUBLISH_ALL_ENTITIES]))
    if config[CONF_LOG]:
        from esphome.components.logger import request_log_listener

        request_log_listener()
    else:
        cg.add(var.set_expose_log(False))

    port = config[CONF_PORT]
    cg.add(var.set_port(port))
    cg.add_define("USE_WEBSERVER")
    cg.add_define("USE_WEBSERVER_PORT", port)
    if CORE.is_esp32 or CORE.is_libretiny:
        # The event source builds state documents in a 2 KB stack arena; LibreTiny's main task has 8 KB,
        # ESP8266 and RP2040 only 4 KB
        enable_arena()
    if CORE.is_esp32:
        cg.add(var.set_tls_certificate(config[CONF_TLS_CERTIFICATE]))
        cg.add(var.set_tls_port(config[CONF_TLS_PORT]))
        cg.add(var.set_tls_max_sessions(config[CONF_TLS_MAX_SESSIONS]))
        if (store := config.get(CONF_CERT_STORE_ID)) is not None:
            from esphome.components.esp32 import (
                include_builtin_idf_component,
                request_tls,
                require_mbedtls_tls_server,
            )

            cg.add_define("USE_WEBSERVER_CERT_STORE")
            cg.add_define("WEB_SERVER_TLS_SESSIONS_MAX", TLS_SESSIONS_MAX)
            cg.add(var.set_cert_store(await cg.get_variable(store)))
            include_builtin_idf_component("esp_https_server")
            require_mbedtls_tls_server()
            request_tls()
    cg.add_define("USE_WEBSERVER_VERSION", config[CONF_VERSION])
    # Don't compress the index HTML as the data sizes are almost the same.
    index_page = add_resource_as_progmem("INDEX_HTML", build_index_html(config), compress=False)
    # OTA is now handled by the web_server OTA platform
    # The CONF_OTA option is kept to allow explicitly disabling OTA for web_server
    # IMPORTANT: This ONLY affects the web_server component, NOT captive_portal
    # Captive portal will still be able to perform OTA updates even when this is set
    if config.get(CONF_OTA) is False:
        cg.add_define("USE_WEBSERVER_OTA_DISABLED")
    if _tabs(config):
        cg.add_define("USE_WEBSERVER_TABS")
        strip_js = (Path(__file__).parent / "web_tabs.js").read_text(encoding="utf-8")
        cg.add(var.set_tabs_script(*tab_script("strip", strip_js)))
        browser = config.get(CONF_FILE_BROWSER)
        advanced = browser is not None and browser.get(CONF_VARIANT) == BROWSER_ADVANCED
        if not advanced and not any(own_key(name) for name in ADDITIONS):
            cg.add(var.set_tab_strip(False))
    if config[CONF_ENABLE_PRIVATE_NETWORK_ACCESS]:
        cg.add_define("USE_WEBSERVER_PRIVATE_NETWORK_ACCESS")
    allowed_origins = config.get(CONF_ALLOWED_ORIGINS, [])
    if "*" in allowed_origins:
        # Any origin is allowed, so the check compiles to nothing and no table is stored.
        cg.add_define("USE_WEBSERVER_ALLOW_ANY_ORIGIN")
    elif allowed_origins:
        cg.add_define("USE_WEBSERVER_ALLOWED_ORIGINS")
        # Shared flash table ended by nullptr, so the server stores only a pointer.
        # Set on web_server_base so every handler added through add_handler() uses it.
        cg.add(
            paren.set_allowed_origins(
                cg.shared_progmem_array(
                    "web_server_allowed_origins",
                    cg.const_char_ptr,
                    [*allowed_origins, cg.nullptr],
                )
            )
        )
    if (auth := config.get(CONF_AUTH)) is not None:
        cg.add_define("USE_WEBSERVER_AUTH")
        # The scheme is fixed at build time so the unused Basic/Digest code path is compiled
        # out. Basic is the current default (the absence of this define); an explicit
        # 'type: digest' opts in early. Default changes to digest in 2027.1.0.
        is_digest = auth.get(CONF_TYPE) == AUTH_TYPE_DIGEST
        if is_digest:
            cg.add_define("USE_WEBSERVER_AUTH_DIGEST")
        if CORE.is_esp32:
            cg.add(var.set_auth_username(auth[CONF_USERNAME]))
            cg.add(var.set_auth_password(auth[CONF_PASSWORD]))
        elif is_digest:
            cg.add(paren.set_auth_username(auth[CONF_USERNAME]))
            cg.add(paren.set_auth_password(auth[CONF_PASSWORD]))
        else:
            # Every non-ESP32 basic auth build takes this path. The ESP8266 and RP2040
            # core base64 encoders wrap output every 72 chars, which breaks
            # ESPAsyncWebServer's basic auth compare for long credentials.
            # Precompute the hash here and let C++ compare the raw header payload.
            basic_hash = base64.b64encode(
                f"{auth[CONF_USERNAME]}:{auth[CONF_PASSWORD]}".encode()
            ).decode()
            cg.add(paren.set_auth_basic_hash(basic_hash))
    if CONF_CSS_INCLUDE in config:
        cg.add_define("USE_WEBSERVER_CSS_INCLUDE")
        path = CORE.relative_config_path(config[CONF_CSS_INCLUDE])
        with path.open(encoding="utf-8") as css_file:
            add_resource_as_progmem("CSS_INCLUDE", css_file.read())
    if CONF_JS_INCLUDE in config:
        cg.add_define("USE_WEBSERVER_JS_INCLUDE")
        path = CORE.relative_config_path(config[CONF_JS_INCLUDE])
        with path.open(encoding="utf-8") as js_file:
            add_resource_as_progmem("JS_INCLUDE", js_file.read())
    # include_internal_ is false in C++; only emit the setter to turn it on.
    if config[CONF_INCLUDE_INTERNAL]:
        cg.add(var.set_include_internal(True))
    if serve_local(config, CORE.config.get(CONF_WIFI)):
        cg.add_define("USE_WEBSERVER_LOCAL")
        if _tabs(config):
            header = (Path(__file__).parent / "server_index_v3.h").read_text(encoding="utf-8")
            start = header.index("{", header.index("#ifdef USE_WEBSERVER_GZIP"))
            data = bytes(int(value, 16) for value in re.findall(r"0x[0-9a-fA-F]{2}", header[start : header.index("};", start)]))
            page = gzip.decompress(data).decode("utf-8")
            end = page.rfind("</body>")
            page = page[:end] + "<script src=/tabs.js></script>" + page[end:] if end >= 0 else page + "<script src=/tabs.js></script>"
            cg.add(var.set_index_page(*add_resource_as_progmem("LOCAL_TABS_HTML", page)))
            cg.add_define("USE_WEBSERVER_LOCAL_TABS")
    else:
        cg.add(var.set_index_page(*index_page))
    if serve_captive(config, CORE.config):
        # AP mode: DNS server plus redirect of unknown URLs so phones open the interface
        cg.add_define("USE_WEBSERVER_CAPTIVE")
        web_server_base.add_captive_dns_library()
    if config[CONF_COMPRESSION] == "gzip":
        cg.add_define("USE_WEBSERVER_GZIP")

    if (sorting_group_config := config.get(CONF_SORTING_GROUPS)) is not None:
        cg.add_define("USE_WEBSERVER_SORTING")
        add_sorting_groups(var, sorting_group_config)

    file_browser = config.get(CONF_FILE_BROWSER) is not None

    raw_api_config = config.get(CONF_RAW_API)
    # A configured device node needs an API to talk to, exactly like file_browser implies
    # file_api above. Read-only: showing a node is not consent to write or erase.
    # binary_storage's final validation resolves the node name into its config, so the
    # presence of that key is the reliable signal here — and needs no import of a component
    # that may not even be vendored.
    if (
        raw_api_config is None
        and file_browser
        and any(
            "device_node_name" in device
            for device in CORE.config.get("binary_storage", [])
        )
    ):
        raw_api_config = {CONF_ENABLE_WRITE: True}
    if raw_api_config is not None:
        cg.add_define("USE_WEBSERVER_RAW_API")
        # Same pattern as the file api above: no YAML-visible id, a real Component whose
        # setup() registers the handler.
        raw_id = ID(f"{var}_raw_api", is_declaration=True, type=WebServerRawApi)
        CORE.component_ids.add(str(raw_id))
        raw_var = cg.new_Pvariable(raw_id)
        await cg.register_component(raw_var, {})
        cg.add(raw_var.set_web_server_base(paren))
        cg.add(raw_var.set_enable_write(raw_api_config[CONF_ENABLE_WRITE]))
        if device_id := raw_api_config.get(CONF_DEVICE_ID):
            cg.add(raw_var.set_scoped_device(await cg.get_variable(device_id)))

    if CORE.is_esp32:
        cg.add_define("USE_WEBSERVER_COMMAND_API")
        cmd_id = ID(f"{var}_command_api", is_declaration=True, type=WebServerCommandApi)
        CORE.component_ids.add(str(cmd_id))
        cmd_var = cg.new_Pvariable(cmd_id)
        await cg.register_component(cmd_var, {})
        cg.add(cmd_var.set_web_server_base(paren))


def FILTER_SOURCE_FILES() -> list[str]:
    """Filter out the server on host."""
    # The host has no web server; it builds only sse_chunk.cpp, for its unit tests
    if CORE.is_host:
        return ["event_source.cpp", "list_entities.cpp", "web_server.cpp"]
    return []
