from esphome import automation
import esphome.codegen as cg
from esphome.components.bt_host.pairing import AudioHost, DevicePicker, Host
from esphome.components.esp32 import add_idf_sdkconfig_option
from esphome.components.esp32_hosted import CONF_SPI_RUNTIME, DOMAIN as HOSTED_DOMAIN
from esphome.components.hid import HID_INPUT_SCHEMA, HIDInput, setup_hid_input
import esphome.config_validation as cv
from esphome.const import CONF_ADDRESS, CONF_CODE, CONF_ID, CONF_PIN, CONF_TRIGGER_ID
from esphome.core import CORE
import esphome.final_validate as fv

DEPENDENCIES = ["esp32", "esp32_hosted"]
AUTO_LOAD = ["hid", "bt_host"]

bt_offload_ns = cg.esphome_ns.namespace("bt_offload")
BTOffload = bt_offload_ns.class_(
    "BTOffload", cg.Component, HIDInput, DevicePicker, Host, AudioHost
)
StatusTrigger = bt_offload_ns.class_("StatusTrigger", automation.Trigger.template(cg.std_string))
ConnectedTrigger = bt_offload_ns.class_("ConnectedTrigger", automation.Trigger.template(cg.std_string))
CodeRequestTrigger = bt_offload_ns.class_(
    "CodeRequestTrigger", automation.Trigger.template(cg.std_string, cg.bool_, cg.std_string)
)
PairReplyAction = bt_offload_ns.class_("PairReplyAction", automation.Action)
PairCancelAction = bt_offload_ns.class_("PairCancelAction", automation.Action)
PairPresetAction = bt_offload_ns.class_("PairPresetAction", automation.Action)
CodeIsPinCondition = bt_offload_ns.class_("CodeIsPinCondition", automation.Condition)
HasPresetPinCondition = bt_offload_ns.class_("HasPresetPinCondition", automation.Condition)
_DATA = cg.std_vector.template(cg.uint8)
ManufacturerDataTrigger = bt_offload_ns.class_(
    "ManufacturerDataTrigger", automation.Trigger.template(_DATA, cg.uint16, cg.std_string)
)
ServiceDataTrigger = bt_offload_ns.class_(
    "ServiceDataTrigger", automation.Trigger.template(_DATA, cg.uint16, cg.std_string)
)
ScannedTrigger = bt_offload_ns.class_("ScannedTrigger", automation.Trigger.template())
RecordsTrigger = bt_offload_ns.class_("RecordsTrigger", automation.Trigger.template())
DevicesTrigger = bt_offload_ns.class_("DevicesTrigger", automation.Trigger.template())
ScanAction = bt_offload_ns.class_("ScanAction", automation.Action)
CancelScanAction = bt_offload_ns.class_("CancelScanAction", automation.Action)
SetPagingAction = bt_offload_ns.class_("SetPagingAction", automation.Action)
SetReconnectPausedAction = bt_offload_ns.class_("SetReconnectPausedAction", automation.Action)
SetPagingIntervalAction = bt_offload_ns.class_("SetPagingIntervalAction", automation.Action)
PairFoundAction = bt_offload_ns.class_("PairFoundAction", automation.Action)
ConnectAction = bt_offload_ns.class_("ConnectAction", automation.Action)
DisconnectAction = bt_offload_ns.class_("DisconnectAction", automation.Action)
ForgetAction = bt_offload_ns.class_("ForgetAction", automation.Action)
IsConnectedCondition = bt_offload_ns.class_("IsConnectedCondition", automation.Condition)
StateReadAction = bt_offload_ns.class_("StateReadAction", automation.Action)
FoundReadAction = bt_offload_ns.class_("FoundReadAction", automation.Action)
RecordReadAction = bt_offload_ns.class_("RecordReadAction", automation.Action)
IsPagingCondition = bt_offload_ns.class_("IsPagingCondition", automation.Condition)
AudioReadAction = bt_offload_ns.class_("AudioReadAction", automation.Action)
SetOutputDelayAction = bt_offload_ns.class_("SetOutputDelayAction", automation.Action)

PackageManager = cg.esphome_ns.namespace("package_manager").class_("PackageManager", cg.Component)

