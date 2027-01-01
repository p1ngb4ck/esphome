# mipi_dsi (scanout): guide for AI agents

The additions to upstream's MIPI DSI driver (esphome-mipi-display).

- Link options (`frame_ack`, `continuous_clock`, `eotp`, `lp_*`, `video_mode`), `command_mode: generic` (bridge
  chips: the init sequence before the video starts, generic writes), `read_registers`, `video_mode_only`, I2C writes
  in init sequences (`mipi.i2c_write()` in model files, `i2c_id`).
- Scanout: `frame_buffers` (1-3, PSRAM). The display hands its frame buffers to one direct client at a time (LVGL or
  a video writer); a flip happens at the frame end, and waiting for it is event-driven (the DSI frame-done callback),
  never a delay loop. With two buffers LVGL renders straight into the back buffer and LVGL's PPA draw unit is off.
- Without `model:` the display is neutral (`display_schema`): frame buffer format, buffers, boot image, view rotation.
  Every value of a panel (size, init sequence, timings, pins, the I2C bus of its controller, transforms) comes from the
  `mipi_dsi_model` entry of the panel's own package before `setup()`; with none, `setup()` fails with a message. Nothing
  may take the screen size from this config while building (metadata 0 x 0): ask the display at run time.
- New panels are model files in `models/`; a model carries its init sequence, timings, link options and defaults.
  Panels taken from other projects carry their credit in `models/CREDITS.md`.
- TC358762 bridge + ATTINY88 (0x45) panels: `RPI-7INCH-V1` has its own tested sequence; the Raspberry Pi compatible
  5" panels (`ELECROW-DSI05379I`, `BUYDISPLAY-ER-TFTV050A3-1`) use `AttinyBridgeDisplay` (models/raspberrypi.py), which
  builds the ATTINY power-up and bridge writes from the model's own timings and PORTA from `transform`. A model with
  I2C writes is built as a model package only with an `i2c_id` (display.py `model_config`).
- Raspberry Pi Touch Display 2 (`RPI-5INCH-V2`, `RPI-7INCH-V2`): ILI9881C panel, its MCU at 0x45 (reg 0x02 bit 0 LCD
  reset, bit 1 touch reset, 1 = released; reg 0x03 backlight, bit 7 enable + 5-bit value); the model's first entry
  releases both resets. The backlight is an `i2c_device` output (register 0x03, max_value 31, set_bits 0x80).
- A table that sends SLPOUT itself (with the maker's wait after it) sets `no_slpout=True`; the driver then appends only
  DISPON.
- `no_madctl=True` (mipi `skip_command("MADCTL")`): no MADCTL is appended, for a panel whose maker driver sends none at init
  (EK79007, Amelin); orientation then comes only from the run-time rotation setting (`view_rotation`, LVGL).
- The wait between the reset and the first command is the panel's own: a `delay()` first in its init sequence, the value
  from the maker's driver (JD9165, JD9365, ST7703: 120 ms; EK79007: 20 ms; ST7701, ILI9881C: 10 ms after a pin, 20 ms
  after SWRESET). Without it a running panel (flash, OTA, coreinstall) ignores the table and stays white, a cold start
  hides it (measured for the JD9165 in ESPHome PR 18695). The driver itself holds back SLPOUT only.
- Boot screen (`boot_image`): the screen BEFORE LVGL, never beside it. No timer and no task: `boot_paint_()` runs on the
  main loop at a real step of the boot only (`App.set_setup_progress_callback()`: a component's setup, a tier;
  `set_boot_progress()`: package starts, the end of the boot) and the ring shows exactly that percentage, so it stands
  while one step takes long. `boot_end_()` at the first picture of LVGL (first flip or first write) ends it for good:
  nothing of it is drawn after that. Until 2026-12-20 an esp_timer on the other core drew it into the shown frame buffer
  and could still paint while LVGL flipped: parts of the ring stayed in the install screen.
- The frame buffers are the largest allocations on the device: never add a buffer beside them - writers use the
  scanout interface.
