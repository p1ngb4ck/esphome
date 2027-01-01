from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import esp32, spi
from esphome.components.esp32 import only_on_variant
from esphome.components.esp32.const import (
    VARIANT_ESP32P4,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
)
from esphome.components.esp_ldo import CHANNELS, EspLdo, validate_ldo_voltage
from esphome.components.storage import (
    CONF_MOUNT_PATH,
    FILE_SYSTEM_SCHEMA_ENTRY,
    MountableStorage,
    fatfs_package_libs,
    file_system_to_code,
    final_validate_file_system,
    register_mount_path,
    request_fatfs_path_length,
    request_storage_device,
    request_storage_worker,
    validate_file_system_value,
    validate_mount_path,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_CLK_PIN,
    CONF_CS_PIN,
    CONF_DATA_RATE,
    CONF_ID,
    CONF_SPI,
    CONF_TRIGGER_ID,
    CONF_TYPE,
)
from esphome.core import CORE
import esphome.final_validate as fv

CODEOWNERS = ["@p1ngb4ck"]

DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["storage"]
# Several cards: the SDMMC host's two slots, and SPI cards on their own chip selects.
MULTI_CONF = True

def _require_fatfs_in_core() -> None:
    from esphome.components.storage import _esp32_exfat_enabled

    esp32.require_vfs_dir()
    esp32.require_vfs_select()
    esp32.require_fatfs(1)
    esp32.include_builtin_idf_component("fatfs")
    esp32.include_builtin_idf_component("esp_vfs_fat")
    if _esp32_exfat_enabled(CORE.config):
        cg.add_define("USE_STORAGE_FILE_SYSTEM_SELECT")


PACKAGE_CORE_REQUIRES = (_require_fatfs_in_core,)


def PACKAGE_LIBS() -> list[dict]:
    return [*fatfs_package_libs(sd_card=True), {"lib": "esp_driver_sdmmc", "may_be_empty": True}]


sd_storage_ns = cg.esphome_ns.namespace("sd_storage")
# MountableStorage parent makes SD ids valid targets for the generic storage.mount /
# storage.unmount actions (cv.use_id(MountableStorage) checks declared Python parents).
SdStorageBase = sd_storage_ns.class_("SdStorageBase", cg.Component, MountableStorage)
SdMmc = sd_storage_ns.class_("SdMmc", SdStorageBase)
SdSpi = sd_storage_ns.class_("SdSpi", spi.SPIDevice, SdStorageBase)

CardMountedTrigger = sd_storage_ns.class_(
    "CardMountedTrigger", automation.Trigger.template(cg.const_char_ptr)
)
CardRemovedTrigger = sd_storage_ns.class_(
    "CardRemovedTrigger", automation.Trigger.template()
)
CardInsertedTrigger = sd_storage_ns.class_(
    "CardInsertedTrigger", automation.Trigger.template()
)
MountCardAction = sd_storage_ns.class_("MountCardAction", automation.Action)
UnmountCardAction = sd_storage_ns.class_("UnmountCardAction", automation.Action)
ListFilesAction = sd_storage_ns.class_("ListFilesAction", automation.Action)
CardMountedCondition = sd_storage_ns.class_(
    "CardMountedCondition", automation.Condition
)
SpiReadAction = sd_storage_ns.class_("SpiReadAction", automation.Action)
SpiBusUsableCondition = sd_storage_ns.class_(
    "SpiBusUsableCondition", automation.Condition
)

CONF_CMD_PIN = "cmd_pin"
CONF_DATA0_PIN = "data0_pin"
CONF_DATA1_PIN = "data1_pin"
CONF_DATA2_PIN = "data2_pin"
CONF_DATA3_PIN = "data3_pin"
CONF_MODE_1BIT = "mode_1bit"
CONF_SLOT = "slot"
CONF_ON_MOUNTED = "on_mounted"
CONF_ON_REMOVED = "on_removed"
CONF_ON_INSERTED = "on_inserted"
CONF_CD_PIN = "cd_pin"
CONF_FORMAT_ON_MISMATCH = "format_on_mismatch"
CONF_SPI_INTERFACE = "spi_interface"
CONF_ASSUME_EXCLUSIVE_BUS = "assume_exclusive_bus"
CONF_POWER_LDO = "power_ldo"
CONF_POWER_PIN = "power_pin"
CONF_POWER_PIN_INVERTED = "power_pin_inverted"
CONF_POWER_LDO_CHANNEL = "power_ldo_channel"
CONF_POWER_LDO_VOLTAGE = "power_ldo_voltage"
CONF_POWER_CYCLE = "power_cycle"
CONF_AT_BOOT = "at_boot"
CONF_OFF_TIME = "off_time"
CONF_SETTLE_TIME = "settle_time"
CONF_RETRIES = "retries"
CONF_MHZ = "mhz"
CONF_ALTERNATIVE_TO = "alternative_to"
CONF_ALTERNATIVE_PATH = "alternative_mount_path"
CONF_BUS = "bus"
CONF_ON_READ = "on_read"

