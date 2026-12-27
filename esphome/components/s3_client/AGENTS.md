# s3_client: guide for AI agents

The S3 bucket share service (package kind service, section Services): a subpackage of network_shares that provides the share type `s3`. Read
`esphome/components/network_shares/AGENTS.md` and `esphome/components/storage/AGENTS.md` first. ESP-IDF only.

- `s3_client:` has no share in YAML. The component `S3Shares` registers its type into network_shares at its start
  and takes it back at its stop (answers false while one of its shares still stops).
- A share is a record `share[<name>]` of package `network_shares` with the fields `type` (`s3`), `host` (a bare
  host), `port` (default 443, 80 without TLS), `path` (the bucket), `user` (access key), `secret` (secret key),
  `mount`, `auto` (default on), `region` (default us-east-1), `path_style` (default on), `base_path` (a reverse proxy
  prefix), `tls` (default on), `tls_ca`, `tls_client_certificate` (cert_store names). `check()` refuses a share
  without host, bucket, keys or mount point.
- `make()` builds an `S3Client` from the record; network_shares calls its `setup()` (registers the storage, prepares
  the TLS config, mounts through the worker when the network is up and `auto` is on). No loop.
- TLS: the config is prepared once on the main loop: cert_store's `apply_async()` with NAMED references when the
  cert_store id is there (feature `tls`, optional import, guarded by `USE_S3_CLIENT_CERT_STORE`), else the
  certificate bundle; names without a store fail with an error. Each connection's handshake uses that config on the
  worker task; a saved session resumes reconnects.
- Requests are SigV4 signed over one keep-alive connection on the worker task. Writes collect one episode per file in
  RAM and upload it as one PUT at `write_done()` (the worker and the blocking helpers call it at the end of a file),
  at another operation on the key, a new truncate or unmount.
- `stop(true)`: cancels the idle waiter, waits while a certificate load runs, unregisters the storage (the registry
  drains the worker), waits while the worker mount runs, drops an unfinished episode, closes the connection and frees
  the TLS config. When it had to wait, the instance calls network_shares' `instance_idle()` once it can finish.
