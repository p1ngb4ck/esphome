# package_manager: guide for AI agents

## Prebuilt libraries in packages

`tools/build_libs.py` links the members of a prebuilt archive that only packages use into a library package. The archive
is the one the build itself links (`linked_archives()` reads build.ninja): components keep variants for chip revisions and
ESP-IDF versions beside each other (`esp32p4`, `esp32p4_less_v3`, `v6.0+`), and only the component's own CMake file knows
the right one. Never pick one by its folder name.

## Start order of packages and the end of the boot

Packages load in dependency order, correct without being slow; the boot screen ends only after the last one, and the
language is loaded right before that.

- `load()` starts a package only when every package it depends on is up: started AND through its start-up
  (`Package::ready` cleared: every component of it ran its setup and reports `can_proceed()`). A package whose
  dependency is still starting is held (`start_wait_`); the moment that dependency reports ready (`loop()`,
  `became_ready`) `load()` runs again. Packages without a dependency between them are not held for each other, so
  nothing is slower than before; only the order is right. Corepackages are up before `load()` starts anything.
- The boot is settled (`boot_settled()`) when every package that is to start has started, none is held and none is
  still in its start-up. Only then the UI's boot release runs: UI generated, Home arranged, language file loaded,
  boot screen ends.
- The driver of a package disk's storage (internal only when exactly this storage holds the package disk,
  with the dependencies of that storage; everything else goes where the user installs it):
  - install: `disk_driver_` (`mount_provider_` = which package gave this mount, `disk_needs_` = its hard dependencies) sends it
    to the internal store;
  - installed packages are never moved to another store: the place is right from the install on, by the
    user's choice of the package disk;
  - boot: while the default disk is awaited only its driver and what that needs start, right after the corepackages;
  - the disk is opened at the registration of its storage, at `load()` and when a mount came (`disks_mounted_`).
- Never start packages "all at once" and never declare the boot settled while packages are still starting.

- `on_installed_change` fires once per install, uninstall or restore, after its last package is up: `changed_()` holds
  it while a queue, an install, a restore or a package load runs, or a package waits for a dependency's start-up.

## An install run: load all, install, write once, start

First load all packages of the list into the PSRAM disk over one connection, then install them like the
corepackages; only the source differs.

- `ahead_start_` plans what goes on the existing `/ramdisk`: the rest of the queue and, in a restore, the rest of the
  list, at most half the free PSRAM, else in portions (`ahead_`). The names in `loaded_` are installed from there by
  `install_` with a path, the way of the corepackages.
