# usb_uvc: guide for AI agents

USB video class cameras as `camera` entities. Read `esphome/components/usb_host/AGENTS.md` (isochronous streams,
channel budget) first.

- `usb_uvc.*`: `UVCClient` (any number of cameras) and `UvcCamera`. Probe / commit of format, resolution and frame
  interval, the alternate setting with the smallest bandwidth that fits, isochronous IN streams (`num_urbs` in
  flight), payload headers parsed into frames.
- `uvc_types.h`: UVC descriptors and controls.
- Frames: MJPEG frames go to the camera's encoder (`jpeg` passes them through, `h264` re-encodes on the ESP32-P4)
  and, with `lvgl_id`, to the display's video output (esphome-esp-video), where the hardware JPEG decoder writes
  them into the scanout.

Rules:
- Stream packets arrive on the USB task; frames are assembled into PSRAM buffers and handed on without copies on the
  main loop.
- Streams start on request and return to `StreamState::IDLE` when stopped; keep stream buffers tied to the stream's
  lifetime.
- `UvcCamera` takes the second place in `camera::Camera` (`Camera(true)`), beside a CSI camera; it never changes or
  limits the CSI camera. Official ESPHome allows one camera because it has no USB camera.
- One camera delivers one format at a time: its H.264 stream pauses while a JPEG picture or stream of the same camera is
  asked for; the size shown before comes back after (`jpeg_pick_`, `raw_pick_`).
- `show_on_canvas(camera, on, canvas)`: without a canvas the display's full screen canvas, with one that embedded canvas
  (`video_output_canvas`; the Camera page, the Messenger's preview): MJPEG scaled through the scanout layer, YUY2 / UYVY
  as the camera's own buffer (`VideoOutput::show_raw_on`, held until drawn); the full screen canvas takes MJPEG only.
- Isochronous bandwidth is the scarce resource: request the camera's real need, never the largest alternate setting.
