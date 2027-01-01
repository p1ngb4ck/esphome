import esphome.codegen as cg
from esphome.components import remote_base
from esphome.components.remote_receiver import validate_tolerance
from esphome.components.usb_uart import USBUartChannel
import esphome.config_validation as cv
from esphome.const import (
    CONF_DUMP,
    CONF_ID,
    CONF_IDLE,
    CONF_TOLERANCE,
    CONF_TYPE,
    CONF_UART_ID,
    CONF_VALUE,
)
from esphome.core import TimePeriod
from esphome.types import ConfigType

AUTO_LOAD = ["remote_base"]
DEPENDENCIES = ["usb_uart"]
MULTI_CONF = True

irtoy_ns = cg.esphome_ns.namespace("irtoy")
IRToy = irtoy_ns.class_(
    "IRToy",
    remote_base.RemoteReceiverBase,
    remote_base.RemoteTransmitterBase,
    cg.Component,
)

CONFIG_SCHEMA = remote_base.validate_triggers(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(IRToy),
            cv.Required(CONF_UART_ID): cv.use_id(USBUartChannel),
            cv.Optional(CONF_DUMP, default=[]): remote_base.validate_dumpers,
            cv.Optional(CONF_TOLERANCE, default="25%"): validate_tolerance,
            cv.Optional(CONF_IDLE, default="10ms"): cv.All(
                cv.positive_time_period_microseconds,
                cv.Range(max=TimePeriod(microseconds=4294967295)),
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    channel = await cg.get_variable(config[CONF_UART_ID])
    var = cg.new_Pvariable(config[CONF_ID], channel)
    await cg.register_component(var, config)

    dumpers = await remote_base.build_dumpers(config[CONF_DUMP])
    for dumper in dumpers:
        remote_base.add_dumper(var, dumper)
    triggers = await remote_base.build_triggers(config)
    for trigger in triggers:
        remote_base.add_listener(var, trigger)

    cg.add(
        var.set_tolerance(
            config[CONF_TOLERANCE][CONF_VALUE], config[CONF_TOLERANCE][CONF_TYPE]
        )
    )
    cg.add(var.set_idle_us(config[CONF_IDLE]))
