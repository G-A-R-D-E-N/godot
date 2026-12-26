# Effects engine modules: code notes

## modules/garden_media/medium_contract.h:Medium

- Every participating medium uses one contract: smoke, steam, dust, fire and local fog.
- Units are meters. `scattering_per_m` (σs) and `absorption_per_m` (σa) are RGB coefficients in 1/m at density 1, in the renderer's linear Rec.709 primaries; σt = σs + σa.
- `emission` is radiance added per meter of path (dL/ds) at density 1, in nits per meter, since the game runs with physical light units.
- A temperature channel adds σa · Le(T) · `temperature_scale`. That is Kirchhoff's law: an absorbing medium at temperature T emits what it absorbs. Le(T) is `blackbody_radiance_nits`.
- `display_emission` (`MediumMaterial.emission_display_referred`, `flags[1]` bit 0 on the GPU) makes both emission terms display values, as FO4's effect cards are: the march divides them by the camera's exposure normalisation times the display exposure before it multiplies all emission by the normalisation, so the glow reads the same on screen at any EV. The display exposure and its luminance texture come from `render_forward_clustered.cpp:_get_display_exposure` (below), the values the `DISPLAY_EXPOSURE` built-in uses, through `MediaFrameView::display_exposure` and `display_exposure_texture` (set 0 binding 29 of the march; the march divides by the texel). The luminance texel is the one the tonemapper used last frame, one adaptation step behind, and local exposure is not in it. Dividing by the normalisation alone left the tonemap exposure in: at a locked EV 14 that is 2^(7 - 14), so a flame meant to show at display 1 showed at about 0.008 and only its sunlit soot was seen, and at EV 4.5 indoors it showed 5.7 times too bright. Converted FO4 flames use it to keep the vanilla card's on-screen strength (parity); everything else stays physical.
- Weather's cloud medium is in 1/km (`RegionalMedium.cs`). An adapter divides by 1000.
- Phase kinds: isotropic, HG(g), two-term HG (g_forward, g_back, forward_weight), and Draine (g, alpha).
  - Each normalizes to 1 over the sphere. `phase_integral` checks this numerically.
  - Draine's normalization 1 + α(1 + 2g²)/3 follows from ⟨μ²⟩ under HG being (1 + 2g²)/3.

## modules/garden_media/medium_contract.cpp:blackbody_radiance_nits

- Planck spectral radiance, integrated from 360 to 830 nm at 1 nm steps against the CIE 1931 2° colour matching functions, times 683.002 lm/W.
- The functions are the multi-lobe Gaussian fit of Wyman, Sloan and Shirley, "Simple Analytic Approximations to the CIE XYZ Color Matching Functions", JCGT 2013.
- XYZ goes to linear sRGB (D65) with the standard matrix. Negative components clamp to 0; this happens below about 1000 K in blue.
- `blackbody_table` packs (R, G, B, kelvin) per row for a GPU lookup.

## modules/garden_media/shaders/medium_contract_inc.glsl

- `MediumParams` mirrors `MediumParamsGPU` (80 bytes).
- **Overlap.** `medium_accumulate` adds σs, σt and emission of every medium present at a point. It also adds the medium's phase lobes, weighted by the luminance of its σs at that point.
  - The phase at the point is the weighted mixture Σ w_i p_i / Σ w_i. That is exact for in-scattering from one light direction: Σ σs_i p_i = (Σ σs_i) · mixture, when weights are per channel. Using luminance weights is the approximation.
  - Up to 4 lobes are kept. A fifth merges into the lightest lobe by weighted mean g and alpha.
- **Moments.** `medium_moments` returns the phase's mean cosine g and its second Legendre moment f, for the diffusion grid: isotropic (0, 0); HG (g, g²); two-lobe HG the weighted sums of each lobe's g and g²; Draine the exact mean g(1 + α(3 + 2g²)/5) / (1 + α(1 + 2g²)/3), with f taken as its square.
- **Segment integral.** `medium_integrate` applies the exact uniform-segment integral, T · S · (1 − e^(−σt·len)) / σt. Below σt·len = 2e-3 it uses a 4-term series, so the zero-extinction limit S · len holds without a divide by zero. Transmittance updates multiplicatively.

## servers/rendering/renderer_rd/environment/media_renderer_hooks.h:MediaRenderer

- **The engine's one hook for participating media,** in the same style as `DirectResampler`. A module registers a singleton, and the forward clustered renderer calls `render` once per view.
- **When it runs:** after opaque, sky, subsurface scattering and the specular merge, and before the screen copy and the transparent pass. So refraction and screen-reading transparents see the medium.
- **When it is skipped:** MSAA, multiview and reflection probes, for now. Each needs its own composite. A view skipped for MSAA or multiview while there is media to draw prints one warning per run.
- **`MediaFrameView`** carries everything the march reads: colour, depth, the cluster and light buffers, the shadow atlas, the directional light buffer and count with the directional shadow atlas, and the fog inputs.
  - The fog inputs are the volumetric fog map, the aerial perspective texture, the water fog mask and the depth-fog parameters, so the composite can split the fog at the medium's depth.
  - The depth-fog parameters are copied from the environment the same way `RenderSceneDataRD::update_ubo` fills them.
  - Not copied: the sky-colour blend (`fog_aerial_perspective`) and sun scatter. The composite uses the plain fog light colour.
  - The ambient inputs are the scene's own: `RenderSceneDataRD::get_current_ambient()` keeps what `update_ubo` wrote for surfaces. So the media honor the ambient source as surfaces do. Disabled gives no ambient. A colour background with the background source gives the background colour times its energy. Otherwise it is the ambient colour times energy times the exposure normalization.
  - When surfaces read the sky (the sky source, or the background source over a sky background), `ambient_sky_mix` is the environment's sky contribution and `ambient_sky_energy` is the background energy times the IBL exposure normalization, the two factors surfaces put on the sky ambient. `sky_radiance` is the sky's radiance octmap, `sky_border` its border, and `world_to_sky` the inverse of the sky orientation.
  - The ambient is the fallback where DDGI has no coverage.
  - **Lamp ray inputs:** `omni_count` and `spot_count` are the entries in the omni and spot buffers this frame. `lamp_buffer` and `lamp_exclude_buffer` are `DirectShadows`' per-slot lamp data and exclude spans. They are set only when direct shadows processed this view, and stay empty otherwise, which turns the media's lamp rays off.

## servers/rendering/renderer_rd/forward_clustered/render_forward_clustered.cpp:_render_scene (Participating Media)

- **The call site.** It fills `MediaFrameView` from the render data and calls the registered `MediaRenderer` when it has work.
- **The projection** is `get_cam_projection()`, with depth correction and TAA jitter, as `DirectShadows` uses. So the view position rebuilt from depth matches the opaque pass.
- **Directional lights:** the light storage's directional buffer and shadow texture, and the frame's `directional_light_count` (set by `update_light_buffers` earlier in the frame).
- **Lamp rays:** the omni and spot counts come from `water_omni_light_count` and `water_spot_light_count`, which `update_light_buffers` writes for every view. The lamp buffer and exclude buffer come from `DirectShadows` only when `direct_shadow_slots` is valid, that is when direct shadows ran for this view. The direct shadow block runs before this call, so the lamp buffer holds this frame's slots.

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
  - The depth prepass builds its uniform set without render data; it passes that render data as `p_exposure_data`, and binding 56 takes the luminance texture `_get_display_exposure` picks for it, so the prepass and the colour pass agree on `DISPLAY_EXPOSURE`.
- The media pass (`_render_scene`, `MediaFrameView::display_exposure` and `display_exposure_texture`) takes its value and texture from it too, so the volume flames and the effect cards agree.
- It does not reuse `_get_screen_space_exposure`. That helper returns 1 and a white texture while `rendering/environment/screen_space_lighting/legacy_last_frame_source` is on (the default) and when there is no environment, which would leave the built-in wrong.
- The scene pass reads the luminance buffer before this frame's reduction swaps it, so the value is one frame old. No CPU readback.
- The scalar rides in `ImplementationData.display_exposure` (the old `aerial_perspective_pad[0]`; same size and offsets) and the texture in render-pass set binding 56.

## servers/rendering/renderer_rd/shaders/forward_clustered/scene_forward_clustered_inc.glsl:display_exposure_value

- `1 / (emissive_exposure_normalization * display)`, display = `implementation_data.display_exposure / lum`. The scene shader multiplies `EMISSION` by `emissive_exposure_normalization` afterwards, so the buffer holds `color / display` and the tonemap brings it back to `color`.
- `lum` of exactly 0 (a freshly cleared luminance buffer, read the frame it is created) counts as display 1 for that frame; any positive value is used as the tonemap uses it. A stored factor of 0 (environment exposure 0) gives 0.
- On the first auto-exposure frame of a new render buffer the luminance buffer does not exist yet at scene time, so the scene uses the manual gain for one frame.
- `MODE_RENDER_SDF` declares no set-1 textures past binding 27, so there it returns `EXPOSURE`'s value. A function, not an inline rename, keeps the material code compiling in that variant.
- Not compensated: local exposure gain, glow and night vision, which the tonemap applies after the global exposure; viewports under 8 px, where the tonemap skips auto exposure.

## servers/rendering/renderer_rd/environment/direct_shadows.h:get_exclude_buffer

- Returns the exclude spans `DirectLightTable::write_slots` builds for the lamps: a uvec2 (first material, count) per span, indexed by a lamp's `exclude` field (first span in the high bits, count in the low three). Garden media's lamp rays read it so a lamp's own shell does not shadow the light it gives a medium, as it does not for surfaces. It may be empty when no lamp has a shell; the media then bind a dummy.

## modules/garden_media/media_server.h:GardenMediaServer

- **The main-thread API for media instances,** exposed to scripts as the `GardenMedia` singleton.
- An instance has a transform, local bounds, a voxel size, a `MediumMaterial`, a source (box, ellipsoid or particle splats), a density scale and the shape noise.
- **Thread safety:** every call takes the mutex. The render thread copies the visible instances once a frame with `snapshot`, which also converts each material to a `Medium`.
- **`layout_version`** goes up when an instance is created, freed, resized or changes source. The renderer then rebuilds its brick allocation. Setting the same bounds or the same source again does not count, so a script that rewrites a medium's density, temperature or noise every frame never rebuilds the atlas or clears the splats.
- **Drawn count:** the renderer reports how many instances the last view drew, with its frame number. `get_drawn_count()` returns that count, or 0 when no view has drawn media for more than 2 frames (no work, media off, or the view skipped, as under MSAA). Probes log it to show whether a medium drew.
- **`noise_offset`** (m) is how far the instance's noise pattern has been moved. A script that integrates a changing wind sets it each frame, so the pattern follows the wind without jumping.

## modules/garden_media/media_server.h:MediumMaterial

- **The artist-facing medium,** a Resource.
- Extinction is one number in 1/m, with a tint for chromatic extinction, plus the single-scattering albedo. σs = σt·albedo and σa = σt − σs.
- Emission is a colour times energy in nits per meter.
- The phase choice and its parameters map one to one onto `Medium`.

## modules/garden_media/medium_instance_3d.h:MediumInstance3D

- **A placeable medium:** a box or ellipsoid with soft edges and scrolling fBm noise, or a particle target that garden_fx splats into.
- **Noise** lives in world space, in the instance's axes: two media with the same axes, frequency and motion see one continuous pattern where they overlap. The pattern moves by `noise_scroll` (m/s) times the renderer's clock plus `noise_offset` (m). The clock is the rasterizer's total time, the same one shader `TIME` uses: it follows the frame step, stops with it, and rolls over at `rendering/limits/time/time_rollover_secs`.
- **`set_density`** and **`set_temperature`** send only that value, so changing them each frame is cheap.
- It owns one `GardenMedia` instance from entering the world to leaving it. Its bounds are centred on the node.
- **`temperature`** (K) gives a box or ellipsoid one temperature everywhere, such as hot gas over a fire or a furnace mouth. It glows only where its material has absorption and `temperature_scale` above 0. A particle target takes its heat from the splats instead.