- The packages of that plan come in ONE request (the selection exists only at install time, nothing about
  it is ever made at the build): `pack_start_` asks GitHub's Git protocol (version 2, `POST
  https://github.com/<owner>/<repo>.git/git-upload-pack`, one `want <blob id>` per package, no login), GitHub packs exactly
  these files. The address comes from the repository's raw.githubusercontent.com URL, the blob id from the index field
  `Git-Blob` (a fact of each file, written by the device builder's package_publish.py). The "pkg_http" task reads and
  unpacks the answer (`pack_parse_`: pkt-lines, sideband 1, pack header, one zlib stream per file) into one buffer of the
  biggest package; a package is known by its SHA256 from the index, then written as one job of the storage worker.
- The way for everything else (another host, an index without `Git-Blob`, a failed or incomplete answer): `ahead_next_`
  loads what is still in `ahead_` one by one (`download_`, connection kept with `HttpContainer::reopen`); what that misses
  too is downloaded alone by its install.
- Progress (downloading and installing are shown apart): while `is_downloading()` (loading phase or a single
  download), `restore_read` reports `loading` = true and `restore_fetched()` as `done`, else the installed count. The line
  `<name>: downloading, N KB (3 of 185)` comes once per package in every way, the install line ends the same way
  (`restore_count_text_`, only in a restore). The flashers take these numbers: the USB console drops lines when the host
  reads too slowly, a counted line would leave their bars behind.
- The start after a restore is a step of its own in the same dialog, shown to the user:
  `restore_finish_` sets `starting_` with the number of packages still to start (`start_left_`), `restore_read` then
  reports `starting` = true, `start_done()` of `start_total()` and the package being loaded. It ends only in `changed_()`:
  nothing runs or waits any more and the UI has seen the installed change. `installed_change_seen()` (the UI arranges Home
  in the same script) defers one `changed_()`, so the dialog closes right after Home stands; a switch to safe mode ends it
  at once. Nothing is started later than before by it. Its end is logged once as `Package start finished` (right after
  `Package restore finished` when nothing is left to start); the flashers wait for that line before their last step.
- A package's `module_loop` goes on past a failed component (`is_failed()`), as the core's setup does; before, one that
  never came up held its dependents, Home and this dialog for good.
- The unpack task reads, unpacks and checks (`unpack_work_`); only what needs the manager's state goes to the main loop
  (control file, needs / ids, region, hand-over). Partition: one PSRAM block, erase and write as whole jobs of the storage
  worker. Package disk file and packages installed as files: `write_chunk_direct`. The storage worker is only used, never
  changed.
- `index_changed_` marks a store's index; while a queue, a restore or a corepackage install runs it is written once by
  `index_flush_`: before the new packages start, at the end, with a new portion, when the store has no room. A failed
  write stays marked.
- The saved list (`pm_restore`) keeps the names of packages whose index is not written yet (`restore_held_`), so a power
  cut installs them again instead of losing them. Regions the index in flash still names are not reused
  (`StoreIndex::kept`).
- New packages carry `start_queued` and start together after the index is written; providers of the package disk, the
  download folder and the install folder come first (`restore_first_`).
- The index is stored packed (`PSK6`); the older full form is read.
- Nothing waits for a time. A queue that needs a package disk or the install folder (`queue_disk_wait_`) goes on by the
  event that decides it (`queue_disk_resume_`): storage registered, removable scan done, a mount came or went (the
  registry's roots level), a package started, came up or failed. `install_dir_starting_` is true only while one of these is
  under way, so a missing drive ends with the install's own error.

## First install and firmware update

The first packages after the coreinstall are no firmware update: only a progress bar on the device; the
update dialogs stay for real updates.

- `first_install_` by the origin of the list: 1 = `[packages] list=` came during the coreinstall and nothing of another
  firmware was found (`restore_set_`), 2 = its install was started (`restore()`), 0 = everything else. Packages of
  another firmware in the internal index (`clean_other_firmware` -> `restore_note`) make it an update (0).
- Saved as the head of the list in `pm_restore` / `list`: `*1,` / `*2,` (an update: `*,`). 2 goes on by itself after a
  restart once the network is up, 1 never starts by itself.
- The end of a run (`first_install_end_`) counts the names of that run that are not installed (`restore_failed()`): some
  failed = back to 1, all installed and nothing left = 0. The flasher may send two runs (package disk driver first).
- UI: condition `package_manager.first_install`, actions `package_manager.restore_read` / `restore_seen`.
- `App.set_packages_busy()` follows `changed_()`: every end of an install, a failed or cancelled one too, has to reach
  `changed_()`, else Home Assistant is kept out.

### First start of a new firmware from its note
A firmware that finds the NVS blob `first_start` in `pm_restore` installs its own corepackages, without the coreinstaller.

- Who writes it: the old firmware during an update, or the web flasher. `FirstStartNote` + the corepackage names. The
  last sectors of `packages` hold the dependency tree, then the bundle (the coreinstaller's format, read by
  `core_bundle`), each padded to whole sectors with 0xFF; `sha256` covers both with the padding. The writer also stores the
  list of the normal packages (`pm_restore` / `list`, head `*,`): the old index is not read any more, so nothing else names
  them.
- `first_start_load_` (in `setup()`): firmware id, attempts and SHA-256 are right -> the store starts with an empty index
  (`PackageStore::start_empty`: the sequence goes on, so the new index wins over the old one) and never uses the tail
  (`keep_tail`). Anything else drops the note, and the panel waits for the coreinstaller as before.
- Then the coreinstaller's own steps, called directly: `core_select`, `tree_store`, `core_bundle`, `core_install`. Their
  completions drive it (`first_start_next_`), no command call: a call answers "timeout" after 30 s.
- `first_tries` counts the starts; after 3 without success the note is dropped. Success drops it too.

### The firmware's own update
`PackageUpdate` (`update/`) finds a build in the repositories' `updates.json`, `UpdateChain` writes it: CHECK (own task) ->
SAFE_MODE -> LOAD (own task, all into PSRAM) -> WRITE -> RESTART. The coprocessor has its own update; nothing of it is
read here.

- When it checks: "at start" once when the network is up, daily / weekly when the last check is that old, both also right
  after a settings change. A due check without network waits for the active-interface event (`due_`). The poller's first
  call comes within 5 s of its start, so `update()` compares with `due_at_`; every end of a check arms it again
  (`schedule_next_`), a failed one too. Without a set clock the age is unknown: then it checks at each start.
- The own build's `published` counts over all repositories, 0 is ignored (then the build time counts); the offer is
  compared with it after the last list. A check that ends while the update runs is dropped.
- Automatic: every check that ends with an offer starts the update, a refused one is tried again at the next check. The
  "available" trigger comes only for a new offer.
- While the chain runs `update_refuses_()` refuses install, uninstall, feature changes, restore, repository refresh,
  `core_select`, `tree_store` and formatting the partition; `busy_()` is asked at the start and again before the write.
- `tier_started()` (from `package_manager::go_normal()`) tells the chain that a tier came up: safe mode left while it
  waits, or before the write, ends it as failed. It goes back to normal mode only when it made the switch (`switched_`).
- A failure before the first byte is written takes the note and the restore list back (`restore_update_undo_`, with
  `first_install_` and `restore_auto_`). After it the blocks stay in PSRAM and the reboot stays locked for the next try.

### The update file
One file with the firmware and the corepackages of one board and display, the second source of `UpdateChain` (`Source::FILE`, `Source::STREAM`).

- Layout (`update_file.h`, little endian): firmware image, `UpdateFileHead`, corepackage names, setup, partition table (0xC00 bytes),
  tail, `UpdateFileFooter`. The tail is the one of the first-start note (tree, bundle, each padded to whole sectors). The footer holds
  the offset of the head, so the head is read without the image. A panel with this firmware ignores setup and table: its settings
  and its partition table stay.
- `FILE`: a path on a storage, read through the storage worker. `STREAM`: the `ota` component received the whole file and hands
  over its PSRAM block (`ota::UpdateFileHandler`).
- Refused before anything is written: no update file, another format, chip revision, partition table, too big, a corepackage of
  this board missing, corepackages that are not the ones the tree gives for this board. An image without the block is refused too.
- Actions: `package_manager.update_file_read` reads the head only (`firmware_id`, `revision`, `size_kb`, `packages`, `problem`, empty
  = it fits), `package_manager.update_start` with `file:` starts it. `update_read` gives `target`, the build being installed.

### The same file on a device with official ESPHome
ESPHome writes the whole file into its free OTA slot and starts it there: it checks the image only, not what follows it.

- `UpdateChain::move_start()` in `setup()`, before the store opens: started from an OTA slot and no partition `packages` = a foreign
  table. A task of its own reads the slot into one PSRAM block and checks everything (file, revision, image, corepackages, setup,
  table; `esp_partition_table_verify` refuses a table larger than the flash the bootloader knows, as the bootloader itself would).
- Anything wrong, or no block behind the image: back to the slot that ran before, restart. Nothing was written then.
- Else: image to the app partition of the new table (not when it runs there already), NVS area and the store's two index sectors
  erased, tail to the end of `packages`, coredump area erased, the image verified, the table last. Then the partitions are read again, NVS
  gets the setup (`first_setup`) and the first-start note, restart. The bootloader stays ESPHome's; without otadata it starts the
  factory app. Three tries from PSRAM.
- The setup is what the web flasher sends over USB, in its order: one line per command, `<command>\t<json>`, or `improv\t<hex frame>`
  for what only improv can set. The line `-` stands where the corepackages are installed.
- `setup_next_()` runs it, one command at a time (`setup_answer_`): before `-` in the step `SETUP` of the first start, after it when the
  boot is settled and nothing runs (`setup_ready_`); repository and restore wait for the network, a package disk for its storage. It
  goes on by the events that are there anyway (`changed_`, active interface, a storage registered or mounted). `package_restore` and
  `package_disk_create` answer before their work is done: their line stays until `setup_result_` sees the packages installed / the disk
  open; what failed is tried again at the next event of its kind (`setup_wait_`), never at every `changed_`. What is left is stored
  whenever it waits, so a restart goes on from there; such a rest has no `-` and never runs before the corepackages. The language is
  the first line after `-`: its file is on the RAM disk. At the end the listed packages install by themselves.
- Option values and feature choices for packages that are not installed yet are kept over a restart (`parked`, written at
  `core_resume`, without those of installed packages).

### A coprocessor firmware beside the corepackages
Chosen in the flasher, it lies in the bundle (`c6.json` and its images) on both ways, USB and update file, so on `/ramdisk`.

- Part of the coreinstall: all corepackages are installed and loaded, `esp32_hosted` has its connection, then `Esp32HostedUpdate` sets up,
  right before Wi-Fi. Is `/ramdisk/c6.json` there, it runs the coprocessor's own update at once and holds the setup until that has
  ended (`can_proceed()`): nothing to stop, no safe mode, no restart. No file: nothing waits. Without the RAM disk (every other start) it
  sets up after Wi-Fi as before (`get_setup_priority()`; the components are sorted again once the corepackages are loaded).
- Failed or already installed: the setup goes on with the firmware the coprocessor has; the page shows why.
- The bundle's other files stay until the corepackages are up: `core_resume()` gives them back when no setup follows (`bundle_last_`).

### What a restore keeps
- A name leaves the saved list only when every enabled repository gave its index (`index_complete_`): a failed download
  is no proof that the package is gone.
- A pin stored for a package wins over the assignment when it is installed again (`pins_stored_read_`): an uninstall
  leaves option values in NVS. Not when another package got that pin meanwhile: then a free one is assigned as before.
- Board pins, folders, download and auto restore settings that arrive while the coreinstall waits are saved right after it
  (`early_prefs_`): the preferences are not up before.

## One of several (`any:` / `a|b`) and the packages of a board

- `a|b` = any of them or several: one installed alternative satisfies it, an install brings every offered one
  (a5e4122fa5).
- The dependency text has no fixed size (since 2026-12-31): `lvgl` depends on one of every `dsi_`
  model, so it grows with each display model; it was a `char depends[492]` and refused the max build at 531. Store
  entries, packages and available packages keep it as a PSRAM copy of its own length; the flash index was already
  variable (pack / unpack_).
- A group with board hardware in it (`corepackage: board` in the package entry, `ESPHome-Core: board` in the index,
  `AvailablePackage::board`; the camera groups) is a choice (`group_choice_`): a member comes only when it is installed,
  chosen (install step, package list) or the board's own. 2026-12-18: without this all 25 camera sensor packages came,
  each registers itself with the camera and the last one won.
- Camera functions of apps: CSI and USB (UVC) are both cameras, a function needs any of the two.
  `usb_uvc` needs only usb_host: it is offered on every board, independent of the CSI camera, beside it or alone, and
  is installed only when chosen.
- One package per port (`port_holder_`): two board packages of one family that need the same base package (the csi_
  sensors on csi_camera) are never installed at the same time, on no way (queue, list, file); every P4 has one CSI port.
- A feature with an open choice (`feature_open_`, also one step further: live_stream -> rtsp_server -> a camera) stays
  off and does not stop the app's install; a hard dependency like that is refused with the names to choose from.
- Sub-functions (features) belong to their app: the user turns them on there, at the install or later with the Features
  button (`set_features` installs what is missing, so the choice of sub-functions can be changed afterwards). Nothing beside
  it turns a feature on when a driver comes later: an unticked one stays off; one left ticked without
  its packages is off until they are there and works from the app's next start.
- The board's own sensor counts as chosen only while nothing else in the group is installed, queued or chosen: a USB
  camera that serves a function does not bring back a built-in camera the user removed.
- `[packages] board_only=csi_camera,csi_ov02c10` (settings import, sent by the flasher for a board with a built-in
  camera, kept in NVS): of the family `csi_` this board offers only these. Every other `csi_` package is left out of
  the available list and refused at install; the named ones can be removed and installed again although they came with
  the corepackages. Options and features sent for a named package that is not installed (the camera switched off in the
  flasher) are kept in NVS too (`only_opts`, `board_options_`) and taken at its install, also after a restart. Without
  the key the choice is free (a board with a CSI port). So: with a built-in
  camera sensor the user may install and remove only that one, else the choice is free.
- Display and touch packages are corepackages (`corepackage: true`): listed when installed, never changeable, never
  offered.

## GPIOs of packages

The design: a package that needs GPIOs gets them set at its install, from the pins that are free. Free is what is left
after taking off every pin the board file and the improv settings use. The firmware is a general one for many different
boards, so the used pins are the same only for the chip itself; everything else is board-related (SD connection,
ethernet, coprocessor, and more). For the same reason the checks and guards of pin use matter in general: the firmware
has to work safely on many boards.

One function answers "is this GPIO free, and who holds it": `PackageManager::pin_holder_()` (`package_manager.cpp`).
The guard at a package's start and the assignment at an install both call it; nothing else decides about a pin. No
list of board features and no pin table exists anywhere: the sources below are walked.

The three sources of "used", plus the chip:
1. The board: every pin option value of every installed package, running or not (`Package::pins`). The board's own
   parts are corepackages whose pins arrive as option values from the board file through the coreinstaller, so they
   count like any package. A pin a package document fixes without a settable option is held too (never refused,
   never handed out). The setting `board_pins` of the `[packages]` settings section (comma list of GPIO numbers,
   kept as a preference) = every pin the board file names, sent once by the coreinstaller: assignment only, so a
   pin of a board part whose package is installed later is not handed out before; the guard does not refuse them,
   the board's own packages use them. Without a received board list nothing is assigned.
2. The user's settings (improv / settings import): every pin of every slot of `preferences/nvs_slots` - SPI buses
   with clk / mosi / miso / d2 / d3 and the chip select of the device on it, I2C buses, UART ports, SD card slots.
   A new slot kind reports its pins through `NvsSlots::pins`.
3. Pins the IDF holds reserved (`esp_gpio_is_reserved`, where `esp_private/esp_gpio_reserve.h` exists), unless the
   asking package claimed that pin itself at an earlier start in this boot (`Package::claimed`; drivers such as LEDC
   never give a reservation back). Nothing is ever revoked.
4. The chip's own pins, the same on every board of that chip: ONE mask per build, `PACKAGE_MANAGER_CHIP_PINS`, made
   by `esp32/gpio.py chip_pins()` from the variant's `ESP32PinSpec` (flash / PSRAM and unusable pins, strapping
   pins, USB-JTAG pins; on the S3 with octal PSRAM also GPIO33-37), plus the UART0 pins from the IDF's
   `soc/uart_pins.h`. It only keeps the assignment away
   from these pins; the guard does not refuse them, because boards wire parts to strapping pins on purpose.

`Package::pins` has no buffer and no read chain of its own: it is built at the package's own start (its generated
claim calls) and at its install (from the option lines the install holds anyway), saved as `.pins` with the
package's title and icon in the install's batch, and renewed when a pin option is stored. A package that did not
start in this boot gets it back through the metadata read that runs for every installed package anyway
(`meta_fetch_`). It stays in the record while the package is stopped. An uninstall erases `.pins` and clears the
record, so its pins are free.

