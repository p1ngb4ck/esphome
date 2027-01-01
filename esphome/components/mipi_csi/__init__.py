import difflib
import logging
from pathlib import Path
import re

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import esp32, i2c, network
from esphome.components.const import (
    CONF_COLOR_DEPTH,
    CONF_FRAME_BUFFER_COUNT,
    CONF_FRAMERATE,
    CONF_JPEG_QUALITY,
)
from esphome.components.display import DOMAIN as DISPLAY_DOMAIN
from esphome.components.camera import (
    CONF_ENCODER,
    ENCODER_H264,
    ENCODER_SCHEMA,
    encoder_to_code,
)
from esphome.components.esp32 import (
    CONF_EXECUTE_FROM_PSRAM,
    add_idf_component,
    add_idf_sdkconfig_option,
)
from esphome.components.esp32.const import VARIANT_ESP32P4
from esphome.components.esp_ldo import DOMAIN as ESP_LDO_DOMAIN
from esphome.components.lvgl.defines import CONF_LVGL_ID
from esphome.components.lvgl.video_output import (
    VIDEO_OUTPUT_SCHEMA,
    final_validate_video_output,
    screen_size,
    video_output_to_code,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADVANCED,
    CONF_CHANNEL,
    CONF_FRAMEWORK,
    CONF_FREQUENCY,
    CONF_I2C_ID,
    CONF_ID,
    CONF_PIN,
    CONF_RESET_PIN,
    CONF_RESOLUTION,
    CONF_SENSOR,
    CONF_TRIGGER_ID,
    CONF_TYPE,
    KEY_ESP32,
    Framework,
)
from esphome.core import CORE
from esphome.core.entity_helpers import setup_entity
import esphome.final_validate as fv
from esphome.types import ConfigType

from .const import (
    CONF_EXTERNAL_CLOCK,
    CONF_HORIZONTAL_FLIP,
    CONF_INIT_LDO,
    CONF_ON_IMAGE,
    CONF_ON_STREAM_START,
    CONF_ON_PREVIEW_FRAME,
    CONF_ON_PREVIEW_RELEASED,
    CONF_ON_STREAM_STOP,
    CONF_PIXEL_FORMAT,
    CONF_POWER_PIN,
    CONF_SCCB_FREQUENCY,
    CONF_VERTICAL_FLIP,
)
from .sensors import SENSOR_FORMATS, SENSOR_MODES, SENSORS_TUNED, whole_picture


_LOGGER = logging.getLogger(__name__)

DOMAIN = "mipi_csi"
CODEOWNERS = ["@Horstexplorer"]

DEPENDENCIES = ["esp32", "i2c", "psram"]
AUTO_LOAD = ["camera"]
MULTI_CONF = False
PACKAGE_CORE_REQUIRES = (esp32.require_hw_jpeg,)

mipi_csi_ns = cg.esphome_ns.namespace("mipi_csi")
MipiCsiCamera = mipi_csi_ns.class_("MipiCsiCamera", cg.Component, cg.EntityBase)
CameraImageData = mipi_csi_ns.struct("CameraImageData")
MipiCsiImageTrigger = mipi_csi_ns.class_(
    "MipiCsiImageTrigger", automation.Trigger.template()
)
MipiCsiStreamStartTrigger = mipi_csi_ns.class_(
    "MipiCsiStreamStartTrigger", automation.Trigger.template()
)
MipiCsiStreamStopTrigger = mipi_csi_ns.class_(
    "MipiCsiStreamStopTrigger", automation.Trigger.template()
)
MipiCsiPreviewFrameTrigger = mipi_csi_ns.class_(
    "MipiCsiPreviewFrameTrigger", automation.Trigger.template()
)
MipiCsiPreviewReleasedTrigger = mipi_csi_ns.class_(
    "MipiCsiPreviewReleasedTrigger", automation.Trigger.template(cg.uint8.operator("ptr"))
)

PixelFormat = mipi_csi_ns.enum("PixelFormat", is_class=True)
PIXEL_FORMATS = {
    "RGB565": PixelFormat.PIXEL_FORMAT_RGB565,
    "RGB888": PixelFormat.PIXEL_FORMAT_RGB888,
    "YUV422": PixelFormat.PIXEL_FORMAT_YUV422,
    "YUV420": PixelFormat.PIXEL_FORMAT_YUV420,
    "GRAYSCALE": PixelFormat.PIXEL_FORMAT_GRAYSCALE,
}

_FORMAT_RESOLUTION = re.compile(r"_(\d+)X(\d+)_")


