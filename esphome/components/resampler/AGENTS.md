# resampler: guide for AI agents

Reworked from upstream: the resampler speaker routes to one of several outputs, the resampler microphone takes one
of several sources, both switched at runtime; echo cancellation on a source.

- `speaker/`: `ResamplerSpeaker` - the output list (each with its own format), the active output, USB audio outputs
  added / removed at runtime (`usb_audio:` entries), `finish()` ends with its input. The resample task runs at
  priority 2 on `LOOP_TASK_CORE`.
- `microphone/`: `ResamplerMicrophone` - the source list, channel conversion (`num_channels`), the capture time of
  the source carried through to the data callbacks, `echo_cancellation` (esp-sr AEC, 16 kHz / 16 bit, microphone +
  reference channel) in its own task.
- `select/`: `OutputSelect` / `SourceSelect`.

Rules:
- Switching an output or a source happens on the main loop; the audio tasks see the change at a buffer boundary,
  never mid-buffer.
- Buffers belong to the running stream: allocated when the stream starts, freed when it stops; PSRAM for ring
  buffers where the chip has it.
- Echo cancellation mode for calls: `fd_low_cost` (the default). Espressif names it for full duplex talk: linear filter
  plus suppression of the residual echo. The `voip_*` and `sr_*` modes are marked by Espressif as no longer supported,
  and `voip_high_perf` takes 69 KB of internal RAM on a P4. `sr_*` and `fd_*` take a `filter_length` of 2, 4 or 8.
- The reference has to be the played audio. ES8311 with `dac_reference`: the chip returns the RIGHT slot it receives
  (ADC + DACR, register 0x44), so the I2S speaker needs `channel: mono` (the same samples in both slots). With
  `channel: left` the right slot is zero and nothing is cancelled.
- The AEC task exists only while an AEC source is active. Without it (not loaded yet, no memory, another format) only
  the microphone channel is passed on, never the reference: the other side of a call would hear itself.
- Task cores and priorities of the audio path are a tested layout; do not move them.
