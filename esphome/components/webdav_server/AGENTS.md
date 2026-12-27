# webdav_server: guide for AI agents

WebDAV on the web server's port: a handler on web_server_base that uses web_file_api's paths (plan
reports/2026-11-22-shr1-plan.md 2.5). A service, subpackage of network_services; depends on web_file_api. No own
httpd, port, task or operation map.

- URLs below `url_prefix` (default `/webdav`) map to VFS paths below `root` (default `/`) and the user's own root.
- Methods: OPTIONS (DAV 1, 2), PROPFIND (depth 0 / 1, at most 512 entries), GET (web_file_api's download pipeline,
  ranges included), HEAD, PUT (body read on the httpd task in 16 KB PSRAM chunks into a worker write stream, put in place at the end by
  web_file_api's `SafeSave`; without `STORAGE_CAP_RENAME` straight to the file), DELETE
  (recursive, worker), MKCOL, MOVE / COPY (worker jobs, `Destination`, `Overwrite`), LOCK / UNLOCK (a token, no real
  lock), PROPPATCH (accepted, nothing stored). The extra methods are registered on the web server's httpd through
  `AsyncWebServer::add_method()` at start and taken back at stop.
- Storage: every call goes through web_file_api's `worker_await_()` / `resolve_()` (main-loop resolve, worker
  operation, httpd task waits); no storage call from the httpd task itself.
- Login: the web server's own (the handler is added with `add_handler()`, so the web server's auth guards it; plan
  2.5 / mockup G). The `root` option is the storage or folder WebDAV is limited to.
- Per request a PSRAM scratch (URL, paths, headers) and session; the PROPFIND listing and XML text in PSRAM, freed at
  the request's end.
- Stop: removes the handler, waits while a request is inside it (package stop), takes the methods back.
