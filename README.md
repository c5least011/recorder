# GD Recorder (Windows)

Two recorders in one mod, both pipe frames to `ffmpeg.exe`:

- **F9 – Live**: records in real time. GPU downscale + async readback (low CPU cost), constant-fps output
  even when the game fps varies, adaptive capture when the encoder falls behind, microphone recorded
  on the same clock as the frames. The game's click sounds are mixed in at the exact click time, and the mic is
  auto-aligned by detecting the real click in the mic (only shifts the track; optional gentle high-band reduction
  of the real click, nothing is cut).
- **F10 – Offline**: fixed timestep (1/fps per frame, no dropped frames, the game may run slower than real time)
  with a separate **click track** (`<name>.clicks.wav`) built from the exact physics-frame time of every
  click and release. Final `<name>.mp4` has that track muxed in. Music/SFX of the game are not recorded.

Output goes to `<mod save dir>/recordings`. Set `ffmpeg.exe` in the mod settings first.