CONF_PACKAGE_MANAGER_ID = "package_manager_id"
CONF_BOND_FILE = "bond_file"
CONF_MAX_HID_DEVICES = "max_hid_devices"
CONF_C6_LOG_LEVEL = "c6_log_level"
C6_LOG_LEVELS = {"NONE": 0, "ERROR": 1, "WARN": 2, "INFO": 3, "DEBUG": 4, "VERBOSE": 5}
CONF_ON_STATUS = "on_status"
CONF_ON_CONNECTED = "on_connected"
CONF_ON_CODE_REQUEST = "on_code_request"
CONF_ON_MANUFACTURER_DATA = "on_manufacturer_data"
CONF_ON_SERVICE_DATA = "on_service_data"
CONF_ON_SCANNED = "on_scanned"
CONF_ON_RECORDS = "on_records"
CONF_ON_DEVICES = "on_devices"
CONF_OFFSET = "offset"
CONF_ON_READ = "on_read"
CONF_ON_MISSING = "on_missing"
CONF_ON_NONE = "on_none"
CONF_DELAY = "delay"
CONF_STEP = "step"
CONF_SECONDS = "seconds"
CONF_PAGING = "paging"
CONF_PAUSED = "paused"
CONF_INDEX = "index"

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(BTOffload),
            cv.OnlyWith(CONF_PACKAGE_MANAGER_ID, "package_manager"): cv.use_id(PackageManager),
            cv.Optional(CONF_MAX_HID_DEVICES, default=4): cv.int_range(min=1, max=8),
            cv.Optional(CONF_PIN, default=""): cv.All(cv.string, cv.Length(max=16)),
            cv.Optional(CONF_BOND_FILE, default=""): cv.All(cv.string, cv.Length(max=255)),
            cv.Optional(CONF_C6_LOG_LEVEL): cv.enum(C6_LOG_LEVELS, upper=True),
            cv.Optional(CONF_ON_CODE_REQUEST): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(CodeRequestTrigger)}
            ),
            cv.Optional(CONF_ON_STATUS): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(StatusTrigger)}
            ),
            cv.Optional(CONF_ON_CONNECTED): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ConnectedTrigger)}
            ),
            cv.Optional(CONF_ON_MANUFACTURER_DATA): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ManufacturerDataTrigger)}
            ),
            cv.Optional(CONF_ON_SERVICE_DATA): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ServiceDataTrigger)}
            ),
            cv.Optional(CONF_ON_SCANNED): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(ScannedTrigger)}
            ),
            cv.Optional(CONF_ON_RECORDS): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(RecordsTrigger)}
            ),
            cv.Optional(CONF_ON_DEVICES): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(DevicesTrigger)}
            ),
        }
    )
    .extend(HID_INPUT_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)


def _final_validate(config):
    full = fv.full_config.get()
    if "esp32_ble" in full and "esp32_hosted" not in full:
        raise cv.Invalid(
            "bt_offload: the C6's offload firmware runs no controller for esp32_ble; "
            "Bluetooth LE goes through the C6's own host stack"
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await setup_hid_input(var, config)
    cg.add(var.set_max_hid_devices(config[CONF_MAX_HID_DEVICES]))
    cg.add_define("USE_BT_OFFLOAD")
    add_idf_sdkconfig_option("CONFIG_ESP_HOSTED_HOST_FEAT_BT", True)
    cg.add_build_flag("-DESP_TRANSPORT_SDIO_MAX_BUF_SIZE=2048")
    if CORE.config.get(HOSTED_DOMAIN, {}).get(CONF_SPI_RUNTIME, False):
        cg.add_build_flag("-DESP_TRANSPORT_SPI_MAX_BUF_SIZE=2048")
        cg.add_build_flag("-DESP_TRANSPORT_HOST_MAX_BUF_SIZE=2048")
    cg.add(var.set_pin(config[CONF_PIN]))
    cg.add(var.set_bond_file(config[CONF_BOND_FILE]))
    if CONF_C6_LOG_LEVEL in config:
        cg.add(var.set_c6_log_level(config[CONF_C6_LOG_LEVEL]))
    if CONF_PACKAGE_MANAGER_ID in config:
        cg.add_define("USE_BT_OFFLOAD_PACKAGE_MANAGER")
        package_manager = await cg.get_variable(config[CONF_PACKAGE_MANAGER_ID])
        cg.add(var.set_package_manager(package_manager))
    for conf in config.get(CONF_ON_CODE_REQUEST, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(
            trigger,
            [(cg.std_string, "device"), (cg.bool_, "pin"), (cg.std_string, "preset")],
            conf,
        )
    for conf in config.get(CONF_ON_STATUS, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [(cg.std_string, "message")], conf)
    for conf in config.get(CONF_ON_CONNECTED, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(trigger, [(cg.std_string, "device")], conf)
    for conf in config.get(CONF_ON_MANUFACTURER_DATA, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(
            trigger, [(_DATA, "x"), (cg.uint16, "id"), (cg.std_string, "device")], conf
        )
    for conf in config.get(CONF_ON_SERVICE_DATA, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
        await automation.build_automation(
            trigger, [(_DATA, "x"), (cg.uint16, "uuid"), (cg.std_string, "device")], conf
        )
    for key in (CONF_ON_SCANNED, CONF_ON_RECORDS, CONF_ON_DEVICES):
        for conf in config.get(key, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
            await automation.build_automation(trigger, [], conf)


@automation.register_action(
    "bt_offload.pair_reply",
    PairReplyAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(BTOffload),
            cv.Required(CONF_CODE): cv.templatable(cv.string),
        }
    ),
    synchronous=True,
)
async def bt_offload_pair_reply_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    code = await cg.templatable(config[CONF_CODE], args, cg.std_string)
    cg.add(var.set_code(code))
    return var


@automation.register_action(
    "bt_offload.pair_cancel",
    PairCancelAction,
    cv.Schema({cv.GenerateID(): cv.use_id(BTOffload)}),
    synchronous=True,
)
async def bt_offload_pair_cancel_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(action_id, template_arg, parent)


@automation.register_action(
    "bt_offload.scan",
    ScanAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(BTOffload),
            cv.Optional(CONF_SECONDS, default=20): cv.templatable(
                cv.int_range(min=1, max=255)
            ),
        }
    ),
    synchronous=True,
)
async def bt_offload_scan_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    seconds = await cg.templatable(config[CONF_SECONDS], args, cg.uint8)
    cg.add(var.set_seconds(seconds))
    return var


@automation.register_action(
    "bt_offload.cancel_scan",
    CancelScanAction,
    automation.maybe_simple_id({cv.GenerateID(): cv.use_id(BTOffload)}),
    synchronous=True,
)
async def bt_offload_cancel_scan_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(action_id, template_arg, parent)


@automation.register_action(
    "bt_offload.set_paging",
    SetPagingAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(BTOffload),
            cv.Required(CONF_PAGING): cv.templatable(cv.boolean),
        }
    ),
    synchronous=True,
)
async def bt_offload_set_paging_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    paging = await cg.templatable(config[CONF_PAGING], args, cg.bool_)
    cg.add(var.set_paging(paging))
    return var