### Pins of an IO expander (`pin_hub.h`)
- An expander package (`ioexp_<chip>`, component `io_expander`) registers its chip as a `PinHub` under the package's name.
  A pin option whose schema takes any pin (`gpio_output_pin_schema`, `gpio_input_pin_schema`) then accepts
  `ioexp_xl9535:2` beside `GPIO2`; its allowed list ends with `*` (`PIN_HUB_MARK`). `internal_*` pins stay GPIO only.
  The mark is no entry of the list: a list of `*` alone is an empty list, every GPIO is allowed. `-` (the
  board has no such pin) is allowed with an empty list without the mark only: a pin object has no "none".
- `HubPin` is the pin object behind such a value; `pin_claim` claims it on the hub, never as a GPIO. Two users of one
  expander pin are refused like two users of a GPIO; the claim goes back when the claiming package stops.
- A document that needs its board's expander names it itself: `reset_pin: {io_expander: ioexp_xl9535, number: 2}` with a
  hard dependency on that package. It is a fixed option, held and never offered.
- `after: [packages]` of a package entry is start order only: the package starts after those of them that are
  installed and will start in this boot, and needs none of them. Third part of a tree line, `name<tab>hard;soft;after`. The
  builder adds every expander to a package with an any-pin option by itself; written by hand only for others (coprocessor
  or Ethernet reset on an expander). A corepackage waits only for expanders that are corepackages. `after` and optional
  dependencies can form a loop (lvgl, expander, its settings page, ui, lvgl): in the tree's line order the optional ones give
  way first, then `after`, a hard dependency never (`write_start_tree`).