TYPE_SD_MMC = "sd_mmc"
TYPE_SD_SPI = "sd_spi"
TYPE_SD_SPI_RUNTIME = "sd_spi_runtime"

def PACKAGE_LIVE_OPTIONS(config):
    if config.get(CONF_TYPE) != TYPE_SD_SPI_RUNTIME:
        return ()
    return (spi.CONF_SPI_ID, CONF_CS_PIN, CONF_MHZ)


def validate_spi_cs_config(config):
    data3_pin_config = config.get(CONF_DATA3_PIN)
    cs_pin_config = config.get(CONF_CS_PIN)
    if data3_pin_config and cs_pin_config:
        raise cv.Invalid(
            f"{CONF_DATA3_PIN} is the same as {CONF_CS_PIN}. Please remove one."
        )
    if not data3_pin_config and not cs_pin_config:
        raise cv.Invalid(
            f"{CONF_DATA3_PIN} or {CONF_CS_PIN} required. Please specify one."
        )
    if data3_pin_config:
        config[CONF_CS_PIN] = data3_pin_config
        del config[CONF_DATA3_PIN]
    return config


def validate_spi_bus_pins(config):
    cmd_pin = config.get(CONF_CMD_PIN)
    data0_pin = config.get(CONF_DATA0_PIN)
    clk_pin = config.get(CONF_CLK_PIN)
    if cmd_pin or data0_pin or clk_pin:
        raise cv.Invalid(
            f"Please move pins to SPI bus definition:\n"
            f" '{CONF_CMD_PIN}' to '{spi.CONF_MOSI_PIN}'\n"
            f" '{CONF_DATA0_PIN}' to '{spi.CONF_MISO_PIN}'\n"
            f" '{CONF_CLK_PIN}' to '{spi.CONF_CLK_PIN}'"
        )
    return config


def validate_spi_mode(config):
    if CORE.using_arduino:
        raise cv.Invalid("Only esp-idf supported for SD SPI")
    if config[CONF_MODE_1BIT] is False:
        raise cv.Invalid("Only 1bit mode supported for SPI")
    return config


SDMMC_VARIANTS = [VARIANT_ESP32S3, VARIANT_ESP32P4, VARIANT_ESP32S31]


def validate_platform_variant(config):
    if config.get(CONF_TYPE) == TYPE_SD_MMC:
        only_on_variant(
            supported=SDMMC_VARIANTS,
            msg_prefix="SD MMC mode",
        )(config)
    return config


