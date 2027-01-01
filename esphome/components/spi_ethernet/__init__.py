from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import spi
from esphome.components.esp32 import (
    add_idf_component,
    add_idf_sdkconfig_option,
    idf_version,
    include_builtin_idf_component,
)
from esphome.components.ethernet import (
    _ALWAYS_EXTERNAL_IDF_COMPONENTS,
    _IDF6_ETHERNET_COMPONENTS,
    CONF_CLOCK_SPEED,
    MANUAL_IP_SCHEMA,
    SPI_ETHERNET_DEFAULT_POLLING_INTERVAL,
    SPI_ETHERNET_TYPES,
    _option_pass,
)
from esphome.components.network import get_network_priority, ip_address_literal
import esphome.config_validation as cv
from esphome.const import (
    CONF_CS_PIN,
    CONF_DNS1,
    CONF_DNS2,
    CONF_GATEWAY,
    CONF_ID,
    CONF_INTERRUPT_PIN,
    CONF_MANUAL_IP,
    CONF_POLLING_INTERVAL,
    CONF_RESET_PIN,
    CONF_STATIC_IP,
    CONF_SUBNET,
    CONF_TYPE,
    Framework,
)
from esphome.core import TimePeriodMilliseconds
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["esp32", "spi"]
AUTO_LOAD = ["network"]
DOMAIN = "spi_ethernet"

spi_ethernet_ns = cg.esphome_ns.namespace("spi_ethernet")
SPIEthernet = spi_ethernet_ns.class_("SPIEthernet", cg.Component)
ManualIP = spi_ethernet_ns.struct("ManualIP")
IsConnectedCondition = spi_ethernet_ns.class_(
    "IsConnectedCondition", automation.Condition
)
LinkUpCondition = spi_ethernet_ns.class_("LinkUpCondition", automation.Condition)
ReadAction = spi_ethernet_ns.class_("ReadAction", automation.Action)
CONF_ON_READ = "on_read"
SPIEthernetType = spi_ethernet_ns.enum("SPIEthernetType", is_class=True)
SPI_ETHERNET_TYPE_ENUM = {
    name: getattr(SPIEthernetType, f"SPI_ETHERNET_TYPE_{name}")
    for name in sorted(SPI_ETHERNET_TYPES)
}

DEFAULT_CLOCK_MHZ = 26.67
MIN_CLOCK_MHZ = 8.0
MAX_CLOCK_MHZ = 80.0


def _validate(config: ConfigType) -> ConfigType:
    if CONF_POLLING_INTERVAL in config:
        if CONF_INTERRUPT_PIN in config:
            raise cv.Invalid(
                f"Cannot specify more than one of {CONF_INTERRUPT_PIN}, {CONF_POLLING_INTERVAL}"
            )
    else:
        config[CONF_POLLING_INTERVAL] = SPI_ETHERNET_DEFAULT_POLLING_INTERVAL
    return config


CONFIG_SCHEMA = cv.All(
    cv.COMPONENT_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(SPIEthernet),
            cv.Required(CONF_TYPE): cv.enum(SPI_ETHERNET_TYPE_ENUM, upper=True),
            cv.GenerateID(spi.CONF_SPI_ID): cv.use_id(spi.SPIComponent),
            cv.Required(CONF_CS_PIN): pins.internal_gpio_output_pin_number,
            cv.Optional(CONF_INTERRUPT_PIN): pins.internal_gpio_pin_number,
            cv.Optional(CONF_RESET_PIN): pins.internal_gpio_output_pin_number,
            cv.Optional(CONF_POLLING_INTERVAL): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=TimePeriodMilliseconds(milliseconds=1)),
            ),
            cv.Optional(CONF_CLOCK_SPEED, default=DEFAULT_CLOCK_MHZ): cv.float_range(
                min=MIN_CLOCK_MHZ, max=MAX_CLOCK_MHZ
            ),
            cv.Optional(CONF_MANUAL_IP): MANUAL_IP_SCHEMA,
        }
    ),
    cv.only_on_esp32,
    cv.only_with_framework(Framework.ESP_IDF),
    _validate,
)