- Who really has a pin of an expander counts as its user (`pin_hub_used`): the expander is not stopped under it, and a
  restart of the expander restarts it too. A chip that failed in setup gives out no pin.
- A settings page for several drivers needs one of them (`depends: [ui, {any: [...]}]`): only then is the driver's
  feature "Settings page" seen as a way back (`depends_back`), else the package build loops through ui, lvgl and the
  display back to the driver.
- The settings page's actions `package_manager.pin_hubs_read`, `.pin_hub_wiring_read` and `.pin_hub_wiring_save`
  (`pin_hub_automation.h`) work on any registered hub and need no display.

### Pin option setters
- The i2s_audio pin keys `i2s_lrclk_pin`, `i2s_bclk_pin`, `i2s_mclk_pin`, `i2s_dout_pin`, `i2s_din_pin` reach
  `set_lrclk_pin` / `set_bclk_pin` / `set_mclk_pin` / `set_dout_pin` / `set_din_pin` through `SETTER_ALIASES`
  (`build.py`), so they are settable pin options with a `pin_claim`, never constant claims.
- A pin schema's `inverted` is its own bool option `<pin path>.inverted` on the pin object (`options.py`), setter
  `set_inverted`; an ESP32 internal pin gets it also when its document is not inverted (esp32 `gpio.py` emits
  `set_inverted` only for true; `gpio.h` has the setter, `gpio.cpp` digital_write reads the flag at every write).
  Applied in `package_options_` after construct, before any setup of the package. Kept only when the package entry
  lists `<pin path>.inverted` in `basic_options` (`build.py`, where `basic` is marked); then it is must-set with its
  pin: a stored pin without a stored `.inverted` fails the start like an unset pin (a pin claim line `ok = ... && ok`),
  so an amplifier enable never runs on the document's level.
