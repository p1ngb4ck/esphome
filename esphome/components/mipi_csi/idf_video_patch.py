"""esp_video without its USB UVC device (usb_uvc takes USB cameras).

USB cameras are this fork's usb_uvc's (on usb_host); esp_video's own UVC device and the usb_host_uvc component it
pulls in on the P4 (its manifest, unconditionally) leave the build: the manifest dependency, the CMake source
block, the Kconfig menu and the source file. Its remaining references sit under
#if CONFIG_ESP_VIDEO_ENABLE_USB_UVC_VIDEO_DEVICE, a symbol that no longer exists.

A MIPI-CSI sensor the camera hands over (esp_video_init_set_csi_detect, a built-in sensor of the config or of a
sensor model package) is the only one probed; without one esp_video walks the linker's list of sensor drivers as
before (a sensor whose driver comes from another IDF component). Its ISP tuning comes with it; esp_ipa's own table
(a custom tuning file of the config) goes first.

Exact-string patches (as idf_usb_patch.py): a changed upstream line fails the build naming the file.
"""

from __future__ import annotations

import hashlib

ESP_VIDEO_VERSION = "2.6.0"
ESP_VIDEO_URL = (
    "https://components-file.espressif.com/components/espressif/esp_video/"
    f"{ESP_VIDEO_VERSION}/espressif__esp_video-v{ESP_VIDEO_VERSION}.zip"
)

# Files removed from the copy (the UVC device and its example)
REMOVED = (
    "src/device/esp_video_usb_uvc_device.c",
    "src/device/esp_video_uvc_h264_xu.c",
    "src/device/esp_video_uvc_camera_terminal.c",
    "private_include/esp_video_uvc_controls.h",
    "examples/uvc",
)

PATCHES = (
    ("idf_component.yml", '  usb_host_uvc:\n    rules:\n    - if: target in [esp32p4, esp32s3, esp32s31]\n    version: 2.6.*\n', ""),
    ("CMakeLists.txt", 'if(CONFIG_ESP_VIDEO_ENABLE_USB_UVC_VIDEO_DEVICE)\n    list(APPEND srcs "src/device/esp_video_usb_uvc_device.c"\n                     "src/device/esp_video_uvc_h264_xu.c"\n                     "src/device/esp_video_uvc_camera_terminal.c")\nendif()\n\n', ""),
    ("Kconfig", '    menuconfig ESP_VIDEO_ENABLE_USB_UVC_VIDEO_DEVICE\n        bool "Enable USB-UVC based Video Device"\n        depends on SOC_USB_OTG_SUPPORTED\n        default n\n        help\n            Enable USB Video Class (UVC) video device support.\n\n            UVC is a standard USB device class that provides a universal\n            interface for video devices like USB cameras, webcams, and\n            video capture devices.\n\n            Features:\n            - Plug-and-play compatibility with standard USB cameras\n            - No driver installation required for UVC-compliant devices\n            - Support for multiple video formats and resolutions\n            - Standard USB power delivery for connected devices\n            - Hot-plug detection and device enumeration\n\n            Supported device types:\n            - USB webcams and external cameras\n            - USB video capture devices\n            - Professional USB cameras\n            - Streaming devices with UVC support\n\n            Best for: Applications requiring external camera connectivity,\n            surveillance systems with USB cameras, or scenarios where\n            flexibility in camera selection is important.\n\n            Note: Requires USB OTG host functionality and sufficient\n            power supply for connected USB devices.\n\n\n    if ESP_VIDEO_ENABLE_USB_UVC_VIDEO_DEVICE\n\n        config ESP_VIDEO_UVC_H264_BITRATE_BPS\n            int "Initial value of V4L2_CID_MPEG_VIDEO_BITRATE, in bps (0 = leave the camera alone)"\n            default 0\n            help\n                Starting value of the V4L2_CID_MPEG_VIDEO_BITRATE control on a UVC device,\n                applied through the UVC H.264 extension unit when an H.264 stream starts.\n\n                Leave it at 0 to use the camera default.\n\n                The value is absolute bits per second for whatever resolution the stream\n                negotiates so set accordingly.\n\n        config ESP_VIDEO_UVC_H264_GOP_SIZE\n            int "Initial value of V4L2_CID_MPEG_VIDEO_H264_I_PERIOD, in frames (0 = leave alone)"\n            default 0\n            help\n                Starting value of the V4L2_CID_MPEG_VIDEO_H264_I_PERIOD control on a UVC\n                device, in frames, converted to the extension unit\'s millisecond key-frame\n                period using the negotiated frame interval.\n\n                Every key frame carries the parameter sets a decoder needs to start, so a\n                camera\'s multi-second default leaves a joining viewer blank and makes loss\n                recovery unbounded. How short a period is worth its bitrate depends on the\n                application, so the default here is to change nothing.\n\n        config USB_UVC_VIDEO_DEVICE_URB_SIZE\n            int "USB UVC Video Device URB Size"\n            default 10240\n            help\n                Size in bytes of 1 URB, 10kB should be enough for start.\n                Larger value results in less frequent interrupts at the\n                cost of memory consumption\n\n        config USB_UVC_INIT_TIMEOUT_MS\n            int "UVC device initialization timeout (ms)"\n            default 10000\n            range 500 60000\n            help\n                Timeout in milliseconds for waiting for UVC device enumeration.\n                Default is 10000ms (10 seconds).\n    endif\n', ""),
    (
        "src/esp_video_init.c",
        '#include "esp_video_device_internal.h"\n',
        '#include "esp_video_device_internal.h"\n\n'
        "static esp_cam_sensor_detect_fn_t *s_csi_detect;\n"
        "static const void *s_csi_tuning;\n\n"
        "void esp_video_init_set_csi_detect(esp_cam_sensor_detect_fn_t *detect, const void *tuning)\n"
        "{\n"
        "    s_csi_detect = detect;\n"
        "    s_csi_tuning = tuning;\n"
        "}\n",
    ),
    (
        "src/esp_video_init.c",
        "        const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(cam->name);\n",
        "        const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(cam->name);\n"
        "        if (ipa_config == NULL) {\n"
        "            ipa_config = (const esp_ipa_config_t *)s_csi_tuning;\n"
        "        }\n",
    ),
    (
        "src/esp_video_init.c",
        "    esp_cam_sensor_detect_fn_t *array_start = NULL;\n"
        "    esp_cam_sensor_detect_fn_t *array_end = NULL;\n"
        "    esp_cam_sensor_detect_get_array(&array_start, &array_end);\n",
        "    esp_cam_sensor_detect_fn_t *array_start = NULL;\n"
        "    esp_cam_sensor_detect_fn_t *array_end = NULL;\n"
        "    esp_cam_sensor_detect_get_array(&array_start, &array_end);\n"
        "    if (s_csi_detect != NULL) {\n"
        "        array_start = s_csi_detect;\n"
        "        array_end = s_csi_detect + 1;\n"
        "    }\n",
    ),
    (
        "include/esp_video_init.h",
        "esp_err_t esp_video_init(const esp_video_init_config_t *config);\n",
        "esp_err_t esp_video_init(const esp_video_init_config_t *config);\n\n"
        '#include "esp_cam_sensor_types.h"\n\n'
        "void esp_video_init_set_csi_detect(esp_cam_sensor_detect_fn_t *detect, const void *tuning);\n",
    ),
)

PATCH_STAMP = hashlib.sha256(
    repr((ESP_VIDEO_URL, REMOVED, PATCHES)).encode()
).hexdigest()