SD_MMC_SCHEMA = cv.Schema(
    {
        FILE_SYSTEM_SCHEMA_ENTRY: validate_file_system_value,
        cv.GenerateID(): cv.declare_id(SdMmc),
        cv.Optional(CONF_CLK_PIN): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_CMD_PIN): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_DATA0_PIN): pins.internal_gpio_pin_number,
        cv.Optional(CONF_DATA1_PIN): pins.internal_gpio_pin_number,
        cv.Optional(CONF_DATA2_PIN): pins.internal_gpio_pin_number,
        cv.Optional(CONF_DATA3_PIN): pins.internal_gpio_pin_number,
        cv.Optional(CONF_MODE_1BIT, default=False): cv.boolean,
        cv.Optional(CONF_SLOT, default=0): cv.int_range(min=0, max=1),
        # Default is platform dependent and applied in to_code(): SDMMC_FREQ_HIGHSPEED
        # (40 MHz) on ESP32-P4, SDMMC_FREQ_DEFAULT (20 MHz) elsewhere.
        cv.Optional(CONF_DATA_RATE): cv.All(
            cv.frequency, cv.Range(min=400e3, max=40e6)
        ),
        cv.Optional(CONF_MOUNT_PATH, default="/sdcard"): validate_mount_path,
        cv.Optional(CONF_CD_PIN): pins.gpio_input_pullup_pin_schema,
        cv.Optional(CONF_FORMAT_ON_MISMATCH, default=False): cv.boolean,
        cv.Optional(CONF_POWER_LDO): cv.use_id(EspLdo),
        cv.Optional(CONF_POWER_LDO_CHANNEL, default=-1): cv.one_of(-1, *CHANNELS, int=True),
        cv.Optional(CONF_POWER_LDO_VOLTAGE, default="passthrough"): validate_ldo_voltage,
        cv.Optional(CONF_POWER_PIN): pins.gpio_output_pin_schema,
        cv.Optional(CONF_POWER_PIN_INVERTED, default=False): cv.boolean,
        cv.Optional(CONF_POWER_CYCLE, default={}): cv.Schema(
            {
                cv.Optional(CONF_AT_BOOT, default=True): cv.boolean,
                cv.Optional(CONF_OFF_TIME, default="300ms"): cv.positive_time_period_milliseconds,
                cv.Optional(CONF_SETTLE_TIME, default="0ms"): cv.positive_time_period_milliseconds,
                cv.Optional(CONF_RETRIES, default=1): cv.int_range(min=0, max=5),
            }
        ),
        cv.Optional(CONF_ON_MOUNTED): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(CardMountedTrigger)}
        ),
        cv.Optional(CONF_ON_REMOVED): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(CardRemovedTrigger)}
        ),
        cv.Optional(CONF_ON_INSERTED): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(CardInsertedTrigger)}
        ),
    }
).extend(cv.COMPONENT_SCHEMA)

SD_SPI_SCHEMA = (
    cv.Schema(
        {
            FILE_SYSTEM_SCHEMA_ENTRY: validate_file_system_value,
            cv.GenerateID(): cv.declare_id(SdSpi),
            cv.Optional(CONF_CLK_PIN): pins.internal_gpio_output_pin_number,
            cv.Optional(CONF_CMD_PIN): pins.internal_gpio_output_pin_number,
            cv.Optional(CONF_DATA0_PIN): pins.internal_gpio_output_pin_number,
            cv.Optional(CONF_DATA3_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_DATA1_PIN): pins.gpio_input_pullup_pin_schema,
            cv.Optional(CONF_DATA2_PIN): pins.gpio_input_pullup_pin_schema,
            cv.Optional(CONF_MODE_1BIT, default=True): cv.boolean,
            cv.Optional(CONF_SLOT, default=0): cv.int_range(min=0, max=1),
            cv.Optional(CONF_MOUNT_PATH, default="/sdcard"): validate_mount_path,
            cv.Optional(CONF_CD_PIN): pins.gpio_input_pullup_pin_schema,
            cv.Optional(CONF_FORMAT_ON_MISMATCH, default=False): cv.boolean,
            cv.Optional(CONF_ASSUME_EXCLUSIVE_BUS, default=False): cv.All(
                cv.boolean, cv.only_on_esp32
            ),
            cv.Optional(CONF_ON_MOUNTED): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(CardMountedTrigger)}
            ),
            cv.Optional(CONF_ON_REMOVED): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(CardRemovedTrigger)}
            ),
            cv.Optional(CONF_ON_INSERTED): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(CardInsertedTrigger)}
            ),
        },
        extra_schemas=[
            validate_spi_cs_config,
            validate_spi_bus_pins,
            validate_spi_mode,
        ],
    )
    .extend(spi.spi_device_schema(cs_pin_required=False))
    .extend(cv.COMPONENT_SCHEMA)
)

def _keep_alternative_path(config):
    if CONF_ALTERNATIVE_TO in config:
        config[CONF_ALTERNATIVE_PATH] = config.pop(CONF_MOUNT_PATH)
    return config