- binary_storage I2C FRAM `addressing_bits` is must-set when basic (the FRAM driver has no runtime fallback for
  it: `i2c_fram.h` default 16, not derived from model or device); the rule tests the entry's typed `type`
  (FRAM / I2C_FRAM) of the same `binary_storage.<n>.` prefix and nothing else. Same `?` / refusal as below.
- A basic I2C device address is must-set like a basic pin: `options.py` marks an `address` option `i2c_address` only
  when the same schema has `i2c_id` (built from `i2c.i2c_device_schema`); any other `address` (network, BLE, SPI,
  Modbus, ...) is untouched. Shown as `?` (JSON `value`, `basic`), applied from the stored value; without one the
  start is refused with `<package>: <path> not set` (the start line calls `pin_claim(path, nullptr)` only when no
  value is stored; the same line form for a must-set `.inverted`). The address is install-time package config: a
  package document carries no `address:` line (only a schema without default, ads1115, keeps one as a placeholder);
  the schema default is the never-running placeholder. `allowed` stays what `options.py` builds from the schema
  (`cv.i2c_address`: free hex entry); a component whose schema fixed a list would offer it through the same field.
- A `cv.typed_schema` is walked by its own key (`key=` of the schema: `type`, `dac_type`, `adc_type`, ...;
  `options.py _typed`), so i2s_audio speakers and microphones have options (`i2s_dout_pin`, `enable_pin`,
  `i2s_din_pin`); before, only `type` keyed schemas were walked and these platforms had none.

