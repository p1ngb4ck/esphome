# nfs_client: guide for AI agents

The NFS v3 share service (package kind service, section Services): a subpackage of network_shares that provides the share type `nfs`. Read
`esphome/components/network_shares/AGENTS.md` and `esphome/components/storage/AGENTS.md` first.

- `nfs_client:` has no share in YAML. The component `NfsShares` registers its type into network_shares at its start
  and takes it back at its stop (answers false while one of its shares still stops).
- A share is a record `share[<name>]` of package `network_shares` with the fields `type` (`nfs`), `host`, `port`
  (default 2049), `path` (the export), `mount`, `uid`, `gid` (default 0), `auto` (default on). `check()` refuses a
  share without host, export path or mount point.
- `make()` builds an `NFSClient` in PSRAM from the record (it keeps its own copy of the mount path); network_shares
  calls its `setup()` (RPC reply buffer, registers the storage, mounts through the worker when the network is up and
  `auto` is on). Without the network a share mounts on its first use: on the main loop through the worker, on any
  other task inline, at most every 3 s. No loop.
- `nfs_client.*`: an own ONC RPC / XDR implementation over one lwIP socket per share (`RPCClient`, `XDRBuffer`),
  MOUNT and NFS3 procedures, file handles and attributes, `read_chunk` / `write_chunk` / `truncate`.
- Calls arrive from the main loop, the storage worker's task and consumers' own tasks (an audio reader); a
  `CallLock` serializes them over the one socket and reply buffer. The share reports `IO_TASK_SAFE`.
- The reply buffer lives in PSRAM where there is PSRAM and is decoded in place; keep it that way (no copies).
- A mount state change is noted in the storage change feed from the main loop (worker mount completion, unmount,
  stop); an inline mount on another task is noted with the next of those.
- `stop(true)`: shuts the socket down, unregisters the storage (the registry drains the worker and its users), waits
  while the worker mount runs or a caller still holds the `CallLock`, then closes the connection. When it had to wait
  for the worker mount, the mount's completion calls network_shares' `instance_idle()`.
- A rename never crosses file systems on the server; the storage worker's `move_fallback_copy` covers that case.