@automation.register_action(
    "bt_offload.set_reconnect_paused",
    SetReconnectPausedAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(BTOffload),
            cv.Required(CONF_PAUSED): cv.templatable(cv.boolean),
        }
    ),
    synchronous=True,
)
async def bt_offload_set_reconnect_paused_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    cg.add(var.set_paused(await cg.templatable(config[CONF_PAUSED], args, cg.bool_)))
    return var


@automation.register_action(
    "bt_offload.set_paging_interval",
    SetPagingIntervalAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(BTOffload),
            cv.Required(CONF_SECONDS): cv.templatable(cv.int_range(min=1, max=65535)),
        }
    ),
    synchronous=True,
)
async def bt_offload_set_paging_interval_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    seconds = await cg.templatable(config[CONF_SECONDS], args, cg.int_)
    cg.add(var.set_seconds(seconds))
    return var


@automation.register_action(
    "bt_offload.pair_found",
    PairFoundAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(BTOffload),
            cv.Required(CONF_INDEX): cv.templatable(cv.int_range(min=0)),
        }
    ),
    synchronous=True,
)
async def bt_offload_pair_found_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    index = await cg.templatable(config[CONF_INDEX], args, cg.int_)
    cg.add(var.set_index(index))
    return var


ADDRESS_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(BTOffload),
        cv.Required(CONF_ADDRESS): cv.templatable(cv.string),
    }
)


async def _address_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    address = await cg.templatable(config[CONF_ADDRESS], args, cg.std_string)
    cg.add(var.set_address(address))
    return var


automation.register_action(
    "bt_offload.connect", ConnectAction, ADDRESS_SCHEMA, synchronous=True
)(_address_to_code)
automation.register_action(
    "bt_offload.disconnect", DisconnectAction, ADDRESS_SCHEMA, synchronous=True
)(_address_to_code)
automation.register_action(
    "bt_offload.forget", ForgetAction, ADDRESS_SCHEMA, synchronous=True
)(_address_to_code)
automation.register_condition(
    "bt_offload.is_connected", IsConnectedCondition, ADDRESS_SCHEMA
)(_address_to_code)

BT_OFFLOAD_ID_SCHEMA = automation.maybe_simple_id({cv.GenerateID(): cv.use_id(BTOffload)})


@automation.register_action(
    "bt_offload.pair_preset", PairPresetAction, BT_OFFLOAD_ID_SCHEMA, synchronous=True
)
async def bt_offload_pair_preset_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(action_id, template_arg, parent)