SD_SPI_RUNTIME_SCHEMA = cv.All(
    cv.Schema(
        {
            FILE_SYSTEM_SCHEMA_ENTRY: validate_file_system_value,
            cv.GenerateID(): cv.declare_id(SdSpi),
            cv.GenerateID(spi.CONF_SPI_ID): cv.use_id(spi.SPIComponent),
            cv.Optional(CONF_CS_PIN): pins.internal_gpio_output_pin_number,
            cv.Optional(CONF_MHZ, default=10.0): cv.float_range(min=0.4, max=40.0),
            cv.Optional(CONF_ALTERNATIVE_TO): cv.use_id(SdMmc),
            cv.Optional(CONF_MODE_1BIT, default=True): cv.boolean,
            cv.Optional(CONF_MOUNT_PATH, default="/sdcard"): validate_mount_path,
            cv.Optional(CONF_CD_PIN): pins.gpio_input_pullup_pin_schema,
            cv.Optional(CONF_FORMAT_ON_MISMATCH, default=False): cv.boolean,
            cv.Optional(CONF_ON_MOUNTED): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(CardMountedTrigger)}
            ),
            cv.Optional(CONF_ON_REMOVED): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(CardRemovedTrigger)}
            ),
            cv.Optional(CONF_ON_INSERTED): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(CardInsertedTrigger)}
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    validate_spi_mode,
    cv.only_on_esp32,
    _keep_alternative_path,
)


CONFIG_SCHEMA = cv.All(
    cv.typed_schema(
        {
            TYPE_SD_MMC: SD_MMC_SCHEMA,
            TYPE_SD_SPI: SD_SPI_SCHEMA,
            TYPE_SD_SPI_RUNTIME: SD_SPI_RUNTIME_SCHEMA,
        },
        default_type=TYPE_SD_MMC,
    ),
    validate_platform_variant,
)


def _in_package_pass() -> bool:
    try:
        from esphome.components.package_manager.build import package_pass
    except ImportError:
        return False
    return package_pass()


def _reserved_pin_mask() -> int:
    from esphome import pins as pin_registry
    from esphome.components.esp32.gpio import _esp32_pin_specs

    mask = 0
    spec = _esp32_pin_specs.get(esp32.get_esp32_variant())
    if spec is not None:
        for number in range(64):
            if (
                number > spec.max_pin
                or number in spec.fatal_pins
                or number in spec.error_pins
                or number in spec.usb_jtag_pins
                or number in spec.input_only_pins
            ):
                mask |= 1 << number
    for (key, _ref, number), entries in pin_registry.PIN_SCHEMA_REGISTRY.pins_used.items():
        if key != "esp32" or not isinstance(number, int) or not 0 <= number < 64:
            continue
        if any(entry[1] is None for entry in entries):
            mask |= 1 << number
    for card in CORE.config.get("sd_storage", []):
        if card.get(CONF_TYPE) != TYPE_SD_MMC:
            continue
        for key in (
            CONF_CLK_PIN,
            CONF_CMD_PIN,
            CONF_DATA0_PIN,
            CONF_DATA1_PIN,
            CONF_DATA2_PIN,
            CONF_DATA3_PIN,
        ):
            number = card.get(key)
            if isinstance(number, int) and 0 <= number < 64:
                mask |= 1 << number
    return mask


def _final_validate_runtime_spi(config):
    if config[CONF_TYPE] != TYPE_SD_SPI_RUNTIME:
        return
    fconf = fv.full_config.get()
    if not _in_package_pass():
        if "preferences" not in fconf:
            raise cv.Invalid(
                f"'{TYPE_SD_SPI_RUNTIME}' needs the preferences component (NVS slot sets)"
            )
        if not any(
            spi.CONF_NVS_PINS in bus and spi.CONF_INTERFACE_INDEX in bus
            for bus in fconf.get(CONF_SPI, [])
        ):
            raise cv.Invalid(
                f"'{TYPE_SD_SPI_RUNTIME}' needs a hardware SPI bus slot (spi: with nvs_pins)"
            )
    partner_id = config.get(CONF_ALTERNATIVE_TO)
    if partner_id is None:
        return
    partner = None
    for other in fconf.get("sd_storage", []):
        if other[CONF_ID] == partner_id:
            partner = other
        elif other is not config and other.get(CONF_ALTERNATIVE_TO) == partner_id:
            raise cv.Invalid(
                f"SD card '{partner_id}' already has the alternative '{other[CONF_ID]}'"
            )
    if partner is None or partner[CONF_TYPE] != TYPE_SD_MMC:
        raise cv.Invalid(f"'{CONF_ALTERNATIVE_TO}' must name an sd_mmc card")
    if partner[CONF_MOUNT_PATH] != config[CONF_ALTERNATIVE_PATH]:
        raise cv.Invalid(
            f"'{config[CONF_ID]}' and its alternative '{partner_id}' must use the same mount_path "
            f"('{config[CONF_ALTERNATIVE_PATH]}' vs '{partner[CONF_MOUNT_PATH]}')"
        )


