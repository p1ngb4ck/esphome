from esphome.components.mipi import delay, i2c_write

from . import DsiDriverChip

DsiDriverChip(
    "LUCKFOX-5INCH-DSI-TOUCHSCREEN",
    width=800,
    height=480,
    hsync_pulse_width=45,
    hsync_back_porch=2,
    hsync_front_porch=131,
    vsync_pulse_width=22,
    vsync_back_porch=2,
    vsync_front_porch=7,
    pclk_frequency="30MHz",
    lane_bit_rate="800Mbps",
    lanes=1,
    color_order="BGR",
    no_slpout=True,
    initsequence=[
        i2c_write(0x45, 0xC0, 0x01),
        i2c_write(0x45, 0xC2, 0x01),
        i2c_write(0x45, 0xAC, 0x01),
        i2c_write(0x45, 0xAB, 0x00),
        i2c_write(0x45, 0xAA, 0x01),
        i2c_write(0x45, 0xAD, 0x01),
        delay(250), delay(250), delay(250), delay(250),
        (0x01,),
        delay(120),
        (0x11,),
        delay(120),
        (0x29,),
        delay(20),
    ],
)
