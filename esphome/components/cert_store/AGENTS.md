# cert_store: guide for AI agents

The one place for every certificate and key of the device. A consumer never reads certificate files itself and keeps
no certificate text of its own: it names a certificate and asks cert_store. cert_store is an optional package; a
consumer's TLS package depends on it (mqtt_tls) and reaches it through `global_cert_store` (null-guarded). In a
package pass its object is made with `new_Pvariable` (destroyed by the package glue), in the core with `create()`.
Its stop answers false while an operation runs (worker callbacks hold its `this`), then drops the idle waiters and
clears `global_cert_store`.

Python side (`__init__.py`), used by consumers:
- `TLS_SCHEMA`: the options `ca`, `client_certificate`, `client_certificate_key`; extend a client schema with it and
  add `validate_tls` (certificate and key go together). `tls_keys_present(config)` tells whether any is set.
- `tls_refs(config)`: a `cert_store::TlsRefs` expression for the client's setter. Each `CertRef` is `EMBEDDED` (a
  file next to the YAML, its text built in), `STORAGE` (an absolute storage path) or `NAMED` (resolved at runtime).

C++ side (`cert_store.*`):
- The store: NVS namespace `cert_store` in the settings store (`preferences::settings_store()`, only with
  `USE_ESP32_PREFERENCES_STORAGE`). Per name (`[A-Za-z0-9_-]`, up to 31 characters): the certificate PEM in string
  chunks `c<fnv1(name)><n>`, the key PEM in `k<fnv1(name)><n>` (3800 bytes a chunk, NVS strings end at 4000), the
  chunk counts in `m<fnv1(name)>` (`c<n>k<n>`), the names in the index `idx0..idx9` (comma list) with its chunk count
  `idxn`. Every read and write goes through the storage worker (`async_kv_read` / `async_kv_batch`), never on the
  main loop. Nothing of it is shown to the user.
- `read_pem(name, kind, done)`: the PEM text of a stored certificate or key, in one PSRAM buffer the caller owns and
  gives back with `CertStore::free_pem()`.
- `import_files(name, cert_path, key_path, done)`: reads the files (any storage, through worker streams) and stores
  them under the name; `key_path` may be empty (a CA). `remove(name, done)`, `list_names(done)` (the names are valid
  only inside the callback).
- `apply_async(conf, out, refs, rng, rng_ctx, done)`: fills an `mbedtls_ssl_config` with CA, client certificate and
  key, step by step, and calls `done` on the main loop. A `NAMED` reference is looked up in the store first, then in
  `directory`, then through the relay link (`/cert?name=`, Home Assistant) and the `http_sources`
  (`USE_CERT_STORE_LINK`). `TlsMaterial` is owned by the consumer: `init()` before, `free()` when the connection is
  gone. Without a CA the ESP-IDF certificate bundle is attached.
- Commands (every way: web, MQTT, serial; a CommandProvider added at setup, taken back at the package stop by the
  registry's note_registration; `json` is auto-loaded for them): `cert_list` answers `{"certificates": [names]}`,
  `cert_add` {name, certificate, key} imports the files (key empty for a CA), `cert_remove` {name}. Each answers from
  its operation's callback; a busy store answers "the certificate store is busy". The web package options
  (web_packages, package cert_store) show the list with Remove and an Add row.
- One operation at a time (`busy()`); a second one gets NOT_READY at once and is asked again by its caller's own next
  step. Every buffer (file read, store chunks, index, write items) is PSRAM, allocated for the operation and freed at
  its end. The `CertStore` object itself lives in PSRAM.