def _final_validate(config: ConfigType) -> None:
    if _option_pass():
        return
    cv.Schema(
        {
            cv.Required(spi.CONF_SPI_ID): fv.id_declaration_match_schema(
                {
                    cv.Required(
                        spi.CONF_INTERFACE_INDEX,
                        msg="Component spi_ethernet requires this spi bus to use "
                        "a hardware interface",
                    ): cv.valid
                }
            )
        },
        extra=cv.ALLOW_EXTRA,
    )(config)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    prio = get_network_priority("spi_ethernet")
    if prio is not None:
        cg.set_setup_priority(var, prio)
    await cg.register_component(var, config)

    cg.add(var.set_type(config[CONF_TYPE]))
    await cg.add_variable(var.set_spi_parent, config[spi.CONF_SPI_ID])
    cg.add(var.set_cs_pin_number(config[CONF_CS_PIN]))
    cg.add(var.set_interrupt_pin(config.get(CONF_INTERRUPT_PIN, -1)))
    cg.add(var.set_reset_pin(config.get(CONF_RESET_PIN, -1)))
    cg.add(var.set_polling_interval(config.get(CONF_POLLING_INTERVAL, 0)))
    cg.add(var.set_clock_speed(config[CONF_CLOCK_SPEED]))

    cg.add_define("USE_SPI_ETHERNET")
    for eth_type in sorted(SPI_ETHERNET_TYPES):
        cg.add_define(f"USE_SPI_ETHERNET_{eth_type}")
    cg.add_define("USE_SPI_ETHERNET_POLLING_SUPPORT")

    if (manual_ip := config.get(CONF_MANUAL_IP)) is not None:
        cg.add_define("USE_SPI_ETHERNET_MANUAL_IP")
        cg.add(
            var.set_manual_ip(
                cg.StructInitializer(
                    ManualIP,
                    ("static_ip", ip_address_literal(manual_ip[CONF_STATIC_IP])),
                    ("gateway", ip_address_literal(manual_ip[CONF_GATEWAY])),
                    ("subnet", ip_address_literal(manual_ip[CONF_SUBNET])),
                    ("dns1", ip_address_literal(manual_ip[CONF_DNS1])),
                    ("dns2", ip_address_literal(manual_ip[CONF_DNS2])),
                )
            )
        )

    include_builtin_idf_component("esp_eth")
    add_idf_sdkconfig_option("CONFIG_ETH_USE_SPI_ETHERNET", True)
    for eth_type in sorted(SPI_ETHERNET_TYPES):
        always_external = eth_type in _ALWAYS_EXTERNAL_IDF_COMPONENTS
        if idf_version() < cv.Version(6, 0, 0) and not always_external:
            add_idf_sdkconfig_option(f"CONFIG_ETH_SPI_ETHERNET_{eth_type}", True)
        if always_external or idf_version() >= cv.Version(6, 0, 0):
            component = _IDF6_ETHERNET_COMPONENTS[eth_type]
            add_idf_component(name=component.name, ref=component.version)


SPI_ETHERNET_CONDITION_SCHEMA = automation.maybe_simple_id(
    {cv.GenerateID(): cv.use_id(SPIEthernet)}
)


@automation.register_condition(
    "spi_ethernet.is_connected", IsConnectedCondition, SPI_ETHERNET_CONDITION_SCHEMA
)
async def spi_ethernet_is_connected_to_code(
    config, condition_id, template_arg, args
):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(condition_id, template_arg, parent)


@automation.register_condition(
    "spi_ethernet.link_up", LinkUpCondition, SPI_ETHERNET_CONDITION_SCHEMA
)
async def spi_ethernet_link_up_to_code(config, condition_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(condition_id, template_arg, parent)


SPI_ETHERNET_READ_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(SPIEthernet),
        cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
    }
)


@automation.register_action(
    "spi_ethernet.read", ReadAction, SPI_ETHERNET_READ_SCHEMA, synchronous=True
)
async def spi_ethernet_read_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.bool_, "connected"),
            (cg.bool_, "link"),
            (cg.std_string, "ip"),
            (cg.int_, "speed"),
            (cg.bool_, "full_duplex"),
            (cg.int_, "bus"),
            (cg.int_, "cs_pin"),
            (cg.std_string, "state"),
        ],
        config[CONF_ON_READ],
    )
    return var