def _final_validate_spi_interface(config):
    if config[CONF_TYPE] != TYPE_SD_SPI:
        return

    spi_id = config.get(spi.CONF_SPI_ID)
    if spi_configs := fv.full_config.get().get(CONF_SPI):
        if len(spi_configs) > 1 and spi_id is None:
            raise cv.Invalid(
                "Multiple SPI buses defined. Please specify which one to use with 'spi_id'"
            )

        if spi_id is None:
            spi_conf = spi_configs[0]
        else:
            spi_conf = None
            for conf in spi_configs:
                if conf[spi.CONF_ID] == spi_id:
                    spi_conf = conf
                    break
            if spi_conf is None:
                raise cv.Invalid(f"SPI bus '{spi_id}' not found")

        index = spi_conf.get(spi.CONF_INTERFACE_INDEX)
        if index is None:
            raise cv.Invalid(
                f"SD card requires hardware SPI interface. "
                f"The spi bus '{spi_conf[spi.CONF_ID]}' is configured as software SPI. "
                f"Please use hardware SPI pins or specify 'interface: hardware' in your spi: config."
            )

        config[CONF_SPI_INTERFACE] = spi.get_spi_interface(index)


def _count_devices_on_spi_bus(fconf, bus_id):
    """Count component configs across the whole config that reference the same spi bus id.

    Walks every domain's component list and looks for the spi_id key. The bus is only READ
    here -- never modified. Returns (count, names) where names lists the other devices' ids for
    a helpful error message.
    """
    count = 0
    names = []
    wanted = str(bus_id)

    def walk(node):
        nonlocal count
        if isinstance(node, list):
            for item in node:
                walk(item)
            return
        if not isinstance(node, dict):
            return
        ref = node.get(spi.CONF_SPI_ID)
        if ref is not None and str(ref) == wanted:
            count += 1
            if (other_id := node.get(CONF_ID)) is not None:
                names.append(str(other_id))
        # Keep descending even after a hit: a device may nest further sub-configs, and this
        # check may not pass on an incomplete view of the bus.
        for value in node.values():
            walk(value)

    walk(fconf.get_config_for_path([]))
    return count, names


def _final_validate_spi_card_alone(config):
    if config[CONF_TYPE] != TYPE_SD_SPI:
        return

    bus_id = config.get(spi.CONF_SPI_ID)
    fconf = fv.full_config.get()

    if bus_id is not None:
        count, others = _count_devices_on_spi_bus(fconf, bus_id)
        if count > 1:
            shared_with = (
                ", ".join(n for n in others if n != str(config.get(CONF_ID)))
                or f"{count - 1} other device(s)"
            )
            raise cv.Invalid(
                f"an SD card in SPI mode must be the only device on its bus '{bus_id}', but it "
                f"is shared with: {shared_with}. Until the card is in SPI mode it may answer "
                f"the other devices' transfers. Give the card its own SPI bus."
            )


def _final_validate_sdmmc_slot(config):
    """Two SD_MMC cards cannot share one slot of the SDMMC host."""
    if config[CONF_TYPE] != TYPE_SD_MMC:
        return
    for other in fv.full_config.get().get("sd_storage", []):
        if (
            other is not config
            and other[CONF_ID] != config[CONF_ID]
            and other[CONF_TYPE] == TYPE_SD_MMC
            and other[CONF_SLOT] == config[CONF_SLOT]
        ):
            raise cv.Invalid(
                f"SD card '{other[CONF_ID]}' already uses SDMMC slot {config[CONF_SLOT]}; "
                f"the host has slots 0 and 1, one card each"
            )


