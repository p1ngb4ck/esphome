# browser: guide for AI agents

A browser app as a thin layer on `remote_desktop`: `open()` connects the remote desktop to the configured browser
server and remembers the session number; `owns_session()` / `is_open()` compare it with the remote desktop's current
session, so closing the browser never ends a session someone else opened. The object lives in PSRAM. All
rendering, input and protocol work is `remote_desktop`'s - add features there, not here.

- `relay: true` with an empty `host`: the browser runs on the Media Relay's host. `open()` asks the relay
  (`POST /desktop {"action": "vnc", "width", "height"}`, a `relay_link` job, up to `INSTALL_TIMEOUT_MS`: the first start
  installs the browser there) and gets a port and a one-time password; the remote desktop then connects by VNC to the
  relay's address. The relay lets in only the asking panel, once.
- `is_opening()` while the relay is asked, `failed()` afterwards, `on_change` at each of these changes.
- `close()` while the relay is asked, or another session started meanwhile: the relay's answer is dropped.
- Without a relay and without a host `open()` fails; nothing waits.