@automation.register_condition("bt_offload.code_is_pin", CodeIsPinCondition, BT_OFFLOAD_ID_SCHEMA)
async def bt_offload_code_is_pin_to_code(config, condition_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(condition_id, template_arg, parent)


@automation.register_condition("bt_offload.has_preset_pin", HasPresetPinCondition, BT_OFFLOAD_ID_SCHEMA)
async def bt_offload_has_preset_pin_to_code(config, condition_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(condition_id, template_arg, parent)


CONF_MESSAGE = "message"
StatusIsPromptCondition = bt_offload_ns.class_("StatusIsPromptCondition", automation.Condition)


@automation.register_condition(
    "bt_offload.status_is_prompt",
    StatusIsPromptCondition,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(BTOffload),
            cv.Required(CONF_MESSAGE): cv.templatable(cv.string),
        }
    ),
)
async def bt_offload_status_is_prompt_to_code(config, condition_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(condition_id, template_arg, parent)
    cg.add(var.set_message(await cg.templatable(config[CONF_MESSAGE], args, cg.std_string)))
    return var


@automation.register_action(
    "bt_offload.state_read",
    StateReadAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(BTOffload),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def bt_offload_state_read_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    await automation.build_automation(
        var.get_read_trigger(),
        [(cg.bool_, "scanning"), (cg.int_, "found"), (cg.int_, "paired")],
        config[CONF_ON_READ],
    )
    return var


LIST_READ_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(BTOffload),
        cv.Required(CONF_INDEX): cv.templatable(cv.int_range(min=0)),
        cv.Optional(CONF_OFFSET): cv.templatable(cv.int_range(min=0)),
        cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        cv.Optional(CONF_ON_MISSING): automation.validate_automation(single=True),
    }
)


async def _list_read_to_code(config, action_id, template_arg, args, read_args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    index = await cg.templatable(config[CONF_INDEX], args, cg.int_)
    cg.add(var.set_index(index))
    if CONF_OFFSET in config:
        offset = await cg.templatable(config[CONF_OFFSET], args, cg.int_)
        cg.add(var.set_offset(offset))
    await automation.build_automation(
        var.get_read_trigger(), read_args, config[CONF_ON_READ]
    )
    if CONF_ON_MISSING in config:
        await automation.build_automation(
            var.get_missing_trigger(), [(cg.int_, "index")], config[CONF_ON_MISSING]
        )
    return var


@automation.register_action(
    "bt_offload.found_read", FoundReadAction, LIST_READ_SCHEMA, synchronous=True
)
async def bt_offload_found_read_to_code(config, action_id, template_arg, args):
    return await _list_read_to_code(
        config,
        action_id,
        template_arg,
        args,
        [
            (cg.int_, "index"),
            (cg.std_string, "name"),
            (cg.std_string, "address"),
            (cg.int_, "kind"),
            (cg.bool_, "le"),
            (cg.bool_, "paired"),
        ],
    )


@automation.register_action(
    "bt_offload.record_read", RecordReadAction, LIST_READ_SCHEMA, synchronous=True
)
async def bt_offload_record_read_to_code(config, action_id, template_arg, args):
    return await _list_read_to_code(
        config,
        action_id,
        template_arg,
        args,
        [
            (cg.int_, "index"),
            (cg.std_string, "name"),
            (cg.std_string, "address"),
            (cg.bool_, "le"),
            (cg.bool_, "connected"),
            (cg.int_, "kinds"),
            (cg.bool_, "pairing_slot"),
        ],
    )


@automation.register_condition(
    "bt_offload.is_paging",
    IsPagingCondition,
    cv.maybe_simple_value(
        cv.Schema({cv.GenerateID(): cv.use_id(BTOffload)}), key=CONF_ID
    ),
)
async def bt_offload_is_paging_to_code(config, condition_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    return cg.new_Pvariable(condition_id, template_arg, parent)


@automation.register_action(
    "bt_offload.audio_read",
    AudioReadAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(BTOffload),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_NONE): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def bt_offload_audio_read_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    await automation.build_automation(
        var.get_read_trigger(),
        [
            (cg.std_string, "name"),
            (cg.bool_, "connected"),
            (cg.bool_, "streaming"),
            (cg.bool_, "paging"),
            (cg.int_, "delay_ms"),
        ],
        config[CONF_ON_READ],
    )
    if CONF_ON_NONE in config:
        await automation.build_automation(
            var.get_none_trigger(), [], config[CONF_ON_NONE]
        )
    return var


@automation.register_action(
    "bt_offload.set_output_delay",
    SetOutputDelayAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(BTOffload),
            cv.Required(CONF_DELAY): cv.templatable(cv.int_),
            cv.Optional(CONF_STEP, default=1): cv.int_range(min=1, max=1000),
        }
    ),
    synchronous=True,
)
async def bt_offload_set_output_delay_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    delay = await cg.templatable(config[CONF_DELAY], args, cg.int_)
    cg.add(var.set_delay(delay))
    cg.add(var.set_step(config[CONF_STEP]))
    return var