def _final_validate(config):
    _final_validate_sdmmc_slot(config)
    _final_validate_runtime_spi(config)
    _final_validate_spi_interface(config)
    _final_validate_spi_card_alone(config)
    final_validate_file_system(config)
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    esp32.require_vfs_dir()
    esp32.require_vfs_select()
    # LFN mode/length and volume count are set as user-overridable defaults by the esp32
    # platform once any component calls require_fatfs() -- see
    # _reconcile_vfs_fatfs_sdkconfig(). Override via esp32 framework sdkconfig_options.
    esp32.require_fatfs(1)
    esp32.include_builtin_idf_component("fatfs")
    esp32.include_builtin_idf_component("esp_vfs_fat")

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await file_system_to_code(var, config)

    card_type = config[CONF_TYPE]
    runtime_spi = card_type == TYPE_SD_SPI_RUNTIME
    mount_path = config.get(CONF_MOUNT_PATH, config.get(CONF_ALTERNATIVE_PATH))
    if runtime_spi:
        cg.add_define("USE_SD_STORAGE_SPI")
        cg.add_define("USE_SD_STORAGE_SPI_RUNTIME")
        if not _in_package_pass():
            from esphome.components.preferences import _enable_backup_engine

            _enable_backup_engine()
        cg.add(var.set_runtime(True))
        await cg.add_variable(var.set_spi_parent, config[spi.CONF_SPI_ID])
        cg.add(var.set_cs_pin_number(config.get(CONF_CS_PIN, -1)))
        cg.add(var.set_mhz(config[CONF_MHZ]))
        cg.add(var.set_reserved_pins(_reserved_pin_mask()))
        if (partner_id := config.get(CONF_ALTERNATIVE_TO)) is not None:
            partner = await cg.get_variable(partner_id)
            cg.add(var.set_alternative(partner))
            cg.add(partner.set_alternative(var))
    elif card_type == TYPE_SD_SPI:
        cg.add_define("USE_SD_STORAGE_SPI")

        await spi.register_spi_device(var, config)

        if (mode_1bit := config.get(CONF_MODE_1BIT)) is not None:
            cg.add(var.set_mode_1bit(mode_1bit))

        if spi_interface := config.get(CONF_SPI_INTERFACE):
            cg.add(var.set_spi_interface(cg.RawExpression(spi_interface)))

        if pin := config.get(CONF_DATA1_PIN):
            cg.add(var.set_data1_pin(await cg.gpio_pin_expression(pin)))
        if pin := config.get(CONF_DATA2_PIN):
            cg.add(var.set_data2_pin(await cg.gpio_pin_expression(pin)))

    elif card_type == TYPE_SD_MMC:
        cg.add_define("USE_SD_STORAGE_SDMMC")
        esp32.add_sdmmc_auto_stop_fix()

        mode_1bit = config.get(CONF_MODE_1BIT, False)
        cg.add(var.set_mode_1bit(mode_1bit))

        # The P4 host runs the bus at high speed; every other variant stays at the
        # SD default speed. An explicit data_rate wins over both.
        if (data_rate := config.get(CONF_DATA_RATE)) is not None:
            data_rate_khz = int(data_rate / 1000)
        elif esp32.get_esp32_variant() == VARIANT_ESP32P4:
            data_rate_khz = 40000
        else:
            data_rate_khz = 20000
        cg.add(var.set_data_rate_khz(data_rate_khz))

        if CONF_SLOT in config:
            cg.add(var.set_slot(config[CONF_SLOT]))

        for key, setter in (
            (CONF_CLK_PIN, var.set_clk_pin),
            (CONF_CMD_PIN, var.set_cmd_pin),
            (CONF_DATA0_PIN, var.set_data0_pin),
            (CONF_DATA1_PIN, var.set_data1_pin),
            (CONF_DATA2_PIN, var.set_data2_pin),
            (CONF_DATA3_PIN, var.set_data3_pin),
        ):
            cg.add(setter(config.get(key, -1)))

        if power_ldo := config.get(CONF_POWER_LDO):
            cg.add_define("USE_SD_STORAGE_POWER_LDO")
            cg.add(var.set_power_ldo(await cg.get_variable(power_ldo)))
        elif "esp_ldo" in CORE.loaded_integrations:
            cg.add_define("USE_SD_STORAGE_POWER_LDO")
            cg.add(var.set_power_ldo_channel(config[CONF_POWER_LDO_CHANNEL]))
            voltage = config[CONF_POWER_LDO_VOLTAGE]
            cg.add(
                var.set_power_ldo_voltage(
                    voltage if voltage == "passthrough" else str(int(round(voltage * 1000)))
                )
            )
        cg.add_define("USE_SD_STORAGE_POWER_PIN")
        if power_pin := config.get(CONF_POWER_PIN):
            cg.add(var.set_power_pin(await cg.gpio_pin_expression(power_pin)))
        else:
            cg.add(var.set_power_pin_number(-1))
            cg.add(var.set_power_pin_inverted(config[CONF_POWER_PIN_INVERTED]))
        cycle = config[CONF_POWER_CYCLE]
        cg.add(
            var.set_power_cycle(
                cycle[CONF_AT_BOOT],
                cycle[CONF_OFF_TIME].total_milliseconds,
                cycle[CONF_SETTLE_TIME].total_milliseconds,
                cycle[CONF_RETRIES],
            )
        )

    cg.add(var.set_mount_path(mount_path))
    # Full VFS paths carry the mount point; the storage component sizes its buffers from the
    # paths registered here. Shared by both card types: SdMmc and SdSpi differ in pins only.
    register_mount_path(mount_path)
    cg.add(var.set_id(str(config[CONF_ID])))

    if cd_pin := config.get(CONF_CD_PIN):
        cg.add(var.set_cd_pin(await cg.gpio_pin_expression(cd_pin)))
    cg.add(var.set_format_on_mismatch(config[CONF_FORMAT_ON_MISMATCH]))

    request_storage_device()
    # Bounded by FATFS long filenames, i.e. by CONFIG_FATFS_MAX_LFN -- resolved at codegen
    # time rather than baked in, so a user who lowers it gets a matching API bound.
    request_fatfs_path_length()
    request_storage_worker(task_safe=True)

    for conf in config.get(CONF_ON_MOUNTED, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(
            trigger, [(cg.const_char_ptr, "mount_path")], conf
        )

    for conf in config.get(CONF_ON_REMOVED, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)

    for conf in config.get(CONF_ON_INSERTED, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [], conf)


SD_STORAGE_ACTION_SCHEMA = automation.maybe_simple_id(
    {cv.Required(CONF_ID): cv.use_id(SdStorageBase)}
)


@automation.register_action(
    "sd_storage.mount", MountCardAction, SD_STORAGE_ACTION_SCHEMA, synchronous=True
)
async def sd_storage_mount_to_code(config, action_id, template_arg, args):
    paren = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(action_id, template_arg, paren)


@automation.register_action(
    "sd_storage.unmount", UnmountCardAction, SD_STORAGE_ACTION_SCHEMA, synchronous=True
)
async def sd_storage_unmount_to_code(config, action_id, template_arg, args):
    paren = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(action_id, template_arg, paren)


LIST_FILES_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(SdStorageBase),
        cv.Optional("path", default=""): cv.templatable(cv.string),
    }
)


