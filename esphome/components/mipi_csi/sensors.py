"""The MIPI-CSI sensors that espressif/esp_cam_sensor supports.

Each sensor maps to the Kconfig options that compile in its output formats. A sensor can only
produce the resolutions whose register tables were built into the firmware, and most of them are
off by default. Every format of the selected sensor is therefore enabled, which lets `resolution`
pick any of them. The driver for the selected sensor is the only one built.

Sensors not listed here are still accepted when their driver comes from a separate IDF component;
those get no Kconfig options from this table.

SENSOR_MODES: the MIPI-CSI modes (width, height, fps) of a sensor whose formats are no Kconfig options, as its
driver's format table lists them (OV02C10: mipi_csi/ov02c10/ov02c10.c).

SENSOR_ARRAYS: the sensor's pixel array. A mode reads the whole array (or skips / bins by 2 or 4), or it is a cut-out
of it: most small modes are (OV02C10 640x480 is a third of the width). whole_picture() tells them apart; a sensor that
is not listed has one mode, scales by itself or converts HDMI.

SENSORS_TUNED: the sensors esp_cam_sensor has an ISP tuning (cfg/*.json) for.
"""

SENSORS_TUNED = {
    "GC2053",
    "GC2607",
    "GC4053",
    "MIRA220",
    "MIT245",
    "OS02N10",
    "OS04C10",
    "OV02C10",
    "OV2710",
    "OV5647",
    "OV9281",
    "SC035HGS",
    "SC132GS",
    "SC1346",
    "SC202CS",
    "SC2331",
    "SC2336",
    "SC2337P",
    "STI2250",
}

SENSOR_MODES = {
    "OV02C10": [
        (1288, 728, 30),
        (640, 480, 30),
        (800, 600, 30),
        (480, 640, 30),
        (640, 368, 30),
        (1920, 1080, 30),
    ],
}

SENSOR_ARRAYS = {
    "GC2053": (1920, 1080),
    "GC2607": (1920, 1080),
    "MIT245": (1920, 1080),
    "OS02N10": (1920, 1080),
    "OS04C10": (2688, 1520),
    "OV02C10": (1920, 1080),
    "OV2710": (1920, 1080),
    "OV5645": (2592, 1944),
    "OV5647": (2592, 1944),
    "OV9281": (1280, 800),
    "SC035HGS": (640, 480),
    "SC121AT": (1280, 960),
    "SC132GS": (1080, 1280),
    "SC1346": (1280, 720),
    "SC202CS": (1600, 1200),
    "SC2331": (1920, 1080),
    "SC2336": (1920, 1080),
    "SC2337P": (1920, 1080),
}


def whole_picture(sensor: str, width: int, height: int) -> bool:
    """False for a mode that shows only a part of what the sensor sees."""
    if (array := SENSOR_ARRAYS.get(sensor)) is None:
        return True
    return any(
        0.93 * array[0] <= width * step <= 1.05 * array[0] and 0.93 * array[1] <= height * step <= 1.05 * array[1]
        for step in (1, 2, 4)
    )


