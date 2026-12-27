# spi_ethernet: guide for AI agents

SPI Ethernet chips (W5500, DM9051, ENC28J60, CH390, KSZ8851SNL) as an extra esp_netif interface beside the
`ethernet` component's interface, Wi-Fi and `usb_ethernet`. Read `esphome/components/usb_ethernet/AGENTS.md`, the
`network` component's interface kinds (`AddOnInterface`, `NetworkInterface`, `network: priority`) and the bus rule of
`esphome/components/sd_storage/AGENTS.md` ("One rule for every SPI consumer") first.

- Why its own component: `ethernet` exists once per build and picks the built-in EMAC or an SPI chip at compile time
  (`USE_ETHERNET_SPI`). A board can have both, on different SPI hosts or beside an SD card.
- `__init__.py`: one entry. The chip list, the IDF driver components per IDF version and the polling check come from
  `ethernet/__init__.py` (imported, not copied). `spi_id`, `cs_pin`, `interrupt_pin`, `reset_pin`,
  `polling_interval` and `clock_speed` (MHz) are set through setters, every one emitted in every build, so the package
  manager can set them at a package start; they are read at `setup()`.
- `spi_ethernet.*` (`SPIEthernet`): `setup()` claims the bus shared (`SPIComponent::bus_claim`), needs
  `device_usable()` (hardware host, set up, MISO), creates its own netif (`SPI_ETH` / `spi_eth`), installs the IDF
  esp_eth driver of the chip on the bus's host with its own chip select, attaches the IDF netif glue and starts the
  driver. The MAC address is the locally administered form of the ESP chip's Ethernet MAC (`esp_derive_local_mac`
  of `ESP_MAC_ETH`), so it differs from the built-in Ethernet's and from `usb_ethernet`'s fallback address.
- Link and address state come from `ETH_EVENT` / `IP_EVENT` only, filtered by the own driver handle / netif. The
  handlers run on the event task: they store the state and defer `apply_link_()` to the main loop. No `loop()`.
- The interface takes part in `network: priority` as `spi_ethernet` (`network::addon_spi_ethernet`,
  `NETWORK_INTERFACE_SPI_ETHERNET`).
- `release_()` (from `teardown()` and from the registration undo) ends everything in reverse order and can run after
  a half finished `setup()`: addon pointer, event handlers, deferred calls, driver stop, netif stop, glue, driver
  uninstall, MAC / PHY (the MAC removes its SPI device), netif, bus claim. A later `setup()` starts again.
- `automation.h`: conditions `spi_ethernet.is_connected` and `spi_ethernet.link_up`, action `spi_ethernet.read` with
  `on_read` handing `connected`, `link`, `ip`, `speed` (Mbit/s), `full_duplex`, `bus` (host number), `cs_pin` and
  `state` (`SPIEthernet::state_text()`). A package document or settings page uses these, never a YAML lambda.
- No lambda expressions in the C++ except the scheduler calls, which capture the object and call one named member
  (`apply_link_()`, `log_address_()`); the `AddOnInterface` entries and the undo are named static members.
- The W5500 uses the IDF's stock SPI access: the custom SPI driver of `ethernet` (`w5500_custom_spi.cpp`) keeps one
  static context for the one chip of that component.
