# gsl3680: guide for AI agents

Silead GSL3680 touch controller (used on several ESP32-P4 panels). At start the controller gets its firmware (a
register table in the component) over I2C, then reports touches on the interrupt pin.

- The firmware table is large const data in flash, never copied to RAM.
- The start (reset, register sequence, firmware upload, RAM check) runs in a short-lived start task (PSRAM stack), not
  on the main loop; `can_proceed()` holds the components after it until the task has a result; the loop then frees the
  task, attaches the interrupt and initializes the point tracking.
- Silead's GPL notice stays in the files; the driver came from kvj/esphome `jd9365_gsl3680`.
- Touches are read on the interrupt, not polled.
