# usb_bluetooth: guide for AI agents

Bluetooth dongles as HCI controllers. The Bluetooth host side lives in esphome-bluetooth (`esp32_ble`, `bt_classic`,
...); this component is the transport.

- `usb_bluetooth.*`: the USB HCI transport (commands by control transfer, events on interrupt IN, ACL on bulk, SCO
  on isochronous), the virtual HCI that ESP-IDF's Bluedroid talks to (`bluedroid: true`), start-up ordering with
  `esp32_ble` (Bluedroid starts only once the dongle is ready).
- `realtek.py` + firmware download: Realtek dongles get their firmware (and config) at start, validated and packed
  at build time.
- `bt_hci_split/hci_split.*` (its own component, shared by esp32_ble, bt_host and this driver): BLE and Classic split
  across two controllers (the chip's own BLE radio or a co-processor and the dongle for Classic).
- `c6_offload: true`: on an ESP32-P4 with an ESP32-C6, the C6 runs the host stack for the dongle. The tunnel to the
  C6 is bt_offload's (`bt_offload/tunnel.*`); the driver plugs in as its controller (`TunnelLink`: `attach` after the
  probe, `detach` in `on_disconnected` and in the destructor).

Rules:
- Package: with `c6_offload: true` (stop = the unplug path through `USBClient::teardown`; the tunnel holds the only
  pointer into the driver, under its lock), and with `bluedroid: true` only beside esp32_ble (hci_split, attached by
  esp32_ble without a linker wrap). `bluedroid: true` without esp32_ble stays in the core config: Bluedroid keeps the
  transport (`HCI_OPS`) until the device restarts.
- `c6_offload: true` + `bluedroid: true` (needs esp32_ble): the C6's firmware decides at run time. Offload firmware:
  the dongle goes to the C6 through the tunnel. Stock firmware: Bluedroid runs on the P4, LE on the C6, Classic on the
  dongle (hci_split); a2dp_source then registers as `bt_host::active_audio()`.
- HCI traffic runs on the USB task and Bluedroid's tasks; nothing from there touches ESPHome entities directly.
- The SCO interface does not fit every controller's channel budget; it is claimed only when a profile needs it.
- A dongle that starts in the wrong mode is switched by `usb_host`'s `mode_switch`, not here.
