from esphome import automation
import esphome.codegen as cg
from esphome.components import select, usb_host
from esphome.components.esp32 import add_idf_sdkconfig_option
import esphome.config_validation as cv
from esphome.const import CONF_ID
import esphome.final_validate as fv

from .. import RemoteDesktop, remote_desktop_ns

DEPENDENCIES = ["remote_desktop", "usb_host"]

CONF_REMOTE_DESKTOP_ID = "remote_desktop_id"
MAX_SLOTS = 4

UsbSlot = remote_desktop_ns.class_("UsbSlot", select.Select, cg.Component)
UsbSlotReadAction = remote_desktop_ns.class_("UsbSlotReadAction", automation.Action)
CONF_ON_READ = "on_read"

CONFIG_SCHEMA = (
    select.select_schema(UsbSlot)
    .extend({cv.GenerateID(CONF_REMOTE_DESKTOP_ID): cv.use_id(RemoteDesktop)})
    .extend(cv.COMPONENT_SCHEMA)
)


def _final_validate(config):
    fconf = fv.full_config.get()
    slots = [block for block in fconf.get("select") or [] if block.get("platform") == "remote_desktop"]
    if len(slots) > MAX_SLOTS:
        raise cv.Invalid(f"At most {MAX_SLOTS} USB redirection slots.")
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = await select.new_select(config, options=["None"])
    await cg.register_component(var, config)
    parent = await cg.get_variable(config[CONF_REMOTE_DESKTOP_ID])
    cg.add(var.set_parent(parent))
    cg.add(parent.add_usb_slot(var))
    cg.add_define("USE_REMOTE_DESKTOP_USB")
    usb_host.require_bulk_transfers()
    usb_host.require_control_transfers()
    add_idf_sdkconfig_option("CONFIG_USB_HOST_DWC_DMA_CAP_MEMORY_IN_PSRAM", True)


@automation.register_action(
    "remote_desktop.read_usb_slot",
    UsbSlotReadAction,
    cv.Schema(
        {
            cv.Required(CONF_ID): cv.use_id(UsbSlot),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def read_usb_slot_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.std_string, "options"),
            (cg.int_, "index"),
            (cg.bool_, "used"),
        ],
        config[CONF_ON_READ],
    )
    return var
