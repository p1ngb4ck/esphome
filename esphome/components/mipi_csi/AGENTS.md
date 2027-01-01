# mipi_csi: guide for AI agents

MIPI-CSI cameras on the ESP32-P4 through esp_video / esp_cam_sensor.

- `mipi_csi.*`: `MipiCsiCamera` (a `camera`) - sensor init over SCCB, the CSI / ISP pipeline (esp_ipa, a library
  override for chip revisions below 3), runtime resolutions, image controls and flips, direct frames to a callback,
  preview frames to the video output, frames to the encoder (JPEG / H.264), exposure settling before the first JPEG.
- `jpeg_encoder.*`: the camera's own hardware JPEG encoder session.
- `sensors.py`: built-in sensors and their formats; another sensor's driver can come from an IDF component.
- `ov02c10/`: Espressif's OV02C10 driver (Apache-2.0) with extra formats.
  Exposure: esp_video hands the exposure over as sensor lines (`exposure_val`, `exposure_us` 0) and needs `tline_ns`.
- `show_on_canvas(on, canvas)`: without a canvas the display's full screen canvas, with one that embedded canvas
  (`video_output_canvas`, `VideoOutput::show_raw_on`: the sensor's buffer through the scanout layer, held until drawn).
  A direct frame callback gets the same frame beside it; both release it. Screenshots and recordings take the camera's
  own JPEG / H.264 (`screen_capture`, RECORD_REQUESTER).
- Only modes that show the sensor's whole picture are built and offered; a cut-out of it helps nobody:
  `whole_picture()` in `sensors.py` compares a mode (read 1:1, or binned / skipped by 2 or 4) with
  the sensor's pixel array. An explicit `resolution:` or a sensor without such a mode takes what there is.
- Size without `resolution:`: the smallest of them at least as large as the screen once fitted into it (one side reaches
  the screen's: nothing is enlarged), else the largest; with an H.264 encoder only widths it takes (16 pixel steps, at
  most 1920) when there are any; while building
  (`fit_sensor`) or, with the display's size unknown then, on the device (`fit_resolution_()`). One PPA pass fits it into
  the canvas, turned as the UI is, straight into the display's back frame buffer (lvgl `cam_layer_draw_()`: not blocking,
  from half size down only every n-th row is read).
- `set_turned()` (usb_uvc: the same, action `usb_uvc.turn`): the picture on the screen follows LVGL's software rotation.
  A built-in camera always does (nobody can turn it); for one on a port or USB it is the user's option, off = the camera
  itself is turned. Streams and recordings are never turned.
- One stream, one set of frame buffers for everything, never a second set: raw to the display, encoded to the
  network. A frame goes to the display first, the capture task encodes the same
  buffer after that; it goes back to the driver once the display has released it.
- `pixel_format: YUV420` (12 bits per pixel, limited range BT.601) is the format to use: the only one the H.264
  hardware takes below chip v3.0 (`esp_h264_types.h`), and one the PPA takes on every revision. A sensor
  without RAW output is captured in its own format (`get_pixel_format()` is what is captured): below v3.0 nothing
  converts it, and esp_video accepts the request but the stream then does not start. The
  JPEG encoder takes no YUV420 below v3.0: one PPA pass into an RGB565 buffer that exists while a JPEG is wanted.
- Frame buffers hold whole 16 row blocks: the H.264 encoder takes heights like 1080 (the stream's SPS cuts them back).
  Three of them (one filled, one queued, one with the readers); with little PSRAM two, and the capture task waits for
  the display to give its frame back before it takes the next one (the driver repeats into its last buffer without a
  queued one: `esp_video_device_common_on_get_new_trans`).
- A sensor's driver and its ISP tuning are a library package of their own (`PACKAGE_LIBS`, `lib_cam_<sensor>`); the
  tuning is generated from esp_cam_sensor's `cfg/*.json` as a source of the sensor (`_split_tuning`) and handed over in
  `set_sensor()`, so only the installed sensor's is loaded. `SENSORS_TUNED` lists the sensors that have one.
- The camera runs on demand: streams start when a client, the video output or a recording asks, and stop (buffers
  freed) when the last one goes.

Video rules (all video components):
- Never touch LVGL while LVGL is paused or the video output writes the frame buffers directly.
- The device never rescales or resizes at runtime beyond what the hardware (PPA, JPEG decoder) does in one pass;
  frames are not dropped to keep up - fix the pipeline instead.
- Frame and stream buffers live in PSRAM, are allocated when playback / capture starts and freed when it stops.
- Decoding and encoding run on the hardware engines asynchronously; the main loop only starts jobs and takes
  completions.
