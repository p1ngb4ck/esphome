# bt_offload: guide for AI agents

ESP32-P4 with an ESP32-C6 co-processor: Bluetooth HID input and a Bluetooth speaker run on the C6 (a custom C6
firmware); the P4 receives HID reports and sends audio over `esp32_hosted`'s HCI channel (`tunnel.*`:
byte 0 an H4 type, or 0x80 | message type), not over peer data (an RPC per message).

- `tunnel.*`: the tunnel to the C6 (queues, sender task, credit flow). It runs without a dongle (C6 radio alone). A
  USB dongle driver (usb_bluetooth with `c6_offload: true`, core or package) plugs in as `tunnel::Controller` with
  `attach` / `detach`; every call into it runs under the tunnel's lock, so after `detach` nothing points at the driver.
- `bt_offload.*`: `BTOffload` (a `hid::HIDInput`), the peer data handlers, connection state (`std::atomic`).
- `speaker/`: `BTOffloadSpeaker`, the one Bluetooth speaker. The C6 runs either the offload firmware or stock
  firmware, never both: with offload the speaker sends to the C6; with stock the Bluetooth stacks run on the P4 and
  the speaker plays into the stack registered as `bt_host::active_audio()` (a2dp_source, Classic over the dongle).
  No YAML link: each stack registers itself when it runs (BTOffload on offload firmware, a2dp_source when Classic is
  up), undone at its package's stop. Its audio port follows `bt_host::audio_callbacks()`.
- `BTOffload` is a `bt_host::Host` and a `bt_host::AudioHost`: the bt_host actions (`bt_host.audio_*`, pairing,
  records) reach it through `active_host()` / `active_audio()`.
- One `OffloadSlot` (a `hid::HIDInput`, PSRAM) per connected device (`max_hid_devices`); the parent forwards each
  slot's keys / pointer / controls with the slot as key source, like bt_host's HID slots. Records, scan state, audio
  state (streaming, paging) come from the C6.
- Messages arrive on esp32_hosted's rx task (tunnel::set_receiver); they are queued and handed to `hid` on the
  main loop. Audio credits do not wait for the main loop: the speaker's pump (one pumper at a time, atomics) sends PCM
  from the rx task and from play(); its loop() only reports the played frames and finishes a stop.

Bluetooth threading (all Bluetooth components):
- Bluedroid callbacks (GAP, HID host, GATT, A2DP) run on Bluedroid's tasks. They copy what they need, set atomics or
  queue events, and return; entities, triggers, storages and LVGL are touched on the main loop only.
- Long-lived buffers (records, reports, audio) live in PSRAM; nothing grows per event.