def validate_sensor(value: str) -> str:
    """Accepts a built-in sensor, or the name of one whose driver comes from another IDF component."""
    value = cv.string_strict(value).strip().upper()
    if not value:
        raise cv.Invalid("Sensor name must not be empty")
    if value not in SENSOR_FORMATS:
        # Warn only: real sensors such as SC2356 are one digit from a built-in name
        close = difflib.get_close_matches(value, SENSOR_FORMATS, n=1, cutoff=0.8)
        _LOGGER.warning(
            "Sensor '%s' is not built into esp_cam_sensor%s. Its driver must come from another "
            "IDF component (for example under esp32: framework: components:).",
            value,
            f" (did you mean '{close[0]}'?)" if close else "",
        )
    return value


def validate_resolution(value) -> tuple[int, int]:
    width, height = cv.dimensions(value)
    if width > 65535 or height > 65535:
        raise cv.Invalid(f"Width and height must be at most 65535, got {width}x{height}")
    return width, height


def _validate_resolution(config: ConfigType) -> ConfigType:
    if (resolution := config.get(CONF_RESOLUTION)) is None:
        return config
    sensor = config.get(CONF_SENSOR)
    supported = sorted(
        {
            (int(match[1]), int(match[2]))
            for name in SENSOR_FORMATS.get(sensor, [])
            if (match := _FORMAT_RESOLUTION.search(name)) is not None
        }
    )
    if supported and tuple(resolution) not in supported:
        raise cv.Invalid(
            f"{sensor} cannot capture {resolution[0]}x{resolution[1]}. Supported "
            f"resolutions are: {', '.join(f'{w}x{h}' for w, h in supported)}",
            path=[CONF_RESOLUTION],
        )
    return config


def _whole_framerate(value: float) -> float:
    """The capture rate is a whole number of frames per second."""
    if value != int(value):
        raise cv.Invalid("framerate must be a whole number of fps")
    return value


def _request_high_performance_networking(config: ConfigType) -> ConfigType:
    """Streams send whole frames; the default lwIP buffers cap them at about a third of the frame rate."""
    network.require_high_performance_networking()
    return config


def _validate_h264_format(config: ConfigType) -> ConfigType:
    if config[CONF_ENCODER][CONF_TYPE] == ENCODER_H264 and config[CONF_PIXEL_FORMAT] not in (
        "RGB565",
        "YUV422",
        "YUV420",
    ):
        raise cv.Invalid(
            f"{CONF_ENCODER} h264 needs {CONF_PIXEL_FORMAT} YUV420 (every chip revision), RGB565 or YUV422 (from "
            f"v3.0), not {config[CONF_PIXEL_FORMAT]}"
        )
    return config


SENSOR_MODE = re.compile(r"_(\d+)X(\d+)(?:_[A-Z]+)*_(\d+)FPS$")


CONF_SHOWN_FORMATS = "shown_formats"


def format_mode(name: str) -> tuple[int, int, int] | None:
    if (match := SENSOR_MODE.search(name)) is None:
        return None
    return int(match[1]), int(match[2]), int(match[3])


def sensor_formats(config: ConfigType) -> list[str]:
    return config.get(CONF_SHOWN_FORMATS, SENSOR_FORMATS.get(config.get(CONF_SENSOR), []))


def known_modes(sensor: str) -> list[tuple[int, int, int]]:
    return SENSOR_MODES.get(sensor) or [
        mode for name in SENSOR_FORMATS.get(sensor, []) if (mode := format_mode(name)) is not None
    ]


def whole_modes(sensor: str) -> list[tuple[int, int, int]]:
    modes = known_modes(sensor)
    return [mode for mode in modes if whole_picture(sensor, mode[0], mode[1])] or modes


def sensor_modes(config: ConfigType) -> list[tuple[int, int, int]]:
    return [mode for name in sensor_formats(config) if (mode := format_mode(name)) is not None]


def _validate_canvas(config: ConfigType) -> ConfigType:
    if CONF_LVGL_ID not in config:
        return config
    if config[CONF_PIXEL_FORMAT] not in ("RGB565", "RGB888", "YUV420"):
        raise cv.Invalid(f"Showing frames in LVGL needs {CONF_PIXEL_FORMAT} RGB565, RGB888 or YUV420")
    return config


CSI_LDO_CHANNEL = 3


