from esphome import automation
import esphome.codegen as cg
from esphome.components import esp32
from esphome.components.esp32 import (
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
)
from esphome.components.network import get_network_priority
from esphome.components.usb_host import (
    CONF_PID,
    CONF_VID,
    USB_BLACKLIST_SCHEMA,
    USBClient,
    require_bulk_transfers,
    require_control_transfers,
    setup_usb_match,
)
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_NETWORKS, CONF_PASSWORD, CONF_SSID, CONF_WIFI
from esphome.core import CORE

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["esp32", "storage"]
AUTO_LOAD = ["usb_host", "network"]

CONF_FIRMWARE_PATH = "firmware_path"

usb_wifi_ns = cg.esphome_ns.namespace("usb_wifi")
USBWifi = usb_wifi_ns.class_("USBWifi", USBClient)
FirmwareFolderAction = usb_wifi_ns.class_("FirmwareFolderAction", automation.Action, cg.Parented.template(USBWifi))


def _validate_password(value):
    value = cv.string_strict(value)
    if value and not 8 <= len(value) <= 63:
        raise cv.Invalid("A WPA2 passphrase has 8 to 63 characters")
    return value


CONFIG_SCHEMA = cv.All(
    cv.COMPONENT_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(USBWifi),
            cv.Optional(CONF_VID, default=0x0000): cv.hex_uint16_t,
            cv.Optional(CONF_PID, default=0x0000): cv.hex_uint16_t,
            **USB_BLACKLIST_SCHEMA,
            cv.Optional(CONF_SSID): cv.ssid,
            cv.Optional(CONF_PASSWORD): _validate_password,
            cv.Required(CONF_FIRMWARE_PATH): cv.string_strict,
        }
    ),
    esp32.only_on_variant(
        supported=[VARIANT_ESP32P4, VARIANT_ESP32S2, VARIANT_ESP32S3, VARIANT_ESP32S31]
    ),
)


def _credentials(config):
    if CONF_SSID in config:
        return config[CONF_SSID], config.get(CONF_PASSWORD, "")
    wifi = CORE.config.get(CONF_WIFI)
    if wifi and wifi.get(CONF_NETWORKS):
        network = wifi[CONF_NETWORKS][0]
        return network[CONF_SSID], network.get(CONF_PASSWORD, "")
    return "", ""


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID], config[CONF_VID], config[CONF_PID])
    prio = get_network_priority("usb_wifi")
    if prio is not None:
        cg.set_setup_priority(var, prio)
    await cg.register_component(var, config)
    await setup_usb_match(var, config)
    require_control_transfers()
    require_bulk_transfers()
    cg.add_define("USE_USB_WIFI")
    ssid, password = _credentials(config)
    cg.add(var.set_ssid(ssid))
    cg.add(var.set_password(password))
    cg.add(var.set_firmware_path(config[CONF_FIRMWARE_PATH]))


@automation.register_action(
    "usb_wifi.firmware_folder",
    FirmwareFolderAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(USBWifi),
            cv.Required("text"): cv.use_id(cg.esphome_ns.namespace("text").class_("Text")),
        }
    ),
    synchronous=True,
)
async def firmware_folder_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_text(await cg.get_variable(config["text"])))
    return var
