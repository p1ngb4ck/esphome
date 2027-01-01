# i2c_device: guide for AI agents

Upstream's plain I2C device (`I2CDeviceComponent`) plus one addition of this fork:

- `output: - platform: i2c_device`: a float output that writes one register of an `i2c_device`: the value is
  `set_bits | (state * max_value)` as one byte (`register`, `max_value` 1-255, default 255, `set_bits` default 0).
  Made for display backlights behind a small MCU on the DSI connector (Raspberry Pi 7" v1 style: register 0x86, 0-255;
  Raspberry Pi Touch Display 2: register 0x03, max_value 31, set_bits 0x80), so a display package needs no lambda.
- `power_on`: optional list of `register` / `value` writes sent in order before the first value; when one fails, the
  whole list is tried again at the next write (Waveshare 10.1" DSI: 0x95=0x11, 0x95=0x17, 0x96=0x00).