def _final_validate(config: ConfigType) -> ConfigType:
    """With a MIPI-DSI display, require the firmware to run from PSRAM.

    From flash, mipi_dsi makes the DSI interrupt cache safe, and the shared DW-GDMA driver then
    starts the camera only with a cache-safe CSI interrupt, which hangs the chip on an OTA update.

    Revisit once ESP-IDF has the DW-GDMA fix (after 6.1.1) and esp_video has #106: the CSI option
    can then go back on when DSI is cache safe, and the PSRAM requirement can be dropped.
    https://github.com/espressif/esp-idf/commit/d04febe477f099d527e2a24feb8707bd7bafc181
    https://github.com/espressif/esp-video-components/pull/106
    """
    if fv.platform_entries(domain=DISPLAY_DOMAIN, platform="mipi_dsi"):
        if not esp32.execute_from_psram():
            raise cv.Invalid(
                "A MIPI-CSI camera with a MIPI-DSI display requires the firmware to run from PSRAM. "
                "Set 'execute_from_psram: true' under 'esp32: framework: advanced:'"
            )
        if esp32.user_sdkconfig_bool("CONFIG_LCD_DSI_ISR_CACHE_SAFE"):
            raise cv.Invalid(
                "A MIPI-CSI camera with a MIPI-DSI display requires "
                "'CONFIG_LCD_DSI_ISR_CACHE_SAFE' to be disabled. "
                "Remove it from 'esp32: framework: sdkconfig_options:'"
            )
    if config[CONF_INIT_LDO] and any(
        ldo[CONF_CHANNEL] == CSI_LDO_CHANNEL
        for ldo in fv.full_config.get().get(ESP_LDO_DOMAIN, [])
    ):
        raise cv.Invalid(
            f"LDO channel {CSI_LDO_CHANNEL} is configured both here ({CONF_INIT_LDO}) and in {ESP_LDO_DOMAIN}; "
            f"keep one of them",
            path=[CONF_INIT_LDO],
        )
    config = final_validate_video_output(config)
    if CONF_LVGL_ID not in config:
        return config
    fconf = fv.full_config.get()
    lvgl = fconf.get_config_for_path(fconf.get_path_for_id(config[CONF_LVGL_ID])[:-1])
    wanted = "RGB565" if lvgl.get(CONF_COLOR_DEPTH, 16) == 16 else "RGB888"
    if config[CONF_PIXEL_FORMAT] not in (wanted, "YUV420"):
        raise cv.Invalid(f"Showing frames in this LVGL needs {CONF_PIXEL_FORMAT} {wanted} or YUV420")
    if config.get(CONF_SENSOR) is None:
        return config
    own = fconf.get_config_for_path(fconf.get_path_for_id(config[CONF_ID])[:-1])
    shown, resolution = fit_sensor(config, config[CONF_SENSOR])
    if shown:
        own[CONF_SHOWN_FORMATS] = shown
    if resolution != config.get(CONF_RESOLUTION):
        own[CONF_RESOLUTION] = resolution
    return config


def fit_sensor(config: ConfigType, sensor: str) -> tuple[list[str], tuple[int, int] | None]:
    """The sensor's formats that show its whole picture and the resolution taken (config: the camera's)."""
    resolution = config.get(CONF_RESOLUTION)
    if CONF_LVGL_ID not in config:
        return [], resolution
    wanted = tuple(resolution) if resolution is not None and resolution != (0, 0) else None
    shown = [
        name
        for name in SENSOR_FORMATS.get(sensor, [])
        if (mode := format_mode(name)) is not None
        and (whole_picture(sensor, mode[0], mode[1]) or mode[:2] == wanted)
    ]
    if wanted is not None:
        return shown, resolution
    screen_w, screen_h = screen_size(config[CONF_LVGL_ID])
    if screen_w == 0 or screen_h == 0:
        return shown, None
    modes = whole_modes(sensor)
    if not modes:
        raise cv.Invalid(f"No mode of {sensor} is known here: set {CONF_RESOLUTION}")
    if config[CONF_ENCODER][CONF_TYPE] == ENCODER_H264:
        modes = [mode for mode in modes if mode[0] % 16 == 0 and mode[0] <= 1920] or modes
    filling = [mode[:2] for mode in modes if mode[0] >= screen_w or mode[1] >= screen_h]
    if filling:
        return shown, min(filling, key=lambda mode: mode[0] * mode[1])
    return shown, tuple(max(modes, key=lambda mode: mode[0] * mode[1])[:2])


