# sd_storage: guide for AI agents

An SD card as a `FilesystemStorage` + `MountableStorage` of the storage interface (read
`esphome/components/storage/AGENTS.md` first).

- `sd_storage_base.*`: everything common - mount / unmount through ESP-IDF's FatFs VFS, card detect, the triggers,
  file handles, the optional `file_system` choice (exFAT builds only, `USE_STORAGE_FILE_SYSTEM_SELECT`).
- `file_system` (`auto` / `fat32` / `exfat`) and `format_on_mismatch` are package options too (set at install, or as
  lines of a `[package sd_storage]` settings section). No YAML names them: `file_system` has the schema default
  `auto`, so the option exists in every build; `fat32` / `exfat` are accepted only in a build with exFAT. `auto` mounts a card with a filesystem as it is (FAT or exFAT,
  any size) and never reformats it; where `auto` formats (the format action, a card without a filesystem with
  `format_on_mismatch: true`) a card above 32 GB gets exFAT, a smaller one FAT. `fat32` / `exfat` override that:
  the card gets exactly that family; a card with the other one is reformatted only with `format_on_mismatch: true`,
  else it is not mounted.
- `sd_storage.*` (`SdMmc`): the SD-MMC host (S3, S31, P4). Reports `IO_TASK_SAFE | DMA_STREAM`: the storage worker
  may run its I/O on its task, and DMA-capable buffers stream straight to the card.
- `sd_storage_spi.*` (`SdSpi`): SD over SPI. The card always has its SPI bus alone:
  until a card is in SPI mode it may answer other devices' transfers (ESP-IDF "Sharing the SPI Bus Among
  SD Cards and Other SPI Devices"). The static card (`type: sd_spi`) is checked at validation (no other entry may
  name its `spi_id`; the key `assume_exclusive_bus` is still accepted, without effect) and claims the bus exclusive
  in `spi_setup()`; a refused claim marks it failed. The runtime card claims in `apply_settings_()`. Both report
  `IO_TASK_SAFE`; `mount()` answers NOT_READY for a card that does not hold a usable bus.
- One rule for every consumer of an SPI bus, not only for the card (`spi` component):
  `SPIComponent::bus_claim(user, reason, exclusive)` / `bus_release` / `bus_refusal`. Every device
  registers there (`register_device` for every `SPIDevice`, the esp_flash flash of binary_storage, the runtime card,
  SPI Ethernet on an `spi_id` bus), exclusive or shared. Refused both ways: a device onto a bus held alone, and
  "alone" onto a bus somebody uses. A storage on a shared bus is not task safe (binary_storage). An SPI device that
  can stop (a package) calls `spi_teardown()` at its stop, else its claim stays.
- `power_ldo` (`SdMmc`, `USE_SD_STORAGE_POWER_LDO`): the esp_ldo channel that powers the card. When it is off at
  `setup()`, the first mount waits for its turn-on callback and `can_proceed()` holds the components after it; the
  core keeps running the scheduler meanwhile, so `esp_ldo.turn_off` / `delay` / `esp_ldo.turn_on` in an on_boot
  before priority 800 power-cycles the card without blocking. A failed first mount power-cycles the card once
  (`power_cycle_retry_()`: LDO off, `POWER_CYCLE_OFF_MS` by a scheduler timeout, on, mount again), held the same way.
- An LDO the driver owns (`power_ldo_channel`, from the board file) without a power pin (2026-12-20): with
  `power_cycle: at_boot` the first mount takes the same way as the reset after a failed mount (`power_reset_()`: card
  lines low, LDO off, `off_time`, LDO on, mount). Before, the LDO was switched on and the first command went out in the
  same moment, without an off phase: on a Guition JC1060P470 three mounts of 3 s each ended in a timeout at
  `send_op_cond` and held the display's start, the mount after the reset worked at once. With a power pin the pin's own
  cycle does it, the LDO stays on.
