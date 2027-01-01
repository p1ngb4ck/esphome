from esphome.components.mipi import delay
from esphome.const import CONF_MIRROR_X, CONF_MIRROR_Y

from . import DsiDriverChip
from .raspberrypi import AttinyBridgeDisplay

DsiDriverChip(
    "ELECROW-P4-7",
    width=1024,
    height=600,
    hsync_back_porch=160,
    hsync_pulse_width=70,
    hsync_front_porch=160,
    vsync_back_porch=23,
    vsync_pulse_width=10,
    vsync_front_porch=12,
    pclk_frequency="51MHz",
    lane_bit_rate="900Mbps",
    lanes=2,
    no_transform=True,
    color_order="RGB",
    enable_pin=[{"number": 32, "inverted": True}, {"number": 33}],
    initsequence=[
        delay(20),
        (0xB2, 0x10),
        (0x80, 0x8B),
        (0x81, 0x78),
        (0x82, 0x84),
        (0x83, 0x88),
        (0x84, 0xA8),
        (0x85, 0xE3),
        (0x86, 0x88),
    ],
)

AttinyBridgeDisplay(
    "ELECROW-DSI05379I",
    width=800,
    height=480,
    hsync_pulse_width=2,
    hsync_back_porch=46,
    hsync_front_porch=210,
    vsync_pulse_width=20,
    vsync_back_porch=4,
    vsync_front_porch=22,
    pclk_frequency="25.98MHz",
    lane_bit_rate="600Mbps",
    lanes=1,
    color_depth="24",
    pixel_mode="24bit",
    color_order="RGB",
    video_mode="non_burst_sync_pulses",
    frame_ack=False,
    continuous_clock=True,
    command_mode="generic",
    transforms={CONF_MIRROR_X, CONF_MIRROR_Y},
)