CONFIG_SCHEMA = cv.All(
    cv.ENTITY_BASE_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(MipiCsiCamera),
            cv.Optional(CONF_SENSOR): validate_sensor,
            cv.Optional(CONF_RESOLUTION): validate_resolution,
            cv.Optional(CONF_PIXEL_FORMAT, default="RGB565"): cv.enum(
                PIXEL_FORMATS, upper=True
            ),
            cv.Optional(CONF_JPEG_QUALITY, default=40): cv.int_range(min=10, max=100),
            cv.Optional(CONF_ENCODER, default={}): ENCODER_SCHEMA,
            cv.Optional(CONF_FRAMERATE, default="10 fps"): cv.All(
                cv.framerate, cv.Range(min=1, max=60), _whole_framerate
            ),
            # One of them is the driver's reserve (its own backup buffer is off): all from the buffer allocator
            cv.Optional(CONF_FRAME_BUFFER_COUNT, default=3): cv.int_range(min=2, max=4),
            cv.Optional(CONF_INIT_LDO, default=True): cv.boolean,
            cv.Optional(CONF_HORIZONTAL_FLIP): cv.boolean,
            cv.Optional(CONF_VERTICAL_FLIP): cv.boolean,
            cv.GenerateID(CONF_I2C_ID): cv.use_id(i2c.InternalI2CBus),
            cv.Required(CONF_SCCB_FREQUENCY): cv.All(
                cv.frequency, cv.Range(min=10000, max=1000000)
            ),
            cv.Optional(CONF_RESET_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_POWER_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_EXTERNAL_CLOCK): cv.Schema(
                {
                    cv.Required(CONF_PIN): pins.internal_gpio_output_pin_number,
                    cv.Optional(CONF_FREQUENCY, default="24MHz"): cv.All(
                        cv.frequency, cv.Range(min=6e6, max=40e6)
                    ),
                }
            ),
            cv.Optional(CONF_ON_STREAM_START): automation.validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(
                        MipiCsiStreamStartTrigger
                    )
                }
            ),
            cv.Optional(CONF_ON_STREAM_STOP): automation.validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(
                        MipiCsiStreamStopTrigger
                    )
                }
            ),
            cv.Optional(CONF_ON_IMAGE): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(MipiCsiImageTrigger)}
            ),
            # set_preview_buffer(): each frame copied into it; the buffer handed back when the preview ends
            cv.Optional(CONF_ON_PREVIEW_FRAME): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(MipiCsiPreviewFrameTrigger)}
            ),
            cv.Optional(CONF_ON_PREVIEW_RELEASED): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(MipiCsiPreviewReleasedTrigger)}
            ),
        }
    )
    .extend(VIDEO_OUTPUT_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA),
    _validate_resolution,
    _request_high_performance_networking,
    cv.only_with_framework(Framework.ESP_IDF),
    esp32.only_on_variant(supported=[VARIANT_ESP32P4]),
    _validate_h264_format,
    _validate_canvas,
)

FINAL_VALIDATE_SCHEMA = _final_validate

SETTERS = {
    CONF_PIXEL_FORMAT: "set_pixel_format",
    CONF_JPEG_QUALITY: "set_jpeg_quality",
    CONF_HORIZONTAL_FLIP: "set_horizontal_flip",
    CONF_VERTICAL_FLIP: "set_vertical_flip",
    CONF_FRAME_BUFFER_COUNT: "set_frame_buffer_count",
}


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_CAMERA")
    cg.add_define("USE_MIPI_CSI")
    esp32.require_hw_jpeg()
    var = cg.new_Pvariable(config[CONF_ID])
    await setup_entity(var, config, "camera")
    await cg.register_component(var, config)

    for key, setter in SETTERS.items():
        if key in config:
            cg.add(getattr(var, setter)(config[key]))

    if (resolution := config.get(CONF_RESOLUTION)) is not None:
        cg.add(var.set_resolution(*resolution))
    await cg.add_pin(var.set_reset_pin, config.get(CONF_RESET_PIN))
    await cg.add_pin(var.set_power_pin, config.get(CONF_POWER_PIN))
    if CONF_LVGL_ID in config:
        cg.add_define("USE_CSI_VIDEO_OUTPUT")
        await video_output_to_code(var, config)
    if (sensor := config.get(CONF_SENSOR)) is not None:
        sensor_to_code(var, sensor, sensor_formats(config), None)
    cg.add(var.set_init_ldo(config.get(CONF_INIT_LDO)))
    cg.add(var.set_framerate(int(config[CONF_FRAMERATE])))
    cg.add(var.set_sccb_frequency(int(config[CONF_SCCB_FREQUENCY])))
    if (encoder := await encoder_to_code(config[CONF_ENCODER])) is not None:
        cg.add(var.set_h264_encoder(encoder))

    i2c_bus = await cg.get_variable(config[CONF_I2C_ID])
    cg.add(var.set_i2c_bus(i2c_bus))

    if (external_clock := config.get(CONF_EXTERNAL_CLOCK)) is not None:
        cg.add(
            var.set_external_clock(
                external_clock[CONF_PIN], int(external_clock[CONF_FREQUENCY])
            )
        )
        add_idf_sdkconfig_option("CONFIG_CAMERA_XCLK_USE_ESP_CLOCK_ROUTER", True)

    for conf_key, args in (
        (CONF_ON_STREAM_START, []),
        (CONF_ON_STREAM_STOP, []),
        (CONF_ON_IMAGE, [(CameraImageData, "image")]),
        (CONF_ON_PREVIEW_FRAME, []),
        (CONF_ON_PREVIEW_RELEASED, [(cg.uint8.operator("ptr"), "buffer")]),
    ):
        for conf in config.get(conf_key, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], var)
            await automation.build_automation(trigger, args, conf)

    _add_idf_config(config)


