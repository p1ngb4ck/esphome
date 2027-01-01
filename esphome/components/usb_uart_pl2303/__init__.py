import esphome.codegen as cg
from esphome.components.usb_uart import (
    CONF_USB_UART_ID,
    UART_TYPES,
    USBUartClient,
    USBUartDriverLink,
    usb_uart_ns,
)
import esphome.config_validation as cv
from esphome.const import CONF_ID

DEPENDENCIES = ["usb_uart"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(USBUartDriverLink),
        cv.GenerateID(CONF_USB_UART_ID): cv.use_id(USBUartClient),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    client = await cg.get_variable(config[CONF_USB_UART_ID])
    var = cg.new_Pvariable(config[CONF_ID], client, UART_TYPES["PL2303"])
    await cg.register_component(var, config)
    cg.add(client.register_driver(UART_TYPES["PL2303"], usb_uart_ns.make_pl2303))
