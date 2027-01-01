from esphome.components.mipi import delay

from . import DsiDriverChip

DsiDriverChip(
    "AMELIN-AML070JGI50-07403L",
    width=1024,
    height=600,
    hsync_pulse_width=10,
    hsync_back_porch=160,
    hsync_front_porch=160,
    vsync_pulse_width=1,
    vsync_back_porch=23,
    vsync_front_porch=12,
    pclk_frequency="52MHz",
    lane_bit_rate="1000Mbps",
    lanes=2,
    no_transform=True,
    color_order="RGB",
    no_slpout=True,
    no_madctl=True,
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
        (0x11,),
        delay(120),
    ],
)