def sensor_to_code(var: cg.MockObj, sensor: str, formats: list[str], resolution: tuple[int, int] | None) -> None:
    """The camera's sensor: its driver and formats built, a built-in one handed to the camera as the only one probed."""
    modes = [mode for name in formats if (mode := format_mode(name)) is not None]
    if not modes and sensor in SENSOR_MODES:
        modes = whole_modes(sensor)
    for width, height, fps in modes:
        cg.add(var.add_resolution(width, height, fps))
    if resolution is not None:
        cg.add(var.set_resolution(*resolution))
    if SENSOR_FORMATS.get(sensor) is None:
        cg.add(var.set_sensor_name(sensor))
        return
    add_idf_sdkconfig_option(f"CONFIG_CAMERA_{sensor}", True)
    for format_option in formats:
        add_idf_sdkconfig_option(f"CONFIG_{format_option}", True)
    lower = sensor.lower()
    cg.add_global(cg.RawStatement(f'#include "{lower}.h"'))
    detect = cg.RawExpression(
        "[](void *config) -> esp_cam_sensor_device_t * { "
        "static_cast<esp_cam_sensor_config_t *>(config)->sensor_port = ESP_CAM_SENSOR_MIPI_CSI; "
        f"return {lower}_detect(static_cast<esp_cam_sensor_config_t *>(config)); }}"
    )
    tuning = cg.nullptr
    if sensor in SENSORS_TUNED:
        cg.add_global(cg.RawStatement(f'extern "C" const void *{lower}_ipa_get_config(const char *name);'))
        tuning = cg.RawExpression(f'{lower}_ipa_get_config("{sensor}")')
    cg.add(var.set_sensor(sensor, detect, cg.RawExpression(f"{sensor}_SCCB_ADDR"), tuning))


SizeReadAction = mipi_csi_ns.class_(
    "SizeReadAction", automation.Action, cg.Parented.template(MipiCsiCamera)
)
CONF_ON_READ = "on_read"


@automation.register_action(
    "mipi_csi.size_read",
    SizeReadAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(MipiCsiCamera),
            cv.Required(CONF_ON_READ): automation.validate_automation(single=True),
        }
    ),
    synchronous=True,
)
async def mipi_csi_size_read_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    await automation.build_automation(
        var.get_read_trigger(),
        [(cg.bool_, "present"), (cg.int_, "width"), (cg.int_, "height")],
        config[CONF_ON_READ],
    )
    return var


_ESP_VIDEO_OVERRIDE_MARKER = ".esphome_mipi_csi_patch"


