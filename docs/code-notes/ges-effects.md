# Effects engine modules: code notes

## modules/garden_media/medium_contract.h:Medium

- Every participating medium uses one contract: smoke, steam, dust, fire and local fog.
- Units are metres. `scattering_per_m` (σs) and `absorption_per_m` (σa) are RGB coefficients in 1/m at density 1, in the renderer's linear Rec.709 primaries; σt = σs + σa.
- `emission` is radiance added per metre of path (dL/ds) at density 1, in nits per metre, since the game runs with physical light units.
- A temperature channel adds σa · Le(T) · `temperature_scale`. That is Kirchhoff's law: an absorbing medium at temperature T emits what it absorbs. Le(T) is `blackbody_radiance_nits`.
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
- **Segment integral.** `medium_integrate` applies the exact uniform-segment integral, T · S · (1 − e^(−σt·len)) / σt. Below σt·len = 2e-3 it uses a 4-term series, so the zero-extinction limit S · len holds without a divide by zero. Transmittance updates multiplicatively.

## servers/rendering/renderer_rd/environment/media_renderer_hooks.h:MediaRenderer

- **The engine's one hook for participating media,** in the same style as `DirectResampler`. A module registers a singleton, and the forward clustered renderer calls `render` once per view.
- **When it runs:** after opaque, sky, subsurface scattering and the specular merge, and before the screen copy and the transparent pass. So refraction and screen-reading transparents see the medium.
- **When it is skipped:** MSAA, multiview and reflection probes, for now. Each needs its own composite.
- **`MediaFrameView`** carries everything the march reads: colour, depth, the cluster and light buffers, the shadow atlas, and the fog inputs.
  - The fog inputs are the volumetric fog map, the aerial perspective texture, the water fog mask and the depth-fog parameters, so the composite can split the fog at the medium's depth.
  - The depth-fog parameters are copied from the environment the same way `RenderSceneDataRD::update_ubo` fills them.
  - Not copied: the sky-colour blend (`fog_aerial_perspective`) and sun scatter. The composite uses the plain fog light colour.
  - `ambient_light` is the environment's ambient colour times energy times the exposure normalization. It is the fallback where DDGI has no coverage.

## servers/rendering/renderer_rd/forward_clustered/render_forward_clustered.cpp:_render_scene (Participating Media)

- **The call site.** It fills `MediaFrameView` from the render data and calls the registered `MediaRenderer` when it has work.
- **The projection** is `get_cam_projection()`, with depth correction and TAA jitter, as `DirectShadows` uses. So the view position rebuilt from depth matches the opaque pass.

## modules/garden_media/media_server.h:GardenMediaServer

- **The main-thread API for media instances,** exposed to scripts as the `GardenMedia` singleton.
- An instance has a transform, local bounds, a voxel size, a `MediumMaterial`, a source (box, ellipsoid or particle splats), a density scale and the shape noise.
- **Thread safety:** every call takes the mutex. The render thread copies the visible instances once a frame with `snapshot`, which also converts each material to a `Medium`.
- **`layout_version`** goes up when an instance is created, freed, resized or changes source. The renderer then rebuilds its brick allocation.

## modules/garden_media/media_server.h:MediumMaterial

- **The artist-facing medium,** a Resource.
- Extinction is one number in 1/m, with a tint for chromatic extinction, plus the single-scattering albedo. σs = σt·albedo and σa = σt − σs.
- Emission is a colour times energy in nits per metre.
- The phase choice and its parameters map one to one onto `Medium`.

## modules/garden_media/medium_instance_3d.h:MediumInstance3D

- **A placeable medium:** a box or ellipsoid with soft edges and scrolling fBm noise, or a particle target that garden_fx splats into.
- It owns one `GardenMedia` instance from entering the world to leaving it. Its bounds are centred on the node.

## modules/garden_media/media_renderer_rd.h:MediaRendererRD

- **Bricks:**
  - The atlas is a 3D R16F texture of `atlas_bricks` slots. Each slot is 9³ texels, holding one brick of 8³ cells on a lattice.
  - Instance pages are dense in version 1: every brick of an instance's bounds gets a slot.
  - Occupancy per slot is a quarter mask plus the maximum density. Empty bricks return zero before the texture tap.
  - The layout is rebuilt only when `layout_version` changes or the visible set changes.
- **Resolve, once a frame:**
  - One workgroup per brick, one thread per stored sample.
  - Analytic sources are evaluated in place. Splat sources read the fixed-point accumulator (density × 4096 in a uint per lattice point).
  - The accumulator is cleared after the resolve, ready for the next frame's splats.
  - Every brick is re-resolved each frame in version 1. That is simple and lets the noise scroll; static media can skip it later.
- **Per view:**
  - The instances go to view space; boxes wholly behind the camera are dropped.
  - Each visible instance gets view-to-box and box-to-camera-relative transforms. They are built in double precision on the CPU, so large world coordinates keep their precision on the GPU.
  - The ambient pass runs first, then the march.
- **`get_splat_target`** gives garden_fx the accumulator buffer, the instance's offset, its lattice size and the world-to-lattice transform.
- **Settings** live under `rendering/garden_media/`: enabled, atlas size, splat capacity, step scale, steps per segment, shadow steps, transmittance cutoff, ambient scale and instances per view.

## modules/garden_media/shaders/media_march.glsl (MODE_AMBIENT)

- **One workgroup per visible instance,** one thread per point of a 3×3×3 grid over its box.
- With DDGI, each point averages six axis lookups. DDGI stores cosine-weighted mean radiance (`ddgi.glsl` divides Σ L·cosθ by Σ cosθ), so a uniform field returns L, and the mean of six axes approximates the mean incoming radiance.
  - The isotropic in-scattering σs·L_mean uses it; the lamp terms carry the phase.
  - Where DDGI has partial coverage, the value blends to the flat ambient.
- Positions are camera-relative world, as DDGI expects (`rtgi.glsl` passes mat3(cam_transform) · view position).

## modules/garden_media/shaders/media_march.glsl (march)

- **Per pixel at internal resolution.**
  - The ray runs to the opaque depth, or to z_far on sky pixels. Each instance's box gives an entry and an exit, up to 8 per pixel.
  - The bounds are sorted into segments, and each segment marches only the instances whose interval covers its midpoint.
  - The step is the smallest voxel of those instances times `step_scale`, capped at `max_steps` per segment, with one interleaved-gradient-noise offset per pixel per frame.
- **Each step:**
  - sums σs, σt, emission and the phase lobes of every medium present (`medium_accumulate`);
  - adds ambient in-scattering from the instance's grid;
  - adds lamp in-scattering.
- **Lamps:**
  - The engine clusters supply the omni and spot lights, with the same attenuation, cone and shadow-atlas lookups as `volumetric_fog_process.glsl`, at a sharper fade (20).
  - Volumetric self-shadowing in version 1 is a short march toward each lamp through every visible instance (up to `shadow_steps` samples at two voxels apart). The moment shadow maps of the plan replace it in version 1.1.
  - Area lights and the sun are not in version 1. The first pair is an interior lit by lamps.
- **Composite:**
  - The representative depth is the opacity-weighted mean depth.
  - The fog to that depth is rebuilt as the scene shader builds it, in the non-legacy blend: depth fog, then aerial perspective, then volumetric fog, then the water override.
  - Then C = T·C_s + (1 − T)·F + T_f·M.
  - The write goes straight into the internal colour texture.
