# network_services: guide for AI agents

The main app of the server services (plan reports/2026-11-22-shr1-plan.md 2.3): ftp_server and webdav are its
subpackages (they depend on it); web_server, mqtt, ha_api and rtsp_server join it by `network_services` in their
package depends, nothing else of them changes.

- The service registry is the package manager's reverse dependency list of `network_services`
  (`package_whatdepends network_services`); the component keeps no list and owns no commands. Enabling, disabling
  and options of a service are the package manager's own commands (`package_enable` / `package_disable`,
  `package_option_set`), users of a service its records (`package_record_set`).
- The component holds nothing and runs nothing; it exists so the services have the main app they belong to.
- The Settings > Network > Services pages are network_services_ui's.