def _sync_esp_video_override() -> str:
    """esp_video downloaded, its UVC device removed (idf_video_patch.py), in the build's components-src."""
    import io
    import shutil
    import zipfile

    from esphome.external_files import compute_local_file_path, download_content

    from . import idf_video_patch as patch

    dest = Path(CORE.build_path) / "components-src" / "espressif__esp_video"
    marker = dest / _ESP_VIDEO_OVERRIDE_MARKER
    if marker.is_file() and marker.read_text() == patch.PATCH_STAMP:
        return str(dest)

    archive = download_content(
        patch.ESP_VIDEO_URL,
        compute_local_file_path("mipi_csi", patch.ESP_VIDEO_URL),
    )
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    with zipfile.ZipFile(io.BytesIO(archive)) as zf:
        zf.extractall(dest)

    for rel in patch.REMOVED:
        target = dest / rel
        if not target.exists():
            raise cv.Invalid(
                f"mipi_csi: {rel} is missing from esp_video {patch.ESP_VIDEO_VERSION}; "
                f"the UVC removal does not fit this version"
            )
        if target.is_dir():
            shutil.rmtree(target)
        else:
            target.unlink()
    for rel, old, new in patch.PATCHES:
        target = dest / rel
        text = target.read_text(encoding="utf-8") if target.is_file() else ""
        if text.count(old) != 1:
            raise cv.Invalid(
                f"mipi_csi: the esp_video patch (idf_video_patch.py) no longer applies to {rel} in esp_video "
                f"{patch.ESP_VIDEO_VERSION} -- the code it anchors on is missing or appears more than once"
            )
        target.write_text(text.replace(old, new, 1), encoding="utf-8")

    marker.write_text(patch.PATCH_STAMP)
    return str(dest)


ESP_CAM_SENSOR_VERSION = "2.7.0"
ESP_CAM_SENSOR_URL = (
    "https://components-file.espressif.com/components/espressif/esp_cam_sensor/"
    f"{ESP_CAM_SENSOR_VERSION}/espressif__esp_cam_sensor-v{ESP_CAM_SENSOR_VERSION}.zip"
)
OV02C10_PATCHES = (
    (
        "CMakeLists.txt",
        "idf_component_register(SRCS ${srcs}\n",
        "if(CONFIG_CAMERA_OV02C10)\n"
        '    list(APPEND srcs "sensors/ov02c10/ov02c10.c")\n'
        '    list(APPEND include_dirs "sensors/ov02c10/include")\n'
        '    list(APPEND priv_include_dirs "sensors/ov02c10/private_include")\n'
        "endif()\n\n"
        "idf_component_register(SRCS ${srcs}\n",
    ),
    (
        "CMakeLists.txt",
        "if(CONFIG_CAMERA_SENSOR_MOTOR_DETECT_METHOD_DYNAMIC_LINK)\n"
        "    if(CONFIG_CAMERA_OV2640_AUTO_DETECT_DVP_INTERFACE_SENSOR)\n",
        "if(CONFIG_CAMERA_SENSOR_MOTOR_DETECT_METHOD_DYNAMIC_LINK)\n"
        "    if(CONFIG_CAMERA_OV02C10_AUTO_DETECT_MIPI_INTERFACE_SENSOR)\n"
        '        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ov02c10_detect")\n'
        "    endif()\n\n"
        "    if(CONFIG_CAMERA_OV2640_AUTO_DETECT_DVP_INTERFACE_SENSOR)\n",
    ),
    (
        "Kconfig",
        '            rsource "sensors/gc2145/Kconfig.gc2145"\n',
        '            rsource "sensors/gc2145/Kconfig.gc2145"\n'
        '            rsource "sensors/ov02c10/Kconfig.ov02c10"\n',
    ),
    (
        "project_include.cmake",
        "if(CONFIG_CAMERA_OV5647)\n",
        "if(CONFIG_CAMERA_OV02C10)\n"
        "    if(CONFIG_CAMERA_OV02C10_DEFAULT_IPA_JSON_CONFIGURATION_FILE)\n"
        '        idf_build_set_property(ESP_IPA_JSON_CONFIG_FILE_PATH "${COMPONENT_PATH}/sensors/ov02c10/cfg/'
        'ov02c10_default.json" APPEND)\n'
        "    elseif(CONFIG_CAMERA_OV02C10_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE)\n"
        "        idf_build_set_property(ESP_IPA_JSON_CONFIG_FILE_PATH "
        "${CONFIG_CAMERA_OV02C10_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE_PATH} APPEND)\n"
        "    endif()\n"
        "endif()\n\n"
        "if(CONFIG_CAMERA_OV5647)\n",
    ),
)


