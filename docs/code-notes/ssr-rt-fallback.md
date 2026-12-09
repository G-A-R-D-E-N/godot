# SSR fallback trace: ray-traced fill for missed stochastic SSR rays

Stochastic SSR rays that miss on screen, or hit with partial confidence, are traced against the RayScene used by DDGI (`DDGI::trace_reflect`). A hit
is shaded with the DDGI hit shader and written into the SSR ray buffers before the resolve in
`SSEffects::screen_space_reflection_stochastic`, so the resolve, temporal pass and forward shader are unchanged. Off
by default (`rendering/reflections/rt_fallback/enabled`); with it off the hook is never set, the shader group is never
compiled and no new pass runs.

### `servers/rendering/renderer_rd/shaders/environment/ddgi_trace.glsl:MODE_REFLECT`

One thread per SSR ray, over the ray image (trace width times rays per pixel, by trace height). Set 0 binding 2
(`ray_image`) is the SSR `ray_radiance` slice and is read/write in this mode only. Set 3 holds the fill UBO, the SSR
scene UBO, the SSR Hi-Z mip 0, the SSR trace normal/roughness and the SSR `ray_hit` slice (read/write).

A ray is filled when: `ray_hit.w != 0` (the SSR trace ran it), `0 <= ray_radiance.a < 1` (a miss or a partial
hit), the pixel has depth, and its roughness is below the roughness limit. Rejected rays (`a == -1`) and full hits
(`a >= 1`) are left alone. Partial hits are filled so the SSR-to-RT hand-over at screen borders, distance fade,
thickness and grazing angles is a blend, not a band of probe/sky wash next to RT-filled misses.

Direction: for a true miss (`a == 0`) the SSR trace stored `ray_dir * MISS_DISTANCE` (1000 m) as the hit vector, so
its direction is exact. For any other ray the stored hit vector is `hit_pos - origin`, where `origin` is the pixel's
own view position before the SSR ray-origin bias (`pos = origin + geom_normal * normal_bias`, a physical-meter bias of
millimeters to centimeters). The fill starts from that same pixel position, so it normalizes the hit vector as is and
traces toward the SSR hit point; there is no geometric normal correction. A hit vector with squared length at or
below 1e-12 is not traced. What remains is the gap between the depth-buffer hit point and the ray's point at the hit
pixel, which the SSR thickness test keeps within its depth tolerance. The SSR trace itself is not changed, so the off
path stays the same.

Every eligible ray is traced every frame; there is no ray thinning. A hash-thinned fill needs the skipped rays'
weight carried by the traced ones, and the resolve cannot carry it: it caps a sample's weight at `MAX_SAMPLE_WEIGHT`
after `ray_hit.w` is multiplied in, and its mirror path ignores `ray_hit.w`, so any reweighting leaves a ray-fraction
dependent bias and seams at fade edges and roughness boundaries. The SSR trace already traces pixels at roughness 0.35
and above on alternate frames, so the fill's cost on rough surfaces is already halved. Cost is set with
`roughness_limit` and `max_distance`.

The origin is the trace pixel's view position (SSR scene UBO `inv_projection`, the same formula as the SSR trace)
turned to world by the camera basis, moved into RayScene anchor space, and pushed along the shading normal by
`0.01 + 0.002 * view distance` meters.

Write-back, with `c` the old confidence clamped at 0 (0 when `debug_force` is on): a trace miss or a back-face hit
leaves the ray as it was, so sky, probe and GI fill stay. A hit writes `k = (1 - c) * w` and
`radiance = ((c * old + k * shaded) / (c + k), c + k)`, where `w` falls from 1 to 0 over the last 0.1 of roughness
below the limit. The resolve reads rgb as unpremultiplied and alpha as confidence, so filled confidence ramps out
instead of stepping at the limit; with the limit below the SSR roughness cutoff (High tier) the resolve fade is still
1 there and would not hide a step. When the RT share is larger (`k > c`, always so for a true
miss) the write sets `ray_hit.xyz = dir_view * t` and keeps the ray's weight (the SSR `inv_pdf`, or -1 for mirror
rays), so the resolve's GGX weight and the temporal pass's
hit-distance reprojection see the RT hit instead of the 1000 m miss vector. When `c >= k` the SSR hit vector is kept,
since the screen hit dominates the blend.

Shaded radiance is scaled down by luminance to `max_radiance`, keeping hue. NaN or infinite results are dropped.

`RAY_SCENE_REPLAY` is not defined for this mode. Replay keys light choice by light id so the ReSTIR GI resampler can
re-evaluate a stored path. Fill rays are used once by the SSR resolve and never replayed, so the cheaper stream pick
is used and the race-pick registers are not spent.

Units: the SSR trace samples the reflection source (or last frame's internal color), which is linear scene radiance
in exposure-normalized units. The forward shader's SSR rescale (inverse tonemap and exposure divide) runs only for
the Mirror backend at full size; `RenderForwardClustered` does not set `RESOLVE_SSR` for stochastic.
`shade_hit` returns emission times the camera exposure normalization plus albedo times RayScene light energy, which
`RayScene::light_energy` also multiplies by the exposure normalization. Both sides share units, so the write needs no
conversion. Known gaps: RayScene light energy includes the light's indirect energy multiplier, and the hit shade is
Lambert only.

### `servers/rendering/renderer_rd/environment/ddgi.cpp:DDGI::trace_reflect`

Cloned from `trace_rtgi`. `TRACE_GROUP_REFLECT` is a lazy group, enabled and compiled the first time the pass runs,
for the software or the hardware trace shader, whichever RayScene uses. On any failure it returns false and the SSR
rays stay as the SSR trace left them. It never calls `refuse_hardware`: a dead fill pipeline must not move every
other RayScene user to software. A hardware RayScene cannot use the software variant (set 1 differs), so a hardware
failure means no fill. The fill UBO is owned by `DDGI` and freed in `DDGI::free`.

### `servers/rendering/renderer_rd/environment/ddgi.cpp:DDGI::_trace_mode_lazy`

Lists the lazy trace modes (RTGI, reflect) that `init` and `_ensure_trace_hw` skip when building pipelines and
checking the hardware variant.

### `servers/rendering/renderer_rd/effects/ss_effects.cpp:SSEffects::screen_space_reflection_stochastic`

When a fill hook is set (`ssr_set_fill`), it is called once per view after the stochastic trace and before the
resolve, with the SSR scene UBO, Hi-Z, trace normal/roughness, both ray slices, trace size, rays per pixel and the
roughness cutoff. With no hook the function is unchanged.

### `servers/rendering/renderer_rd/forward_clustered/render_forward_clustered.cpp:RenderForwardClustered::_process_ssr`

Sets the hook only when GI is active this frame (`p_use_gi` from `_pre_opaque_render`, false under GI hold and the
unshaded debug draw, when `DDGI::process` is skipped and its trace constant is stale), the setting is on, the stochastic backend is active, a DDGI volume exists, RayScene is ready
and there is one view, and clears it after the SSR call. The hook adds the "SSR Fallback Trace" timestamp and debug
label. The pass uses the DDGI volume's trace push constant from this frame's `DDGI::process` (sky and emission
exposure); like RTGI, it relies on DDGI having processed before `_pre_opaque_render`.
