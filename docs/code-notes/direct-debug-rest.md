# Emitter diagnostics: one print per camera rest

### `servers/rendering/renderer_rd/environment/direct_resampler_hooks.h`

#### DirectDebugRest

- Per-viewport state for the debug readbacks of the resampled direct lights and the direct shadows.
- `due(camera, n)` is called once per frame. A move of more than 0.25 m from the eye where the rest began starts a new
  rest. It returns true on the n-th call of a rest, at most 8 times per viewport.
- `armed(n)` is true on the n-th call of a rest while prints are left. It does not use up a print.
- Before this, the same lines printed once per process at frame 30 or 31, whatever the camera was doing. A view-shot run
  without `--settle-at-pose` therefore printed them at the spawn camera in the middle of the settle, not at the capture
  pose.

### `modules/gi_restir_di/direct_resampler.cpp`

#### DirectResamplerRD::run: DIRECT_EMITTERS samples and reuse lines

- The rest counts only frames where the emitter path is active, so the print is not spent on a frame where the ray scene
  is not ready yet.
- The samples line is a readback of that frame's samples. The reuse line compares the same frame's samples before and
  after the emitter spatial pass. Both print after 30 active frames at rest, and the samples line ends with the eye.

### `servers/rendering/renderer_rd/environment/direct_shadows.cpp`

#### DirectShadows::process: DIRECT_SHADOWS counters and the DIRECT_EMITTERS blocked, length, receiver and blocker lines

- The shader adds to `counter_buffer` and `emitter_hit_hist` every frame. Outside counted (lamps dump) mode nothing
  cleared them, so they held totals since process start.
- On the 15th frame of a rest the counters are cleared and the histogram is reset by `_reset_emitter_hit_hist` (words 2
  and 6 of each row start at 0xFFFFFFFF; they hold minimums). The readback on the 31st frame comes before that frame's
  dispatch, so it covers the 16 frames in between, all at the printed eye. The counters line says `rest_frames 16`.
- In counted mode the buffer is cleared every frame as before, and the rest reset is skipped.
- The two buffers belong to `DirectShadows`, not to a viewport, while the rest state is per viewport. With two active
  viewports, one viewport's reset clears what the other gathered. Runs with one 3D viewport are not affected.