ESP_IPA_VERSION = "2.5.0"
ESP_IPA_URL = (
    "https://components-file.espressif.com/components/espressif/esp_ipa/"
    f"{ESP_IPA_VERSION}/espressif__esp_ipa-v{ESP_IPA_VERSION}.zip"
)
TUNING_PATCHES = (
    (
        "CMakeLists.txt",
        "idf_component_register(SRCS ${srcs}\n",
        "idf_build_get_property(tuning_srcs ESPHOME_CAMERA_TUNING)\n"
        "list(APPEND srcs ${tuning_srcs})\n"
        'list(APPEND priv_requires "esp_ipa")\n\n'
        "idf_component_register(SRCS ${srcs}\n",
    ),
    (
        "idf_component.yml",
        "dependencies:\n",
        "dependencies:\n  esp_ipa:\n    rules:\n    - if: target in [esp32p4]\n    version: 2.5.*\n",
    ),
)
_BUILT_IN_TUNING = re.compile(
    r'idf_build_set_property\(ESP_IPA_JSON_CONFIG_FILE_PATH "\$\{COMPONENT_PATH\}/(sensors/(\w+)/cfg/\w+)\.json" APPEND\)'
)
_OWN_TUNING = re.compile(
    r"( *)(idf_build_set_property\(ESP_IPA_JSON_CONFIG_FILE_PATH "
    r"\$\{CONFIG_CAMERA_(\w+)_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE_PATH\} APPEND\))"
)


def _cam_sensor_stamp() -> str:
    import hashlib

    driver = Path(__file__).parent / "ov02c10"
    digest = hashlib.sha256(
        repr(
            (
                ESP_CAM_SENSOR_URL,
                OV02C10_PATCHES,
                ESP_IPA_URL,
                TUNING_PATCHES,
                _BUILT_IN_TUNING.pattern,
                _OWN_TUNING.pattern,
                sorted(SENSORS_TUNED),
            )
        ).encode()
    )
    for path in sorted(p for p in driver.rglob("*") if p.is_file()):
        digest.update(path.relative_to(driver).as_posix().encode())
        digest.update(path.read_bytes())
    return digest.hexdigest()


def PACKAGE_LIBS() -> list[dict]:
    stamp = _cam_sensor_stamp()
    folders = {sensor.lower(): f"sensors/{sensor.lower()}" for sensor in sorted(SENSOR_FORMATS)}
    return [
        {
            "lib": "espressif/esp_cam_sensor",
            "exclude": list(folders.values()),
            "unforce": True,
            "stamp": stamp,
        },
        *(
            {
                "lib": "espressif/esp_cam_sensor",
                "package": f"cam_{name}",
                "sources": [folder],
                "may_be_empty": True,
                "stamp": stamp,
            }
            for name, folder in folders.items()
        ),
    ]


def _split_tuning(dest: Path) -> None:
    """Each sensor's tuning as a source of its own driver instead of one table with every sensor's in esp_ipa."""
    import io
    import shutil
    import subprocess
    import sys
    import zipfile

    from esphome.external_files import compute_local_file_path, download_content

    tools = dest / ".ipa_tools"
    archive = download_content(ESP_IPA_URL, compute_local_file_path("mipi_csi", ESP_IPA_URL))
    with zipfile.ZipFile(io.BytesIO(archive)) as zf:
        zf.extractall(tools, [name for name in zf.namelist() if name.startswith("tools/config/")])
    made = set()

    def built_in(match: re.Match) -> str:
        source, sensor = match[1], match[2]
        if sensor.upper() not in SENSORS_TUNED:
            return match[0]
        result = subprocess.run(
            [sys.executable, "-B", ".ipa_tools/tools/config/esp_ipa_config.py", "-i", f"{source}.json", "-o",
             f"{source}.c", "-v", "1"],
            cwd=dest,
            capture_output=True,
            text=True,
            check=False,
        )
        target = dest / f"{source}.c"
        text = target.read_text(encoding="utf-8") if target.is_file() else ""
        if result.returncode != 0 or "esp_ipa_pipeline_get_config(" not in text:
            raise cv.Invalid(f"mipi_csi: no tuning made from {source}.json: {result.stdout}{result.stderr}")
        target.write_text(text.replace("esp_ipa_pipeline_", f"{sensor}_ipa_"), encoding="utf-8")
        made.add(sensor.upper())
        return f'idf_build_set_property(ESPHOME_CAMERA_TUNING "{source}.c" APPEND)'

    def own(match: re.Match) -> str:
        sensor = match[3].lower()
        if match[3] not in SENSORS_TUNED:
            return match[0]
        source = f"sensors/{sensor}/cfg/{sensor}_own.c"
        (dest / source).write_text(
            f"const void *{sensor}_ipa_get_config(const char *name) {{ return 0; }}\n", encoding="utf-8"
        )
        return (
            f"{match[1]}{match[2]}\n"
            f'{match[1]}idf_build_set_property(ESPHOME_CAMERA_TUNING "{source}" APPEND)'
        )

    project = dest / "project_include.cmake"
    text = _OWN_TUNING.sub(own, _BUILT_IN_TUNING.sub(built_in, project.read_text(encoding="utf-8")))
    project.write_text(text, encoding="utf-8")
    shutil.rmtree(tools)
    if made != SENSORS_TUNED:
        raise cv.Invalid(
            f"mipi_csi: the sensors with a tuning in esp_cam_sensor {ESP_CAM_SENSOR_VERSION} are not those of "
            f"SENSORS_TUNED: {', '.join(sorted(made ^ SENSORS_TUNED))}"
        )


