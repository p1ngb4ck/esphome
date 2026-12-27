# audio_devices

- The interfaces between the register and its users (`OutputUser`, `InputUser`, `OutputDevice`, `InputDevice`) are in
  `audio/audio_device_users.h`: `resampler` and `usb_audio` build without the register; they include `audio_devices.h`
  only with `USE_AUDIO_DEVICES`.

## Microphone level meter
- One meter for every input device of the register (audio_port inputs, usb_audio captures, any later kind): the
  register meters the input at an index, no microphone package carries meter code.
- `audio_devices.meter_start` (`index`: the input's index in the register) / `audio_devices.meter_stop` (simple id),
  condition `audio_devices.meter_running`; trigger `on_mic_level` on the register (`range`, default 60 dB) with
  `peak` / `rms` in dBFS and `level` (0..range); C++: `meter_peak()` / `meter_rms()` (0..32767, the last window).
- Data path: the first `meter_start` of a microphone adds ONE data callback to it (kept for the microphone's life;
  a second start of the same microphone reuses it). The callback returns at once unless its microphone is the metered
  one (two atomic loads); while metered it sums channel 0 (the two most significant bytes of each sample, so 16 / 24 /
  32 bit) for a quarter second of the stream's rate, stores peak / RMS and wakes the register's loop with
  `enable_loop_soon_any_context()`. No allocation, no log, no lock on the microphone task.
- Main loop: `loop()` fires `on_mic_level` once per stored window while the meter runs; nothing runs while it is
  stopped.
- `forget_microphone()` (audio_port teardown, usb_audio capture gone, and the register's own input undo for an
  input with a microphone) stops the meter on that microphone and frees its entry for the next microphone; a second
  forget of the same microphone finds nothing. Entries: PSRAM (`MeterSource`, 24 bytes each, one per microphone ever metered at
  the same time); the pointer list is a PSRAM vector. `teardown()` stops the meter; the destructor frees the entries.