## modules/garden_media/media_renderer_rd.h:MediaRendererRD

- **Bricks:**
  - The atlas is a 3D RG16F texture of `atlas_bricks` slots. Each slot is 9³ texels, holding one brick of 8³ cells on a lattice.
  - R is density and G is heat, density × temperature in kK. Linear filtering interpolates both, so heat / density is the density-weighted temperature and a hot puff's rim does not cool against empty voxels.
  - Instance pages are dense in version 1: every brick of an instance's bounds gets a slot.
  - Occupancy per slot is a quarter mask plus the maximum density. Empty bricks return zero before the texture tap.
  - The layout is rebuilt only when `layout_version` changes or the visible set changes.
- **Resolve, once a frame:**
  - One workgroup per brick, one thread per stored sample.
  - Analytic sources are evaluated in place, with heat = density × `temperature`. Splat sources read the fixed-point accumulator, a uint per lattice point: density × 4096, and for a hot instance a second region of heat × 4096. Hot means a splat source whose material has `temperature_scale` above 0, the only case the march reads heat in. So a cold splat instance (steam) takes its lattice points of `splat_capacity`, exactly as before heat existed, and a hot one twice that. A cold instance has the no-slot heat offset and resolves heat 0. A material crossing `temperature_scale` 0 forces a relayout.
  - The noise and the instance density scale multiply density and heat alike, so they leave the temperature unchanged. Density takes them in the order the density-only resolve used (noise, then scale), so it is bit-identical to it.
  - The accumulator is cleared after the resolve, ready for the next frame's splats.
  - Every brick is re-resolved each frame in version 1. That is simple and lets the noise scroll; static media can skip it later.
- **Per view:**
  - The instances go to view space; boxes wholly behind the camera are dropped.
  - The rest are sorted by the distance from the camera to the nearest point of their view-space bounds, and the nearest `max_view_instances` are kept. The march keeps the first 8 boxes a pixel's ray crosses in that order, so over either cap the farthest media drop out, never a near one. The lamp and sun self-shadow marches loop over the same list, so in version 1 a medium behind the camera does not shadow one in front of it. With the sun behind the camera the 10 km sun march is where this shows.
  - Each visible instance gets view-to-box and box-to-camera-relative transforms. They are built in double precision on the CPU, so large world coordinates keep their precision on the GPU.
  - The ambient pass runs first, then the march.
- **`get_splat_target`** gives garden_fx the accumulator buffer, the instance's density and heat offsets, its lattice size and the world-to-lattice transform.
- **Settings** live under `rendering/garden_media/`: enabled, atlas size, splat capacity, step scale, steps per segment, shadow steps, transmittance cutoff, ambient scale, sun scale, area scale, instances per view, march downscale, march depth sharpness, march edge similarity and diffusion grid threads (`multi_scatter_grid_threads`, 64 to 256 in steps of 64, default 256, read when the shader is made). `area_scale` (0 to 4, default 1) scales the area lights in media; at 0 the march skips their cluster type, so a probe can turn it off between arms (the settings are read every frame), `surfel_ambient` (default on) and `surfel_ambient_range` (0.5 to 16 m, default 4), `lamp_min_radius` (0 to 1 m, default 0.1).
- **Lamp ray settings:**
  - `lamp_rays` (0 to 8, default 8) is how many lamps per medium get ray-traced visibility. 0 turns the feature off and the march keeps the shadow-atlas lookups.
  - `lamp_ray_samples` (1 to 16, default 4) is the number of jittered points per 4-voxel sub-cell per trace, each casting one ray; the visibility is the fraction that reach the lamp.
  - `lamp_ray_budget` (default 65536) caps the rays traced in one frame. The counter is cleared on the frame's first view only, so later views in the same frame draw on what is left.
  - `lamp_ray_refresh` (0 to 600 frames, default 60) re-traces each cached brick and lamp at that period, staggered by slot, so a door or a body that moves near a lamp the table does not mark is caught within a second. 0 never refreshes.
  - `lamp_ray_bias` (0 to 0.5 m, default 0.01) offsets each ray's start along the ray.
- **Lamp rays run** only when `lamp_rays` is above 0, the view has a lamp buffer (direct shadows ran, which they do at High and Reference), the frame has omni or spot lights, the ray scene is ready, and the lamp ray shader for the ray scene's mode (software or hardware) compiled. Each mode compiles the first time it is needed. If one fails, the media keep the shadow-atlas path and print one warning; the ray scene's mode is left alone. Otherwise the lamp pick pass and the lamp ray pass run before the ambient pass, inside the same "Garden Media" timestamp.
- **Lamp ray resources,** made with the device: the picks (16 uints for each of up to 256 view instances), the stamps (8 uints per atlas slot), a one-uint ray counter cleared on each frame's first view that runs lamp rays, a 16-byte exclude dummy, and two RGBA8 3D textures at twice the atlas size in bricks, so each slot has 2×2×2 texels with one lamp per channel (lamps 0 to 3 in A, 4 to 7 in B). A relayout clears the stamps before the next trace.
- **Sun inputs** (bindings 18 to 21 of the march): the directional light UBO sized like the scene's (`MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS` from the light storage, set as a shader define), the directional shadow atlas (black when there is none, which reads as lit), the 8 cloud shadow textures (white when unset) and a repeating mipmapped sampler, as `Fog` binds them. `sun_scale` 0, a missing buffer or no directional light sets the count to 0 and skips the sun.
- **Blackbody table** (binding 22 of the march): `blackbody_table(1024, 0, 6000 K)`, made once with the device. `BLACKBODY_SAMPLES` and `RendererRD::MEDIA_MAX_KELVIN` must equal `MEDIA_BLACKBODY_SAMPLES` and `MEDIA_BLACKBODY_MAX_KK` in the shader. The step is under 6 K, so the linear lookup stays within 1 % where Le climbs fastest (about 1.22× per step in red at 800 K).
- **GPU timing:** `render()` captures a "Garden Media" timestamp first, so the profiler shows the resolve, ambient and march under that name instead of the pass before it.

## GardenCore/rendering/garden_render_hooks.h:MediaRenderer.take_update

- **Fixed update rate for smoke** (setting `rendering/garden_fx/medium_updates_per_second`, 0 to 240, default 0 = every picture, values from 1 to 14 count as 15; can be changed at run-time). Above 0, `FxServer::_frame_pre_draw` steps emitters of the medium kind at most that many times per second of real time, with the held time added up, so the smoke moves at the same speed. An emitter that was switched on and off again in between still gets its step. A moving volume keeps the transform of its last splats until the next update. Below that frame rate nothing changes. Sprite and mesh emitters are still stepped in every picture.
- All medium emitters step in the same picture, because `begin_splats` empties the accumulator of all volumes. An instance with a medium emitter that waits for its preprocess starts with the next update.
- `MediaRendererRD::_resolve` leaves the bricks of splat volumes as they are when no new splats came. A change of the layout waits for the next update as well, because a new layout without splats would show empty volumes. Both waits end three updates plus 100 ms after the last splats, so smoke of removed emitters does not stay behind. One picture counts for at most one update there, otherwise a long picture would show empty volumes once. Splats of a picture without a media pass are kept for the next one.
- The march, the lamp picks, the scatter grid and the lamp rays still run in every picture.

## modules/garden_media/shaders/media_march.glsl (MODE_AMBIENT)