def _sync_esp_cam_sensor_override() -> str:
    import io
    import shutil
    import zipfile

    from esphome.external_files import compute_local_file_path, download_content

    driver = Path(__file__).parent / "ov02c10"
    stamp = _cam_sensor_stamp()
    dest = Path(CORE.build_path) / "components-src" / "espressif__esp_cam_sensor"
    marker = dest / _ESP_VIDEO_OVERRIDE_MARKER
    if marker.is_file() and marker.read_text() == stamp:
        return str(dest)

    archive = download_content(ESP_CAM_SENSOR_URL, compute_local_file_path("mipi_csi", ESP_CAM_SENSOR_URL))
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    with zipfile.ZipFile(io.BytesIO(archive)) as zf:
        zf.extractall(dest)
    shutil.copytree(driver, dest / "sensors" / "ov02c10")
    for rel, old, new in (*OV02C10_PATCHES, *TUNING_PATCHES):
        target = dest / rel
        text = target.read_text(encoding="utf-8") if target.is_file() else ""
        if text.count(old) != 1:
            raise cv.Invalid(
                f"mipi_csi: an addition no longer applies to {rel} in esp_cam_sensor "
                f"{ESP_CAM_SENSOR_VERSION} -- the code it anchors on is missing or appears more than once"
            )
        target.write_text(text.replace(old, new, 1), encoding="utf-8")
    _split_tuning(dest)

    marker.write_text(stamp)
    return str(dest)


def _add_idf_config(config: ConfigType) -> None:
    # A copy without its USB UVC device (idf_video_patch.py): USB cameras are usb_uvc's
    from . import idf_video_patch as patch

    add_idf_component(
        name="espressif/esp_video",
        ref=patch.ESP_VIDEO_VERSION,
        override_path=_sync_esp_video_override(),
    )
    add_idf_component(
        name="espressif/esp_cam_sensor",
        ref=ESP_CAM_SENSOR_VERSION,
        override_path=_sync_esp_cam_sensor_override(),
    )
    add_idf_component(name="espressif/esp_ipa", ref=ESP_IPA_VERSION)

    for option, value in {
        # The MIPI-CSI capture path is the only one used. DVP defaults to on, so turn it off; SPI
        # is already off unless an SPI sensor selects it, so it needs no entry here.
        "CONFIG_ESP_VIDEO_ENABLE_MIPI_CSI_VIDEO_DEVICE": True,
        "CONFIG_ESP_VIDEO_ENABLE_DVP_VIDEO_DEVICE": False,
        "CONFIG_CAM_CTLR_SPI_ISR_CACHE_SAFE": False,
        # The ISP debayers RAW sensors. Its pipeline controller is what runs the IPA algorithms
        # (auto exposure, auto white balance, denoise) and is off by default.
        "CONFIG_ESP_VIDEO_ENABLE_ISP_VIDEO_DEVICE": True,
        "CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER": True,
        # The driver's own backup buffer would be allocated outside the buffer allocator: off, and one of the
        # frame buffers is its reserve instead (frame_buffer_count counts it).
        "CONFIG_ESP_VIDEO_DISABLE_MIPI_CSI_DRIVER_BACKUP_BUFFER": True,
        # The video devices are reached as /dev/videoN, so open(), ioctl() and mmap() all go
        # through VFS. Select support is deliberately not requested: the capture task blocks in
        # VIDIOC_DQBUF and esp_video registers no select handlers, so ESPHome is free to leave
        # CONFIG_VFS_SUPPORT_SELECT off and save the code it would otherwise pull in.
        "CONFIG_VFS_SUPPORT_IO": True,
    }.items():
        add_idf_sdkconfig_option(option, value)
    if not CORE.config[KEY_ESP32][CONF_FRAMEWORK][CONF_ADVANCED][
        CONF_EXECUTE_FROM_PSRAM
    ]:
        # With mipi_dsi (ISR cache safe GDMA) the CSI controller must be in internal RAM
        add_idf_sdkconfig_option("CONFIG_CAM_CTLR_MIPI_CSI_ISR_CACHE_SAFE", True)
