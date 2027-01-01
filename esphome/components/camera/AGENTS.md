# camera: guide for AI agents

- Two cameras at the same time: one CSI (`Camera()`, first place, `instance()`) and one USB (`Camera(true)`, second
  place). With one of them `instance()` is that one. A second camera of the same kind is refused.
- Every user of a camera has its own choice, the package option `camera_source` CSI / USB (rtsp_server, api, messenger);
  the Camera app has its own in the app. Take the chosen one with
  `Camera::pick(usb)`; with only one camera installed that one is used.
- Stop a stream and ask for a key frame on the camera it was started on, checked with `Camera::present()`: the choice can
  change and the camera's package can be gone.
- Call `Camera::listen(this)` at setup and again when a stream or a picture is asked for: a camera installed later has no
  listener yet; adding one twice is ignored.
- Home Assistant's protocol has one camera per device, so `api` sends the chosen one under the key of `instance()`.
- The ESP32-P4 has one H.264 encoder: `H264Encoder::start` is refused while the other camera encodes.
