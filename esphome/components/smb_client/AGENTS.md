# smb_client: guide for AI agents

The SMB share service (package kind service, section Services): a subpackage of network_shares that provides the
share type `smb`. Read `esphome/components/network_shares/AGENTS.md` and `esphome/components/storage/AGENTS.md`
first.

- `smb_client:` has no share in YAML. `SmbShares` registers its type into network_shares at its start and takes it
  back at its stop (answers false while one of its shares still stops).
- A share is a record `share[<name>]` of package `network_shares` with the fields `type` (`smb`), `host`, `port`
  (default 445), `path` (the share name), `user`, `secret`, `domain`, `mount`, `auto` (default on). `check()` refuses
  a share without host, share name or mount point. The Settings > Shares page (network_shares_ui) edits them.
- `SMBClient` is a `FilesystemStorage` + `MountableStorage` (SMB is stateful, file ids: storage.h puts it there, not
  under NetworkStorage). Up to 4 open files per share.
- Protocol: SMB 2.0.2 / 2.1 over one lwIP socket, NTLMv2 login (MD4 is own code: IDF 5.5 mbedtls has none; HMAC-MD5
  on the md5 component), signing with HMAC-SHA256 (hmac_sha256 component) for every message after a non-guest
  login, reply signatures checked. Reads / writes up to 64 KB per request.
- Memory: the client object and its two buffers (reply 64.5 KB, request 1.5 KB) are PSRAM only; the buffers are
  made at the mount and given back at the unmount / destruction. A failed allocation fails the mount.
- Threads: calls come from the main loop, the storage worker and consumers' own tasks (audio reader); a recursive
  `CallLock` serializes them over the socket and the buffers. The share reports `IO_TASK_SAFE`.
- Mount like nfs_client: through the storage worker from the main loop, inline on other tasks (at most every 3 s);
  no loop. A transport error drops the connection; the next call mounts again.
- `stop(true)`: shuts the socket down, unregisters the storage, waits while the worker mount runs or a caller holds
  the lock; the worker mount's completion calls network_shares' `instance_idle()`.