SENSOR_FORMATS = {
    "GC2053": [
        "CAMERA_GC2053_MIPI_RAW10_1920X1080_30FPS",
        "CAMERA_GC2053_MIPI_RAW8_1920X1080_25FPS",
    ],
    "GC2145": [
        "CAMERA_GC2145_MIPI_RGB565_640X480_15FPS",
        "CAMERA_GC2145_MIPI_RGB565_800X600_30FPS",
        "CAMERA_GC2145_MIPI_RGB565_1600X1200_7FPS",
    ],
    "GC2607": [
        "CAMERA_GC2607_MIPI_RAW10_1920X1080_25FPS",
    ],
    "GC4053": [
        "CAMERA_GC4053_MIPI_RAW10_1440X1440_25FPS",
    ],
    "LT6911": [
        "CAMERA_LT6911_MIPI_YUV422_1280X720_60FPS",
        "CAMERA_LT6911_MIPI_YUV422_1920X1080_48FPS",
    ],
    "MIRA220": [
        "CAMERA_MIRA220_MIPI_RAW8_1024X600_15FPS",
    ],
    "MIT245": [
        "CAMERA_MIT245_MIPI_RAW8_1920X1080_30FPS",
        "CAMERA_MIT245_MIPI_RAW10_1920X1080_30FPS",
    ],
    "OS02N10": [
        "CAMERA_OS02N10_MIPI_RAW8_960X540_25FPS",
        "CAMERA_OS02N10_MIPI_RAW8_1280X720_50FPS",
        "CAMERA_OS02N10_MIPI_RAW8_1920X1080_25FPS",
        "CAMERA_OS02N10_MIPI_RAW10_1280X720_50FPS",
        "CAMERA_OS02N10_MIPI_RAW10_1920X1080_25FPS",
    ],
    "OS04C10": [
        "CAMERA_OS04C10_MIPI_RAW10_810X1080_30FPS",
        "CAMERA_OS04C10_MIPI_RAW10_960X1280_30FPS",
        "CAMERA_OS04C10_MIPI_RAW10_1280X720_25FPS",
    ],
    "OV02C10": [],
    "OV2710": [
        "CAMERA_OV2710_MIPI_RAW10_1280X720_25FPS",
        "CAMERA_OV2710_MIPI_RAW10_1920X1080_25FPS",
    ],
    "OV5640": [
        "CAMERA_OV5640_MIPI_RGB565_1280X720_14FPS",
    ],
    "OV5645": [
        "CAMERA_OV5645_MIPI_RGB565_1280X960_30FPS",
        "CAMERA_OV5645_MIPI_YUV420_1280X960_30FPS",
        "CAMERA_OV5645_MIPI_YUV422_640X480_24FPS",
        "CAMERA_OV5645_MIPI_YUV422_1280X960_30FPS",
        "CAMERA_OV5645_MIPI_YUV422_1920X1080_15FPS",
        "CAMERA_OV5645_MIPI_YUV422_2592X1944_15FPS",
    ],
    "OV5647": [
        "CAMERA_OV5647_MIPI_RAW8_800X640_50FPS",
        "CAMERA_OV5647_MIPI_RAW8_800X800_50FPS",
        "CAMERA_OV5647_MIPI_RAW8_800X1280_50FPS",
        "CAMERA_OV5647_MIPI_RAW10_1920X1080_30FPS",
        "CAMERA_OV5647_MIPI_RAW10_1280X960_BINNING_45FPS",
    ],
    "OV9281": [
        "CAMERA_OV9281_MIPI_RAW8_640X400_100FPS",
        "CAMERA_OV9281_MIPI_RAW8_1280X720_50FPS",
    ],
    "SC035HGS": [
        "CAMERA_SC035HGS_MIPI_RAW8_640X480_50FPS",
        "CAMERA_SC035HGS_MIPI_RAW8_640X480_100FPS",
        "CAMERA_SC035HGS_MIPI_RAW10_640X480_48FPS",
        "CAMERA_SC035HGS_MIPI_RAW10_640X480_120FPS",
    ],
    "SC121AT": [
        "CAMERA_SC121AT_MIPI_YUV422_1280X800_25FPS",
        "CAMERA_SC121AT_MIPI_YUV422_1280X960_30FPS",
    ],
    "SC132GS": [
        "CAMERA_SC132GS_MIPI_RAW10_544X640_60FPS",
        "CAMERA_SC132GS_MIPI_RAW10_1080X1280_60FPS",
    ],
    "SC1346": [
        "CAMERA_SC1346_MIPI_RAW10_1280X720_25FPS",
        "CAMERA_SC1346_MIPI_RAW10_1280X720_30FPS",
        "CAMERA_SC1346_MIPI_RAW8_1280X720_30FPS",
    ],
    "SC202CS": [
        "CAMERA_SC202CS_MIPI_RAW8_1280X720_30FPS",
        "CAMERA_SC202CS_MIPI_RAW8_1600X1200_30FPS",
        "CAMERA_SC202CS_MIPI_RAW10_1600X900_30FPS",
        "CAMERA_SC202CS_MIPI_RAW10_1600X1200_30FPS",
    ],
    "SC2331": [
        "CAMERA_SC2331_MIPI_RAW8_1280X720_25FPS",
        "CAMERA_SC2331_MIPI_RAW8_1280X720_30FPS",
        "CAMERA_SC2331_MIPI_RAW8_1920X1080_5FPS",
        "CAMERA_SC2331_MIPI_RAW8_1920X1080_25FPS",
        "CAMERA_SC2331_MIPI_RAW10_1920X1080_25FPS",
        "CAMERA_SC2331_MIPI_RAW8_1920X1080_30FPS",
    ],
    "SC2336": [
        "CAMERA_SC2336_MIPI_RAW8_800X800_30FPS",
        "CAMERA_SC2336_MIPI_RAW8_1024X600_30FPS",
        "CAMERA_SC2336_MIPI_RAW8_1280X720_30FPS",
        "CAMERA_SC2336_MIPI_RAW8_1920X1080_30FPS",
        "CAMERA_SC2336_MIPI_RAW10_640X480_50FPS",
        "CAMERA_SC2336_MIPI_RAW10_800X800_30FPS",
        "CAMERA_SC2336_MIPI_RAW10_1280X720_30FPS",
        "CAMERA_SC2336_MIPI_RAW10_1280X720_50FPS",
        "CAMERA_SC2336_MIPI_RAW10_1280X720_60FPS",
        "CAMERA_SC2336_MIPI_RAW10_1920X1080_25FPS_1_LANE",
        "CAMERA_SC2336_MIPI_RAW10_1920X1080_25FPS_2_LANE",
        "CAMERA_SC2336_MIPI_RAW10_1920X1080_30FPS",
    ],
    "SC2337P": [
        "CAMERA_SC2337P_MIPI_RAW10_1088X1080_30FPS",
        "CAMERA_SC2337P_MIPI_RAW10_1920X1080_30FPS",
        "CAMERA_SC2337P_MIPI_RAW8_1920X1080_30FPS",
    ],
    "STI2250": [
        "CAMERA_STI2250_MIPI_RAW8_800X600_50FPS",
    ],
    "TC358743": [
        "CAMERA_TC358743_MIPI_RGB888_1920X1080_30FPS",
        "CAMERA_TC358743_MIPI_YUV422_1920X1080_30FPS",
    ],
}
