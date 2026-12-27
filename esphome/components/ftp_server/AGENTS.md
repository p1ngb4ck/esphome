# ftp_server: guide for AI agents

FTP server (explicit FTPS optional) with an optional TFTP server, serving a local storage below `root`. Carved out of
the former `ftp` component together with `ftp_client`; the two share no source. ESP32 only. Read
`esphome/components/storage/AGENTS.md` first.

Runtime options (schema defaults): port, root (`/`), max_sessions, `tftp` (`enabled`, port, access, max file size),
`tls`, `tls_certificate` (a cert_store name; certificate and key under one name). TFTP and FTPS code is compiled in
(ESP32 / ESP-IDF); the options choose.

Users are records `user[<name>]` of package `ftp_server` (package_manager records, plan 2.1) with the fields
`password`, `access` (`read_only` / `read_write`, default read only) and `root` (optional: the storage or folder the
user is limited to, below the server root, as `/sdcard/music`; without it the server root); none are in YAML and none
are kept in RAM. A `root` with `.` / `..` parts or a trailing `/` refuses the login.
`PASS` reads the two fields of the name given in `USER` on the server task (a name of letters, digits, `_`, `-`, at
most 31 characters; any other name is refused without a read), so an added, changed or removed user counts from the
next login on.

Threading and memory:
- One `StaticTask` (stack in PSRAM: 6144 B, 10240 B with `tls` for the handshake, to be confirmed by the measured high
  water mark) with `select()` over the listener, a loopback wake socket, the TFTP socket and its sessions; it never
  polls. File data goes through storage worker streams; metadata operations run on the main loop by `defer()` and the
  task waits for their notification.
- Sessions (1-4) and directory listings live in PSRAM (`RAMAllocator`); nothing grows with traffic.
- FTPS: `AUTH TLS` on the control connection, `PBSZ 0`, `PROT P` / `PROT C`; with `PROT P` every data connection is
  TLS too. One mbedtls_ssl_context per TLS connection in PSRAM (its record buffers come from mbedTLS's allocator,
  PSRAM with CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC), freed when the connection closes. The certificate and key are applied
  once on the main loop by cert_store's `apply_async()` (optional import, feature `tls`; the pointer is null without
  it); while that is not ready the server answers `431` to `AUTH` and plain FTP works.
- Stop: `teardown()` sets the stop flag and sends one datagram to the wake socket; the task closes its sessions and
  sockets, marks itself parked and suspends; teardown answers false until the task is freed (`StaticTask::
  deallocate()`) and a running certificate load ended, then frees the TLS config, the buffer and the sessions. On a
  reboot (no package stop) it returns after the wake.
- The access a login gave is checked per command; paths are resolved inside `root` and never leave it.
