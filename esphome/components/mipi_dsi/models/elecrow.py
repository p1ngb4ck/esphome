from esphome.components.mipi import delay

from . import DsiDriverChip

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
