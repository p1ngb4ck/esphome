import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv

from .. import CONF_BT_HOST_ID, bt_host_ns
from ..pairing import DevicePicker

DEPENDENCIES = ["bt_host"]

BTHostSelect = bt_host_ns.class_("BTHostSelect", select.Select, cg.Component)

CONFIG_SCHEMA = (
    select.select_schema(BTHostSelect, icon="mdi:bluetooth-connect")
    .extend(
        {
            cv.GenerateID(CONF_BT_HOST_ID): cv.Any(
                cv.use_id(DevicePicker), cv.All(cv.ensure_list(cv.use_id(DevicePicker)), cv.Length(min=1))
            )
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config):
    # The options are the devices bt_host.scan finds, at runtime.
    var = await select.new_select(config, options=["(no devices found)"])
    await cg.register_component(var, config)
    hosts = config[CONF_BT_HOST_ID]
    for index, host_id in enumerate(hosts if isinstance(hosts, list) else [hosts]):
        parent = await cg.get_variable(host_id)
        if index == 0:
            cg.add(var.set_parent(parent))
        cg.add(parent.set_device_select(var))
    cg.add_define("USE_BT_PAIRING_SELECT")
