# relay_link: guide for AI agents

The link to the relay integration in Home Assistant - the place for work the MCU cannot do on its own. Everything a
user does still happens on the device; the relay only serves files and renders what the device cannot.

- One instance: in the core config `RelayLink::create()` makes it (PSRAM); in a package document that owns it
  (package entry key `components: [relay_link]`) it is a placement-new object of that package, destroyed at the
  package's stop. Consumers get it with `relay_link.get_relay_link()` in codegen, or at run time through
  `relay_link::global_relay_link` (null while the owning package does not run: null-check it).
- URL and token are set with `set_url()` / `set_token()`, the stream port with `set_stream_port()`; the API action
  that takes them from Home Assistant lives in the config of the package that owns the object, not in this component.
- Channel list actions: `relay_link.channels.refresh`, `relay_link.channels.play` (`index`),
  `relay_link.channels.stop`.
- `teardown()` ends the task, calls the job function of every queued job so its user sees the end, frees every list.
- One task (`relay_link`, `StaticTask`) runs the consumers' requests one after another: `submit(fn, ctx, index)`
  queues a job; `fetch_start()` / `fetch_done()` / `fetch_drop()` fetch into the consumer's buffer. A job runs on the
  task and signals completion with an atomic flag or `defer()`; the consumer applies the result on the main loop.
- `http_at(base, ...)`: the consumers' plain HTTP sources over the same task (no relay needed).
- Requests go through ESPHome's `http_request`; no second HTTP client.
- Buffers belong to the consumer and live only for the request.
