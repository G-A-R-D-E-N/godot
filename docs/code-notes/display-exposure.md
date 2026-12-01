# DISPLAY_EXPOSURE: code notes

## servers/rendering/shader_types.cpp:DISPLAY_EXPOSURE

- A fragment-only spatial built-in, beside `EXPOSURE`. `EXPOSURE` keeps its meaning: `1 / emissive_exposure_normalization`, the camera's storage scale.
- `DISPLAY_EXPOSURE` is the factor that makes `EMISSION * DISPLAY_EXPOSURE` reach the screen at the value written, at any camera exposure. It is meant for display-referred emitters, such as effect cards authored for an LDR screen, that must look the same by day and by night.
- `DISPLAY_EXPOSURE_AVAILABLE` is defined on every renderer, so shaders can fall back to `EXPOSURE` on engines that lack it: `#ifndef DISPLAY_EXPOSURE_AVAILABLE` / `#define DISPLAY_EXPOSURE EXPOSURE`.
- Mobile and Compatibility rename it to the same text as `EXPOSURE`. It compiles there and gives today's look; there is no display compensation on those renderers.

## servers/rendering/renderer_rd/forward_clustered/render_forward_clustered.cpp:_get_display_exposure

- Returns the tonemapper's net global exposure without the luminance read, and hands out the luminance texture the shader divides by.
  - Auto exposure on: `env_exposure * auto_exposure_scale`, texture = the current luminance buffer. The tonemap applies `env_exposure * auto_exposure_scale / lum` once the `luminance_multiplier` terms cancel (tonemap.glsl: `color *= luminance_multiplier`, then `exposure *= auto_exposure_scale / (lum * luminance_multiplier)`).
  - Auto exposure off: `env_exposure * luminance_multiplier`, texture = white.
  - No environment: env_exposure is 1, as in the tonemap. No render buffers: 1 and white.
  - The luminance texture is used only where the tonemap applies auto exposure: target at least 8x8 and a debug draw that allows camera effects (`_debug_draw_can_use_effects`), the tonemap's `can_use_effects`. Otherwise a luminance buffer kept from earlier frames would compensate for an exposure the tonemap does not apply.
  - Debug draws where the tonemap forces exposure 1 (`_debug_draw_forces_unit_exposure`: the AO, GI-source, reflection-weight and specular-occlusion views) use base exposure 1 here too. The tonemap and this helper share that predicate.
  - The depth prepass builds its uniform set without render data; it passes the luminance texture `_get_display_exposure` picks for the same render data (`p_display_luminance`), so the prepass and the colour pass agree on `DISPLAY_EXPOSURE`.
- It does not reuse `_get_screen_space_exposure`. That helper returns 1 and a white texture while `rendering/environment/screen_space_lighting/legacy_last_frame_source` is on (the default) and when there is no environment, which would leave the built-in wrong.
- The scene pass reads the luminance buffer before this frame's reduction swaps it, so the value is one frame old. No CPU readback.
- The scalar rides in `ImplementationData.display_exposure` (the old `aerial_perspective_pad[0]`; same size and offsets) and the texture in render-pass set binding 56.

## servers/rendering/renderer_rd/shaders/forward_clustered/scene_forward_clustered_inc.glsl:display_exposure_value

- `1 / (emissive_exposure_normalization * display)`, display = `implementation_data.display_exposure / lum`. The scene shader multiplies `EMISSION` by `emissive_exposure_normalization` afterwards, so the buffer holds `color / display` and the tonemap brings it back to `color`.
- `lum` of exactly 0 (a freshly cleared luminance buffer, read the frame it is created) counts as display 1 for that frame; any positive value is used as the tonemap uses it. A stored factor of 0 (environment exposure 0) gives 0.
- On the first auto-exposure frame of a new render buffer the luminance buffer does not exist yet at scene time, so the scene uses the manual gain for one frame.
- `MODE_RENDER_SDF` declares no set-1 textures past binding 27, so there it returns `EXPOSURE`'s value. A function, not an inline rename, keeps the material code compiling in that variant.
- Not compensated: local exposure gain, glow and night vision, which the tonemap applies after the global exposure; viewports under 8 px, where the tonemap skips auto exposure.
