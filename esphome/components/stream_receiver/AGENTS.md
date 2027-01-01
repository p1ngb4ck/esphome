# stream_receiver: guide for AI agents

A media player for a stream from Home Assistant (a desktop or browser rendered on the server): screen rectangles
into an LVGL canvas through the video output's page mode, sound to a speaker, touches back, AVI streams handed to
an `avi` player.

- `media_player/stream_media_player.*`: two tasks - `stream_net` (the TCP receiver) and `stream_draw` (rectangles
  through the hardware JPEG decoder or copied raw into the page) - the output modes (canvas / full screen).
- Speaker, resampler, AVI player and canvas are given at run time (`set_speaker`, `set_resampler`,
  `set_avi_player`, `set_canvas`; nullptr takes one back) by whoever owns them; the YAML keys call the same setters
  at setup. A take-back is a request: the tasks may still be inside the object for one chunk, so each setter notes an
  undo that asks the package manager to call it again (`retry_registration_undo()`) until the tasks let go.
- `shows_page_stream_fullscreen()`: a sender is connected, no AVI hand-over runs and the target is the full screen.
- Seek of a relay AVI: the AVI player calls the `seek` hook given in `play_stream(room, seek, arg, canvas)`; the next
  `send_pending_` sends 'J' mark:4 (ms, little endian) to the relay, which plays the source again from it. A mark not
  sent yet is dropped at a new connection.
- A replay asked during an AVI stream ('J', or a new size 'V' after an output switch) ends the old AVI at the relay's
  close at once (`replay_asked_`), without playing its read-ahead: the relay's new connection is served within its
  format wait, so it learns the new size.
- The full screen is the video output's own canvas (the lvgl `video_output: canvases:`); an embedded canvas
  (`video_output_canvas`) is reached only through `open_on` / `open_page_on`.
- An AVI handed over while the output is the canvas plays on that canvas (`play_stream(room, seek, arg, canvas)`, the video
  output's `open_on`); in full screen the AVI player takes the screen as for a file. The full screen size reported
  ('V') counts a canvas the AVI player holds after a stream as this stream's own: a relay restart (output switch,
  channel change) connects while the last AVI's canvas still closes.
- `stream_format()` (the size and rotation of a stream request) gives in full screen the display's native size with the
  height rounded down to whole 16 rows: the JPEG decoder writes whole blocks into the frame buffer. The relay encodes
  the whole picture to that size; the video output centres it, the rows left over stay black. The canvas size and
  the size of the page mode ('V') are not rounded.
- No software rotation (LVGL rotation 0 or the display's hardware rotation): a picture that fits the screen fits the
  canvas as it is; the pixel rate limit applies only to LVGL's software rotation.
- The channel list is the relay link's (`relay_link.channels.*` actions), not this component's.
- The tasks fill PSRAM buffers and draw through the video output's page calls, never through LVGL objects.

Video rules (all video components):
- Never touch LVGL while LVGL is paused or the video output writes the frame buffers directly.
- The device never rescales or resizes at runtime beyond what the hardware (PPA, JPEG decoder) does in one pass;
  frames are not dropped to keep up - fix the pipeline instead.
- Frame and stream buffers live in PSRAM, are allocated when playback / capture starts and freed when it stops.
- Decoding and encoding run on the hardware engines asynchronously; the main loop only starts jobs and takes
  completions.