- **One workgroup per visible instance,** one thread per point of a 3×3×3 grid over its box.
- **Sky ambient:** each of the six axes takes the flat ambient mixed toward the sky's radiance in that direction, by the sky contribution, the way surfaces mix it. The radiance comes from the octmap's roughest level (`MEDIA_SKY_LOD`, the scene's roughness layers minus one; the layer in array mode, the mip otherwise), at bindings 23 and 24, black when there is no sky. That level is a wide lobe, so six axes give a close mean. The shader is built with `USE_RADIANCE_OCTMAP_ARRAY` when the scene renderer uses it. Without DDGI, the point keeps the six-axis mean; outdoors under the sky source, this is what lights mist and steam where DDGI does not reach.
- With DDGI, each point averages six axis lookups. DDGI stores cosine-weighted mean radiance (`ddgi.glsl` divides Σ L·cosθ by Σ cosθ), so a uniform field returns L, and the mean of six axes approximates the mean incoming radiance.
  - The isotropic in-scattering σs·L_mean uses it; the lamp terms carry the phase.
  - Where DDGI has partial coverage, the value blends to that axis's flat or sky ambient.
- Positions are camera-relative world, as DDGI expects (`rtgi.glsl` passes mat3(cam_transform) · view position).
- **Surfel GI** (`MediaRendererRD::_ensure_surfel_ambient`, `media_surfel_hit`; the GI owner's read-only OK, lighting #1043 through MC effects #146). Surfaces at the High and Reference tiers blend DDGI with surfel GI (`gi.glsl:process_gi`), and the lattice used to take DDGI only. In Vault 111's cryo room that left the steam 2 to 4 times darker than the wall behind it, because the wall's surfels carry more light than the probes.
  - With DDGI and a live surfel volume (`RB_SCOPE_SURFELS`, its UBO and buffers valid), outside a GI hold and the unshaded debug view, the ambient pass runs a separate variant, `MODE_AMBIENT` + `USE_DDGI` + `USE_SURFELS`. It is compiled on first use, so a compile failure only leaves the ambient on DDGI. Set 2 binds the surfel UBO (0), the surfels (1), the bucket offsets (4) and the cells (5), read-only. No GI file changes.
  - `surfel_lookup` rejects points off a surfel's plane, so it finds nothing for a point in mid-air. Instead, for each axis slot `a` the point walks the surfel cell grid along −a (up to 32 cells, at most 128 entries per cell, within `surfel_ambient_range`) to the first disc that faces back along +a, lies within its reach, and is not clipped there. 32 cells reach the 16 m maximum even for a medium beside the camera, where cells are 0.2 m out to about 2.5 m and 0.4 m to 5 m. A disc with no traced samples yet still ends the walk: its lookup weight is 0, so the slot stays on DDGI instead of reading through the wall. A point up to half a disc radius behind the disc's plane (a box corner against the wall) counts as on the disc, at distance 0. It then runs the unchanged `surfel_lookup` at that hit point with normal +a. A wall found along −a faces +a, so its front-hemisphere irradiance is the light arriving from +a, the same quantity as `ddgi_sample(p, a)`. Each slot takes only surfels aligned with it, and the walk stops at the first surface, so the next room is read only when the near wall has no surfels at all (unseen for the expiry window below).
  - The surfel light is 2 × the SH DC term × `ddgi.energy`. The trace stores DC = E/(2π) (uniform hemisphere rays, `ddgi_trace.glsl`), and 2·DC is `surfel_eval_irradiance` at the surfel's own normal, E/π, the unit of `ddgi_sample`.
  - The slot mixes toward it by `surfel_blend` × a fade from half the range to the range. That is gi.glsl's alpha composite of surfels over DDGI, applied per axis. Where the walk finds nothing, or the hit or point is past the surfel `max_distance`, the slot keeps its DDGI (or flat) value.
  - Surfels exist only for surfaces seen in about the last 600 frames, so a slot whose wall has been off screen that long falls back to DDGI. The steam can dim by up to a sixth per slot when its walls leave the view for that long.
  - Cost: at most 6 × (32 × 128 + 128) surfel reads per lattice point, 27 points per visible instance; the walk usually stops within a few cells.

## modules/garden_media/shaders/media_march.glsl (march)

- **The march body** is `media_march_pixel`: one pixel's ray, returning T, the fog at the representative depth, the radiance and the surface distance, or false when the ray crosses no media or gathers nothing. `media_compose` writes T·colour + (1 − T)·fog + fog.a·radiance, the composite the march has always written.
- **Per pixel at internal resolution, or per block at `march_downscale`** (1 to 4, default 2; read every frame):
  - At 1 the march (`MARCH_VARIANT_MARCH`) composes into the colour image itself, as it always has.
  - Above 1 (`MODE_MARCH_LOW`) one thread marches one pixel of each `march_downscale` × `march_downscale` block, the one at offset `march_downscale / 2`, and stores the two composite terms in two RGBA16F images owned by the view's render buffers (context `garden_media`, rebuilt when the size changes): `march_low_light` holds (1 − T)·fog + fog.a·radiance and, in alpha, the sample's surface distance (z_far on sky); `march_low_transmittance` holds T. The composite T·colour + that sum is the same one the full-resolution march writes, split so the colour image is read only once, at full resolution. Pixels with no media store T = 1 and 0.
  - The upsample (`MODE_UPSAMPLE`, full resolution) takes the four low-resolution samples around each pixel, at their real sample positions, with bilinear weights (plus 0.001) times a depth weight, 1 / (1 + `march_depth_sharpness` · |d_sample − d_pixel| / d_pixel)², then writes T·colour + the sum. Where the four samples hold no media it leaves the pixel alone. The depth weight keeps media marched to a far wall off a near pole and the other way round; at 0 it is a plain bilinear upsample. When even the closest of the four in depth is less similar than `march_edge_similarity` (0 to 1, default 0.25, about a 9 % depth difference at sharpness 32), the pixel is marched again at full resolution: a wire or post thinner than a block, or a gap in it, has no sample on its own surface. At 0 no pixel is marched again.
  - Without render buffers the march stays at full resolution.
  - The ray runs to the opaque depth, or to z_far on sky pixels. Each instance's box gives an entry and an exit, up to 8 per pixel. Instances without `MEDIA_VIEW_IN_FRUSTUM` are skipped before the box test: no pixel ray reaches a box outside a side plane, and they no longer take one of the 8 places.
  - The bounds are sorted into segments, and each segment marches only the instances whose interval covers its midpoint.
  - The step is the smallest voxel of those instances times `step_scale`, capped at `max_steps` per segment, with one interleaved-gradient-noise offset per pixel per frame.
- **Each step:**
  - sums σs, σt, emission and the phase lobes of every medium present (`medium_accumulate`);
  - for a medium with `temperature_scale` above 0, adds σa · density · Le(T) · `temperature_scale` to its emission, with T = heat / density from the atlas (Kirchhoff, as in the contract), clamped to the table's 6000 K;
  - for a medium with `display_emission`, divides its constant and temperature emission by `emissive_exposure`, so the later multiply by it cancels;
  - adds ambient in-scattering from the instance's grid;
  - adds lamp and sun in-scattering, each through `media_scatter` (multiple scattering, below).
- **Lamps:**
  - The engine clusters supply the omni and spot lights, with the same attenuation, cone and shadow-atlas lookups as `volumetric_fog_process.glsl`, at a sharper fade (20).
  - **Fog energy** (`media_march.glsl:media_lamps`, `media_ms_light`, `MODE_LAMP_PICK`; `MEDIA_FOG_ENERGY_MIN` 0.001, the volumetric fog's own cut): a light's `light_volumetric_fog_energy` scales its light in the media, and a light at or under the cut is skipped before any work, as the volumetric fog does. Before this the media ignored it, so the game's lights that ask to stay out of fog still lit and cost: Lighting's `GiMeanProxy` (one unshadowed copy of each flickering light, fog energy 0, for GI) and FO4's ambient-only lights (fog energy 0 in `Fo4LightConversion`). An unpicked, unshadowed light costs one optical-depth march per step, so with fire light flicker on the Cambridge street fires paid 31 ms of Garden_Media for 11 proxies (effects-firelight-audit1: 51.4 against 18.4 ms with flicker off).
  - Volumetric self-shadowing in version 1 is a short march toward each lamp through every visible instance (up to `shadow_steps` samples at two voxels apart). The moment shadow maps of the plan replace it in version 1.1.
  - **Shadow-ray instance reject** (`media_march.glsl:media_optical_depth`; `MediaViewInstance.bound`, filled in `media_renderer_rd.cpp` from the view-space box bounds): each visible instance carries a view-space sphere around its box (half the bounds' diagonal, widened by 0.1 % plus 1 mm against rounding). A shadow segment that misses the sphere cannot enter the box, so the instance is skipped before its 128-byte read, box transform and slab test. The result is the same; only the cost of the instances a segment misses goes down. effects-mediacost-steps1 showed the exact marches are about half of Garden_Media at a fire filling the view (8.0 ms at `shadow_steps` 8, 4.1 ms at 1).
  - **Lamp cull** (`media_march.glsl:media_lamps`, `media_sun`; setting `rendering/garden_media/lamp_cull`, 0 to 0.05, default 0.004): before a lamp's shadow lookup and optical depth, the march bounds what the lamp can add at that sample, σs × colour × attenuation × fog energy × the scatter with no optical depth (shadow and transmittance taken as 1, the sun with its real shadow). Lamps and then the sun draw on one budget, `lamp_cull` × the sample's own source (emission × exposure + ambient), passed `inout` from `media_lamps` to `media_sun`; each light whose bound (taken as a magnitude, so a negative-energy lamp counts too) still fits is skipped and spends it. So the light dropped at a sample is at most that fraction of the light already there; with ordinary positive lights it is a little darker, never brighter. It fires in flames, where the glow is far above the fire's own stand-in lights; smoke and steam have no emission, so a lamp that lights them is always above the cut and keeps its exact shadowing. 0 turns it off. With one scatter octave (the grid-lit default) the kept lamp's scatter reuses the bound's phase times exp(−τ), the same value as before.
  - **Lamp core** (`media_march.glsl:media_lamp_falloff`; setting `rendering/garden_media/lamp_min_radius`, 0 to 1 m, default 0.1, 0 turns it off): the media's lamp falloff never uses a distance below max(the lamp's own size, lamp_min_radius). The plain falloff divides by distance^decay down to 0.1 mm, so a lamp sitting inside a medium had an unbounded core, and the jittered march turned it into a grainy, blown-out disc. Vault111Cryo shows it: FO4's cryo walkway and pod-base lamps (VaultCryoLightCool01NS*, size 0.114 m, decay 2) sit 0 to 0.3 m above the floor, inside the ground vapour (effects-mistvar-pair2: luminance 0.94 with the vapour against 0.09 without, at the lamp 05318D, 1.2 m from the camera). A sphere lamp of radius r gives the same irradiance as a point lamp outside r, so clamping at its size is exact outside the bulb and bounded inside it. Used for single scattering (`media_lamps`), the diffusion grid's lamp light (`media_ms_light`) and the lamp pick score (MODE_LAMP_PICK).
  - **Traced lamp visibility:** almost no lamp has a shadow-atlas shadow, so without it a lamp behind a wall lights the steam on the other side. When lamp rays run, each step also keeps the medium with the largest density × luminance(σs) at that point, with its atlas slot and position in the brick. For an omni or spot light that the pick pass chose for that medium and whose stamp is set, the visibility texture replaces the atlas shadow: trilinear between the slot's 2×2×2 texels, clamped inside the slot so a neighbour brick never bleeds in. Any other lamp keeps the atlas lookup. A lamp with zero attenuation skips the shadow lookup, which leaves the result unchanged.
  - **Area lights** (cluster type 2, the light storage's area buffer at binding 25, its texture atlas at 26, the mipmapped clamp sampler at 24):
    - A one-sided Lambertian rectangle of radiance L gives a point the fluence L × Ω, Ω being the rectangle's solid angle (`quad_solid_angle`, Ureña et al. 2013, from `area_lights_inc.glsl`). So the in-scattering is colour × Ω × phase × window × shadow × transmittance.
    - The colour is the light's own: surfaces add colour × the LTC form factor, which makes it the panel's radiance in the renderer's units, so a medium and a wall under one panel agree. Like surfaces, this inherits Godot's area energy, flux / 2π per unit area with physical units, half a Lambertian panel's flux / π; changing that is Lighting's call, not the media's.
    - The window is the range falloff without its inverse square: `get_omni_attenuation × d²` at the distance d to the nearest point of the rectangle, the same as surfaces' `light_attenuation_ltc` (their `saturateHalf` only caps at the half-float maximum, so it is not a clamp to 1). The solid angle already falls with distance. It is computed as falloff × d^(2 − attenuation), the same value, so an attenuation above 2 near the panel cannot overflow `pow(d, −attenuation)` to infinity first.
    - Only the side the light faces is lit (`dot(direction, p − position) > 0`, as surfaces test).
    - The phase uses the mean of the four corner directions as the light direction.
    - The shadow is the paraboloid atlas lookup Godot's volumetric fog uses for area lights (`cone_attenuation` holds the inverse centre range), with the lamps' fade.
    - A textured panel tints the light by its texture at the nearest point, at the level surfaces use for their isotropic colour (distance over the panel's size).
    - The self-shadow march goes toward the nearest point.
- **Sun** (each directional light with energy above 0, times `sun_scale`):
  - The geometry shadow is the cascade lookup of `volumetric_fog_process.glsl`: the split by view depth, the shadow matrix, the reverse-Z compare as exp(min(0, z − depth) · z_range · 10), the fade to lit between `fade_from` and `fade_to`, and the light's shadow opacity. Then the cloud shadow, with Weather's cloud shadow texture, exponent, strength and plane, the same way.
  - The medium's self-shadow is the same short march as for lamps, toward the light, up to 10 km.
  - In-scattering is colour × energy × phase(l · ray) × shadow × transmittance, with l the light's direction toward the light. That is how the fog and the lamps above weight it, so a medium and the volumetric fog lit by one sun match.
  - The light's `volumetric_fog_energy` is not applied: it is a fog setting, and media follow `sun_scale` instead.
- **Multiple scattering** (`media_scatter`, the octave approximation of Wrenninge et al. 2015, "Art-directable multiple volumetric scattering", as used for Frostbite's and Unreal's clouds):
  - Every lamp, area light and sun replaces phase(θ) · exp(−τ) with the sum over octaves i = 0 … N−1 of aⁱ · phase(θ; gⁱ scaled by cⁱ) · exp(−bⁱ · τ), τ being the self-shadow optical depth toward the light.
  - Octave 0 is the single scattering of before. Later octaves stand for light that scattered more than once inside the medium: weaker (a), less shadowed (b), more isotropic (c).
  - Each octave's weight also takes the medium's single-scattering albedo ω = luminance(σs) / luminance(σt) at the step, so octave i weighs (a·ω)ⁱ: every extra bounce loses what the medium absorbs. Dark smoke and flames (low ω) gain almost nothing; steam and mist (ω near 1) gain the most.
  - Without it a dense, white medium such as vent steam (albedo 0.995) goes grey inside: single scattering lights only the shell facing the lamp, while real steam glows through by multiple scattering.
  - The settings, under `rendering/garden_media/`: `multi_scatter_octaves` N (1 to 4, default 3; 1 is single scattering only), `multi_scatter_contribution` a, `multi_scatter_occlusion` b, `multi_scatter_eccentricity` c (each 0 to 1, default 0.5). a ≤ b keeps the sum from adding energy faster than the shadowing removes it.
  - The cost is N exponentials and phase evaluations per light per step; the optical-depth march runs once.
  - Ambient in-scattering is unshadowed, so it takes no octaves.
  - A slab Monte Carlo (500k photons a case, phases isotropic, HG 0.5 and the steam two-lobe, albedos 0.9 to 0.999, thickness 0.25 to 16 mean free paths) showed the octaves wrong for thick, white media: as low as 0.001× the true multiply scattered light, and 1.25 to 2× too bright in thin wisps. With `multi_scatter_grid` on (the default) lamps and the sun take one octave and the diffusion grid below gives their orders 2 and up (`media_octaves`). Area lights keep N octaves: the grid takes no area lights.
- **Diffusion grid** (`MODE_MULTISCATTER`, run once a frame after the lamp pick and the lamp rays, before the ambient pass, one group of `multi_scatter_grid_threads` threads per visible volume, default 256, lowered to the device's workgroup limits; every loop strides by the group size, so the thread count changes only how fast it runs):
  - Each volume gets an n³ grid over its box (`multi_scatter_grid_cells` n, 4 to 16, default 12), cell size h = extent / n.
  - Inject, per cell: the mean density of 8 sub-samples; σtr = luminance(σs)(1 − g) + luminance(σa); a cell with σtr · min(h) at or under 0.05 (`MEDIA_MS_VACUUM`) is vacuum and takes no part. In a medium cell, D = 1 / (3σtr) and the δ-Eddington source Q = σs (1 − f) · F · exp(−(1 − ωf) τ), with F each picked lamp (attenuation, spot cone, traced or shadow-map visibility) plus the sun times `sun_scale`, τ the optical depth toward the light, g and f the phase's first and second moments (`medium_moments`). One buffer holds the grids (φ, D) of every visible volume, then their sources (Q, luminance σa), with −1 in place of σa marking a vacuum cell.
  - Solve −∇·(D∇φ) + σa φ = Q by red-black over-relaxation (factor 1.5, `multi_scatter_grid_iterations` sweeps, default 32), starting from zero each frame. Between two medium cells the face coefficient is the harmonic mean 2DᵢDⱼ / (Dᵢ + Dⱼ) / h²; toward vacuum or the box edge it is the Marshak boundary D / (h (h/2 + 2.131 D)).
  - Then each vacuum cell beside the medium takes the Marshak ghost value: the mean over its medium face neighbours of φ · max(1 − h / (h/2 + 2.131 D), 0), with their D. The march's trilinear sample then falls off at the medium's edge as the boundary condition does, instead of toward 0 at the vacuum cell's centre.
  - The march adds σs · ρ · (φ + g · clamp(3E · ωo, −φ, φ)) / 4π to the in-scattering at each step (`media_ms_radiance`), with E = −D∇φ from the trilinear grid and ωo toward the camera. Single scattering stays exact.
  - E · ωo is a central difference of the trilinear φ along ωo, half the smallest cell each way (`media_ms_sample` three times). The trilinear field's own derivative jumps at every cell face, and at a flame's edge, where φ falls to the Marshak ghost, those jumps drew the grid's cells as steps along the silhouette (firelight-pair5, EV 7). The difference over a fixed width is continuous, so the steps go.
  - Checked in 1D against the same Monte Carlo: rms error 0.13 (steam), 0.12 (HG 0.5), 0.08 (isotropic), worst case 0.64×.
  - With the grid on, the lamp pick takes the 8 strongest lamps in range, tracked for rays or not, so the grid's lamps stay the same when lamp rays toggle; only the first `lamp_rays` tracked lamps by score keep their direct-light slot, the others store `MEDIA_LAMP_NONE` there, and `media_lamp_rays.glsl` traces only picks with a slot: the same lamps as with the grid off.
  - Box space is taken as metric, as in the rest of the march: h, D and the gradient are in box units.
  - **Split build** (`multi_scatter_grid_split`, default on, read every frame; off runs the single kernel above): the inject runs as its own dispatch (`MEDIA_MS_INIT`), one 64-thread group per 64 cells of each visible volume, so the cells' optical-depth rays spread over the GPU instead of queueing in one group per volume. The solve and the ghost cells follow as a second dispatch (`MEDIA_MS_SOLVE`), one `multi_scatter_grid_threads` group per volume, with φ and D held in shared memory while n³ fits (`MEDIA_MS_SHARED_CELLS`: at most 14³, and no more than the device's shared-memory limit over 16 bytes; a larger grid solves in the buffer as before), written back once at the end. The cells, the update order and every sum are the same, so the grid is the same with the split on or off.
  - Skips (`media_renderer_rd.cpp:render`, `MediaViewInstance.flags`): the view list keeps every volume in front of the camera, so the pass also reached volumes off screen. Each view instance now carries `MEDIA_VIEW_IN_FRUSTUM` when its view-space box is inside the four side planes of the projection (near and far are left out so reversed Z and far clipping need no case); a volume without it returns before any barrier. This is exact: the march reads a volume's grid and transmittance cache only for samples inside that volume, and no pixel's ray reaches a box outside a side plane. A volume with no picked lamp and no directional light writes φ = 0 and returns before the inject and the sweeps; with no picks and no sun the march reads neither the grid's light nor the cache. At the Vault 111 vent the skips save little: the grid's 2.3 ms over the octave march there (steam-grid4) comes from volumes on screen.
  - **Transmittance cache** (`media_march.glsl:media_tau_store`, `media_tau_cell`, `media_tau_lerp`; buffer `lamp_tau`, binding 38): at each cell centre the pass also stores the optical depth toward each of the 8 picks and toward the first directional light (9 slots, `MEDIA_TAU_SLOTS`, rgb half floats capped at 60000, `MEDIA_TAU_MAX`); a pick out of the lamp's range stores 0. The view march reads it trilinearly in place of `media_optical_depth` for picked lamps and the first directional light; lamps the volume did not pick keep the exact march.
  - Within half a cell of the box face the lookup extrapolates linearly from the two outermost cells (u clamped to −0.5 … n − 0.5, the cell pair to 0 … n − 2), and the result is clamped at 0. Clamping to the outer centres instead gave the face that looks at a lamp or the sun the deeper optical depth of the centre half a cell inside, a dark rim.
  - Within one cell diagonal of a lamp (`MediaTauCell.near`, |extent| / n) the march keeps the exact optical depth (`media_lamps`): there τ bends too fast for a linear lerp across the cell, and the lerp darkened the medium right around a flame.
- **Composite:**
  - The representative depth is the opacity-weighted mean depth.
  - The fog to that depth is rebuilt as the scene shader builds it, in the non-legacy blend: depth fog, then aerial perspective, then volumetric fog, then the water override.
  - Then C = T·C_s + (1 − T)·F + T_f·M.
  - The write goes straight into the internal colour texture, clamped to 65504 (`MEDIA_HALF_MAX`, the largest half float), so a flame of thousands of kelvin at a low exposure cannot write Inf into the rgba16f target.

## modules/garden_media/shaders/media_params_inc.glsl

- The march's `Params` block, shared by the march, the lamp pick mode and the lamp ray shader, with `media_box_relative` (box to camera-relative world) and `media_sub_coord` (the 2×2×2 sub-cell of index 0 to 7, x fastest). It must follow `media_bricks_inc.glsl`, which defines `MediaViewInstance`. The block is 480 bytes, matching `ParamsGPU`; `multi_scatter` (the octave count, a, b and c) is followed by `march_low`, `march_depth_sharpness`, `march_edge_similarity`, `lamp_cull`, `surfel_range`, `lamp_min_radius` and 3 pad floats. `ms_grid` packs the diffusion grid: cells in bits 0 to 7, sweeps in bits 8 to 15; 0 is off.
- The lamp keys: a pick is the light's index in this frame's omni or spot buffer, with the top bit set for a spot (`MEDIA_LAMP_SPOT`); `MEDIA_LAMP_NONE` marks an empty pick.

## modules/garden_media/shaders/media_march.glsl (MODE_LAMP_PICK)

- **One workgroup of 64 threads per visible instance.** The threads split the frame's omni and spot lights between them.
- **Only lamps direct shadows owns** (bit 0 of the light's flags) are scored, unless the diffusion grid is on, which scores every lamp; their `DirectLightTable` slot is bits 1 to 16.
- **Score:** luminance of the light colour × its fog energy × the omni falloff at the distance from the lamp to the nearest point of the box (at least one voxel, so lamps inside a box rank by brightness instead of by a near-zero distance) × the spot cone. The nearest point clamps the lamp's box position to the extent, then maps it to camera-relative world, the same frame as the lamp position (mat3 of view-to-world times its view position). For a spot, the cone is evaluated at the angle to the box centre less the box's angular radius, so a cone that grazes any part of the box counts.
- **Merge:** each thread keeps its best 8 in shared memory, sorted. Thread 0 merges the 64 lists up to `lamp_rays` picks (8 with the grid on), ties going to the lower slot, and sorts the picks by slot. So a lamp keeps its pick index while the set does not change, and its cached visibility stays in the same channel.
- **Output:** `picks[v × 16 + k]` is the key, `picks[v × 16 + 8 + k]` the slot.

## modules/garden_media/shaders/media_lamp_rays.glsl

- **Dispatch:** (bricks of the largest visible instance, capped at 65535, visible instances). The workgroup loops over that instance's bricks in steps of the dispatch width, so a larger instance is still covered. Empty and unoccupied bricks are skipped, as the march never reads them.
- **Threads:** 64 per brick, 8 picks × 8 sub-cells (2×2×2 cells of 4 voxels).
- **Stamp** per slot and pick, never 0 (0 means no valid visibility). It hashes:
  - the lamp: its slot, `reset_frame`, `anchor_offset`, size, clearance, caster mask and exclude spans from `DirectLightTable`, and its range (the inverse radius from the light buffer);
  - the medium: the brick's world corner and the instance's local-to-world basis and voxel size, all from the instance's own data, so nothing depends on the camera;
  - the settings that shape a trace: `lamp_ray_samples` and `lamp_ray_bias`.
  - `reset_frame` changes when a lamp is made or hard-reset (caster mask, size, type or shells changed, or it moved past its reset distance), and `anchor_offset` whenever it moves at all. The table does not reset a lamp for a range or clearance change, so those are hashed directly: a lamp whose range grows re-traces the bricks that were out of range. A moved, turned or rescaled medium never reuses an old trace either.
- **Verdict** per pick, by the sub-cell 0 thread:
  - KEEP when the stamp matches, the lamp is not dynamic (`DirectLightTable` marks a lamp dynamic for a while after it moves or something moves within its range) and its refresh is not due (`(slot × 8 + k + frame) mod lamp_ray_refresh` is 0).
  - Otherwise it reserves 8 × `lamp_ray_samples` rays from the frame's counter: TRACE within `lamp_ray_budget`, else KEEP if the stamp matched, else DROP (stamp 0, so the march falls back to the atlas).
- **Trace:** each sub-cell thread casts `lamp_ray_samples` rays from points jittered over its 4-voxel cell to the lamp, the way `direct_shadows.glsl` `lamp_ray` does for surfaces: a cone sample toward a lamp of radius `size`, stopping `clearance` short, with the lamp's exclude spans and caster mask, through `ray_scene_unshadowed` from the anchored position (camera-relative + `camera_to_anchor`). There is no surface, so the ray direction stands in for the normal and `lamp_ray_bias` for the bias. A point beyond the lamp's range counts as visible (the march gives it no light anyway). Visibility is the fraction of rays that reach the lamp.
- **Write:** threads 0 to 7 each own one sub-cell texel and write both textures. A KEEP channel keeps its old value. Then each TRACE pick stores its stamp, and each DROP or empty pick stores 0.
- **Both modes:** built with the ray scene's stack sizes and alpha defines, plus the ray query defines for the hardware mode, like `DirectShadows`.
- **Known limits:**
  - Sample points are not kept in air. Where a medium's box crosses a wall, points inside the wall may count as blocked, darkening that sub-cell's visibility near the wall.
  - The pick set has no hysteresis. A lamp ranked about 8th can switch between traced visibility and the atlas fallback from frame to frame when its score ties another's.

## servers/rendering/renderer_rd/environment/media_renderer_hooks.h:MediaSplatTarget

- **What garden_fx needs to splat into a medium:** the accumulator buffer, the instance's offset in it, its lattice size, the world-to-lattice transform and the fixed-point scale.
- It lives in the engine hook, not in the module, so garden_fx needs no header from garden_media.
- `get_splat_target` returns false for an instance that has no splat slot this frame. A relayout clears the whole accumulator, so splats from before it never land in another instance's slot.
- **`begin_splats`** is called once a frame by the splat writer, on the render thread before it splats and before the frame draws. It takes the frame's snapshot and layout for the coming frame (`get_frame_number() + 1`), so the splats and the resolve use the same transforms and the same slots, and a relayout happens before the splats, not after them. It returns false when media are off or nothing is visible, so nothing is splatted that no resolve will read.
- Splats nobody resolved (no view drew media that frame: MSAA, multiview, a hidden viewport) are cleared by the next `begin_splats` or the next `render`, so they never pile up across frames.

## modules/garden_media/shaders/media_resolve.glsl:shape_noise

- The fBm noise is a multiplier over any density source: analytic boxes and ellipsoids, and splats. Particle smoke then gets the same small-scale breakup as a placed volume.
- `shape_falloff` is the edge falloff alone.

## servers/rendering/renderer_rd/storage_rd/mesh_storage.h:multimesh_gpu_write_begin

- **For compute writers of a MultiMesh** (garden_fx): returns the buffer, the current and previous halves (in instances) and the stride in floats, and marks the buffer set.
- It enables motion vectors when a viewport or compositor effect uses them, and flips the halves once per frame, the same rule as `_multimesh_set_buffer`. So instance motion vectors work for GPU-written particles.
- It refuses a MultiMesh that has a CPU data cache, because the cache would overwrite the GPU writes.

## modules/garden_fx/fx_assets.h:FxEmitter

- **One emitter's description,** baked to `EmitterParamsGPU` (1328 bytes) when its revision changes. The size curve and colour ramp are sampled 32 times.
- **Static and per-frame values:** the params hold only what no track can change (shape, cone, inherit velocity, turbulence scale, flipbook, colour, collision, flags, curves). Everything a track can drive goes into each step's `EmitterFrameGPU` (480 bytes): `fill_dynamic` copies the base values, the system's tracks and then the emitter's tracks change them, and `store_dynamic` packs them (variation clamps, degrees to radians, inactive modules as zero).
  - Params slots: `speed` z inherit velocity, w speed stretch; `aspect` (aspect ratio, speed-aspect ratio, low and high speed); `flipbook` (frames, fps, end frame, loop start) and `flipbook_range` (start frame, start random count, loop-start random count, fps random); `info` w packs the alignment (bits 0 to 3), the mesh emission mode (4 to 7) and the mesh velocity mode (8 to 11). The wind-litter fields fill the slots that were unwritten before (`speed` x and y, `size` x to z, `shape_extents` w, `collision` w, `motion` z and w, `rotation_axis` w); see FxEmitter::fill_params (wind litter) below. Still unwritten: `spawn_extra` w and each collider response's w.
- **Mesh shape** (`SHAPE_MESH`, FO4 NiPSysMeshEmitter): particles start on `emission_mesh` (triangle surfaces, in the emitter's own space; the converter bakes FO4's emitter-mesh node transforms in).
  - `mesh_emission`: Vertices, Face Centers, Edge Centers, Face Surface (a uniform point inside a triangle) or Edge Surface (a uniform point along an edge). Edges are each triangle edge once per surface, by vertex index.
  - `mesh_area_weighted` on (the default): faces are picked in proportion to area and edges to length, so the density is even over the surface. Off: each surface is equally likely and each element in it equally likely, Gamebryo's pick of a random mesh and then a random element. Vertices are always equally likely.
  - `mesh_velocity`: Direction aims the cone or the angles around `direction`; Normals around the surface normal at the point (the vertex normals interpolated, or area-weighted face normals when the mesh has none); Random around a uniformly random axis. FO4's Initial Velocity Type values are Normals 0, Random 1, Direction 2.
  - The bake (`get_emission_data`) runs on the main thread when the emitter's revision changes and is cached. The mesh's `changed` signal bumps the revision. It holds a header (count, total weight, floats per element), the running weights and the elements (position and normal per corner). At most 2^18 elements; more are left out with a warning.
- **Quad shape** (sprites only, FO4 NiParticlesData Aspect Ratio, Speed to Aspect): the quad width is the particle size and its height is the size times the aspect, plus the speed times `speed_stretch` (seconds). With `speed_aspect_enabled`, the aspect goes linearly from `aspect_ratio` at `speed_aspect_low` to `speed_aspect_ratio` at `speed_aspect_high`, held outside. The FO4 meaning of the aspect (height over width) needs a check against the game.
- **Alignment:** Camera (the default) faces the camera and turns by the particle rotation in screen space. Velocity (FO4's Velocity Orientation flag) makes the quad's height axis follow the particle's velocity, turned about it to face the camera; mesh particles get their Y axis along the velocity. A stopped particle falls back to sim-space up. FO4's Initial Rotation from Velocity flag is not covered.
- **Flipbook frames** (FO4 BSPSysSubTexModifier): playback runs from `flipbook_start_frame` plus a random whole number of frames below `flipbook_start_random` (or anywhere from the start to the end when `flipbook_random_start` is on) to `flipbook_end_frame` (−1 for the last frame). Past the end it wraps to `flipbook_loop_start` plus a random amount below `flipbook_loop_start_random`, or holds the end frame when `flipbook_loop` is off. In fps mode the rate is `flipbook_fps ± flipbook_fps_random` per particle; over life, the frames from the start frame to the end frame take the whole life once. With the defaults this is the old playback exactly. Explicit frame rectangles (FO4 Subtexture Offsets) belong to the material: the converter writes them into the sprite material, which indexes them by the phase.
  - FO4's Frame Count and its fudge are not described in nif.xml; the converter maps them to fps or frames once real values are read.
- **Direction modes:**
  - Cone (the default): a cone of half-angle `spread` around `direction`, uniform in solid angle.
  - Angles (FO4 NiPSysEmitter): the polar angle from `direction` is `declination ± declination_random`, the azimuth is `planar_angle ± planar_angle_random`, both uniform in angle.
  - The azimuth is measured from the emitter's local X axis made perpendicular to `direction`, turning towards `direction × X` (or from −Z when `direction` is along X). With `direction` up, X is 0° and −Z is 90°, which is FO4's X and Y after the Z-up to Y-up conversion.
- **Variation modes:**
  - Relative (the default): `speed_random`, `size_random` and `lifetime_random` are fractions, used up to 1. Speed and size are the base times (1 ± r); life is the base times (1 − r·u), one-sided.
  - Absolute (FO4 NIF amounts): value = base ± amount, uniform, symmetric for all three. Life is floored at 1 ms and size at 0. Speed may go negative, which reverses the direction.
  - The FO4 meaning of a variation amount (half width or full width) is not stated in nif.xml; the converter decides, and this mode takes the half width.
- **The birth size lives in the particle** (`spin.z` is the absolute size at birth, with its variation), so a later size change applies to new particles only. The size curve multiplies it over life, in the MultiMesh write and in the splat radius.
- **`emitter_transform`** places and aims the emission volume inside the effect (FO4's Emitter Object and node transform). It moves the emitter rows: spawn positions, the direction basis, the radial-acceleration centre and the point whose motion `inherit_velocity` follows. It does not move the collision plane or `visibility_aabb`, which stay in the effect's own space.
- **`emitter_active`** off stops spawning but lets live particles finish (FO4's saved Active flag).
- **Distance fade:** `fade_near_begin..fade_near_end` fades the emitter in and `fade_far_begin..fade_far_end` fades it out, in meters from the camera, through the instance visibility range in self-fade mode. The threshold is each pair's midpoint and the margin is half its span. Zero ends switch that side off, and a zero span gives a hard cut instead of a fade. Medium emitters have no instance, so the fade does not apply to their splats.
- **Distance LOD** (FO4's BSPSysLODModifier): between `lod_begin_distance` and `lod_end_distance`, in meters from the camera to the emitter origin, the spawn rate and burst scale linearly from 1 to `lod_end_spawn_scale`, and the drawn size of every live particle from 1 to `lod_end_size_scale` (the MultiMesh write only, through the step's `time.z`). An end distance not above the begin distance turns it off, which is the default.
  - The camera is the root viewport's current Camera3D, read on the main thread at `frame_pre_draw`, and only instances in its scenario are scaled. The editor's views are not the root camera, so the editor shows the full rate.
  - Medium emitters are left alone: their particles carry the medium's density, and their cost is the media march, not the particle count.
  - The light renderer counts from an accumulator without the scale, so a thinned effect keeps its light.
  - Settings: `rendering/garden_fx/lod_distance_scale` (default 1) multiplies both distances, and 0 turns distance LOD off everywhere. `rendering/garden_fx/lod_min_spawn_scale` (default 0.1) is the lowest spawn scale, so no effect stops emitting at the default; 0 gives FO4's exact thinning.
  - FO4 stores both distances as fractions of a reference it does not state: all 1,681 vanilla modifiers lie between 0 and 1, most at 0.1 and 0.7. The converter scales them to meters.
- `FxSystem.speed_scale` multiplies the step for every emitter of the system (FO4's update controller Frequency), on top of the instance's own speed scale.
- **`tracks`** on the emitter, and on `FxSystem` for every emitter of the system (FO4's multi-target controller), animate values over emitter time; see FxTrack.
- Every setter bumps `revision`; a structure change (capacity, render mode, alignment, mesh, material, shadows, bounds, local space) makes the server rebuild the emitter's render objects.
- Render modes: sprite (a MultiMesh of quads: camera-facing through `BILLBOARD_PARTICLES`, or velocity-aligned through the server's velocity material), mesh (a MultiMesh of the given mesh), medium (no geometry; the particles splat density into a `MediumInstance3D` set to particles).

- **`forces`** (up to 8 `FxForce`, FO4's gravity, drag and bomb modifiers, more than one per emitter): their shapes go into the params, and each step's strength (0 when off) into `force_scale` in the frame. Slot i is array entry i, so a track's `force_index` names one; a null entry is an empty slot. A force's `changed` signal bumps the emitter's revision. Over 8, the rest are warned about and not simulated.
- **`gravity_world_aligned`** (FO4's World Aligned): the built-in gravity is a world direction, turned into sim space each step, so a local-space effect keeps falling down when its node turns. For world-space emitters the sim axes are the world's, so it changes nothing.
- **`wind_influence`** (default 1, 0 or more): the share of the server's wind that this emitter's built-in drag pulls its particles towards. 0 gives the old still-air drag. An emitter without drag ignores the wind, since drag is what couples a particle to the air. It reaches the frame each step and is not trackable.
- **Inherit velocity:** `inherit_velocity_chance` (0 to 1, FO4's Chance To Inherit as a fraction) is the share of particles that inherit, and `inherit_velocity_random` varies each particle's multiplier by ± that fraction (FO4's Velocity Variation).
- **Spin and axis:** `angular_speed_random_sign` gives each particle's spin speed a random sign (FO4's Random Rot Speed Sign). Mesh particles turn about `rotation_axis` (Y by default, which is the old behaviour), or a random axis per particle with `rotation_random_axis` (FO4's Random Axis and Axis). Sprites always turn in screen space.

- **`colliders`** (up to 4 `FxCollider`, FO4's NiPSysColliderManager chain of planar and spherical colliders): a disabled or null entry is skipped and the rest are packed in order. Each collider's `changed` signal bumps the revision. They work beside the older single `collision_plane`, which still bounces only.
- **`spawn_rule`** (`FxSpawnRule`, FO4's NiPSysSpawnModifier with the Spawn on Death of NiPSysAgeDeathModifier and the Spawn on Collide of the colliders): children are spawned into the same emitter, as in FO4. `get_child_capacity` is the rule's `capacity` when the rule is enabled, has generations and a count, and something triggers it (spawn on death, or a collider with spawn on collide); otherwise 0 and no child slots are made. `get_total_capacity` is `capacity` plus that.

## modules/garden_fx/fx_collision.h:FxCollider

- **One collider** in the system's own space (the space of `collision_plane`), moved into sim space each step with the instance.
- **Plane:** the plane through the transform's origin whose normal is the transform's Y axis. `plane_size` is the full size along its X and Z axes; 0 on an axis means unbounded. FO4 gives Width and Height along an X and a Y axis; the converter builds the transform from the Collider Object and those axes. Whether FO4's Width is the full or the half size is not in nif.xml.
- **Sphere:** centre at the transform's origin, `radius` in meters. Both sizes scale with the transform and the instance (the radius by the mean axis scale).
- **Hits:** a particle collides when its step crosses the surface from the front: from above the plane to below it, inside the bounds at the crossing point, or from outside the sphere into it (a segment and sphere test, so a fast particle does not tunnel through a small sphere). A particle that starts behind the plane or inside the sphere passes through. Of all colliders crossed in one step, the earliest crossing along the step is the hit, whatever the list order. The particle is put 1 mm in front of the surface (so float error cannot leave a resting particle just behind it, where the next step's test would let it through), and its velocity split into normal and tangential parts: v = tangent · (1 − `friction`) − normal part · `bounce`. FO4's Bounce maps to `bounce`; FO4 has no friction, so the converter sets 0.
- **`die_on_collide`** kills the particle at the hit. **`spawn_on_collide`** asks the emitter's spawn rule for children at the hit point with the velocity after the bounce, but only for an impact: the normal speed into the surface must exceed twice what one step of the particle's own acceleration gives along the normal, plus 0.05 m/s. So a particle resting or sliding on a surface (which touches it again every step through the 1 mm skin) does not spawn every step, and a bouncing one stops spawning as its bounces die down. After a hit, the particle does not move further that step.
- **Bounds:** a bounded half size is at least 1e-6 m after scaling, so a plane scaled to zero on an axis is not read as unbounded.
- **GPU:** the response (bounce, friction, packed shape and flags) is in the params; the frame carries 3 vec4 per collider: centre and half X size, unit normal and half Z size, unit X axis and the scaled radius.

## modules/garden_fx/fx_collision.h:FxSpawnRule

- **Child particles,** FO4's NiPSysSpawnModifier. `spawn_on_death` spawns when a particle reaches the end of its life; a collider's `spawn_on_collide` spawns at a hit.
- **Per event:** with probability `chance`, a count drawn evenly from `count_min` to `count_max` (up to 64).
- **Generations:** normal particles are generation 0. A particle spawns children only while its generation is below `generations`, and its children are one more. FO4's Num Spawn Generations.
- **Each child:** starts at the event point with the parent's velocity times `inherit_velocity` (1 in FO4). Its direction then varies in a cone of `direction_random` degrees around that velocity (FO4's Spawn Dir Variation), and its speed by ± `speed_random` as a fraction (FO4's Spawn Speed Variation). Its life is `lifetime` ± `lifetime_random` as a fraction (FO4's Life Span and Life Span Variation), or the emitter's own lifetime draw when `lifetime` is 0. Size, spin, colour and flipbook come from the emitter's own birth draws, so children follow the emitter's curves. The child's birth size is then multiplied by `size_scale` (default 1, so FO4 effects are unchanged; not in FO4), with no extra random draw: a splash's droplets can be a fraction of the drop that made them. How Gamebryo copies the parent's colour and size into a child is not in nif.xml.
- **Draws:** the chance and count of an event are hashed from the slot, the step serial and the instance seed, so two placements of one effect do not draw alike.
- **`capacity`:** the child slots, a second ring after the emitter's own `capacity`. Children overwrite the oldest children when it is full, and events beyond the free records of one step are dropped.
- **`get_tail`:** the time children can outlive their parents (`generations` times the longest child life), added to the redraw window.

## modules/garden_fx/fx_force.h:FxForce

- **One force on an emitter's particles** (Niagara's force modules; FO4's NiPSysGravityModifier, NiPSysDragModifier and NiPSysBombModifier). `center` and `axis` are in the emitter's own space (they move with `emitter_transform`); `world_axis` takes the axis as a world direction instead.
- **Types**, by `strength`:
  - Directional: an acceleration (m/s²) along the axis. Distance for the falloff: from the plane through the centre normal to the axis (FO4 planar gravity).
  - Radial: away from the centre, negative pulls in. `symmetry` Spherical (from the point), Cylindrical (from the axis line) or Planar (from the plane through the centre normal to the axis). FO4's spherical gravity is a negative radial force; its bomb is a positive one, switched by a Force Active track.
  - Vortex: a tangential acceleration around the axis line through the centre, right-handed about the axis for positive strength (counter-clockwise when the axis points at the viewer).
  - Drag: a rate (1/s), exact e^(−rate·f·dt), on the velocity along the axis, or on the whole velocity when the axis is zero. Distance: from the centre. Drags apply after all accelerations and the built-in drag.
  - Turbulence: curl noise like the built-in one, with its own `turbulence_scale` (1/m) and `turbulence_speed` (drift, 1/s). Distance: from the centre.
- **Falloff f** at that distance: `decay` None (1), Linear (max(1 − rate·d, 0)) or Exponential (e^(−rate·d)), with `decay_rate` in 1/m. Then a `range` above zero keeps full strength out to the range and fades linearly to zero over `range_falloff` meters beyond it (zero falloff is a hard edge). Range 0 means no limit. FO4's decay formulas and whether its Range Falloff is an extra width or an end distance are not in nif.xml; the converter maps them once real field values are read.
- **Links:** the emitter keeps its own list of the forces and colliders it is connected to and disconnects exactly those on the next set, so an array edited in place leaves no stale connection.
- **GPU:** `ForceGPU`, 3 vec4: centre and packed type, symmetry, decay and flags; unit axis and decay rate; range, falloff, turbulence scale and speed. The Air Vortex type reuses the decay rate and the two turbulence slots; see FxForce::TYPE_AIR_VORTEX below.

## modules/garden_fx/fx_track.h:FxTrack

- **One animated emitter value** over emitter time, FO4's particle controllers (NiPSysEmitterCtlr, NiPSysModifierActiveCtlr and the speed, radius, life span, gravity strength, declination, planar angle and spin controllers).
- **Value:** `curve` sampled at the track time, times `value_scale`. With no curve, or one without points, the value is `value_scale`, a constant. `blend` Replace sets the target; Multiply scales it. Angle targets are in degrees, like the emitter settings.
- **Flag targets** (Emitter Active and the module Active targets) are steps, FO4's bool keys: the value is the y of the last point at or before the track time (the first point's before it), on at 0.5 or more. Multiply is an AND.
- **Track time,** after Gamebryo's controller time: t = emitter time × `frequency` + `phase`, then Loop, Reverse (ping-pong) or Clamp over `start_time..stop_time`. A `stop_time` at or below the start means the curve's `max_domain`. A zero span gives the start time.
- **Gravity Strength** Replace keeps the gravity direction and sets its length (straight down if the gravity is zero); Multiply scales the vector.
- **Force Strength** and **Force Active** drive the emitter's force at `force_index` (0 to 7); FO4's NiPSysGravityStrengthCtlr and NiPSysModifierActiveCtlr on one of several modifiers.
- **Module Active** off zeroes that module's per-frame input: gravity, drag, radial acceleration or turbulence. Spin Active off gives new particles no spin speed and stops the spin of live ones.
- Order: the system's tracks, then the emitter's, each in array order. Evaluation runs on the main thread at each step's emitter time, also through the preprocess steps.

## modules/garden_fx/fx_server.h:FxServer

- **Runs every effect instance, once a frame.**
- **Main thread, at `frame_pre_draw`:**
  - Rebuilds emitters whose structure changed.
  - Counts spawns from the rate, the burst and the accumulator, times the distance LOD spawn scale; the preprocess time runs as up to 600 steps at about 30 per second on the first frame.
  - Writes one `EmitterFrameGPU` per step: the emitter rows in sim space, the emitter velocity, the collision plane, the spawn ring range, the seed, the time (x: emitter time mod 3600 s; y: 1 while spin is on; z: the distance LOD size scale), and the tracked birth values and forces.
  - Pushes one packet and asks the render thread to run it before the frame draws.
- **Render thread:**
  - Pass 1 makes all uploads: particle and params buffers, the frame buffer, the MultiMesh write targets and the splat targets. RD refuses buffer updates inside a compute list, so nothing is uploaded in pass 2.
  - Pass 2 is one compute list in two phases. First every emitter's sim steps, with barriers only between the steps of one emitter (a pre-iterated start), and the MultiMesh write on the last step. Then one barrier, and the splat pass of every medium emitter with no barrier between splats: each splat reads only its own emitter's particles, which the one barrier orders, and the splats only add into the accumulators with atomics, so their order does not matter.
  - Why one barrier: `compute_list_add_barrier` ends the list and begins a new one. A barrier before each splat made M + 1 lists for M medium emitters, and every sim binds a writable events buffer (the shared zero-filled `dummy_buffer` when the emitter has no spawn rules) and every splat the shared accumulator, so the render graph chained each list after the last. Before the change the "Garden Fx Simulation" region measured 3.4 ms with 24 placed effects bound in Goodneighbor's 3 by 3 cells (sun pair, 28 Nov).
- **Slots:** a ring, one slot per particle, no free list. A slot keeps its index for its whole life, so its previous transform is in the same place and motion vectors are right. A newborn writes both halves.
- **Spaces:** world-space emitters simulate relative to an anchor (the first position), drawn at a translation to the anchor, so floats keep their precision near the effect. Local-space emitters simulate in the node's space and draw at its transform.
- **Seeds:** 0 on the node means a seed from the node's position, so two placements of the same effect differ but one placement repeats.
- **Time:** the step is the process step times the effective time scale (the game scale times the debugger's user scale, 0 when frozen), capped at 0.1 s, times the instance's speed scale and the system's `speed_scale`. A paused node (by the tree's pause) steps 0.
- **Colliders:** each step also carries the enabled colliders, moved from system space into sim space with the same transform as the collision plane.
- **Child ring and events:** an emitter with child slots (`get_child_capacity`) gets particle and MultiMesh slots for its own ring plus the child ring. The CPU spawns only into its own ring, so the cursor and the spawn count use the ring size (`ring` in the push constant). Binding 6 is its event buffer: a 48-byte header of 3 slots (count, child-ring cursor) and 3 record arrays of `capacity` records (position and generation, velocity; 32 bytes each). Emitters without one bind the shared zero-filled `dummy_buffer`, which also stands in for a missing emission buffer and for the instance buffer of non-writing dispatches.
- **Event steps:** each sim step has a serial (`event_step` in the push constant, counted per emitter across frames). Step i appends to record array i mod 3 (atomic count), spawns the children of array (i − 1) mod 3, and its thread 0 writes the advanced child cursor into header i mod 3 and clears the count of array (i + 1) mod 3. Each array is written, then read, then cleared in three steps in a row, with barriers between steps and between frames, so no step reads and writes the same array. Children appear one step after their event. The buffer is cleared with the particles on a reset.
- **World rows:** each step also carries the world-to-sim rotation (the sim-to-world basis, orthonormalised and transposed), which turns world-aligned axes into sim space.
- **Wind:** `set_wind` takes one world air velocity in m/s for every effect (the game passes its weather's published wind, zero indoors). Each step carries it times the emitter's `wind_influence` in the frame's `wind` row, and the sim turns it into sim space with the world rows. It is a plain member: game code sets it on the main thread, and `frame_pre_draw` reads it there. A non-finite value is refused and the last wind kept. One value covers every effect, so gusts and sheltering are the caller's.
- **Emitter velocity** for `inherit_velocity` comes from the real step, not the capped one, and is dropped above 100 m/s (a teleport). It restarts after the instance was hidden.
- **Redraws:** while a visible unpaused emitter is still spawning (an emitter with tracks counts as spawning while it emits, since a track may turn it on), or spawned within the longest life it has spawned with since the start (`get_dynamic_max_lifetime` of each spawning step: the lifetime in relative mode, lifetime + lifetime_random in absolute mode), `frame_post_draw` asks for another frame, so effects keep moving in low-processor mode and in the editor, as GPUParticles do. A finished effect stops asking. Turning emitting back on asks for one frame to restart the loop.
- **The default sprite material** keeps the instance scale (`FLAG_BILLBOARD_KEEP_SCALE`), since the particle size and aspect are in the MultiMesh transform. A sprite material of your own needs the same flag.
- **The default velocity material** (alignment Velocity, no material or mesh of its own) is a spatial shader: it takes the instance's Y column as the axis and its length as the height, the X column's length as the width, and turns the quad about the axis to face the camera (towards the camera position, or along the view direction for an orthographic projection). A velocity-aligned material of your own does the same.
- **Emission buffer** (binding 5): the mesh shape's baked points, uploaded with the params when the revision changes, freed when the bake is empty. Emitters without one bind a zero-filled dummy of their own (not the write dummy), whose zero count makes the kernel use the emitter origin.
- Collision planes are normalised before they are moved into sim space; `Transform3D::xform(Plane)` assumes a unit normal.
- **GPU timing:** the render-thread callable runs before `_draw` opens the frame with "Frame Begin", so without a timestamp of its own the sim would sit outside the frame's timed span. It captures "Garden Fx Simulation" before its uploads, which puts the sim inside the frame total under its own name.

## modules/garden_fx/shaders/fx_sim.glsl

- **Sim (one thread per slot):** spawn when the slot's ring index is in this step's range, with a sub-step age. A particle born `age` before the end of the step starts where the emitter was then (the end pose minus the emitter velocity times `age`), so a moving emitter leaves an even trail. Then gravity (world-aligned if set), radial acceleration, curl-noise turbulence, the force list's accelerations, exact relaxation towards the air under constant acceleration (fx_relax below; the air is the frame's wind in sim space plus the air turbulence and air vortices of fx_air), the force list's drags, plane collision with bounce and friction, the collider list (the earliest crossing; die and spawn on collide), and spin. A particle that reaches its life end spawns its children first when the rule spawns on death.
- **Child slots:** a thread in the child ring spawns a child when its index (from the child cursor) is below the previous step's event count. Its seed comes from the emitter seed, the event step and the child index. It shares the birth draws for spin, size and flipbook with normal particles; the inherit draws are for normal particles only. `spin.w` holds the generation.
- **Spawn order of the extra draws:** the inherit chance, the inherit variation and the spin sign are drawn last and only when in use, so effects without them keep their random sequence and look.
- **MultiMesh write:** dead slots get a zero transform. Live slots get the colour times the ramp, custom data (rotation, life fraction, flipbook phase, random), the layout `BILLBOARD_PARTICLES` reads, and a basis whose X and Z columns are the size times the curve and whose Y column is the quad height (sprites: size times aspect plus speed stretch). In velocity alignment the Y column lies along the velocity.
- **Flipbook:** the particle keeps its start frame (`extra.y`), its loop-start offset (`extra.x`) and its fps offset (`extra.w`, read only while the emitter's `flipbook_range` w is above 0, since an emitter with a resting collider keeps its rest state there); the write turns age or life fraction into a frame, wraps it into the loop range or holds the end, and writes frame / frames as the phase.
- **Mesh shape:** a binary search over the running weights picks the element, then a uniform point on it (square-root barycentrics for a face). The random draws for the mesh shape, the random velocity axis, the loop start and the fps offset happen only when those are in use, so other emitters keep their random order.
- **Splat (MODE_SPLAT):** one thread per live particle. The radius is half the particle's size in lattice points, clamped to the emitter's maximum. The kernel (1 − d²/R²)² adds fixed-point density with atomics.
- **Heat:** with `medium_temperature` or `medium_temperature_end` above 0, each voxel also gets the same kernel share times the particle's temperature in kK, linear from `medium_temperature` at birth to `medium_temperature_end` at death (a flame puff cools as it rises and mixes). It uses the same dither, so heat / density in a voxel is the density-weighted temperature of the puffs in it. Emitters at 0 K write no heat and keep their result exactly.
- **Heat limits:** both temperatures are clamped to `MEDIA_MAX_KELVIN` (6000 K, the top of the blackbody table, so nothing visible is lost) before they reach the push constants. One heat contribution is then at most 6 × 2^20 units, so heat wraps the 32-bit accumulator no sooner than density does by more than that factor. A target without a heat region (its material has `temperature_scale` 0) gets no heat writes. An emitter that sets only `medium_temperature` cools to 0 K at death and goes dark below about 700 K: set `medium_temperature_end` for a puff that dies hot.
- **Mass conservation** (`medium_conserve_mass`, on by default): the peak density is scaled by (R_birth / R)³, both radii in lattice points after the clamp, so a puff keeps its total amount as it grows (the kernel integrates to 32πR³/105). `medium_density` is then the density at birth. Off, the peak stays at `medium_density` and a growing puff gains mass.
- **Stretch** (`speed_stretch`, seconds, the same setting a sprite uses for its streak): a medium particle's kernel becomes an ellipsoid along its velocity. Its half length is R plus half the speed times `speed_stretch`, in lattice points, capped at the emitter's maximum radius. Its cross radius stays R. The peak density is scaled by R over the half length; the kernel integrates to 32πR²A/105, so the scaling moves a puff's amount along its path and adds none. At 0 nothing changes: the kernel stays the old sphere and the result is exact. A flame tongue is hot gas drawn upward by its own buoyancy. A stretched puff reads as a tongue where a round one reads as a blob.
- **Rounding:** each voxel's fixed-point amount is rounded with a hash dither (particle, age and voxel), not to nearest, so a large thin puff keeps its rim and its total in the mean instead of dropping every voxel under half a unit. One contribution is capped at 2^20 units (256 density at the 4096 scale), so a shrinking puff (ratio up to 512) cannot wrap the 32-bit accumulator unless thousands overlap one voxel.
- The size curve is sampled over its own domain (`min_domain + t · domain_range`), not over 0..1.

## modules/garden_fx/fx_instance_3d.h:FxInstance3D

- **A placed effect:** owns one `GardenFx` instance from entering the world to leaving it.
- It follows the node's transform, visibility and pause state.
- `medium_target` is resolved through the target's `get_instance()`. While it is set, the node checks it every frame (internal process) and pushes it only when it changes, so a medium that enters later, leaves and comes back, or is replaced at the same path is followed.
- `get_light_flux()` returns the instance's live luminous flux in lumens (`FxServer::instance_get_light_flux`), for a game light that stands for the effect.

## modules/garden_fx/fx_server.h:FxServer::_light_flux

The light renderer, in its aggregate form: one flux figure per instance, which the game turns into one registered light. Niagara's light renderer makes a light per particle; a few dozen sparks or flame puffs light a room as one source, and the light registry ranks, shadows and budgets lights one by one, so one light per instance is the right grain.
- **Asset** (`FxEmitter.light_lumens`, `FxEmitter.light_curve`): the flux of one particle in lumens, times the curve over its normalised age (`sample_light`, the curve's own domain as `size_curve`). 0 lumens (the default) means no light and no bookkeeping.
- **Bookkeeping on the CPU, no readback:** every frame that spawns particles adds a batch (birth time, count, lifetime, lifetime spread, variation mode) to the emitter state. Each frame sums count x lumens x curve(age / life) over the live batches, with the lifetime spread taken at four quadrature points (u = 1/8, 3/8, 5/8, 7/8) of the same rule the sim kernel uses (`fx_sim.glsl`: relative life x (1 - random x u), absolute life + (2u - 1) x random). A batch whose four lives have all ended is dropped.
- It is an expected value: particles killed early by a collider (`die_on_collide`) and child particles count as their parent's batch would. Neither is used by an emitter with a light yet.
- It follows the emitter clock exactly (the 0.1 s step clamp, speed scale, pause, preprocess), so a burst and its light cannot drift apart. A hidden or unanchored instance reports 0; `instance_restart` clears the batches.
- Re-enabling emission (`fx_server.cpp:FxServer::instance_set_emitting`) restarts the emitter clock at 0 and moves every live batch's birth back by the old clock, so particles still alive keep their age and their light instead of reading as newborn.
- **Distance LOD:** batches count from `light_accum`, the spawn accumulator without the distance LOD scale, so the light of a thinned effect is the light of the full one. Without LOD both accumulators count the same.
- The batch's lifetime spread is clamped as `fx_assets.cpp:FxEmitter::store_dynamic` clamps it for the sim: 0 to 1 in relative mode, at least 0 in absolute mode. Unclamped, a relative spread above 1 gave quadrature lives below zero, which the sim never has.

## modules/garden_fx/shaders/fx_sim.glsl:fx_relax

- **Exact step for constant forcing and linear drag (E0, always on).** With u = v − air, x = k·dt and the step's acceleration a (gravity, radial, built-in turbulence and the force list, all taken at the start of the step): u' = u·e^(−x) + (a / k)(1 − e^(−x)). It has the exact fixed point a / k at any step, so terminal speed no longer depends on the frame rate. The old order (add a·dt, then decay) settled at a·dt / (e^(k·dt) − 1): 0.92 v_t for a leaf and 0.75 v_t for lint (k = 33) at 60 Hz, and 0.55 v_t for lint at 30 Hz.
- 1 − e^(−x) is −expm1(−x). GLSL has no expm1, so below x = 1e-3 it is the series x − x²/2 (relative error under x²/6), else 1 − exp(−x).
- k under 1e-4 gives u + a·dt, which is the old path exactly for drag 0, with or without wind.
- **Change to landed effects:** every emitter with drag moves to the exact terminal speed. The old speed was x / (e^x − 1) of it with x = k·dt, so at 60 Hz the change is under 8 % up to k of about 10.4 and grows with stronger drag (25 % at k = 33). This is intended and is said at land.
- The force list's drags still run after it, unchanged.
- A float and a vec3 overload; the plate split (E1) calls both.

## modules/garden_fx/shaders/fx_sim.glsl:fx_rotation

- The one Rodrigues rotation (rows of R about a unit axis by an angle) shared by the MultiMesh write and the step. The write scales its columns by (size, height, size), as before, so mesh particles draw exactly as before.
- The step reads the plate normal as R·(0, 1, 0), the middle column (r0.y, r1.y, r2.y): the mesh's local +Y after the render rotation, at this step's angle.

## modules/garden_fx/shaders/fx_sim.glsl:fx_spin_axis

- Order: `rotation_axis_horizontal` first, then `rotation_random_axis`, then `rotation_axis`. With both random flags set, the horizontal axis wins.
- Horizontal: azimuth = hash(bits(extra.z) ^ 0x5bd1e995) · 2π, axis (cos, 0, sin). The hash is the first one the random axis already uses. Horizontal means sim-space Y up: the world for world-space emitters, the node's frame for local-space ones.

## modules/garden_fx/shaders/fx_sim.glsl:fx_angle

- **The drawn and stepped angle.** A particle is a flutterer when hash(bits(extra.z) ^ 0x68e31da4) mapped to [0, 1) is below `flutter_fraction` (params `motion` z). Its angle is spin.x + `flutter_amplitude`·sin(spin.y·age) (amplitude in `motion` w), and the step does not add spin.y·dt to its spin.x. So the birth angle is the centre of the swing and the spin speed is the swing's angular frequency.
- The others keep spin.x, as before. A resting particle uses spin.x and does not add to it, so its angle is frozen. A flutterer's angle jumps by up to the amplitude when it lands or lifts; the landing already snaps the plate flat.
- The MultiMesh custom rotation (float 16) carries this angle.
- Limit: Spin Active off stops spin.x but not a flutterer's swing.

## modules/garden_fx/shaders/fx_sim.glsl:fx_air

- **The air a particle relaxes to:** the frame wind (the server wind times `wind_influence`, turned into sim space), plus the air turbulence (E3), plus every Air Vortex in the force list (E4). Moving particles use it in the drag step; resting particles use it for scuttle and lift.
- **E3:** air += (`air_turbulence` · |wind| + `air_turbulence_floor`) · N(pos / `air_turbulence_scale`, time / `air_turbulence_time`), with N from fx_air_noise. Skipped when that sigma is 0, so the default costs nothing.
- **E4:** see FxForce::TYPE_AIR_VORTEX.
- No height profile (the wind is one value per frame, the 2 m wind), and the air does not see terrain.

## modules/garden_fx/shaders/fx_sim.glsl:fx_air_noise

- **A divergence-free velocity with about unit RMS per component.** N(p, τ) = 0.943 · [curl(p + o(i))·cos(πf/2) + curl(p + o(i + 1))·sin(πf/2)], where i = floor(τ), f = τ − i, and o(i) is a hashed offset in [0, 256)³ per time step.
- The weights do not depend on position, so the sum stays divergence-free. cos² + sin² = 1, so the variance stays the same through a blend of two independent samples. The pattern changes on the time scale T without drifting. It is continuous in time, with a kink in slope at whole τ.
- **The 0.943 factor** (`FX_AIR_NOISE_NORM`) normalises fx_curl, the curl noise of the Turbulence force. Its potential is value noise on a unit lattice with values uniform in [−1, 1] (variance 1/3) and a quintic fade s.
  - With exact derivatives: E[s'²] = 900·B(5, 5) = 10/7, and E[(1 − s)² + s²] = 0.7835 per other axis. So Var(∂n/∂x) = 2 · (1/3) · (10/7) · 0.7835² = 0.585.
  - A curl component is the difference of two independent derivatives: variance 1.169, RMS 1.081.
  - fx_curl's central difference (e = 0.1) smooths that a little. A Monte Carlo over 400 000 points with the shader's own hash gives an RMS of 1.058, 1.062 and 1.060 per component, mean under 1e-3. So the factor is 1 / 1.06 = 0.943.
- Time is the emitter time mod 3600 s, so the pattern jumps once an hour.
- Cost: two curls (36 value-noise samples) per particle step, only while E3 is on.

## modules/garden_fx/shaders/fx_sim.glsl:fx_rest_step

- **Rest state (E2) lives in `extra.w`:** −(1 + c) means resting on collider slot c, so it is −1 to −4. The particle has no spare word, and `extra.w` otherwise holds only the flipbook fps offset, which an emitter with a resting collider forces to 0 (FxEmitter::fill_params). A particle counts as resting only when the params flag `STATIC_REST` (16384) is set and `extra.w` ≤ −0.5, so fps offsets of other emitters are never read as rest.
- **Landing:** a hit on a collider with `rest` (and without `die_on_collide`; die wins) sets the state, v = 0 and pos = the hit point + normal · `rest_offset` (params `shape_extents` w). Spawn on collide is checked first, as for any hit.
- **Each resting step:**
  - It skips gravity, the force list, the old collision plane and the collider tests.
  - The normal is recomputed from the collider: the plane normal `colliders[c*3+1]`, or normalize(pos − centre) for a sphere.
  - Only with `rest_lift_wind` above 0 is the air at the particle (wind, E3 and E4) taken at all; at 0 the step costs no air lookup. The tangential air is t = air − n·(air·n) and s = |t|. Its own lift threshold is L = `rest_lift_wind` · (0.6 + 0.8·h), with h = hash(bits(extra.z) ^ 0x2f6b7a91) in [0, 1).
  - **Lift** happens on either test: s > L (the wind along the ground), or (air·n)·k > |gravity| with k the drag (`frame.forces` w), so an updraft along the normal faster than the particle's own fall speed (an E4 column or an E3 gust) picks it up even with no tangential air.
  - On lift it leaves rest (`extra.w` = 0), is put `FX_REST_LIFT_CLEAR` (0.03 m) out along the normal, takes v = 0.3·air + 0.5·n and runs the normal moving step in the same frame. The clearance is larger than one step's fall, so the same step's collider test cannot land it again at once.
  - Otherwise, with s > `rest_scuttle`·L (params `collision` w), it slides by 0.3·t·dt along the surface.
  - Either way it is put back at `rest_offset` from the surface, so it follows a moving plane or sphere.
  - Age and life run, so the colour ramp fades it as usual.
- **Leaving without lift:** a plane with bounds lets it go once it scuttles past an edge. A collider slot that no longer exists (the list shrank) frees it. Both set `extra.w` = 0 with v = 0, and it falls from the next step.
- `rest_lift_wind` 0 (the default) never lifts and never scuttles.
- **Limits:** the design assumes one rest collider per emitter. Each particle stores its own slot, so more than one works in the code, but that is untested. It is a collider plane or sphere, not the terrain. Grass versus pavement lift is not modelled.
- **Live edits:** turning `rest` on for a collider of an emitter that already has living particles makes any particle whose old fps offset in `extra.w` is −0.5 or lower read it as rest slot floor(−w − 0.5). If that slot exists, the particle is snapped onto that collider and held like a landed one until it lifts, scuttles off an edge or dies. It only happens with `flipbook_fps_random` of 0.5 or more and an edit while the effect plays; a scene that loads with `rest` already on packs the fps random as 0 before the first spawn. Turning `rest` off frees every resting particle on the next step, since `STATIC_REST` gates the read.

## modules/garden_fx/shaders/fx_sim.glsl:fx_rest_state

- Computed once per thread after the step and passed to both MultiMesh writes: (normal, 1) for a live resting particle, else 0.
- **Drawing at rest** (mesh emitters only; sprites stay camera-facing): the basis has its Y column on the normal and is turned about it by the particle's angle. The sense matches fx_rotation about +Y, so a plate resting on a level floor draws as the same mesh turned about Y. Size and height are unchanged.

## modules/garden_fx/fx_assets.h:FxEmitter::fill_params (wind litter)

- **Params slots,** all unread before this change (each one checked against every read of `params.p` in fx_sim.glsl):
  - `rotation_axis` w: `plate_drag`, written only for `RENDER_MESH` without `ALIGN_VELOCITY` and 0 otherwise. Velocity alignment draws the Y axis along the velocity and would drop the plate.
  - `motion` z and w: `flutter_fraction` and `flutter_amplitude`.
  - `size` x: `air_turbulence`. `size` y and z: 1 / `air_turbulence_scale` and 1 / `air_turbulence_time`, each floored at 0.01.
  - `speed` x: `air_turbulence_floor`. `speed` y: `rest_lift_wind`.
  - `collision` w: `rest_scuttle`. `shape_extents` w: `rest_offset`.
- **New flags:** `STATIC_ROTATION_HORIZONTAL_AXIS` 8192 and `STATIC_REST` 16384. `STATIC_REST` is set when any enabled collider of the first four has `rest`. Then `flipbook_range` w (fps random) is written as 0, so newborns start with `extra.w` = 0. One WARN_PRINT_ONCE fires when `flipbook_fps_random` was above 0.
- EmitterParamsGPU stays 1328 bytes.

## modules/garden_fx/fx_assets.h:FxEmitter.plate_drag

- **Plates (E1),** 0 (the default) is off, up to 32. It is the ratio of broadside to edgewise drag (leaves and paper 8).
- The relative air u and the acceleration are split along the plate normal (fx_rotation). The normal part relaxes at k_n = `drag`, and the in-plane part at k_t = `drag` / `plate_drag`, both through fx_relax.
- Used only for mesh emitters with Camera alignment.
- Since a turning plate is flat only at instants, the emitter's `drag` is set from the population's mean fall speed. The design's calibration is c = 1.5 for leaves, 1.45 for paper and 1.78 for flakes, on k = c·g / v_t.

## modules/garden_fx/fx_assets.h:FxEmitter.rotation_axis_horizontal

- Default false. On, each mesh particle turns about its own random horizontal axis (fx_spin_axis), for tumbling and fluttering plates. It wins over `rotation_random_axis`.

## modules/garden_fx/fx_assets.h:FxEmitter.flutter_fraction

- The share of particles (0 to 1, default 0) that swing instead of turning (fx_angle). The draw is a per-particle hash, so it is stable for each particle.

## modules/garden_fx/fx_assets.h:FxEmitter.flutter_amplitude

- The swing half-angle in radians (0 to π/2, default 0). The design uses 0.7 for leaves and 0.9 for paper.

## modules/garden_fx/fx_assets.h:FxEmitter.rest_lift_wind

- The tangential air speed in m/s at which a resting particle lifts. Each particle's own threshold is scaled by 0.6 to 1.4 from its seed. An updraft along the surface normal faster than the fall speed |gravity| / drag also lifts it (fx_rest_step). Default 0 means it never lifts or scuttles. The design uses 6 for leaves, 4.5 for paper and 8 for flakes.

## modules/garden_fx/fx_assets.h:FxEmitter.rest_scuttle

- The fraction of the lift threshold (0 to 1, default 0.5) above which a resting particle slides along the surface at 0.3 times the tangential air.

## modules/garden_fx/fx_assets.h:FxEmitter.rest_offset

- The height in meters (default 0.006) a resting particle keeps above the collider surface, so it is not buried in ground drawn a few millimeters off the collider.

## modules/garden_fx/fx_assets.h:FxEmitter.air_turbulence

- **E3,** 0 to 4, default 0. It is the turbulence intensity relative to the wind: the air gets sigma · N with sigma = `air_turbulence` · |wind| + `air_turbulence_floor` (fx_air, fx_air_noise).
- It is a velocity added to the air, not an acceleration, so it reaches a particle through its drag, and resting particles feel it too.
- The ground families use 0.2 (sigma_w about 1.25 u*, about 0.2 of the 2 m wind over short grass).

## modules/garden_fx/fx_assets.h:FxEmitter.air_turbulence_scale

- The noise cell size in meters (default 2, at least 0.01). The pattern varies on about this length.

## modules/garden_fx/fx_assets.h:FxEmitter.air_turbulence_time

- The time in seconds over which the pattern is replaced (default 1.5, at least 0.01).

## modules/garden_fx/fx_assets.h:FxEmitter.air_turbulence_floor

- A sigma in m/s that does not scale with the wind (default 0), so motes still drift in calm air or indoors (0.05 for dust).

## modules/garden_fx/fx_collision.h:FxCollider.rest

- Default false. On, a particle that hits this collider stops on it and stays (fx_rest_step) until the air lifts it or it dies.
- Response bit `COLLIDER_REST` 64, next to DIE 16 and SPAWN 32. `die_on_collide` wins, and a collider with both set does not count as a rest collider for `STATIC_REST` (FxEmitter::fill_params), so it leaves the fps random alone.
- Setting it on any enabled collider turns the emitter's flipbook fps random off (FxEmitter::fill_params).

## modules/garden_fx/fx_force.h:FxForce::TYPE_AIR_VORTEX

- **A Rankine vortex added to the air (E4),** not to the acceleration. Drag does the lifting, the centripetal slip and the throwing out of heavy bits. The acceleration loop skips this type.
- `strength` is U, the tangential air speed in m/s at the core radius. `range` is the core radius r_c (0 turns the force off), `range_falloff` is the outer radius r_out (taken as at least 1.001·r_c), and `column_height` is H. `center` and `axis` follow the other forces, with h along the axis from the centre.
- **Only for h ≥ 0 and r < r_out**, with r the distance from the axis:
  - fade = 1 − smoothstep(r_c, r_out, r), which is 1 inside the core;
  - fh = clamp(1 − h / H, 0, 1);
  - tangential speed s·min(r / r_c, r_c / r)·fade along axis × radial, where s is the step's force scale (U through its tracks). The tangential part does not fade with height;
  - inflow (inflow_speed)·|s / U|·min(r / r_c, 1)·fade·fh toward the axis;
  - updraft (updraft_speed)·|s / U|·e^(−(r / r_c)²)·fh along the axis.
- **Packing (fill_gpu, this type only):** `axis_decay` w = `column_height`. `shape` z = `inflow_speed` / |strength| and `shape` w = `updraft_speed` / |strength| (or the plain speeds when the strength is 0), so ForceParams stays 48 bytes.
  - **Strength 0:** with no track the scale s is 0 and the force is skipped. With a Replace track on a strength-0 vortex, the inflow and updraft come out as `inflow_speed`·|s| and `updraft_speed`·|s|, so they read as speeds per 1 m/s of swirl instead of absolute speeds. Give the vortex its real strength and drive it with a Multiply track, as the design does.
  - The shader multiplies both by |s|. A `TARGET_FORCE_STRENGTH` track (Replace or Multiply) then scales the swirl, the inflow and the updraft together through the same force scale. The design's on and off cycle is a Multiply track on a 0..1 curve.
  - The decay mode and rate do not apply to this type.
- A negative strength turns the swirl clockwise about the axis and keeps the inflow and updraft.
- **Limits:** no ground boundary layer (the inflow is the same down to the ground, inside the column), and no height profile for the swirl.

## modules/garden_fx/fx_force.h:FxForce.inflow_speed

- U_in in m/s at the core edge and beyond (default 0), fading over the column height. A negative value blows outwards. The design uses 1.5.

## modules/garden_fx/fx_force.h:FxForce.updraft_speed

- W in m/s on the axis (default 0), Gaussian in r / r_c, fading over the column height. The design uses 2.5.

## modules/garden_fx/fx_force.h:FxForce.column_height

- H in meters (default 4, at least 0.01), over which the inflow and the updraft fade linearly to 0.
