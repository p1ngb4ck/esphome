# ftp_client: guide for AI agents

The FTP / FTPS / TFTP share service (package kind service, section Services): a subpackage of network_shares that
provides the share types `ftp` and `tftp`.
Carved out of the former `ftp` component together with `ftp_server`; the two share no source. Read
`esphome/components/network_shares/AGENTS.md` and `esphome/components/storage/AGENTS.md` first.

- `ftp_client:` has no share in YAML. The component `FtpShares` registers its types into network_shares at its start
  and takes them back at its stop (answers false while one of its shares still stops).
- A share is a record `share[<name>]` of package `network_shares` with the fields `type` (`ftp` / `tftp`), `host`,
  `port` (default 21 / 69), `path` (the server folder the share starts in, Settings "Folder"; empty = the server's
  root; every remote path is put below it in `remote_path_()`), `user`, `secret`, `mount`, `auto` (default on),
  `tls`, `tls_ca`, `tls_client_certificate` (cert_store names; the client key is stored with the client
  certificate). `check()` refuses a share without host or mount point, TFTP with TLS, TLS without ESP-IDF.
- `make()` builds an `FTPClient` in internal RAM (plan RAM list: touched per chunk) from the record (it keeps its own
  copies of the mount path, base folder and certificate names); network_shares calls its `setup()` (registers the storage, loads the TLS config, mounts through the worker
  when the network is up and `auto` is on). Without the network a share connects on its first use
  (`ensure_connected_` on the worker task). No loop. A dropped control connection (closed by the server while idle, no
  answer, unread data) is noticed before each access and after each failed command (`control_lost_`); the next access
  connects again. `NOT_FOUND` comes only from the server's 550, any other failed look-up is an error.
- FTPS: the TLS config is prepared on the main loop by cert_store's `apply_async()` with NAMED references when the
  cert_store id is there (feature `tls`, optional import, guarded by `USE_FTP_CLIENT_CERT_STORE`), else the
  certificate bundle is attached; names without a store fail with an error.
- `stop(true)`: cancels the idle waiter, waits while a certificate load runs, unregisters the storage (the registry
  drains the worker), waits while the worker mount runs, then closes the control, data and TFTP sockets and frees the
  TLS config. When it had to wait, the instance calls network_shares' `instance_idle()` once it can finish.
