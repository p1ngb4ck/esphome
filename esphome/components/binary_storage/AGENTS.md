# binary_storage: guide for AI agents

Non-volatile memory chips and flash areas as storages (read `esphome/components/storage/AGENTS.md` first). The
user documentation is `CONFIGURATION.md` of esphome-storage-drivers.

Classes:
- `BinaryStorage` (`RawStorage`): the chip drivers - `I2CEeprom`, `I2CFram`, `SPIFlash`, `SPIFram`, `SPIMRAM`,
  `OneWireEEPROM`. Byte read / write / erase with the chip's page and erase geometry (`RawGeometry`).
- Regions on a chip: `raw` (a `RawStorage` window), `littlefs` (`LittleFSMount`, a `FilesystemStorage` on a
  `FlashPartition` view), `kv` (`InplaceKVStore`), `nvs` (`NVSStore`, an ESP-IDF NVS on an `esp_partition`
  registered for the region - used by `preferences: external_nvs`).
- `flash_partition` / `nvs` types: areas of the chip's own flash.

Rules:
- Model tables in `__init__.py` give capacity, page size and addressing; explicit options override them. Model data
  stays there, not in C++.
- `IO_TASK_SAFE` is only reported with `assume_exclusive_bus` (the chip alone on its bus); otherwise the storage
  worker slices the chip's I/O on the main loop. "Alone on the bus" is one rule of the `spi` component for every
  SPI consumer (`SPIComponent::bus_claim`, sd_storage AGENTS.md): SPIFlash / SPIFram / SPIMRAM claim with
  `assume_exclusive_bus` (through `spi_setup()`, or directly in esp_flash mode); a refused claim marks the device
  failed. The YAML check "no other entry names the bus" stays for a YAML flash; for the board flash (wiring from
  NVS) the runtime option `excl` of its bus slot decides at `setup()`: 1 = alone, else shared. The settings import
  `[spi_buses]` refuses `cs` and `excl=1` against devices that use the bus (`SPIComponent::slot_value_allowed`).
- A flash may share its bus, but then it gives no task-safe storage (no task-side I/O by the storage worker): the
  esp_flash flash notes its chip with `storage::note_flash_chip`
  (`task_safe` = it holds the bus alone); `FlashPartition` (LittleFS on a region) and the package manager's
  `PartitionRaw` (package partition) ask `storage::flash_chip_task_safe(chip)` in `get_capabilities()`. The chip's
  own flash is never noted and stays task safe.
- SPI flash on an ESP32 hardware bus goes through ESP-IDF's `esp_flash` (vendor driver `flash_chip`, quad mode from
  the bus type) and `esp_partition`, so LittleFS and NVS use the IDF layers.
- No stop path yet: the SPI drivers have no `teardown()` (the board flash is a core component). A binary_storage SPI
  device that becomes a package needs `spi_teardown()`, and in esp_flash mode the removal of the partitions and the
  flash device together with `bus_release` and `storage::forget_flash_chip`.
- `nvs_cs_pin` and `spi: nvs_pins` read the wiring from the internal NVS at boot (one firmware for different boards).
- `pre_fill` builds a LittleFS image at compile time; `_validate_prefill_fits` estimates the fit, the image build
  enforces it.