### A pin that is "to be set"
A pin option that the package entry lists in `basic_options`, that has a setter and whose document holds a pin
number: the builder writes `?` as its value into the option line (`build.py _option_apply`). The number in the
document is only there because the component's schema needs one at compile time; it never reaches a setup. A pin
option the document leaves out (value `-`) is optional and is never assigned.

### Assignment at install (`parked_apply_`)
After the values kept for the install (settings section, install option) are known, every "to be set" pin without
a value gets the first pin of its own allowed list that `pin_holder_()` reports free and that no other option of the
same package has; it is stored as the option's value before the first start, one line
`<package>: <path> = GPIO<n> (assigned)`. The option's allowed list is made at build time from the pins the option's own validator accepts
(`options.py _pin_choices`: output capable, ADC capable, ...), so the assigned pin fits the option. No free pin:
the install goes on and the start is refused. From then on the pin is the user's: he changes it like any option
(`dump_options` offers only free pins plus the current one).

### Guard at every start (`pin_claim`)
The generated `package_pins_()` runs in `module_init` before anything of the package is constructed and calls
`pin_claim()` once per pin option that has a setter, with the stored value or the document's. A refusal makes
`module_init` return 0: the package is not started, `start_failed` is set, one line says why:
`<package>: <path> not set` or `<package>: GPIO<n> (<path>) is in use by <holder>`. A pin whose document entry
carries `allow_other_uses: true` is never refused, unless it is must-set (`?`, basic): a must-set pin is never
claimed as shared, the document flag only lets the never-running placeholder pass ESPHome's whole-build pin check
(`build.py _option_apply`, `shared and not must_set`). After a refusal the package starts with the next restart request
(storing an option: `option_store_` -> `AfterStop::RESTART` -> `load()`; enabling it).
