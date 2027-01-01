# avi: guide for AI agents

AVI files and streams: demuxer / muxer (`avi_parser.*`), a read-ahead reader on the storage worker
(`buffered_file_reader.*`), `cast_avi.*` (the OpenDML AVI writer of screencasts), and the `media_player` platform
(`media_player/avi_media_player.*`).

- The reader fills a PSRAM ring (`buffer_size`) through worker streams; the player never reads files on the main
  loop.
- Pause of a local file (`BufferedFileReader::set_paused`): the position is kept once at the pause (`pause_pos_`), the file
  closed and opened again exactly there on resume; what the ring already holds is played first. The storage worker ends a
  stream nobody reads for 30 s; without a pause the file stays open and is never opened again. Network streams are not
  touched.
- Video: MJPEG frames to the display's video output (hardware JPEG). Sound: PCM / MP3 / FLAC through the audio
  decoder to the speaker; `audio_latency` shifts the sound clock to match the output's delay: plus the picture waits,
  minus the sound task holds the sound (decoder start held; PCM through a PSRAM ring of hold + 64 KB, per playback).
- The sound and the picture each run on their own clock; the picture is never paced after the sound and frames are
  never dropped.
- `last_error`, `current_file` and the media player state are the player's interface for UIs.
- Where the picture goes: a network stream on the canvas its stream receiver hands over (`play_stream(..., canvas)`;
  the relay fits and turns the picture for it), else the screen. A file on the canvas given by `set_canvas` when
  `set_fullscreen(false)` and LVGL does not rotate in software (a file cannot be turned on the device fast enough):
  1:1 when it fits the canvas; larger, scaled down into the canvas by the PPA in the scanout layer (the decoder writes
  the canvas's picture buffer, one PPA pass into the screen buffer, no other copy) when width x height x fps is within
  the PPA rate of the build's chip revision (`VideoCanvas::scale_fits`); else the screen as before. `set_fullscreen` during a file restarts it on the other
  target at its position; `shows_in_canvas()` tells the UI which one it is (a state publish follows a change).
- Seeking a network stream: the relay puts an `rnge` chunk (12 bytes: flags bit 0 seekable, start ms, length ms, little
  endian) into movi before the first picture and again once it knows the source's length; the parser keeps it
  (`take_range`), the player's `can_seek` / `duration` / `position` (start + played) follow it. A live stream is not
  seekable. `seek(t)` on a stream hands the mark to the stream receiver's hook (`play_stream(room, seek, arg,
  canvas)`), which sends it to the relay; the relay plays the source again from there (a new stream).

Video rules (all video components):
- Never touch LVGL while LVGL is paused or the video output writes the frame buffers directly.
- The device never rescales or resizes at runtime beyond what the hardware (PPA, JPEG decoder) does in one pass;
  frames are not dropped to keep up - fix the pipeline instead.
- Frame and stream buffers live in PSRAM, are allocated when playback / capture starts and freed when it stops.
- Decoding and encoding run on the hardware engines asynchronously; the main loop only starts jobs and takes
  completions.