- No power, no attempt: while the card's LDO is not on
  (not acquired, switched off) nothing is sent to the card on any way (start, card detect, action): `mount()` answers
  NOT_READY, and the power pin is not switched on at the start either.
- `power_pin` (`SdMmc`, `USE_SD_STORAGE_POWER_PIN`): the GPIO of a switch in the card's supply. At `setup()` the card
  goes off for `POWER_CYCLE_OFF_MS`, on, and mounts; a failed first mount cycles it once more, as `power_ldo` does.
  `can_proceed()` holds the components after it.
- Order of the two (a board with the LDO and a transistor on the power pin behind it): the pin is switched off first
  at `setup()`, before the LDO is acquired, and is off whenever the LDO is off: reset after a failed mount = pin off,
  LDO off, off time, LDO on, pin on; stop = pin off, then the LDO released. With the LDO off and the pin on the card
  is fed through the transistor's base from the GPIO and hangs. The card is never driven by the pin alone: with a
  board LDO component (`power_ldo:`) the driver follows it through `esp_ldo`'s turn-off / turn-on callbacks (pin off
  before the LDO goes off, pin on when it is back).
- Card lines while the card is off (`SdMmc::card_lines_low_()`, 2026-11-29): at every power-off of the card (start,
  reset after a failed mount, stop, hold, a board LDO going off) CLK, CMD and D0-D3 are plain GPIO outputs at low
  until the next `mount()` hands them back (`card_lines_free_()`, before the slot is set up). Reason, read from the
  schematic and the logs, not measured on a device: without it the off phase does not take the card's supply down - a
  switch in the supply leaves the card's own capacitor charged (Waveshare
  ESP32-P4-Module-DEV-KIT: Q1 behind LDO 4, 10 uF on SD1_VDD, the six 51 kOhm line pull-ups go to SD1_VDD and are,
  beside the card's own current, its discharge path), and pads left with pull-ups or D3 driven high feed the card
  through its line inputs. A card that came up in a wrong state (first start after a flash: every mount stopped at
  `sdmmc_init_sd_ssr` with a data read timeout, the power cycle did not help, the mount after the next restart worked)
  was never reset. The pads of the card's lines are supplied from LDO 4 on that board: while the LDO is off (the reset
  after a failed mount) the outputs drive nothing, the lines then sit at the unpowered pads; the start (LDO on during
  the off time) is the path where the low level is driven for the whole off time. Not while the card is mounted; a
  call that comes while `mount()` runs (`mount_running_`, set and cleared by `mount()` itself on whichever thread it
  runs) is kept and done when that mount ends without a mounted card. `mount()` resets D3 before the slot is set up
  and after each failed attempt (`gpio_reset_pin`): the IDF's slot set-up reserves D3 as an output and its slot
  removal keeps the reservation, the next set-up then logged `conflict found for GPIO[<D3>]`. `teardown()` cancels a
  pending `sd_power` / `sd_settle` timeout before the LDO object goes.
