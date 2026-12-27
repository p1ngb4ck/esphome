# runtime_language: guide for AI agents

The UI language at runtime. Based on Alexey Titov's ESPHome i18n component (file format, `tr()`, the completeness
check); the runtime is this component's own.

Build time (`__init__.py`):
- `register_text(value)` (called by `lvgl/widgets/label.py` for static label texts) and the `runtime_language::tr("...")`
  literals found in lambdas collect every English text; web_server adds the entity names.
- One sorted key table in flash (key id = position) is emitted; nothing of it is in RAM.

Runtime (`runtime_language.*`):
- A language file is read through storage worker streams (or fetched through the relay link's task) into one PSRAM
  block (`max_file_size`); each line's key is looked up in the flash table; an index of offsets (4 bytes
  per key) lives in the same block. A file that misses keys of the build is loaded all the same:
  the missing texts are shown in English (`text_in_()` falls back per key) and one warning names their count and
  the first one. Before, one missing text refused the whole file and the UI stayed in the old language until a
  completed file was uploaded - after every build that added a text. A file that cannot be parsed is still refused.
- `tr()` returns a pointer into that block (or the English text) - no allocation per call.
- Labels bound to their English text are updated together on a change (`add_on_change_callback`), on the main loop.
- A label bound while a language is loaded (a list row, a package installed later) gets that language's text at once.
- A binding ends with its label: a package stop undoes the bindings before it deletes the package's pages; the labels
  in an LVGL `list` (rows of `lvgl.list.add`, removed by `lvgl.list.remove` / `clear`) carry `label_deleted()` as
  their delete event. A lambda never deletes a label declared outside a list.
- Boot order with a UI: the language is the last step of the boot, after the UI is generated and the storage with the
  file is available, before the boot screen ends. The UI calls `hold_saved()` when it starts, so
  no storage registration loads the saved file during the boot; after its config state is loaded or generated it
  calls `load_saved(done)`, which loads the saved file when its storage is there and calls `done` after the texts are
  applied (or at once when there is nothing to load or the storage is missing); the UI ends the boot screen in
  `done`. A storage that arrives later loads the file at its registration, as before. `saved_step()` is true inside
  that boot load. Without a UI nothing holds the load.
- `write_template` streams the template through the borrowed transfer buffer in chunks, deferred between chunks.
- The chosen language is saved in the preferences and restored at boot.
- Where a language lies: in the language folder on a storage. NVS is only the fallback, when no folder is set (a panel without a file system
  storage) or its storage is missing at the install. `origin_` tells what a load is: `ORIGIN_FILE` (from a storage: shown, a copy left in NVS is erased),
  `ORIGIN_KEPT` (from NVS), `ORIGIN_NEW` (`language_load`, relay / http: with a folder `place_()` writes it there and
  its path becomes the choice, without one `keep_()` writes it to NVS). Folder set but its storage not there: refused,
  except `language_load` with `nvs: true`: `place_missing_()` keeps it in NVS and
  the folder option stays. It stays in NVS: at each boot it loads from there without waiting for the storage, nothing
  moves it into the folder later; the next language shown from a storage file erases it.
- `place_()`: the checked block goes to `<name>.yaml.new` as one chunk, missing folder levels are made, then one
  `async_move` over `<name>.yaml`; a failed write leaves the old file.
- The folder is the option `directory` of this component, path `runtime_language.0.directory` in the package that owns
  it (`ui`), one value: the flasher sets it like any package option, the action `runtime_language.set_directory` (the
  text entity "Language folder", the Settings page) writes the same setting through the saver made in `__init__.py`
  (`PackageManager::setting_set`, as `set_option` refuses corepackages and restarts the package). Without a package
  manager the action only sets it for the running time.
- The copy in NVS: read, `check_()` (a refused file never replaces the kept one), `keep_()`, `show_()` (parse in
  place, labels). Namespace
  `language` in the store of the settings: `a<n>` / `b<n>` = the raw bytes in strings of 1983 bytes, `meta` = length,
  CRC32, the valid prefix (`a` or `b`), path (the name comes from the path). The end marks of the strings are put into
  the block the file was read into (`spread_parts` / `join_parts`), no second buffer. Same bytes: only a changed path
  is written.
- The new copy is written beside the old one: one `async_kv_batch` erases leftovers under the unused prefix, writes the
  texts there and `meta` last, which makes them the valid copy; then a second job (`kept_erase_()`) erases the old
  texts, then `show_()`. For that time both copies need room.
- No room: the old copy stays valid and untouched, the begun one is erased, the language is shown, `not_kept()` is true
  and `get_error()` says so.
- `meta` is read once at setup; loads and lists asked for meanwhile wait for its callback. At boot the kept copy goes
  first when its path is the saved one. By name: folder file, kept copy, network sources. English keeps the copy; it
  is in the language list like a file of the folder.
- Command `language_load {path, nvs}` (core command registry, every way; `nvs` is a bool, left out = false): answered when the texts are shown, or refused with
  the reason (folder's storage not there, file not readable, write failed); a language that is shown but not kept in
  NVS answers success with the reason in `error`.
- `parse_()` finds out whether the texts have Hebrew / Arabic letters and tells it through `rtl_switch_`; English and a
  package stop switch it off. `__init__.py` hands `lvgl::set_rtl_text` in only with `lvgl` in the config: this library
  never names a function of the lvgl component itself, so `comp_runtime_language` (needed by the web server) does not
  pull `comp_lvgl` and `comp_hid`. Its label binding needs only the LVGL library (`lv_label_*`).
- Refused with a reason: an empty file, a file name over 31 characters for the folder, a folder that does not begin
  with `/` or ends with it (`save_directory()`, same rule as the YAML). English chosen while a `language_load` waits
  answers that command as failed.
- "the storage of the language folder is not there" is answered for a storage that is not registered and for one that
  is registered but not mounted (a card slot without a card; `place_mounted_()`, `async_stat` of its root: a
  network storage connects at a file operation only, `get_info` would call it not mounted). The web flasher waits and asks again on exactly this text: never change it alone.
- With `not_kept()`, `get_error()` is only the reason; the page and the command put "not kept for the next start" in
  front.