@automation.register_action(
    "sd_storage.list_files", ListFilesAction, LIST_FILES_SCHEMA, synchronous=True
)
async def sd_storage_list_files_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    if "path" in config:
        template_ = await cg.templatable(config["path"], args, cg.const_char_ptr)
        cg.add(var.set_path(template_))
    return var


@automation.register_condition(
    "sd_storage.is_mounted", CardMountedCondition, SD_STORAGE_ACTION_SCHEMA
)
async def sd_storage_is_mounted_to_code(config, condition_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(condition_id, template_arg, parent)


SPI_READ_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_ID): cv.use_id(SdSpi),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    cv.only_on_esp32,
)


@automation.register_action(
    "sd_storage.spi_read", SpiReadAction, SPI_READ_SCHEMA, synchronous=True
)
async def sd_storage_spi_read_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.int_, "card"),
            (cg.int_, "bus"),
            (cg.int_, "cs_pin"),
            (cg.uint32, "frequency"),
            (cg.bool_, "board_slot"),
            (cg.std_string, "state"),
        ],
        config[CONF_ON_READ],
    )
    return var


@automation.register_condition(
    "sd_storage.spi_bus_usable",
    SpiBusUsableCondition,
    cv.Schema(
        {
            cv.Required(CONF_ID): cv.use_id(SdSpi),
            cv.Required(CONF_BUS): cv.templatable(cv.int_range(min=0, max=7)),
        }
    ),
)
async def sd_storage_spi_bus_usable_to_code(config, condition_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(condition_id, template_arg, parent)
    cg.add(var.set_bus(await cg.templatable(config[CONF_BUS], args, cg.int_)))
    return var
