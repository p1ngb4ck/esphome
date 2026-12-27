# usb_uart: guide for AI agents

USB serial adapters as `uart` buses. Reworked from upstream: one client for every adapter, chip drivers by type.
Read `esphome/components/usb_host/AGENTS.md` first.

- `__init__.py`: the type table (`uart_types`: name, default VID / PID, driver, channel count, maximum baud). A new
  chip is a new row plus, if its protocol differs, a driver component; the option `drivers:` (default all) picks the
  driver components.
- `usb_uart.*`: `USBUartClient`, `USBUartChannel` (a `UARTComponent`); adapters without an entry get their type
  from VID / PID, else CDC ACM.
- Drivers are components calling `register_driver`: `usb_uart_ch34x`, `usb_uart_ch934x` (CH9344 / CH348: channels
  multiplexed over shared endpoints, a shared TX queue, paced channel init, DTR / RTS), `usb_uart_cp210x`,
  `usb_uart_ft23xx`, `usb_uart_pl2303`; CDC ACM in `usb_uart.cpp`.

Rules:
- The RX buffer of a channel is allocated when the device connects and freed after it is drained on disconnect;
  receive chunk sizes follow the endpoint's packet size.
- Line settings (baud, data bits, parity, stop bits) can change at runtime (`uart` runtime line settings,
  esphome-uart-tcp) and are applied with the chip's own requests.
- DTR / RTS at connect: what `set_dtr()` / `set_rts()` set (`dtr_on_connect_`, `rts_on_connect_`), else off for CH934x (its
  setup asserts neither line) and on for every other type. `get_dtr()` / `get_rts()` say so from the start; new line settings keep what `set_modem_control()` set.
- A line without a pin (`has_dtr()` / `has_rts()`; CH9344: DTR of ports 1 to 3, CH348Q: both of ports 4 to 7) stays off:
  `set_modem_control()` that asserts it answers false, the other line is set all the same. Switching it off is fine.
- CH934x setup: `R_C2`, `R_C3` (CH9344 only) and `R_C4 = 0x08` of every used port come first and only at connect, since
  `R_C4` is the whole modem register; DTR, RTS and flow control are written after it. The chip id (vendor read 0x96)
  tells L from Q; without its four bytes no channel is set up. CH9344Q takes the baud rate itself, CH9344L a divisor.
- Flow control of CH934x: RTS/CTS in hardware on every port of CH9344 and CH348L, on ports 0 to 3 of CH348Q; no
  XON/XOFF. What the chip cannot do becomes NONE with a warning, so `get_flow_control()` tells the truth. Turning it on
  switches RTS on, as a 16C550 needs it; from then on the chip works the line. RTS switched off by
  `set_modem_control()` meanwhile holds the other side back. Turning it off takes back an RTS that it had switched on,
  unless `set_modem_control()` was called since. With it on any port of a CH9344 at connect, every port sends the mode
  register after its setup, since each port's setup clears it.
- Flow control of CH34x: RTS/CTS only. CH340 / CH341 (`CH341_PIDS`) have a register for it, all others bit 7 beside DTR and
  RTS in the modem request (WCH's Linux driver github.com/WCHSoftGroup/ch343ser_linux, GPL-2.0+, no code taken).
- `status.data` / `status.data_len` of a control reply hold the reply alone: `usb_host` has taken the setup packet off.
- Register facts of CH934x: WCH's Linux driver github.com/WCHSoftGroup/ch9344ser_linux (V2.3, GPL-2.0+, no code taken),
  pins from the datasheets CH348 1C and CH9344 V1C / V1E.
- Transfer callbacks run on the USB task and only move bytes into the ring buffer; consumers read on the main loop.