- The SDMMC controller is shared (P4: the card on slot 0, an esp_hosted coprocessor over SDIO on slot 1): one
  mutex, one event queue, one interrupt mask register (`intmask`) for both slots. The build compiles a patched copy
  of the IDF's `esp_driver_sdmmc` (`esp32.add_sdmmc_auto_stop_fix()`, called from `to_code()`; IDF >= 6.1, the
  component with `src/sd_trans_sdmmc.c`): (1) a data transfer with auto stop enables the ACD interrupt and waits for
  it before the mutex is given back, so a slot 1 transaction never starts while the card's stop command still runs;
  (2) 2026-11-29: every run-time change of `intmask` is made under the controller's spinlock - the stock driver
  changed the SDIO bits without a lock in `sd_host_slot_sdmmc_io_int_wait()` (the coprocessor's read task sits in
  it all the time) and in the ISR, a plain read-modify-write each; with (1) writing the ACD bit of the same register
  on the other core, an enable could be lost: the SDIO bit (the coprocessor's interrupt masked) or the ACD bit (the
  card's transfer then waits for an event that is never queued and ends in a timeout). Both patch sets are strict:
  an anchor that does not fit exactly once fails the build's validation.
- Runtime SD-SPI (`type: sd_spi_runtime`, `USE_SD_STORAGE_SPI_RUNTIME`): bus, CS and clock are package options like
  every package's settings (set at install, lines of a `[package sd_storage]` settings section, the package
  manager's option actions): `spi_id` (a reference to an SPI bus), `cs_pin` (a pin, unset by default) and `mhz`
  (0.4 to 40, default 10). The package manager keeps them and calls `set_spi_parent()` / `set_cs_pin_number()` /
  `set_mhz()` at every start of the package; a change on a running package arrives through the same setters
  (`PACKAGE_LIVE_OPTIONS` in `__init__.py`, only for this type) and is applied once per loop pass
  (`settings_changed_()` -> `apply_settings_()`). While the card is in use it is not applied: the values the mount
  uses (`spi_interface_`, `data_rate_`, `cs_active_`) stay as they are and the state reads "Card in use: applied at
  the next start". A chip select another user holds is refused by the package manager at the save
  (`option_store_`: the check `pin_claim` makes at a start) or shown as the state "CS pin in use" (`cs_allowed`). Until 2026-12-04 the values lived in an own NVS slot set
  `sd_cards` written by a `spi_save` action; an installer could not give them before the install. No card choice:
  a device has one SD card. The card claims its bus as soon as it is defined (bus and chip select set), before the
  bus and the chip select are checked, and keeps the claim while it is defined: `bus_claim(this, ..., true)`; a
  refusal is the state "Bus in use by another device" and the bus is not touched. No SPIDevice delegate
  (`spi_setup()` is not called): the sdspi driver adds its own device and drives CS. SPI mode 0 is fixed by the
  driver. Offered buses: `SdSpi::bus_usable_for_card(bus, card)` = `SPIComponent::device_usable()` (set up,
  hardware, MISO, not failed) and no other device on it (`bus_refusal`). Mount through `start_mount_()` on the
  worker; `cs_active_` is -1 while no applied setting holds, `mount()` then answers NOT_READY.
- ONE SD card per device, never two at once. A board has either kind of slot, not both: some have SD-MMC and need no
  further slot over SPI, some have SD over SPI on board, and on a board without a slot the user may attach an adapter to
  SPI. Never assume several card slots in use at the same time. Once installed the card behaves the same whatever the
  way; the difference is only in the install. The two
  entries of the build (`type: sd_mmc` and `type: sd_spi_runtime` with `alternative_to: <sd_mmc id>`) are the two
  ways to reach that one card, on one mount path; exactly one is used, and which one follows only from what the
  install gave: SD-MMC pins set = the card sits in an SD-MMC slot (`SdMmc::slot_present()`: CLK, CMD and D0 set,
  not failed), else it is reached over SPI with the given bus and chip select. Nothing depends on how the package
  was installed (corepackage from the board file, or a package the user picked): the installer gives the SD-MMC
  pins (board key `sd_clk_pin` ...) or the SPI values `spi_id` / `cs_pin` / `mhz` (board key `sd_cs_pin`,
  `sd_spi_mhz`, on the board's SPI bus; or the user's values for an adapter), never both. `held_` marks the unused
  entry (`hold_card()`: unmount + unregister, or register + `begin_mount_()`). The alternative keeps its path under
  `alternative_mount_path` so storage's mount path check sees the path once.
- `automation.h`: mount / unmount / list_files actions, `is_mounted` condition; the `spi_read` action and
  the `spi_bus_usable` condition of the runtime card. No UI here: a settings page is LVGL YAML in a UI package that
  uses these and saves through `package_manager.options_save`.

Rules:
- Mount, unmount and card-detect handling run on the main loop; data I/O may come from the worker task.
- A removed card unregisters its storage; consumers learn it from the registry callbacks, never by polling.
- FAT volume slots are counted from the configured mount paths at build time; a new mount path must be registered
  in `to_code()`.
