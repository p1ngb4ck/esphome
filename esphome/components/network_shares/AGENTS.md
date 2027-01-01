# network_shares: guide for AI agents

The main app of the network share services (nfs_client, ftp_client, s3_client, smb_client: package kind service, section
Services; drivers are only hardware drivers). Read `esphome/components/storage/AGENTS.md` and
`esphome/components/package_manager/AGENTS.md` (records) first.

- The share list is records of list `share` of package `network_shares` (package manager records:
  `share[<name>].<field>`): generic fields `type`, `host`, `port`, `path`, `user`, `secret`, `mount`, `auto`, plus the
  fields of a type (ftp: `tls`, `tls_ca`, `tls_client_certificate`; nfs: `uid`, `gid`; s3: `region`, `base_path`,
  `path_style`, `tls`, `tls_ca`, `tls_client_certificate`). They come through improv, the settings import, the
  Settings > Network > Shares page (network_shares_ui) and the package manager's `set_record` / `remove_record`; no
  YAML share.
- A share service registers a `ShareType` at its start (`register_type`) and takes it back at its stop
  (`unregister_type`, answers false while one of its shares still stops). network_shares makes an instance for every
  share of that type (`check` first: an invalid share is not made and keeps its reason), calls the instance's
  `setup()` (it registers the storage), and stops / destroys it when its record changes or goes (a change = stop +
  make again). `ShareType::mounted(instance)` answers from the instance's own flag, no network call.
- No loop: a share mounts when it is made if the network is up, else on its first use (the share service's connect on
  the storage worker). A stop that must wait (a certificate load in flight) answers false; the share service calls
  `instance_idle()` when it can finish.
- `mount(share)` / `unmount(share)` (Settings > Shares buttons): the share is made again (stop + make, never a
  blocking call) with its `auto` flag held on / off in RAM until the next boot or the share's removal; the share
  service's own worker mount runs as for auto connect. `state(share)`: -1 no entry, 0 not made (`reason()`), 1 made,
  2 mounted, 3 stopping.
- Record changes arrive through `PackageManager::add_record_listener` after the commit; the listener and the global
  pointer are undone at the stop (note_registration).
- Instances, entries, the held list and the list buffer are PSRAM; a record read is the package manager's NVS read.
