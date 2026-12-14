# Lifelike real-time volumetric clouds for GardenEngine

**How to use Houdini bakes, measured against shipped and state-of-the-art methods**

*Scope.* This report audits Garden-Engine's cloud stack (`G-A-R-D-E-N/Garden-Engine@10e364f`, `main`, read-only) and the engine fork (`G-A-R-D-E-N/godot`). It compares that stack with shipped and published cloud systems and recommends an architecture.
- **Fixed constraint:** the in-game fluid solver (CloudBox) is out; Houdini bakes are the content source. Runtime simulation is acceptable only where a shipped game has proven it.
- **Not reachable from this session:** `D:\claude\weather\docs` and the bake files themselves (`res://data/weather/vdb` is not in the repo). Bake sizes are therefore taken from code paths and headers, not from the assets.
- **Evidence labels:**
  - **[shipped]**: a figure measured in a shipped title's talk;
  - **[code]**: Garden-Engine's own labels;
  - **[calc]**: my arithmetic;
  - **[est]**: an engineering estimate;
  - **[team]**: the team's own statement during this review.
  
  There is no RTX measurement of any proposed pass yet. Producing one is the first gate (§6.0).

---

## 0. Decision summary

**1. The bakes are the right content. The way they reach the screen is the problem.** The biggest realism ceilings today (§1.3):
- **C1:** the volumetric march runs per pixel, every frame, inside Godot's `sky()`, with static jitter and no temporal reconstruction. Clouds can never appear in front of distant terrain. The code's own cost labels say 5.5–8.5 ms on High and 16–27 ms on Reference (RTX 5090, 1080p).
- **C2/C3:** the Houdini bakes are *tiled*. Each tile's rotation is hashed relative to the camera, so tiles re-rotate whenever a tile edge passes the camera. Bakes also end at a fade radius (4–6.4 km fair weather, 26–38 km Cb), leaving the horizon empty.
- **C4/C5/C6:** the shader re-sculpts the bake (about 40 thresholds, colour multipliers from 0.16 to 1.96). The light march on Reference is geometric and the multi-scatter octaves are unnormalised. Bakes cast no shadow: the terrain is shadowed by a different, procedural field, and no ray-traced path (DDGI, ReSTIR GI) reads any cloud shadow at all.

**2. Recommended architecture (§5): a Nubis³-style Houdini cell library, instanced as a living population and rendered by a temporal compute march.**
- **Bake format.** Bake **per-genus cells**, not skies. The channel set follows Guerrilla's shipped Burning Shores representation for one static cloudscape: dimensional profile, detail type and density scale in BC6 (1 B/voxel) plus a BC1 SDF (0.5 B/voxel), 8 m voxels up-rezzed to "0.5 meter precision", 25 MB per cloudscape [Nubis3-2023]. Lifecycle keyframes, an ice channel and our BC7 (P, T, K, I) + ½-res BC4 SDF encoding are our additions.
- **Runtime population.** Cells are instanced on an absolute world grid into a four-level nested clipmap (50/100/200/400 m on Reference, 0–16 km high, out to 51 km). Each cell carries its own real-time birth-to-decay clock, and weather changes the *population* (birth rate, genus mix, lifetime) rather than swapping tiles.
- **Stratiform genera** (St, Sc, As, Ac, Ns, Ci) stay procedural, in the same field. They share one lighting model and one shadow.
- **Rendering.**
  - A compute march with 1 of 4 half-res pixels traced per frame, SDF skipping, and temporal reconstruction in the RDR2/UE5 style.
  - Mie phase (already in the code), Wrenninge octaves calibrated against CloudTracer with a thin-limit ramp, energy-conserving integration, Nubis³-style light grids and profile ambient, sun/moon dominant-light switching and a settlement-glow term at night.
  - A GPU-built cloud shadow fed to the existing `light_directional_set_cloud_shadow` plumbing, plus new engine work so ray-traced GI reads it.
  - A far layer with Cb column impostors out to 150–300 km.
- **Budget [est].** High on an RTX 4090 at 1440p: 0.5–0.9 ms clear, 0.9–1.55 ms with a storm in view, whose upper end is just over the 1.5 ms gate (1080p: 0.35–0.65 / 0.6–1.0). Standard at 1080p: 0.28–0.49 ms. VRAM: High 105–125 MB, Reference 175–220 MB (≤ 200 MB with library residency capped at 40 MB), Standard 37–50 MB. Disk about 0.6–1.05 GB.
- **The budget holds only with a lean march:** at most 2 clipmap-only near-field light taps per sample. Five full-detail taps push the storm raymarch (P5) alone to 1.66–2.76 ms, and a storm frame to about 1.9–3.3 ms (§5.6).

**3. Rejected, with evidence (§2, §3, §4):**
- **Full-sky VDB/3D-texture loops:** 2.6 GB per frame at 25 m over 64 km [calc]; tiles repeat about 490× across the visible sky [calc]; HZD's own attempt "fell apart when we put the clouds in motion".
- **Runtime 3D fluid simulation:** no shipped game found. HZD generated its cloud maps with a *2D* weather-simulation shader, but the sources do not establish that it ran during gameplay. That is a weak precedent, so a 2D coverage driver stays optional (Phase 3.6) and the team decides whether it meets the "proven" rule.
- **Path-traced clouds:** 61 ms for unbiased 4-spp path tracing plus denoising [Hofmann-2021] and 55–142 ms for volumetric ReSTIR (single scattering to three bounces) [VolReSTIR-2021], at 1080p on an RTX 3090; still 12–70× over budget on a 5090 [est].
- **NanoVDB / NeuralVDB as runtime formats:** NanoVDB samples through software tree walks with no hardware filtering, which a ~100-sample march multiplies (§2.4). NeuralVDB random access is 46–52× slower than NanoVDB trilinear. Both are kept as disk/interchange formats.

**4. Roadmap (§6).**
- **Phase 1:** 14 local fixes on today's code (frame-varying jitter, world-anchored tiles, consistent morph, the shader's existing split light march, a thin-limit octave ramp, a bake-driven shadow map, cloud shadow in ray-traced GI, CPU and upload hitches). Each cites a file and line.
- **Phase 2:** the compute renderer first, as a drop-in for today's fields, then the library, clipmap, up-rez and the Houdini sim production.
- **Phase 3:** ice halos, physical lightning, lit rain shafts, cloud-shadowed air rays, path-tracer integration, an optional 2D coverage driver, photo mode.
- **Ten acceptance plates.** Each has a FLIP-against-CloudTracer, stability or IoU limit; P1's were set first and the others are proposals to confirm against the G1.0 baseline.

**5. The main risk is the novel part.** Per-cell lifecycle evolution has no shipped precedent: Nubis³ voxels are "Pseudomotion Only". It is isolated behind gate G2.3, with a safe fallback: cross-fade the smooth profiles and leave the detail noise to animate. The second risk is the cost model itself: every ms figure is an estimate until gate G1.0 measures it.

**Optional input that would sharpen §2 and §5:** actual bake grid sizes, voxel sizes, frame counts and disk sizes per archetype, plus the Standard-tier target GPU. I sized everything from code paths.

## 1. Current-state diagnosis (audited on `G-A-R-D-E-N/Garden-Engine@main`, commit `10e364f`)

Paths are abbreviated: weather C# lives under `opencw/Services/Worldspace/Weather/` (Climate/, Volume/, Core/, Optics/, Regional/); `OpenCw.World/` and `scripts/` are under `opencw/`; shaders under `opencw/shaders/` (lighting/ unless stated); `data/weather/*.json` is at the repo root. "Verified" means an adversarial second reader re-opened the cited lines. Shader defaults overridden by C# at runtime are reported with their **runtime** values.

### 1.1 What actually renders, by tier

| Tier | What draws the clouds | Light march | Cost label in code |
|---|---|---|---|
| Baseline (integrated GPUs and CPU adapters, `LightingStartTier.cs:96`) | Flat 2D layer | — | none |
| Standard (default discrete GPUs unless NVIDIA desktop RTX 4090/5090 ≥ 20 GB) | Flat 2D `cloud_noise` layer at 2 km (24 km tile). `VolumetricClouds` defaults to false (`OpenCw.World/Lighting/Quality/LightingQualitySettings.Weather.cs:5`; Standard preset `LightingQualitySettings.cs:284-289`; start tier `LightingStartTier.cs:40-42,97-106`). Players can force volumetrics on (`scripts/UI/GameSettings.cs:80,745`) | If forced on: fixed 600 m light step, 12–28 steps | none |
| High (auto tier on 4090/5090) | Procedural **shaped** noise slab (`atmosphere_sky_shaped.gdshader`, `CloudShapeOptions.Port`) + 2.5D Ac/As/Ci/St/Sc slab layers. **No Houdini bakes**: `LiveClouds=false` (`LightingQualitySettings.cs:323`) | 128 view; 6 uniform near light steps over 500 m plus the CPU sun-depth table; growth 1.5 only as the fallback | "about 5.5 to 8.5 ms more each frame under a clear sky … (RTX 5090, 1080p)" (`LightingQualitySettings.Weather.cs:86`) |
| Reference | Houdini `.ocv4` bakes through `LiveCloudField` + 2.5D layers. Procedural noise is **zeroed** whenever a bake outlook is live (`cloud_live_field.gdshaderinc:538`) | 256 view / 32 light, growth 1.5 (no fixed-step or split mode written), sun-depth table **off** (`LightingQualitySettings.cs:382-389`) | "about 16 to 27 ms … clear sky, about 3 to 5 ms when overcast (RTX 5090, 1080p)" (`…Weather.cs:87`) |

The production Houdini path therefore only exists on the tier nobody gets by default, and its label ("Simulated clouds: live cumulus within about 6.4 km in clear weather … Cost not measured yet", `…Weather.cs:93`) still calls the baked path "simulated" and gives no cost, even though `:87` carries Reference timings. The abandoned CloudBox solver is still armed as a fallback provider through a `[ModuleInitializer]` (`Regional/CloudBox/Sim/Runtime/CloudBoxLiveHost.cs:116-131`); it only refuses while `VdbMode && !AllowVdbFallback`.

### 1.2 What is already good and must be kept

- **Phase function.** Octave 0 samples a tabulated Mie log-phase LUT (`opencw/data/weather/cloud_phase_mie.bin`, 512 forward + 128 backward nodes with `u=(1−cosθ)^¼` warping, `Core/Cloud/CloudPhaseTable.cs`, `cloud_volume.gdshaderinc:380-393,590`). Higher octaves use the Jendersie & d'Eon 2023 HG+Draine droplet functional form with in-house scale factors on its four parameters (g_HG ×0.995, g_D ×1.011, α ×0.593, w_D ×1.047; `CloudDropletPhase.cs:8-11`, `cloud_volume.gdshaderinc:91`; at 15 µm, α ≈ 14.8 and g_HG ≈ 0.988 instead of the paper's 25 and 0.993) plus a glory back-lobe (`Core/Cloud/CloudDropletPhase.cs:3-54`, `cloud_volume.gdshaderinc:91-93,351-378`). This is already state of the art for the single-scatter lobe.
- **Air compositing.** `SKY_AIR_SEGMENTS` integrates air in-scatter per cloud segment against the transmittance and multi-scatter LUTs and composites `p + c·(bg − q)` (`cloud_air.gdshaderinc:426-450`, `sky_cloud_volume.gdshaderinc:604-628`). Curved-shell intersection uses the atmosphere's bottom radius (`cloud_volume.gdshaderinc:291-343`, written from `AtmosphereModel.BottomRadiusKm`).
- **Camera-anchored quadratic step grid** (`cloud_volume.gdshaderinc:536-558`). It keeps samples world-stable under rotation, which is the right base for temporal accumulation.
- **The `.ocv4` bake pipeline skeleton**: lifecycle-indexed keyframes, stage descriptors, velocity-advected two-frame morph, 8³ occupancy brick mask for empty-space skipping, background inflate worker (`Regional/CloudBox/Vdb/*`, `shaders/weather/cloudvdb/vdb_morph.glsl`).
- **Engine plumbing.** A per-directional-light cloud shadow texture is already consumed by forward surfaces, froxel volumetric fog (real god rays below the cloud base), the sky and water (godot `scene_forward_clustered.glsl:1156-1160`, `volumetric_fog_process.glsl:492-494`, `sky.glsl:173-174`; `opencw/shaders/water/water_cloud_factor.gdshaderinc`). Double fogging of the sky is already prevented (`WeatherHost.cs:460` `fog_sky_affect = 0.0`; `MetFogSkyParity.cs:60`).
- **Ground truth.** CloudTracer (private `Garden-Probes`, `tests/CloudTracer*.Tests`) is a spherical-planet ratio/delta-tracking path tracer with the same Mie table. That is exactly what the acceptance plates in §6 need.
- **`CloudAsset` (GCA1)** is an already-designed per-cloud hero-stamp format with Full/Half/Quarter LODs and kinds Tower/Congestus/Anvil/Mammatus/Cb/CbAnvil (`Regional/Primitives/CloudAsset.cs:5-50`). Nothing produces or renders it yet.

### 1.3 Realism ceilings, ranked

**C1. No temporal reconstruction. Everything is full-res, every pixel, every frame, inside Godot's `sky()`.** Verified.
- The volumetric march runs per background pixel (`atmosphere_sky.gdshader:1,5`; `atmosphere_sky_body.gdshaderinc:27`). The quarter-res pass only fills the camera-to-cloud air texel (`sky_cloud_volume.gdshaderinc:320,642-661`).
- Jitter is static interleaved-gradient noise with no frame index (`atmosphere_sky.gdshader:229`). It fades to zero once steps exceed 100 m (`cloud_volume.gdshaderinc:681`), is scaled to **×0.08 in tiled bake mode** (`sky_cloud_volume.gdshaderinc:359`), and is zero in the cubemap pass. Slab-layer jitter is dead code (`float jit = 0.5 + 0.0 * ign;`, `sky_mid_clouds.gdshaderinc:373,579,629`).
- Result: wood-grain slicing through sharp bake gradients that TAA cannot converge, and a cost about 4–27× over the 1–1.5 ms target, even at 1080p on a 5090.
- Second consequence: the sky shader only shades background pixels, so clouds can never appear in front of distant terrain or far-LOD buildings, and they have no depth for reprojection or upsampling.

**C2. Baked clouds stop at the fade radius and the rest of the sky goes empty (Reference).**
- The live weight fades at 4.0–6.4 km for fair bakes and 26–38 km for tall Cb (`LiveCloudField.cs:21-26,45-46`; `cloud_live_field.gdshaderinc:181-189`).
- With flow detail on, which is every tier with bakes, procedural noise is zeroed everywhere (`cloud_live_field.gdshaderinc:538`).
- Beyond the fade there is only an 8 % copy of the same tile at 22–58 km (`:504,523`), or a deck if Cover ≥ 0.88 (`:486`). Nothing remains past 58 km except the 2.5D layers.
- Real anvils are visible from 100–200 km. A Cb that ends at 38 km is the single biggest "game sky" tell on the production path.

**C3. Bakes tile periodically with camera-relative re-rotation, so tiles pop.** Verified.
- Each tile's rotation and mirror are hashed from `ci = floor((rel + offset)/extent)`, which is relative to the camera's tile (`cloud_live_field.gdshaderinc:47-56`; offset from `LiveCloudField.cs:274-276`). Every time the camera crosses a tile edge, or the drifting tile grid (4 m/s, `VdbCloudSource.cs:18`) carries a tile edge past the camera (every 12.8 km ÷ 4 m/s ≈ 53 min for a static camera), every visible tile re-rotates in one frame.
- Advection clamps instead of wrapping (`vdb_morph.glsl:44-45`), so edges break periodicity.
- The world-anchored isolated-cell path has no production writer. `LiveCloudField.IsolatedCell` is set only in tests; `CloudVolumeHost.cs:933` writes a different struct field.

**C4. The shader re-sculpts the Houdini result, so the bake is not WYSIWYG.**
- σ below ~0.8 km⁻¹ is removed and the ramp to 10 km⁻¹ is squashed (`cloud_live_field.gdshaderinc:421-423`).
- Procedural carve erodes the shell wherever 0.42–2 km tiling noise exceeds ~0.55 (`:428-435`).
- Bases are cut to `BaseM + 0.06 km` (`:316-317`), extinction is capped at 280/115 km⁻¹ (`:463`), and roughly 40 thresholds keyed on descriptor Base/Top/Cover switch between cumulus, Cb, stratus and cirrus looks (`:300-463`).
- Lit radiance is then multiplied by altitude-band colour factors from 0.16 to 1.96, independent of sun angle (`sky_cloud_volume.gdshaderinc:487-489`; `cloud_live_field.gdshaderinc:597-642`).
- Artists cannot iterate in Houdini and trust what they see in game.

**C5. Light transport on bakes is a geometric light march with heuristic ambient and multiple scattering.** Verified.
- **Sun transmittance:** on Reference, 32 light steps with growth 1.5 (`cloud_volume.gdshaderinc:28,509-516`), because Reference leaves `CloudLightStepMeters` at 0 and no C# writes the split-mode uniforms. The shader also has a fixed-step mode (C#-driven via `CloudLightStepMeters`; Standard uses 600 m, the unused `HighAccurateLight` preset 400 m with 16–32 steps, `LightingQualitySettings.Weather.cs:76-82`) and an unused near/far split mode (`cloud_light_split_km`, `cloud_light_far_steps`, `cloud_light_far_taps`, `cloud_volume.gdshaderinc:29-31,482-508`). For a 22 km sun path the first step is 2.5 cm, about 24 of 32 steps fall inside the first kilometre, and the last step is D/3 ≈ 7 km with one unjittered tap.
  - Cores and anvils at σ 100–280 km⁻¹ get a 6–8-tap optical-depth estimate, which causes light leaks and banding.
  - The CPU sun-depth table cannot help bakes: it is built from the procedural `CloudVolume` (`Optics/CloudSunDepthPublisher.cs:80-84`), so skipping it inside the bake (`cloud_volume.gdshaderinc:470`) is correct today.
- **Multiple-scattering octaves are unnormalised:** total weight 1.75 for storm/congestus (3 octaves, 0.5/0.5/0.5) and 2.24 for fair weather (4 octaves, a=0.46, b=0.62, c=0.56) (`CloudVolumeHost.cs:580-586`; `cloud_octave_normalise=false`, `cloud_volume.gdshaderinc:44`). Thin edges are over-bright and deep cores are ambient-only.
- **Ambient:** an 8-tap sky-view-LUT average (`sky_cloud_volume.gdshaderinc:189-206`), occluded by `exp(−0.5·τ_sun·max(sun.y,0.25))`, which is the **sun-direction** optical depth, not sky visibility. The occluded part is replaced by grey luma (`cloud_volume.gdshaderinc:747-748`). Height visibility `0.35 + 0.65·h` uses a noise-driven pseudo-height that can leave [0,1], making ground bounce negative (`cloud_live_field.gdshaderinc:547-595`; `cloud_volume.gdshaderinc:754`).
- **Two-stream deck top-up:** reads the *procedural* CPU thickness map, not the bake (`sky_cloud_volume.gdshaderinc:264-306`).

**C6. Baked clouds cast no shadow, and no ray-traced path reads any cloud shadow.** Verified.
- Terrain, water and fog god rays read `CloudShadowMap`, which is built on the CPU from the procedural `CloudVolume` (`WeatherHost.cs:737-748`; `Volume/CloudShadowMap.cs`). `BuildMedium`/`KeyForMedium` have no callers (`CloudShadowMap.cs:75-87`).
- Cloud ground irradiance in the sky shader uses a separate scalar, `sky_cloud_shadow` (`sky_cloud_volume.gdshaderinc:240`), from `CloudField.SkyShadow` (`Climate/WeatherBlend.cs:196`).
- DDGI probe rays and the ReSTIR GI path have no cloud term: both light their hits through `ray_scene_direct_light` (godot `ray_scene_inc.glsl:864,926-931`; `ray_scene_hit_shade_inc.glsl:49`; `restir_gi.glsl:1070,1073,1452`). The only hook, `MODE_LIGHT_QUERY` (`ddgi_trace.glsl:575-576`), is never used by Garden-Engine. GI bounce light therefore ignores clouds entirely.
- Under a baked supercell the ground is lit by a different random field.

**C7. Morph artifacts.** Verified.
- `sampleMorph` displaces with linear t but blends with `smoothstep(t)` (`vdb_morph.glsl:44-49,69-70`), so the advected images and their weights disagree. Velocity is sampled Eulerian at x from frame A only. That gives double images whenever cells grow or rotate.
- Fair-pack stamps carry fixed A/B blend overrides that jump at every keyframe advance (`VdbCloudVolume.cs:124-131`; `vdb_morph.glsl:85`).
- Supercell swirl wraps at 2π (`VdbCloudSource.cs:389`). The lifecycle wraps backward from 1 to 0 with no external phase (`VdbCloudVolume.cs:429`).

**C8. Storage precision and residency.**
- R8 extinction is linear over `MaxExtinction·92` (`cloud_live_field.gdshaderinc:397`; `VdbCloudSource.cs:225`). At MaxExt = 4 that is 1.44 km⁻¹ per code, so thin wisps, anvil outflow and virga (1–10 km⁻¹) get about 7 levels and contour.
- Three dense RGBA8 3D textures are live (12 B/voxel × the loaded asset's scaled grid). At the 1024×1024×256 cap that is about 3.2 GB VRAM, though no tier enables the `_1024` assets (`CloudLiveVdbUltra1024` defaults to false, `LightingQualitySettings.Weather.cs:30`).
- Every keyframe advance re-uploads **both** slot textures (frame A moves out of slot B, so both slots change), plus A's velocity, on the render thread: about 268 MB plus velocity at 512×512×128 (`VdbCloudSource.cs:636-652`). There are no mips.

**C9. Genus-blind procedural sky (High and Standard).** Verified.
- One 1.5–4.0 km slab with edge profile (0, 0.04, 0.08, 1.0) is used for every weather (`Climate/CloudProfileFromWeather.cs:47-62`; `Climate/CloudShapeOptions.cs:7-16`). Weather moves only Coverage and ExtinctionPerKm (`Climate/WeatherBlend.cs:9-16,49-59`).
- `data/weather/cloud_genera.json` and `cloud_families.json` are loaded by nothing.
- The weather map is 256² value noise on a 24 km periodic tile (`Climate/CloudField.cs`), so it repeats about 9× to a 225 km horizon. Shape noise is 128³ RGBA8 with no GPU mips and no curl noise (`Climate/CloudNoise.cs:15-71`; `CloudNoiseTexture.cs:21`).
- `cloud_opacity_curve` zeroes α < 0.2 (`sky_cloud_volume.gdshaderinc:308-312,446`).

**C10. Air, haze and layers are not cloud-shadowed and are hand-tinted.**
- The air in-scatter along the view ray has no cloud shadowing. The sky shows a procedural sin-sum fan instead of shafts (`sky_weather_optics.gdshaderinc:28-96`), and a scalar `sky_cloud_shadow` dims everything (`atmosphere_sky_body.gdshaderinc:22`).
- The 2.5D slab layers use view-ray transmittance as a sun-shadow proxy, then multiply again (`sky_mid_clouds.gdshaderinc:370`; `sky_cloud_volume.gdshaderinc:579-583,595,620`). They clamp the sun path at `max(sun.y, 0.24)` and add hard-coded warm tints of about (1.5, 0.8, 0.5) on top of LUT-reddened sunlight (`sky_mid_clouds.gdshaderinc:375,411,462,525,732`). This double-reddens sunsets.
- Rain shafts are never sun-lit: they are ambient luma × 0.14–0.36 (`sky_cloud_volume.gdshaderinc:425,599`).

**C11. CPU hitches and mirror code.**
- Five `CloudField` builds run on the main thread (`CloudVolumeHost.cs:538-543`). `new CloudVolume()` re-bakes the noise without the disk cache in four places (`Volume/CloudVolume.cs:31-32`; `RegionalShapeSampler.cs:17`).
- The shadow map uses an uncapped `Parallel.For` (`CloudShadowMap.cs:146`). The rebuild key grid snaps the sun to 0.643° cells and rebuilds once it moves 0.354° from the published cell centre, i.e. about every 0.64° of sun elevation (`Core/Cloud/CloudKeyGrid.cs:10-15,55-63`; `CloudShadowMap.cs:196-209`). Each sun-depth publish leaks an `ImageTexture3D` until GC (`Optics/CloudSunDepthPublisher.cs:139`).
- The C# `CloudVolume` is a hand-maintained copy of the shader density, which is why nothing CPU-side can see the bakes.

**C12. No edge/crevice contrast term.**
- Nothing models the in-scatter build-up below cloud surfaces that HZD called the "powdered sugar" look: thin sun-facing edges read darker and crevices lighter, because "the deeper you are in the surface of a cloud, the more potential there is for gathered light" [HZD-2015]. Edge and crevice contrast today comes only from the geometric light march, so sunlit billows read flat.

---

## 2. Houdini bakes: what they can and cannot do

The team already uses Houdini bakes, and the in-game fluid solver (CloudBox) was dropped. That is the right call: §3.3 finds no shipped game running a 3D cloud fluid solver at runtime. The question is not *whether* to bake, but **what to bake and how the runtime uses it.** Five options are scored below. Figures marked [calc] are my arithmetic; everything else is cited.

### 2.1 Where Houdini genuinely wins

Convective clouds have structure that comes from buoyancy, entrainment and shear acting together over kilometres:
- turrets that share a common updraft;
- flat condensation bases;
- cauliflower lobes that get smaller toward the edges;
- anvils sheared downwind;
- overshooting tops and mammatus.

Procedural noise gives statistically uniform detail with no km-scale coherence. That is the "cotton-ball" look, and it is what Guerrilla moved away from for *Burning Shores*. Nubis³ grows clouds with Houdini's fluid solver, composites them into "Frankencloudscapes", and samples the voxel grid at render time. The deck's own verdict on the voxel method is "Freeform Modeling: Yes … Potential for Growth: Very Yes" [Nubis3-2023].

So Houdini should own the **macro silhouette** of convective genera, and nothing else.

### 2.2 Option A: full-sky tiled VDB / 3D-texture loops. **Verdict: a trap.**

**Memory.** Guerrilla's own table [Nubis3-2023] puts explicit density for one 4 × 4 km map at 1 m (4096×4096×512) at **17.2 GB uncompressed and 4.29 GB in BC4**, with dense-grid sampling at **30+ ms** at 960×540. Scaled to a real sky [calc]:

| Field | Voxels | Per frame (BC7, 1 B) | Per frame (RGBA8 today) | 64-frame loop (BC7) |
|---|---|---|---|---|
| 64 × 64 × 10 km at 25 m (today's `.ocv4` density) | 2560×2560×400 = 2.6 G | 2.6 GB | 10.5 GB | 168 GB |
| 64 × 64 × 10 km at 50 m | 1280×1280×200 = 328 M | 328 MB | 1.3 GB | 21 GB |
| One 12.8 km tile at 25 m (today's minimum extent) | 512×512×400 = 105 M | 105 MB | 420 MB | 6.7 GB |
| Today's cap, 1024×1024×256 | 268 M | 268 MB | 1.07 GB (× 3 resident = 3.2 GB) | — |

**Repetition.** A cloud layer at 2 km is visible to about √(2·6371·2) ≈ **160 km** [calc]. A 12.8 km tile therefore repeats about 12 times along one line of sight and fills the visible disc about **490 times**. Four rotations times two mirrors give only 8 variants, so each variant appears about 60 times across the whole sky, about 15 times in one 90° view [calc]. Today's camera-relative re-hash (ceiling C3) also makes them all re-rotate in a single frame.

**Bandwidth** [calc]. A 6.7 GB loop cannot be resident, so it streams 105 MB per keyframe (about a 4 ms PCIe burst at 25 GB/s, plus today's render-thread upload, ceiling C8). Sampling two RGBA8 keyframes costs 230 k rays × 100 samples × 8 B = 184 MB per frame, about 11 GB/s at 60 fps, before any noise or lighting fetches.

**Loop seam.** A Pyro sim is not periodic in time, so frame 63 → 0 needs a cross-fade window, which reads as a visible "breathing" cycle every loop.

**Weather.** A loop is one weather state. Six states (clear, fair Cu, congestus, overcast, storm, radstorm) need 30 directed transitions [calc]. Each is either a multi-GB sequence or a hard swap, which is what the code does today (ceiling C2/C7).

**Precedent.** Guerrilla tried this for HZD in 2015: tiling 3D textures from Houdini sims "fell apart when we put the clouds in motion", and every asset approach failed because "none of the solutions made the clouds evolve over time" [HZD-2015].

**Detail.** Even at 25 m a voxel is about 31 pixels wide at 1 km on a 1440p screen with a 60° vertical field of view (pixel footprint 0.80 m at 1 km [calc]). Raw density is blobby up close no matter what. Nubis³ needed 8 m voxels *plus* noise up-rez to reach "0.5 meter precision".

### 2.3 Option B: Houdini hero-cell library + dimensional-profile up-rez. **Verdict: the winning path.**

This is Nubis³'s shipped representation [Nubis3-2023], extended from one static cloudscape to an instanced population:
- **Bake** a smooth dimensional profile P, a detail type T and a density scale K, plus an SDF, per genus and per lifecycle keyframe. Nubis³ shipped BC6 (1 B/voxel) + BC1 (0.5 B/voxel); we use BC7 with ice in alpha + a ½-res BC4 SDF (§5.2).
- **Up-rez** at runtime with a 128³ 4-channel noise. Nubis³: 8 m voxels reach "0.5 meter precision", and up-rez "avoids a memory bottleneck".
- **Cost** (shipped; hardware not stated, PS5 inferred): 2.2–4 ms at 960×540 for a flyable hero cloudscape; 2.1 ms in 40/60 Hz mode with the near/far split. That is *hero* content seen from inside; an ordinary sky costs far less (Nubis Evolved: 0.33–0.43 ms [NubisEvolved-2022]).
- **Memory**: 25.166 MB per 4 × 4 km cloudscape (shipped). Our library estimate is about 0.6–1.05 GB on disk and 2–58 MB resident depending on tier and weather (§5.2).
- **What it fixes**: it gives the macro silhouette, P keeps erosion inside the authored shape (ceiling C4), and T replaces the ~40 hand-tuned thresholds.
- **What it cannot do**: true evolution. Nubis³ rates the voxel method "Pseudomotion Only". Our answer is **population dynamics** (§5.3): every instance runs its own birth-to-decay keyframe clock, and weather sets birth rate, genus mix and lifetime. **That part has no shipped precedent and is the main risk** (Phase 2 gate G2.3).

Why it beats pure procedural: Nubis Evolved modelled its superstorms procedurally (superstorm NDFs on the vertical-profile path, a gradient-plus-cirrus-NDF anvil and a rotating mesocyclone) at ≤ 2–3 ms on PS5; its hand-placed "envelope" models were for orographic clouds only [NubisEvolved-2022]. Procedural storms are therefore possible. The case for bakes is turret- and billow-scale convective structure that shares one updraft, not anvils as such. With a profile, the same erosion noise makes billows on a growing turret and wisps on a dissipating outflow, because T tells it which.

### 2.4 Option C: sparse VDB / NanoVDB on the GPU. **Verdict: interchange format only.**

- **Compression.** NanoVDB's Fp4/Fp8/Fp16/FpN typically cut memory 4–6×. The format also "rarely exceeds 6×" when low noise is needed [NanoVDB-2021; NeuralVDB-2024].
- **What the literature says.** In one peer-reviewed A100 path-tracing study, the authors' own lossy VDB encoding (not NanoVDB's Fp4–FpN) ran 5–26 % fewer fps than dense CUDA textures on single-GPU datasets. On the only cloud (WDAS) the gap was 5 % (25.4 vs 24.2 fps), and on a dataset that needed 3 GPUs dense, VDB was 1.9× faster; the authors call the overhead "little" [Zellmann-2025]. Quantised NanoVDB was 10–30 % faster than uncompressed NanoVDB [NanoVDB-2021].
- **Why it still loses for us: no hardware filtering in a long march** [calc]. A path tracer takes a few samples per ray; our march takes ~100. 230 k rays × 100 samples × 8 software taps = 184 M voxel reads per frame, against about 23 M hardware-filtered fetches for the clipmap. That is ≥ 2× the P5 cost [est], and Zellmann et al. did not measure this case.
- **HDDA** (NanoVDB's hierarchical DDA) skips only whole empty 8³ leaves, i.e. 400 m at 50 m voxels. That is coarser than SDF stepping, which skips by the exact distance to the surface.
- **Hardware RT.** `rayQueryEXT` would need the cloud bricks as procedural AABBs in a TLAS, which contradicts keeping clouds out of the BVH (§5.6), and it returns only the interval that the SDF/brick skip already provides.
- **Better choice** [est]: a dense camera-centred clipmap like the one in §5.2 is likely faster on a GPU. UE5's Sparse Volume Textures ship the page-table design at 2–3 lookups per sample [UE-SVT], but no source compares it with NanoVDB.
- **Use NanoVDB/OpenVDB** as the Houdini export format and offline tool format.

NeuralVDB: its storage configuration is about 60× smaller (Disney Cloud 1.5 GB → 25 MB) but "too slow for real-time"; its random-access configuration compresses leaves only about 16× and still samples **46–52× slower than NanoVDB trilinear** (Disney Cloud 0.533 vs 24.6 ms; Bunny Cloud 0.217 vs 11.3 ms) [NeuralVDB-2024]. Use it only as a download or archive codec that is decoded at install time.

### 2.5 Option D: baked lighting (multi-scatter, AO, optical depth). **Verdict: bake only the view- and sun-independent part.**

- **Pre-lit volumes fix the time of day.** Lighting baked per instance is also wrong as soon as instances shadow each other or rotate.
- **Precedent.** HZD 2015 modelled clouds "as polygons from our fluid simulations", baking lighting "using spherical harmonics", which "only worked for the thick clouds and not whispy ones" [HZD-2015].
- **Directional optical-depth bakes** (for example 6 directions or L1 SH of τ per voxel) cost 4–9 channels and still miss inter-cloud shadowing. Budget [calc]: 6 directions × 1 B = 6 B/voxel, about 5.6× the whole (P, T, K, I) + ½-res SDF payload (1.06 B/voxel), so roughly 3–5 GB of disk and 5–6× the residency.
- **What Nubis³ does instead.** The baked **dimensional profile** serves as a lighting proxy: ambient = `pow(1 − P, 0.5)·exp(−summed_ambient_density)`, and multi-scatter uses P too. Sun-dependent optical depth comes from a runtime light grid of summed density, which costs "0.1 to 0.2ms every 8 frames"; the deck's tables show 20–39 % render-time savings [Nubis3-2023].
- **So:** bake P (which serves erosion, ambient and multi-scatter alike) and compute τ_sun and τ_up at runtime from the composed field.

### 2.6 Option E: Houdini flow fields driving procedural density. **Verdict: optional, last.**

- **No verified source** describes shipped velocity-advected in-betweening of baked cloud frames, or baked 3D velocity driving runtime cloud density.
- **What has shipped** is curl-noise distortion "to fake fluid motion" [HZD-2015] and Nubis³ pseudomotion.
- **Our own morph** (`vdb_morph.glsl`) already shows the failure modes: one-sided displacement and a blend weight that does not match the advection weight (ceiling C7).
- **Plan.**
  - Ship a P cross-fade first. Because detail is added after the blend, cross-fading smooth profiles does not double-image the way cross-fading raw density does.
  - Keep the bidirectional V± fields as an A/B experiment (gate G2.3). Budget [calc]: V± at ¼ res per axis in RGBA8 adds about 12 % to the library (0.125 B on 1.06 B/voxel).
  - Use 2D flow, from the synoptic wind and the storm outflow, only to advect the weather map and the instance positions.

### 2.7 What this means for the existing `.ocv4` assets

None of the Houdini work is wasted:
- The nine assets (`storm_supercell_lifecycle`, `storm_squall_line`, `storm_hurricane_eyewall`, `storm_summer_pulse`, `storm_noreaster_front`, `storm_radstorm_tower`, `storm_nimbostratus_overcast`, `storm_multicell_cluster` and `fair_cumulus_pack`, all `.ocv4`; `VdbCloudVolume.cs:533-540`, `VdbCloudSource.cs:62`) convert to `.gcl` v2 offline (§5.8, step 7). The nimbostratus overcast is stratiform and can move to the procedural layers instead. P, K and the SDF come from R; T comes from 1 − A; ice comes from G.
- Their lifecycle descriptors (stage windows such as CuCongestus 0.25–0.45 and MatureCbIncus 0.55–0.73) become the instance keyframe tables.
- The real changes are in how bakes reach the screen:
  - stop tiling them;
  - stop re-sculpting them in the shader;
  - stop storing raw linear density in RGBA8;
  - stop gating them to the Reference tier.

Re-simulation is needed for the cumulus genera (today 5 shrunken, max-composited stamps in `fair_cumulus_pack`), the two Cb incus cells and the mammatus/lenticular patches. Those should be baked as individual cells at 15–30 m (Cb at ~90 m) with full lifecycles; roadmap item 2i budgets that work.

---

## 3. Proven and state-of-the-art methods: what is actually known

Unless a line says otherwise, each claim below was fetched from a primary source and survived a three-voter adversarial check. Several passed only 2–1: the Nubis Evolved 0.33–0.43 ms capture (read from a profiler image), HZD's 20 → 2 ms, and the NeuralVDB slowdown. The Nubis³ BC1 SDF / 25.166 MB figure was re-checked against the deck after a 1–2 vote. Where evidence is missing, the gap is stated rather than filled with folklore.

### 3.1 Shipped cloud systems

| System | Representation | Lighting | Reconstruction / cost | Relevance to us |
|---|---|---|---|---|
| **HZD Nubis (2015)** [HZD-2015] | 2.5D: weather map (coverage, precipitation, type) × height-gradient presets; the map is modulated by "a simulation that progresses during gameplay" (2015 prototype; see §3.3); 128³ Perlin-Worley + 32³ Worley + 128² curl; low clouds 1.5–4 km volumetric, alto/cirro as 2D scrolling layers; drawn within 35 km, horizon biased to ~50 % cumulus beyond 15 km | Beer × HG × powder `1 − e^(−2d)`, rain absorption multiplier; 6 cone light samples, last one far | ~20 ms naive → target ~2 ms with ¼-res, 1/16 pixel per frame, reprojection; ~20 MB | Template for the stratiform layers and the horizon trick; weak precedent for a 2D weather driver (§3.3) |
| **Nubis (2017)** [Nubis-2017] | Same family; 54–96 view samples, 5 LOD-decreasing cone samples | Replaces plain Beer's law with `max(e^(−d), 0.7·e^(−0.25d))` (a Wrenninge-style multiple-scattering stand-in) and replaces the powder term with an in-scatter probability term (depth probability × vertical probability). The max() formula comes from one verifier's reading of the deck, not a voted claim | — | Replaces the HZD powder term with the in-scatter probability function; in 2015 Schneider had already pointed to Wrenninge's brute-force multiple-scattering talk for the real effect [HZD-2015] |
| **Nubis Evolved (Forbidden West 2022)** [NubisEvolved-2022] | Vertical-profile method for tropospheric clouds **and superstorms** (superstorm NDFs, a gradient-plus-cirrus-NDF anvil, a mesocyclone); envelope models for **orographic** clouds | Same family | Ordinary sky **0.33–0.43 ms** (profiler capture, hardware not stated); superstorm ≤ 4 ms (PS4 settings, 960×540) / ≤ 2–3 ms (PS5) | Budget anchor; proves procedural storms with anvils; storms cost 5–10× an ordinary sky, so a storm clamp is needed |
| **Nubis³ (Burning Shores 2023)** [Nubis3-2023] | Static authored cloudscapes (a 4 × 4 km DLC map plus bespoke ones such as the Stormbird fight) grown with the Aero solver and composited: NVDF P/T/K in BC6 + BC1 SDF, 25.166 MB per 4×4 km; up-rez to 0.5 m | Direct = T·HG + MS·HG (two HG lobes) + ambient `pow(1−P,0.5)·e^(−Σρ_amb)` + secondary (P-driven); 256×256×32 summed-density light voxels | 10 → 6.1 → 2.2 ms (and 12 → 4.0, 10 → 4.0) at 960×540, hardware not stated; near/far split 2.1 ms | **The template for our hero library** (§5) |
| **RDR2 (2019)** [RDR2-2019] | 512² R16G16 cloud map over 32 km (two layers), 1×128 LUT strips blended per weather, 8 km 2D cirrus; procedural noise | Two HG octaves of direct light (octave 0 = single scatter, octave 1 = one attenuated multi-scatter octave) [Wrenninge-2013]; back-scatter clamp "not physically based"; 768² ESM cloud shadow; 32×32 SH sky probes | Half-res, 1 ray per 2×2 tile, 3×3 AABB clamp with depth rejection, checkerboard min/max depth placement, closest-depth upsample; PS4 pass sum ≈ 2.6 ms (raymarch 1.31) | Template for the pass graph, reconstruction and weather LUT blending |
| **Ghost of Tsushima (2020)** [GoT-2021] (not in the brief; added as the best-documented far-sky route) | Clouds rendered into a **768² paraboloid sky texture** (R11G11B10F: Mie, Rayleigh, transmittance); 3 textures, one re-rendered **time-sliced over 60 frames** | Single HG lobe whose g goes from −0.15 (deep) to 0.85 (edge) by a depth proxy; back-scatter ×2.16 for multiple scattering, from their own atmospheric model at albedo 0.9 | No cloud-pass cost given; froxel haze 128×64×64 over 10 cm–100 km, ~0.5 ms async (PS4) | Proves a cheap far-sky route for Baseline; not flyable |
| **UE5 Volumetric Cloud** [UE-Clouds] | Material-driven layer (procedural or texture) | 0–2 extra MS octaves, **1 recommended for games**; Contribution, Occlusion and Eccentricity default 0.5; ray-marched or Beer-shadow-map self shadowing (shadow map base resolution 512); cloud-bottom sky occlusion; optional ground contribution; aerial perspective from Sky Atmosphere LUTs | `r.VolumetricRenderTarget.Mode 0`: trace ¼ res, reconstruct ½, upsample full (recommended); real-time capture 9-frame time slice. No measured ms; the only figure is an illustrative "Sky and Cloud … 0.6 ms" budget example | Industry default; same reconstruction ratio we propose |
| **Frostbite (2016)** [Hillaire-2016] | Procedural, Nubis-style | Energy-conserving analytic per-step integration `(S − S·e^(−σΔ))/σ`; Wrenninge-style octaves | Not verified here | Integration formula adopted in §5.5. Toft et al. derive the same step and cite Hillaire for it [Toft-2016]; Hillaire's own slides were not fetched |

**No primary technical source found** for MSFS 2020/2024, Avatar: Frontiers of Pandora, GT7, Star Citizen, God of War, Sea of Thieves, Forza Horizon 5, Call of Duty, Death Stranding 2 or Ghost of Yōtei, across three research passes. Marketing claims ("real weather data", "volumetric clouds") were not usable, so I do not score these titles.

Negative and secondary findings worth knowing:
- **SIGGRAPH Advances 2024 and 2025 had no cloud or sky talk.** Nubis³ (2023) is still the most recent deep dive at that venue.
- **AC Shadows.** Ubisoft's high-level material describes "Atmos", a procedural physics-based weather simulation that propagates temperature, vapour and humidity and *drives cloud cover*. It drives coverage, not 3D cloud shape, and has no published representation or cost. Source: a search summary, not fetched or verified.
- **Unity HDRP** (vendor blog, not fetched): quarter-res ray march with temporal accumulation; about 2 ms on base PS4 and "well under 0.5 ms" on a recent high-end GPU; a separate 2D cloud layer for the far sky.
- **Borderlands 4** (GDC 2026, "Demystifying the Clouds of Borderlands 4"): a UE5 open-world cloud system driven by localized dynamic weather. Only the abstract was found.
- **GT7** (GDC 2023 Advanced Graphics Summit sky talk): could not be fetched. Its approach and cost are unknown here.

### 3.2 Multi-layer sky and the curved-planet horizon

What the verified systems agree on:
- **Separate representations per altitude band.** HZD: volumetric 1.5–4 km, 2D above 4 km, sampled at the last march step. RDR2: two volumetric layers plus 2D cirrus at 8 km. UE5: one layer per component.
- **March through a spherical shell**, so clouds sink below the horizon with curvature [HZD-2015]. Garden-Engine already does this (`cloud_volume.gdshaderinc:291-343`).
- **Cheap far field.** HZD limits volumetrics to 35 km and biases distant coverage toward readable cumulus. GoT renders the whole hemisphere, horizon included, into a time-sliced paraboloid map. UE5 uses LUT aerial perspective and far-reaching Beer shadow maps.

None of the verified sources gives a method for 100–300 km anvils. Our far layer F (column τ + base/top + anvil-top height, §5.2B, §5.6) is an engineering extrapolation of the GoT/RDR2/HZD ideas, and plate P2 has to prove it.

### 3.3 Runtime fluid / convection simulation

**Verdict: no shipped game runs a cloud fluid solver that shapes volumetric clouds. One shipped game (HZD) documents a 2D weather-simulation shader that generated its cloud maps; whether it ran during gameplay is not established.**
- **HZD 2015** modulates its weather map (coverage, precipitation, type) with "a simulation that progresses during gameplay", with controls "to bias the simulation to keep things art direct-able" [HZD-2015]. That talk describes a pre-release prototype. The shipped-game evidence is Nubis 2017: the weather simulation (a shader) produced the cloud maps "for most of the game", with image-editor overrides and a scheduler of authored weather states; it does not say the simulation progresses during gameplay [Nubis-2017]. A gameplay-time version of this claim failed a 0–3 research vote and was re-checked only against the two decks. Treat it as a **weak precedent** for a runtime **2D coverage driver**: whether it meets the team's "only if proven in another game" rule is the team's call.
- **Shape solvers stay offline.** Guerrilla's Aero solver (Houdini, 2014) has only ever been used offline; HZD 2015 calls its custom solver "hard for artists to control if they had not had any fluid simulation experience". Nubis³ returned to Aero with Atlas tooling and rates the result "Pseudomotion Only". HZD fakes fluid motion at runtime with curl noise.
- **Research solvers** such as Stormscapes (Hädrich et al. 2020) take 0.02–0.25 s per simulation frame (1-minute time step, double precision, GTX 1080) on 128×32×16 to 410×160×320 grids. The authors explore results with an interactive ray caster but render final images offline in Cycles. None has shipped in a game.

This matches the team's own result with its in-game solver. **Do not revive a 3D solver.**

**2D coverage driver (optional; weak precedent).** Advect temperature and humidity on a 2D map with synoptic wind and orographic lift, and output **coverage, genus and birth rate** for the instancing in §5.3, never shapes. Cost [est]: a 256² × 4-field semi-Lagrangian step with 20 Jacobi iterations is about 0.03–0.1 ms on a 4090, dominated by ~25 dependent dispatches, and can be time-sliced to < 0.01 ms per frame. Cost is not the blocker. The remaining gates are the team's call on whether the HZD evidence counts as "proven", then an in-house A/B against the authored synoptic director on plate P8 (Phase 3).

### 3.4 Lighting and scattering models compared

| Model | What it is | Evidence | Use |
|---|---|---|---|
| Beer + HG + powder (HZD 2015) | `e^(−d·r)·HG·(1−e^(−2d))` | Schneider notes it has no literature basis and is view-dependent; replaced in 2017 | Do not use as the physics; at most an art term |
| Wrenninge octaves (2013) | Σ bⁱ·L·T^{aⁱ}·p(θ; cⁱg): attenuated, less-forward copies of single scattering | Shipped in RDR2 (octave 0 + 1, i.e. one extra octave) and UE5 (≤ 2 extra octaves, 1 recommended). N = 3 has only UE5's maximum setting as precedent | **Adopt**: N = 2 on High/Standard, 3 on Reference; **constants calibrated against CloudTracer**; octaves ≥ 1 ramped by (1 − e^{−τ}) so the thin limit is single scatter |
| Hillaire energy-conserving step | `S_int = (S − S·e^(−σΔ))/σ` | Toft 2016 shows naive integration makes brightness depend on step length, and derives this step | **Adopt** (cheap, removes a whole class of step-count artifacts) |
| Mie phase (tabulated or HG+Draine) | Jendersie & d'Eon 2023: HG + Draine fit by droplet diameter; at d = 15 µm g_HG ≈ 0.993, g_D ≈ 0.58, α ≈ 25, w_D ≈ 0.49. Forward half only: the talk notes it produces no fogbow or glory | Talk shows HG-only and double-HG miss brightness/detail against tabulated Mie | **Already in Garden-Engine**: octave 0 uses the tabulated Mie LUT, whose 128 back nodes resolve the fogbow (~140°) and glory; higher octaves use the fit's functional form with in-house scale factors (at 15 µm α ≈ 14.8, g_HG ≈ 0.988; `CloudDropletPhase.cs:8-11`) plus an in-house glory back-lobe. Keep; add sun-disk convolution and per-octave rows |
| Dual-lobe HG (a forward and a backward lobe blended) + octaves | The usual cheap stand-in for Mie in Frostbite/UE-style renderers (exact constants not verified here) | — | Cheaper than the LUT, but misses glory and fogbow; Baseline only |
| Depth-dependent g (GoT) | g from −0.15 deep to 0.85 at edges; ×2.16 back-scatter | Shipped PS4 | Cheap Baseline option if octaves are too costly |
| Nubis³ P-driven ambient/MS | `pow(1−P,0.5)·e^(−Σρ_amb)`; MS from P and summed sun density | Shipped 2023 | **Adopt** for ambient; MS only as fallback to calibrated octaves |
| Neural MS (RPNN 2017, MRPNN 2023, HaloRT 2026) | Networks predict multiple scattering or full radiance | RPNN: 1–3 s/spp at 720p (Titan X Pascal). HaloRT (preprint): 10.66 ms per 512² image on an RTX 5090; one inference pass costs 1.4–10.5 ms from 256² to 2048², and one pass is needed per illumination component and colour channel; HG phase only, one volume, no temporal coherence. MRPNN's timings were not verified here | **Not real-time at our budget.** Use only to distil an offline LUT (Phase 3.7) |
| Path tracing (delta/ratio tracking) | Unbiased | Hofmann et al. 2021: Disney cloud, 1080p, RTX 3090, 4 spp: 53.4 ms + 7.3 ms denoise; render time 20.7 → 115.1 ms from albedo 0.25 to 1.0. Volumetric ReSTIR (same GPU and resolution): 55 ms single scattering, 142 ms three-bounce on the Bunny Cloud | Reference (CloudTracer) and photo mode only |

**Sky and ground bounce.** UE5 has a cheap cloud-bottom sky-occlusion term and an optional ground contribution that adds tracing cost. RDR2 uses 32×32 SH sky probes; GoT projects sky to SH for 60 µs. Our recommendation (§5.5) is L2 sky SH from the sky-view LUT for top-down light, plus ground irradiance × albedo, *including the cloud shadow*, for bottom-up light, plus a settlement-light map at night. That is what makes overcast bases, sunset undersides and night decks over the city right.

**Shadows and god rays.** UE5 offers ray-marched self-shadow (sharp, coloured, short range) or Beer shadow maps (far, cheap, grey). RDR2 uses a 768² ESM. The engine fork already routes one cloud-shadow texture into forward lighting, froxel fog and the sky (`light_directional_set_cloud_shadow`, `rendering_server.h:343`). Two pieces are missing: generating that texture from the *rendered* clouds (Phase 1.10), and reading it in ray-traced hit shading, which today ignores it (Phase 1.10b, §5.6).

### 3.5 Path-traced clouds, ReSTIR and DLSS-RR

- **RTX Volumetrics** (NVIDIA, GDC 2025) applies volume-based ReSTIR to volumetric light and shadow. It shipped inside RTX Remix (Half-Life 2 RTX demo) for light beams, not sky clouds, with no cost figure and no claim of multiple scattering in thick media.
- **Cyberpunk 2077's** path tracer reportedly renders volumetrics separately from the path-traced domain (press interview [CDPR-2023]; not verified here).
- **No verified source** describes DLSS Ray Reconstruction's treatment of participating media. The fork has no DLSS (including 4.5 RR) or NRD integration in source.
- **Viability** [est]: on a 5090 the best measured methods would still cost about 18–71 ms at 1080p, 12–70× over budget (§4).

Conclusion: render clouds as a dedicated pass and feed the path tracer three things: the cloud shadow (sun visibility), a cloud-inclusive sky radiance map (misses), and correct motion vectors. **No ray-traced path reads the cloud shadow today**: DDGI probe hits and ReSTIR GI both light through `ray_scene_direct_light` (`ray_scene_inc.glsl:926-931`), which has no cloud term, and the only hook (`ddgi_trace.glsl:575-576`, `MODE_LIGHT_QUERY`) is never used by Garden-Engine. Item 1.10b adds it.

### 3.6 Temporal reconstruction and sampling

| Technique | Evidence | Take |
|---|---|---|
| ¼-res trace + 1/16 update + reprojection | HZD: ~20 ms → ~2 ms target, "10x faster or more" | Standard and Baseline |
| ½-res, 1 ray per 2×2 tile, 3×3 depth-rejecting AABB clamp, checkerboard min/max ray placement, closest-depth upsample | RDR2; admits residual flicker and early thin-geometry failures | High and Reference (on a ½-res trace) |
| ¼-res trace, ½ reconstruct, full upsample | UE5 Mode 0 (recommended for quality); the docs do not describe the temporal scheme | Same ratio as ours |
| Jitter + analytic integration + TAA | Toft 2016 (GTX 1080, 1080p): full-res 128 steps 297.7 ms; ½-res 128 steps 128.0 ms; ½-res 8 steps 2.3 ms, rising to 7.5 ms with jitter (cache misses); ¼-res 8 steps + jitter + TAA 2.4 ms | Jitter is mandatory, but measure its cache cost; STBN / blocked jitter keeps coherence |
| Spatiotemporal blue noise | STBN, Wolfe et al. 2022 [STBN-2022] | Use for the 2×2/4×4 update order and per-step jitter |
| 4×4 Bayer order | Covers the same pixels as STBN | Shows visible structure under motion; STBN preferred |
| Near/far split | Nubis³: < 200 m at 480×270, > 200 m at 960×540, "saves around 50%" | High and Reference |

**Wind-aware reprojection.** Reproject from the transmittance-weighted cloud depth with the wind at that altitude subtracted; the sky's motion vectors must carry this, otherwise TAA/DLSS smear moving clouds. None of the verified sources gives a formula for this; it is standard practice (RDR2 reprojects but does not detail wind), so treat our formula in §5.6 as a design choice to validate on plate P6.

### 3.7 Compressed and neural representations

| Option | Evidence | Verdict |
|---|---|---|
| BC6/BC1 on cloud fields | **Shipped** (Nubis³) | Adopt the channel set; we encode BC7 + ½-res BC4 (§5.2A) |
| NanoVDB | 4–6× smaller with Fp4–FpN; software filtering. About 5 % fewer fps on a cloud (5–26 % across single-GPU datasets) in one study using the authors' own lossy VDB scheme, not Fp4–FpN [Zellmann-2025] | Interchange / tools |
| UE5 Sparse Volume Textures | Page table + brick atlas, 2–3 lookups per sample; frames "larger than 30–50 MB" stream poorly; Experimental | Design reference for our brick tables |
| NeuralVDB | Storage config ~60× smaller but "too slow for real-time"; random-access config ~16× on leaves and 46–52× slower than NanoVDB trilinear | Disk/archive codec only |
| Neural texture compression (our GNMP2/NTC decoders) | No verified cloud-volume result; the fork's GNMP2 decoder handles 2D material sets only | Possible future experiment for the *library on disk*; not on the critical path. Decoding per sample at march rates is the same trap as NeuralVDB |
| 3D Gaussian splatting for clouds | No verified real-time dynamic-lighting cloud result | Immature for relightable, evolving clouds; skip |

---

## 4. Comparison matrix

Scores run from 1 to 5, where 5 is best. GPU times are for the whole cloud pass. They come in three kinds:
- **[shipped]**: a measured console figure from the cited talk (hardware not always stated);
- **[est]**: my estimate. Row 2 is built pass by pass in §5.6; the other rows scale from it or from the cited figures, using a 0.5625 pixel ratio between 1080p and 1440p for ray-bound work;
- **[code]**: the cost label in Garden-Engine today.

No row has an RTX measurement yet; Phase 1 gate G1.0 produces the first one.

| | 1. Full-sky Houdini VDB loops | **2. Houdini hero-cell library + profile up-rez (recommended)** | 3. Pure procedural (Nubis¹/², RDR2) | 4. Runtime GPU 2D convection driver | 5. Stochastic / path-traced clouds | 6. Neural / NTC-compressed VDB |
|---|---|---|---|---|---|---|
| **Silhouette and macro structure** | 4: true sim shapes, but blobby up close and periodic | **4–5**: sim shapes with up-rez detail inside them. Small Cu keep ≥ 15 profile voxels only within ~13 km; congestus, Cb and storms keep theirs much further (§5.2B) | 3: cotton-ball look on convective genera; good for St/Sc/As/Ci | n/a: drives coverage, not shape | n/a: the renderer; the shape comes from 1–3 | 4: same shapes as row 1 |
| **Lighting and multiple scattering** | 3: live lighting possible, but expensive at dense resolution | **4**: profile-driven ambient and octave multi-scatter plus light grids, calibrated to CloudTracer | 4: same lighting model | n/a | **5**: unbiased reference | 3 |
| **Golden hour, storm drama, horizon depth** | 2: a loop ends at its tile; nothing on the horizon | **4**: Cb column impostors to 150–300 km; baked anvils | 3: procedural superstorms with anvils shipped in Forbidden West, but convective detail is generic [NubisEvolved-2022] | n/a | 5 (offline) | 2 |
| **Dynamic weather and time of day** | 1: one loop per state; hard swaps; "fell apart when we put the clouds in motion" [HZD-2015] | **4**: population dynamics; full live time of day. Per-cell evolution is our extension, unproven | **5**: weather map plus LUT-strip blends [RDR2-2019] | 5 in principle. HZD's cloud maps came from a weather-simulation shader [Nubis-2017], but whether it ran during gameplay is not established (weak precedent, §3.3); a convection solver is not proven | 5 | 1 |
| **VRAM / disk** | 1: 2.6 GB per frame at 25 m over 64 km (BC7) [calc]; up to 3.2 GB VRAM at today's 1024×1024×256 cap [code] | **4**: 105–125 MB High, 175–220 MB Reference, 37–50 MB Standard; disk about 0.6–1.05 GB with storms ≤ 256² [calc] | **5**: about 20 MB [HZD-2015 prototype figure] | 5: a few MB for a 256² multi-field 2D state [est] | 5 if procedural | **5 on disk**: up to about 60× [NeuralVDB-2024] |
| **GPU ms, High-class GPU, 1080p** | 1: 16–27 [code, Reference on a 5090; per-pixel march in `sky()`] | **4**: 0.35–0.65 fair, 0.6–1.0 storm [est, 4090] | **5**: 0.3–0.6 fair, 0.55–0.95 storm [est]; ordinary sky 0.33–0.43 ms [shipped, Nubis Evolved] | row 3 + 0.03–0.1 sim [est] | **1**: 18–71 on a 5090 [est: 3090 figures ÷ 2–3] | **1**: 6–30 [est: P5 sampling × 46–52] |
| **GPU ms, High-class GPU, 1440p** | 1: ≈ 28–48 [est, ×1.78 pixels]; dense sampling 30+ ms at 960×540 [shipped, Nubis³] | **4**: 0.5–0.9 fair, 0.9–1.55 storm [est, 4090]; 0.45–0.85 / 0.85–1.45 on Reference (5090) | **5**: 0.45–0.85 fair, 0.8–1.4 storm [est] | row 3 + 0.03–0.1 | **1**: 33–126 [est] | **1**: 10–54 [est] |
| **GPU ms, Standard, 1080p (mid-range)** | not viable | **4**: 0.28–0.45 fair, 0.31–0.49 storm with the sample cap [est] | 5: 0.25–0.4 [est] | row 3 + 0.03–0.1 | not viable | not viable |
| **Authoring and iteration** | 3: Houdini as today, but every weather state is a sim | **3**: one HDA exports (P, T, K, I) + SDF per genus; WYSIWYG preview in Houdini; a CloudTracer plate in CI | 4: tweak curves and LUTs; poor at hero shapes | 1: no shipped precedent for art-directing a runtime 3D solver; HZD's custom solver was "hard for artists to control if they had not had any fluid simulation experience" (offline) | 4 | 2: minutes-long encode per volume |
| **Fit with Forward+ and the path-traced renderer** | 2 | **4**: one field feeds the march, the shadow map, the light grids, froxel fog and the PT miss lookup. Forward, fog and sky already read `light_directional_set_cloud_shadow`; ray-traced hit shading needs new plumbing (item 1.10b) | 4: same plumbing | 3: only as a weather-map source | 3: photo mode or reference only; CloudTracer already exists | 1 at runtime; 3 as a disk codec |
| **Overall** | **Reject** | **Adopt (#1)** | **Adopt for the stratiform layers and as the Baseline tier** | **Optional 2D coverage driver** (weak HZD precedent; the team decides whether it meets the "proven" rule); reject any 3D solver for rendering | **Reference / photo mode only** | **Disk codec only** |

The team's verdict on its in-game fluid solver ("too expensive and didn't look good") is the team's own statement during this review [team], not a code label; the report treats it as a fixed constraint.

**Why #2 beats #3 even though #3 is cheaper.** Guerrilla proved that procedural noise can make a storm with an anvil [NubisEvolved-2022], so the gap is not anvils as such. It is turret- and billow-scale convective structure that shares one updraft: Cu congestus, Cb towers, squall shelves. Those are exactly the plates FO4's weather leans on (radstorms, thunderstorms). Row 2 *contains* row 3: stratiform layers stay procedural in the same field. So the Baseline tier is row 3: drop the library, keep the procedural layers, and draw Cb as far-layer column impostors.

**Why not path tracing on a 5090.**
- Unbiased volume path tracing of the Disney cloud at 4 spp took 60.7 ms at 1080p on an RTX 3090, including denoising; at albedo 1.0 the render alone took 115.1 ms [Hofmann-2021].
- Volumetric ReSTIR took 55 ms for single scattering and 142 ms for three bounces on its Bunny Cloud (Fig. 1), and its bias grows with camera motion [VolReSTIR-2021].
- A 5090 is perhaps 2–3× a 3090 [est]. That still leaves about 18–30 ms for single scattering at 4 spp and 47–71 ms for three bounces: 12–70× over a 1–1.5 ms budget.
- The newest neural alternative, HaloRT, averages 10.66 ms per 512×512 image on an RTX 5090, with one inference pass per illumination component and colour channel [HaloRT-2026].
- Cyberpunk 2077's path tracer reportedly renders volumetrics outside the path-tracing domain (press interview [CDPR-2023]; not verified here).
- So clouds should stay a dedicated ray-marched pass. The path tracer *consumes* them through the shadow map and the sky radiance map (§5.6).

---

## 5. Recommended architecture: "Houdini cell library → world-anchored nested clipmap → procedural up-rez → temporal compute march"

Tier names follow Garden-Engine's `LightingTier` enum (`LightingQualitySettings.cs:6-12`): Baseline, Standard, High, Reference. The brief's "Ultra" is **Reference** here.

### 5.1 Design principles (each traceable to evidence)

1. **Bake only what fluid dynamics uniquely produce.** That means convective silhouettes: turrets, cauliflower billows, flat condensation bases, sheared and overshooting anvils, mammatus, and supercell structure.
   - Statistically homogeneous genera (St, Ns, As, Sc decks, Ci) stay procedural. A Houdini bake of a stratus deck buys nothing a weather map plus a profile LUT cannot. Shipped precedent: RDR2's procedural multi-layer setup [RDR2-2019].
   - Honest caveat: Guerrilla built its *superstorms* procedurally (superstorm NDFs on the vertical-profile path, an anvil from a gradient plus a cirrus NDF, a mesocyclone) [NubisEvolved-2022]. We keep storms baked because the team already owns those bakes and has ruled out runtime simulation. The procedural superstorm is the documented fallback if storm bakes fail gate G2.2.
2. **Never store the whole sky.** Dense explicit density at about 1 m costs 4.29 GB in BC4 for a single 4 × 4 km map, and dense grid sampling costs 30+ ms at 960×540 [Nubis3-2023]. Store coarse authored fields, add sub-voxel detail procedurally, and use an SDF for skipping. This is the only shipped Houdini-in-the-loop cloud method [Nubis3-2023].
3. **Animate by population, not by playback.** Nubis³ voxel clouds are "Pseudomotion Only" [Nubis3-2023]. We go past that limit by giving every instanced cell its own lifecycle clock: it is born, grows through its Houdini keyframes, matures and decays. Weather changes the birth rate, genus mix and lifetime, so coverage changes the way real cumulus fields change.
   - This is **our extension**: no shipped title has documented it. Nubis³ shipped static authored cloudscapes (a 4 × 4 km DLC map plus bespoke ones such as the Stormbird fight).
4. **Render clouds once, at reduced resolution, with history.** HZD went from about 20 ms to a roughly 2 ms target with quarter-res plus 1/16 temporal updates [HZD-2015]. RDR2 shipped half-res with 1 ray per 2×2 tile and a depth-aware clamp [RDR2-2019]. A full-res per-pixel march in `sky()` (ceiling C1) cannot reach budget.
5. **One density source of truth on the GPU.** Shadow maps, the light grids, ambient visibility, froxel injection, reflection captures and the far layer are all derived from the same composed field. The C# `CloudVolume` mirror is retired for rendering, which fixes ceilings C6 and C11.

### 5.2 Data representation

#### A. Offline: the Houdini Cloud Library (`.gcl` v2; replaces `.ocv4` and absorbs `CloudAsset`/GCA1)

**Assets**

| Asset | Extent (x × z × y) | Bake grid | Bake voxel | Keyframes | Source |
|---|---|---|---|---|---|
| Cu humilis ×4 seeds | 1.5 × 1.5 × 1.0 km | 96×96×64 | 15.6 m | 8 (birth → decay, 10–20 real min) | Pyro + Cloud FX noise, moist-buoyancy setup |
| Cu mediocris ×4 | 2.5 × 2.5 × 2.0 km | 128×128×96 | 19.5–21 m | 10 | Pyro |
| Cu congestus / towering ×4 | 4 × 4 × 6 km | 128×128×192 | 31 m | 12 (20–40 real min) | Pyro, sheared |
| Cb incus (single cell) ×2 | 24 × 24 × 14 km | 256×256×160 | 94 × 87 m | 16–24 (45–90 real min) | Pyro, with anvil |
| Storm archetypes ×7 (`storm_supercell_lifecycle`, `storm_squall_line`, `storm_hurricane_eyewall`, `storm_summer_pulse`, `storm_noreaster_front`, `storm_radstorm_tower`, `storm_multicell_cluster`) | as today's `.ocv4` | **≤ 256×256×160** (re-gridded from today's ≤ 512²) | ~200–400 m | 12–24 | Existing bakes, converted (step 7 of §5.8) |
| Mammatus / lenticular patches | 6 × 6 × 1.5 km | 192×192×48 | 31 m | 4 | Pyro / SOP |

Grids above 128³ are needed only where the extent demands it: a 24 km Cb at 128 voxels would be 188 m per voxel and lose its anvil edge.

**Channels per keyframe.** The channel *set* follows Guerrilla's shipped Burning Shores representation for one static cloudscape: dimensional profile, detail type and density scale in one BC6 NVDF texture (512×512×64, 1 B/texel, 16.777 MB), plus a BC1 SDF at 0.5 B/texel [Nubis3-2023]. The deck up-rezzes 8 m profile voxels to "0.5 meter precision". **Lifecycle keyframes, the ice channel and the BC7/BC4 encodings are our additions.**
- Detail below the voxel comes from a runtime up-rez with 4-channel noise (§5.4).
- We do **not** store raw density. Raw sim density at 15–100 m voxels is blobby up close, contours in 8 bits (ceiling C8), and ghosts when two keyframes are blended (ceiling C7). A smooth profile does none of those.
- Brick-sparse storage keeps only 16³ bricks whose padded SDF is below the skip threshold, plus an indirection table.

| Ch | Meaning | Encoding | Res | Why baked, not procedural |
|---|---|---|---|---|
| **P** | Dimensional profile: 0 at the cloud boundary, rising smoothly to 1 in the core | **BC7 UNORM, RGBA = (P, T, K, I)**, 1 B/voxel | full | This **is** the sim silhouette: turrets, flat base, anvil. Erosion is applied *to* P, so noise can never carve outside the authored shape (fixes ceiling C4). |
| **T** | Detail type: 0 = wispy, 1 = billowy (Nubis convention: `noise_composite = lerp(wispy, billowy, T)`) | BC7 G | full | From the sim's condensation tendency: growing condensate gives billows, evaporating condensate gives wisps. The deck's own cue is "Decreasing Density = Curly Layered Wisps / Increasing Density = Layered Billows". This replaces today's ~40 hand thresholds. |
| **K** | Density scale: smoothed sim extinction ÷ σ_max(asset) | BC7 B, sqrt-encoded | full | Carries the physical optical thickness, so cores are dense and outflow is thin. It also drives the deck's sharpening exponent `pow(d, lerp(0.3, 0.6, K⁴))`. |
| **I** | Ice fraction | BC7 A | full | From the Houdini temperature field: 0 above −5 °C, 1 below −38 °C (homogeneous freezing), smooth in between. Drives the ice-phase LUT on anvils and tops, and so whether halos can appear. |
| **SDF** | Signed distance to the P > 0 surface | **BC4 UNORM at ½ res per axis** (0.06 B/voxel effective) | ½ | Empty-space skipping, with step = max(SDF, max(1, 0.08·√dist)) + jitter. Adaptive stepping plus SDF skipping together took one Nubis³ scene from 6.1 to 2.2 ms (the other two went 8.2 → 4.0 and 8.0 → 4.0). SDFs also **union by `min`**, so instance composition is exact. |
| **V+**, **V−** (optional) | Displacement to the next and previous keyframe, from Houdini **rest-field** advection | RGBA8 signed, `0.5 + 0.5·d/maxDisp` | ¼ | **Our extension; no shipped precedent.** Blending smooth P fields with a plain cross-fade already removes most double-imaging, because detail is added *after* the blend. Ship V± only if the Phase-2 prototype shows a visible win over a P cross-fade (+12 % size [calc]). |

**Format choice** (per voxel, 4 channels unless noted):

| Format | Bytes | Quality on smooth 0–1 fields | Verdict |
|---|---|---|---|
| R8 ×4 (RGBA8) | 4 | 8-bit linear: only ~7 codes below 10 km⁻¹ if density is stored linearly (ceiling C8) | Runtime clipmap only (compute-written) |
| FP16 ×4 | 8 | Lossless for this use | Offline / CI reference only |
| BC4 per channel | 0.5 per channel (2 for 4) | Best per-channel BC quality | SDF |
| **BC7 RGBA** | **1** | Shared endpoints can couple channels; validate PSNR per asset in CI | **Asset (P, T, K, I)** |
| BC6H RGB (as Nubis³) | 1 | HDR, no alpha | Alternative if BC7 fails PSNR; then I goes to a ¼-res BC4 side texture |
| NTC (GNMP2) | ~0.2–0.5 [est] | Unknown on volumes | Not usable today: the fork's GNMP2 decoder handles 2D material sets only; a 3D path and its per-sample cost are unmeasured |

**How to derive P in Houdini.** The deck shows P but not how it was built, so this is our proposal, to be validated:
```
sdf_in  = −SDF(σ_sim, iso = 0.02·σ_max)                     // depth inside the cloud, metres
P       = saturate(sdf_in / R_core(genus)) blurred over 2 voxels
P      *= saturate(σ_sim_smoothed / σ_lo)                     // keeps thin outflow low
R_core  ≈ 150 m (Cu humilis) … 600 m (Cb core)
```
The acceptance test is a side-by-side render: up-rezzed P/T/K against the raw sim density, both in CloudTracer at the same sun angle.

**Header per asset**
- Extent (km), base altitude, σ_max, keyframe times, r_eff ramp.
- **Lifecycle stage per keyframe**: the existing `.ocv4` descriptor idea is kept.
- Genus id and a nominal lifetime in real minutes.
- Mean column optical depth and cover fraction per keyframe, used for the far layer and for statistics.

**Sizes** [calc] at about 1.19 B/voxel (BC7 1 B + ½-res BC4 SDF 0.06 B + optional V± 0.125 B; 1.06 B without V±) and ~35 % brick occupancy. Brick aprons and page tables are not included; measure them on real pages.

| Asset | Per keyframe (sparse) | All keyframes × variants |
|---|---|---|
| Cu humilis | 0.25 MB | 7.8 MB |
| Cu mediocris | 0.65 MB | 26 MB |
| Cu congestus | 1.3 MB | 63 MB |
| Mammatus / lenticular patches | 0.74 MB | 5.9 MB (2 × 4) |
| Cb incus | 4.4 MB | 140–210 MB (2 × 16–24) |
| Storm archetype at ≤ 256×256×160 | 4.4 MB | 0.37–0.73 GB (7 × 12–24) |
| Storm archetype kept at 512×512×160 | 17.4 MB | 1.5–2.9 GB |

- **Disk: about 0.6–1.05 GB** before zstd with storms re-gridded to ≤ 256×256×160, or **1.7–3.2 GB** if they stay at 512². zstd over BC blocks typically saves little; measure it on real pages before fixing the disk gate.
- For comparison: one 1024×1024×256 RGBA8 `.ocv4` frame is **1 GiB raw**, and today's VDB path holds several such textures (up to about 3.2 GB VRAM at the cap; ceiling C8).

**Disk-only option**: NeuralVDB compresses up to about 60× in its storage configuration, but that configuration is "too slow for real-time"; its random-access configuration is only about 16× on leaves and still samples 46–52× slower than trilinear NanoVDB [NeuralVDB-2024]. Use it only as a download codec that decodes to BC at install or load time, never at runtime.

#### B. Runtime, GPU-resident, camera-centred

**Nested clipmap.** Four 2×-nested levels with the same texel count, so every level's outer edge sits at about the same on-screen voxel size: 9.7 px per voxel at 1440p and 7.3 px at 1080p on Reference (High's 67 m C0: 13.0 / 9.8 px; Standard's 100 m C0 at 1080p: 14.6 px) (60° vertical FOV; 0.80 m/km at 1440p, 1.07 m/km at 1080p) [calc]. The finest level holding a sample is used; a 1-voxel band blends adjacent levels.

| Resource | Size and format | Coverage | VRAM (Reference / High / Standard) | Update |
|---|---|---|---|---|
| **Weather/placement map** | 512² RGBA16 (Standard 256²) | 102.4 km at 200 m/texel, world-anchored, toroidal | 2.1 / 2.1 / 0.5 MB | Every frame, 0.02 ms async |
| **Profile LUT strip** | 1×128 RGBA8 per layer | — | — | Blended per frame from an atlas [RDR2-2019] |
| **Instance buffer** | ≤ 16384 × 64 B (Standard 8192) | — | 1.0 / 1.0 / 0.5 MB | Spawn and kill on the world-anchored grids (§5.3) |
| **Clipmap C0–C3**: composed (P, T, K, SDF) | Reference: 4 × 256×256×96 RGBA8. High: 4 × 192×192×80. Standard: 3 × 128×128×64 | Reference: C0 50 m (12.8 km wide, 0–8 km at 83 m); C1 100 m (25.6 km, 0–16 km at 167 m); C2 200 m (51.2 km); C3 400 m (102.4 km). High: same widths at 67/133/267/533 m. Standard: C0–C2 at 100/200/400 m (12.8/25.6/51.2 km) | 100.7 / 47.2 / 12.6 MB | Toroidal scroll; dirty-brick re-splat, C0 at 1/8, C1 1/16, C2 1/32, C3 1/64 of bricks per frame |
| **Occupancy bricks** | 8³ bits per level | — | < 0.5 MB | With each re-splat |
| **Ice side volume** | R8 at ¼ res per axis of C0–C1 | — | ≈ 0.2 / 0.1 / 0.03 MB | With each re-splat |
| **Far layer F** | 1024² RGBA16F: base, top (the anvil-top height on Cb/storm impostor texels), τ_column, ice (Standard 512²) | ±300 km (586 m/texel); Standard ±150 km | 8.4 / 8.4 / 2.1 MB | Columns of C3 + Cb/storm column impostors + procedural layers; 1/32 per frame |
| **Light grid LG0** | 256×256×48 RG16F: τ_sun, τ_up (summed density toward the light and toward the sky). High 192×192×40, Standard 128×128×32 | C1 extent (25.6 km), 0–16 km | 12.6 / 5.9 / 2.1 MB | 1/8 of slices per frame. The Nubis³ lighting figures label a 256×256×32 voxel grid at "0.1 to 0.2ms every 8 frames"; the deck's tables show 20–39 % render-time savings [Nubis3-2023]. |
| **Light grid LG1** | 128×128×40 RG16F (High 128×128×32, Standard 64×64×32) | C3 extent (102.4 km), 0–16 km | 2.6 / 2.1 / 0.5 MB | 1/16 of slices per frame |
| **Cloud shadow map** | 1024² **R16 UNORM**: R = transmittance exp(−τ) **pre-raised to 1/`cloud_shadow_exponent`**, as `CloudShadowMap.cs:154` already does; mips filter R as transmittance (Standard 512²) | 51.2 km along the light | 2.8 / 2.8 / 0.7 MB | 1/16 time-sliced [RDR2: 768² ESM, 1/16 rays]. The engine samples it with REPEAT (`scene_forward_clustered.glsl:1156-1160`), so a camera-centred map needs a clamp-to-border sampler with a fade to F's τ_column (fork change, item 1.10) |
| **Noise** | 128³, 4 channels: low/high-frequency "curly-alligator" (wisps) and low/high-frequency alligator (billows), **with mips**, 2 B/texel. Nubis³ ships the same layout at 2 B/texel = 4.194 MB. Plus 128² curl for the procedural layers. | tiles every ~100–150 m | 4.8 MB | Static. Generate it ourselves with Houdini's alligator noise (SideFX HDK example). The Nubis Voxel Cloud Pack states no license. |
| **Phase LUTs** | Mie (existing) **convolved with the 0.53° sun disk**, one row per octave; ice-crystal row | — | < 0.1 MB | Static |
| **Trace and history** | trace RGBA16F (in-scatter, T) + R16F depth, double-buffered, plus the ¼-res near-field buffer | 1280×720 at 1440p; 960×540 at 1080p | 23.0 (1440p) / 13.0 (1080p) / 10.4 MB | Per frame |
| **Cloud radiance octahedral map** | 256² RGBA16F ×2 (Standard 128²) | sky | 1.0 / 1.0 / 0.3 MB | 1/16 per frame |
| **Library residency** | BC7 + BC4 pages (+ V± if shipped; 1.19 B/voxel) at the mip matching C0 (≈ 50 m Reference, 67 m High, 100 m Standard); full bake resolution only for ≤ 2 Cb within C1 | — | fair 17 / 7 / 2 MB; storm day 58 / 25 / 14 MB (storms at ≤ 256²) | Streamed by lifecycle phase; Cb and storms beyond C1 use mip 1 (1/8) |

**Why the library is small at runtime.** The clipmap's voxel caps the useful asset resolution: a 15.6 m humilis splatted into a 50 m C0 is downsampled anyway. So the resident pages are the asset mip that matches C0, and full bake resolution is kept for offline validation (CloudTracer), for close-range Cb, and for the optional direct-sampling mode below.

**Totals** [calc]:
- **Reference** (RTX 5090, 1440p): ≈ 160 MB without the library; **175–220 MB** with it. Storm days exceed the brief's 200 MB; capping library residency at 40 MB keeps it at or under 200 MB.
- **High** (RTX 4090, 1440p): ≈ 99 MB plus library → **105–125 MB** (1080p: 95–115 MB).
- **Standard** (1080p, mid-range): ≈ 35 MB plus library at ½ res per axis → **37–50 MB**; disk for the ½-res library ≈ 0.08–0.13 GB (1/8 of the full library).
- **Baseline** (integrated GPUs and CPU adapters, `LightingStartTier.cs:96`): the Standard graph at 1/16 update with its own history (no TAA dependency), 32 view samples, C0–C1 only, far layer beyond 12.8 km, ≤ 40 MB.

**Silhouette fidelity by distance** (Reference, 1440p) [calc]: a Cu humilis (1.5 km) is 30 voxels across in C0 (≤ 6.4 km), 15 in C1 (≤ 12.8 km), 7–8 in C2 (≤ 25.6 km) and about 4 in C3 (≤ 51.2 km), where the whole cloud covers about 37 px. Beyond about 13 km a humilis therefore reads mostly as up-rez noise inside a correct envelope. Mediocris, congestus and Cb keep their bake silhouettes much further. **Option, behind a P1 A/B:** in C2–C3, sample instance assets directly through a per-1-km-tile instance list (one extra indirection per full-phase sample, +0.1–0.2 ms [est]).

### 5.3 Runtime composition (what makes Houdini bakes dynamic)

**1. Placement**

- A world-anchored jittered grid holds one candidate per 1 km cell for cumulus genera and one per 8 km for Cb. Storm archetypes are placed by the existing `SynopticWeatherDirector` and storm population code.
- Each candidate hashes on its **absolute** world cell index. The hash sets:
  - spawn probability from the weather map's coverage channel for that genus;
  - variant;
  - rotation: for sheared genera (congestus, Cb, storms) `atan2(shear vector at 8–10 km)` ± 15° hash jitter; free 90° steps only for unsheared Cu humilis and mediocris;
  - uniform scale 0.85–1.15. Scale stays uniform, unlike today's 0.32/0.28 anisotropic squash;
  - birth time.
- Lenticulars spawn from a terrain lee-wave mask (ridge-normal wind above a threshold), are world-fixed and are not advected.
- This fixes ceiling C3 (camera-relative hashes) and removes periodic tiling. Repetition remains statistical: with 12 Cu variants and 0.3–0.6 instances per km², about 50–100 copies of each variant fall inside one 90° view out to 51 km [calc]. Rotation, 0.85–1.15 scale and a continuous lifecycle phase make no two copies identical; plate P8 checks repetition in a blind review.

**2. Lifecycle**

- `phase = (t − t_birth) / lifetime(genus, CAPE proxy, shear)`. **t is real time**, independent of FO4's TimeScale of 20 (`PapyrusWorldTime.cs:25`). Lifetimes are in real minutes (Cu humilis 10–20, congestus 20–40, Cb 45–90).
- Instances fade in at their first keyframe, which is cloudlet-sized, and dissipate through their last.
- The weather state drives birth rate and lifetime in game time, so clear → Cu → Cb is a growth sequence, not a uniform erosion threshold. The visual completion of a transition lags by up to one genus lifetime.
- Transitions never hard-swap assets (ceiling C2/C7 "hard swap"). Outgoing-genus instances simply stop spawning and live out their lifecycle.

**3. Splat**

- A compute pass extending today's `vdb_morph.glsl` evaluates each instance's keyframe pair.
- Default morph, which is shippable: a cross-fade of the smooth fields, `P = mix(P_A, P_B, t)`, and likewise for T and K. The SDF is re-bounded conservatively as `min(SDF_A, SDF_B)`.
- Optional advected morph, behind the prototype gate (V+_A = displacement from A to B, V−_B = displacement from B to A):
  - pA = uvw − V+_A · t
  - pB = uvw − V−_B · (1 − t). With the legacy approximation V−_B ≈ −V+_A this reduces to today's `vdb_morph.glsl` form.
  - P = mix(P_A(pA), P_B(pB), t), with the **same** linear t in both places. Today's code displaces with linear t but blends with smoothstep(t), which is ceiling C7.
- **Composition into the clipmap:** P = max; K is first renormalised to the level, `K_level = √(K_asset² · σ_max(asset) / σ_max(level))`, then max; T is weighted by P; SDF = min. Brick-granular dirty tracking means only bricks touched by changing instances are re-splatted.
- The current 16-stamp limit becomes an instance budget per tile.

**4. Procedural layers in the same field**

- St/Ns/Sc/As/Ac are generated into the same clipmap channels from the weather map plus the profile LUT. P comes from the height profile × coverage (Nubis² "vertical profile method"), T is low for fibrous decks and high for Sc rolls, and K comes from the genus optical-depth table.
- Every layer therefore shares one lighting model and one shadow, fixing ceilings C9 and C10. The hand-tinted 2.5D slab shaders (`sky_mid_clouds.gdshaderinc`) are retired.

**5. Cirrus**

- A layer at 8–11 km: procedural `CirrusGenerators` or a painted or Houdini-baked 2D tile, written into C1–C3 as a thin ice shell (I = 1). It is marched with the ice phase LUT and lit and shadowed by LG0/LG1 and the shadow map. Precedent: RDR2's 8 km 2D cirrus lookup.

### 5.4 Up-rez (procedural detail under the voxel)

At each sample, use the Nubis³ density sampler. The lines marked ✓ are transcribed from the deck [Nubis3-2023]. The body of `ValueErosion` is not in the deck; we use the HZD-2015 remap-erosion form.

```
P, T, K = clipmap.rgb;  K = K*K                                    // sqrt-decoded density scale
if (P <= 0) return 0                                                // ✓ only up-rez inside the profile
mip   = log2(1 + abs(dist * kMipScale))                             // ✓ noise mip by distance
p_n   = p_m − float3(wind.xy, 0) * kAnimSpeed                       // ✓ wind offset first
n     = noise128(p_n * 0.01, mip)                                   // ✓ RGBA = curly-alligator lo/hi, alligator lo/hi
wispy   = lerp(n.r, n.g, P)                                         // ✓
billowy = lerp(n.b*0.3, n.a*0.3, pow(P, 0.25))                      // ✓
nc      = lerp(wispy, billowy, T)                                   // ✓
d       = saturate((P − nc) / (1 − nc))                             //   ValueErosion(P, nc): HZD remap form
d      *= K                                                         // ✓
d       = pow(d, lerp(0.3, 0.6, max(ε, pow(saturate(K), 4))))       // ✓ sharpen
σ_t     = d * σ_max(level)
```

- Beyond an explicit distance (about 40 km, inside C3), the march uses `P·K` at a coarse noise mip. A pixel-size rule would never fire inside the clipmap: a 400 m C3 voxel still spans about 9.7 px at the 51.2 km C3 edge at 1440p and reaches 2 px only at about 250 km, so the far layer F is the only place a footprint rule applies.
- The same function runs in the Houdini preview HDA (a VEX port), so artists see the up-rezzed result while authoring. This is the WYSIWYG fix for ceiling C4.
- Scale check: the pixel footprint at 1440p and 60° vertical FOV is 0.80 m at 1 km, 4.0 m at 5 km and 16 m at 20 km [calc]. The runtime profile voxel is 50 m (C0) against a noise texel of about 0.8–1.2 m, i.e. 43–64:1; Nubis³'s 8 m profile against 0.5 m precision is 16:1. Our profile is coarser by design, because a ground observer sees cumulus from ≥ 1 km. If P1 or P6 shows profile blockiness, Reference can add a 25 m level inside 3.2 km (+25 MB).

### 5.5 Lighting and scattering math

Per view sample *x*, with σ_s ≈ σ_t (single-scatter albedo about 0.9999 in the visible):

**Direct light (sun or moon)**

```
T_light(x) = exp(−τ_near(x) − τ_grid(x + L_near · ŝ))
```
- τ_near is at most **2 fixed-length steps** over the first L_near = 150–300 m, reading the clipmap only (no detail noise), and only for samples within 2 km of the camera. Beyond that, T_light uses the light grid alone. Reference may use 3 steps.
- τ_grid comes from LG0 (inside C1) or LG1, read at the **end** of the near segment so the two terms do not double-count. Today's geometric 1.5× march (ceiling C5) is removed.
- Why only 2 taps: in a texture-rate model of P5, 5 near taps with full noise are 73 % of all lookups and push the storm raymarch (P5) to 1.66–2.76 ms on a 4090 at 1440p (a storm frame of about 1.9–3.3 ms); 2 clipmap-only taps bring P5 to 0.62–1.03 ms and the storm frame to 0.9–1.55 ms (§5.6).
- **Dominant light**: LG0/LG1 and the shadow map are built toward the sun when its elevation is above −4°, otherwise toward the moon. Today's moon shadow map (512² on Reference, 256² on other tiers; `WeatherHost.cs:129-130`) and its scheduler (`_moonShadowScheduler`, `WeatherHost.cs:46,717-735`) are kept for the non-dominant light.
- **Moon**: `L_moon = E_moon(phase) · T_moon · p(θ)`, with the 0.52° moon disk using the sun-disk LUT row.

**Multiple scattering**: Wrenninge-style octaves [Wrenninge-2013], shipped in RDR2 as octave 0 plus one attenuated octave and in UE5 with 0–2 extra octaves, 1 recommended:

```
L_ms(x) = Σ_{i=0}^{N−1}  w_i · b^i · σ_s · L_sun · T_light(x)^{a^i} · p_i(θ)
w_0 = 1,   w_{i≥1} = 1 − e^{−τ_local(x)}          // τ_local from the light grid
p_i(θ)  = MieLUT_i(θ)    // row 0: full Mie (fogbow and glory resolved); rows ≥ 1: Jendersie–d'Eon fit with g scaled by c^i, convolved with sun disk
```

- **N = 2 on High and Standard** (RDR2 and UE5's recommended setting). **N = 3 on Reference** (UE5's maximum; RDR2 shipped no third term).
- **a, b and c are calibrated, not guessed.** Least-squares fit per genus against CloudTracer renders of the *same* composed density field, which the private `Garden-Probes` repo already supports via `RefMediumComponent`.
- **Thin-limit energy conservation**: octave 0 keeps weight 1 and octaves ≥ 1 are ramped by `1 − e^{−τ_local}`, so as τ → 0 the sum collapses exactly to single scattering while thick cores keep their multi-scatter energy. Do **not** normalise Σ b^i: Garden-Engine's `cloud_octave_normalise` divides octave 0 too (`cloud_volume.gdshaderinc:597-614`), which dims the forward peak and the silver lining. Today's unnormalised sums of 1.75 and 2.24 violate the thin limit (ceiling C5).
- **Edge and crevice contrast** (ceiling C12): comes from τ_near, V_up and the octave ramp. If plate P1 shows the edge-to-crevice luminance ratio more than 10 % away from CloudTracer, add the Nubis-2017 in-scatter-probability term as a calibrated factor on octave 0.

**Ambient (sky above, ground below)**, isotropic phase:

```
L_amb(x) = SH_sky_top · V_up(x) + E_ground/π · ρ_ground · V_down(x)
V_up     = pow(1 − P(x), 0.5) · exp(−k_a · τ_up(x))   // Nubis³ ambient term; τ_up from the light grid
V_down   = exp(−k_a · (τ_column − τ_up(x)))
```

- P is the baked dimensional profile. In the Nubis³ ambient term, `pow(1 − P, 0.5)` darkens cloud interiors.
- SH_sky_top is L2 SH of the sky-view LUT, recomputed each frame for less than 0.01 ms.
- E_ground is ground irradiance **including the cloud shadow map**. ρ_ground comes from a terrain albedo map.
- **Night ground term**: `E_ground_night` comes from a world-anchored 256² RGB16F settlement/city emission map (64 km, 250 m/texel, 0.5 MB) built from FO4 light references, applied as `E/π · ρ · V_down`. This is what lights the underside of an overcast deck over Diamond City.
- This replaces the sun-direction AO and grey-luma substitution (ceiling C5).

**Integration**: the energy-conserving analytic step, as used by Hillaire [Hillaire-2016] and derived by Toft et al. [Toft-2016]:

```
S_int = (S − S · e^{−σ_t Δt}) / σ_t
L    += T · S_int
T    *= e^{−σ_t Δt}
```

**Ice**: samples with I > 0 blend the Mie LUT with an ice-crystal LUT (22° and 46° halo peaks plus a strong forward peak). Halos and sundogs then appear where cirrus actually is. The optics overlays in `sky_weather_optics.gdshaderinc` become a fallback.

**Lightning**: a flash at position f inside the cloud adds

```
L_l = I_f · exp(−τ(x→f)) / (4π|x−f|²) · p(θ) · M(τ)
```
- τ(x→f) is an 8-tap march, run only during a flash.
- M is a diffusion-broadening factor calibrated against CloudTracer.
- This replaces the screen-direction glow and cavity tint (`sky_cloud_volume.gdshaderinc:8-43`).

**Rain shafts and virga**: march the bake's rain map as a medium with σ_rain (Marshall–Palmer-style) and a near-isotropic phase. They are lit by T_light from the shadow map, so sunlit virga and backlit shafts appear. Today shafts are ambient luma × 0.14–0.36 (ceiling C10).

**Aerial perspective**

- Near field: the cloud result at its transmittance-weighted depth is attenuated by the Hillaire-2020 aerial-perspective froxel LUT.
- Far field: the existing `SKY_AIR_SEGMENTS` segment integration is kept (it is principled). It runs at trace resolution and gains 8–16 taps of the cloud shadow map along the first 25 km of each air segment (the map's half-extent). Beyond that, shafts come from F's τ_column and are soft. This gives real crepuscular rays across the near sky, replacing the procedural fan in `sky_weather_optics.gdshaderinc:28-96`.

**Radstorm**: an emissive and absorptive tint channel for FO4's radstorm archetype (`storm_radstorm_tower`). It is authored in Houdini as a scalar "rad" field, mapped through a single art LUT, and applied as emission plus extra absorption. It is never applied as a post-lighting radiance multiplier, which is what ceiling C4 forbids.

### 5.6 GPU pass graph and frame budget

All passes are compute, in the engine's RenderingDevice graph, scheduled on the async queue where possible. The ms figures are **estimates**. Fixed-cost passes are scaled from RDR2's PS4 table [RDR2-2019] and the Nubis decks [NubisEvolved-2022, Nubis3-2023], whose hardware is not stated (PS5 inferred). P5 comes from a texture-rate model:
- RTX 4090: 512 TMUs × 2.52 GHz ≈ 1.29 T bilinear lookups/s. RTX 5090: 680 × 2.41 GHz ≈ 1.64 T/s. A trilinear 3D fetch = 2 lookups; mip-filtered 3D noise = 4.
- Full-phase sample ≈ 15 lookups: clipmap 2, noise 4, light grid 2, brick 1, column/ground 2, τ_near 2 × 2. Cheap sample = 3.
- Achieved efficiency 30–50 % of peak for jittered 3D fetches (Toft et al. saw jitter alone raise 2.3 → 7.5 ms through cache misses [Toft-2016]).
- Fair sky = 32 full + 40 cheap samples per ray; storm or fly-through = 112 full + 16 cheap.

There is no RTX measurement yet; gate G1.0 replaces this model with GPU timestamps.

| # | Pass | Work | High, 4090, 1440p | High, 4090, 1080p | Standard, mid-range, 1080p | Anchor |
|---|---|---|---|---|---|---|
| P0 | Weather/placement map; instance spawn and kill | 512², ≤ 16k instances | 0.02 | 0.02 | 0.02 | RDR2 cloud map 0.04 ms (PS4) |
| P1 | Instance morph and splat into C0–C3 (dirty bricks only) | §5.2B rates | 0.05–0.10 | 0.05–0.10 | 0.02–0.04 | extension of `vdb_morph.glsl` |
| P1b | **Froxel injection**: σ_t = P·K·σ_max (coarse noise mip) and cloud phase albedo from C0 into the volumetric-fog density volume for 0–600 m | fog froxels | 0.03–0.06 | 0.02–0.04 | 0.02–0.03 | Garden-Engine fog length is 512–600 m (`WeatherHost.cs:555`); RDR2 hands off the same way |
| P2 | Light grids LG0/LG1 | 1/8 and 1/16 slices | 0.02–0.05 | 0.02–0.05 | 0.01–0.02 | Nubis³ 0.1–0.2 ms per 8 frames |
| P3 | Cloud shadow map, 1/16 time-sliced, plus mips | 1024² | 0.02–0.04 | 0.02–0.04 | 0.01–0.02 (512²) | RDR2 cloud ESM 0.156 ms (PS4) |
| P4 | Sky SH and ground irradiance | — | < 0.01 | < 0.01 | < 0.01 | — |
| P5 | **Raymarch** | 1 of 4 trace pixels per frame (2×2, STBN order): 230 k rays at 1440p, 130 k at 1080p; Standard 1 of 16 at 960×540 = 32 k rays, ≤ 64 samples (≤ 48 in storms), light grid only | **fair 0.21–0.36; storm 0.62–1.03** | fair 0.12–0.20; storm 0.35–0.58 | fair 0.08–0.14; storm 0.11–0.18 (RTX 4060 Ti-class) | RDR2 1.31 ms (PS4); Nubis Evolved ordinary sky 0.33–0.43 ms |
| P6 | Temporal reconstruction (reprojection with wind; 3×3 AABB clamp with depth rejection) and depth-aware upsample to output | full res | 0.08–0.15 | 0.05–0.09 | 0.08–0.12 (1/16 history) | RDR2 0.232 ms (PS4) |
| P7 | Cloud radiance octahedral map for the sky cubemap, GI miss and reflections | 256², 1/16 per frame, 32 steps | 0.02–0.05 | 0.02–0.05 | 0.01–0.02 | RDR2 reflection cubemap 0.15 ms (PS4) |
| P8 | Composite under froxel fog, aerial perspective | full res | 0.02–0.03 | 0.01–0.02 | 0.02 | — |
| P9 | Far layer F update | 1/32 per frame | 0.01–0.02 | 0.01–0.02 | 0.01 | — |
| | **Total, clear/fair sky** | | **≈ 0.5–0.9 ms** | **≈ 0.35–0.65 ms** | **≈ 0.28–0.45 ms** | gate: High ≤ 1.0 (1440p) / ≤ 0.7 (1080p), Standard ≤ 0.45 |
| | **Total, storm or fly-through** | | **≈ 0.9–1.55 ms** | **≈ 0.6–1.0 ms** | **≈ 0.31–0.49 ms** | gate: High ≤ 1.5 (1440p) / ≤ 1.1 (1080p); the 1440p estimate tops out at 1.55, so passing needs storm P5 ≤ 0.97 ms or a trimmed fixed-pass budget. Standard ≤ 0.5 |

- **Reference** (RTX 5090, 1440p, 3 near taps, N = 3): P5 fair 0.19–0.31, storm 0.55–0.91 ms [calc]; totals ≈ 0.45–0.85 ms fair, 0.85–1.45 ms storm.
- **What breaks the budget**: 5 near-field taps with full noise (storm P5 1.66–2.76 ms on a 4090), or High settings on a 4060 Ti-class GPU (storm P5 2.3–3.8 ms). The Standard settings exist for the second case.
- For comparison, today's in-code labels are 5.5–8.5 ms on High and 16–27 ms on Reference (RTX 5090, 1080p).

**Ray setup**

- Start rays at max(froxel fog far plane, cloud shell entry); P1b fills the gap before that, so a Vertibird inside a cumulus base or a hilltop inside stratus is not empty.
- End rays at min(scene depth, shell exit, C3 edge). **Opaque scene depth is honoured**, so clouds appear in front of distant terrain and buildings (ceiling C1).
- Beyond C3 (51.2 km radius; Standard 25.6 km) a single analytic slab evaluation of the far layer F stands in for the march, with two-stream transmission and the same phase LUT. Cb and storms beyond C3 are drawn as column impostors in F: base, top and τ_column per texel, plus an anvil-top height so overshooting tops still break the horizon line. That keeps anvils visible to 150–300 km (ceiling C2).

**Sampling**

- Two march phases, as in HZD:
  - **Cheap phase**: 1 fetch of the bricks and the SDF.
  - **Full phase**: clipmap, then noise, then the light grid.
- Step length = `max(SDF, max(1 m, 0.08·√dist_m)) + jitter` inside C0 [Nubis3-2023]; in C1–C3 the in-cloud step is at least ½ of that level's voxel. If the 128-sample cap is reached before T < 0.01, the remaining path is closed analytically from the LG1/F column τ.
- Jitter is animated within 250 m and static beyond in the deck. We animate it everywhere, because our reprojection needs it.
- **Near/far split**: Nubis³ renders samples under 200 m at 480×270 and beyond 200 m at 960×540, which "saves around 50%". We adopt the split on High and Reference: near at ¼ of the trace resolution, far at the trace resolution.
- Steps re-coarsen after about 10 empty samples. Rays exit early at T < 0.01.
- Jitter uses STBN [STBN-2022], or the existing IGN with a golden-ratio frame offset, at full amplitude. A 4×4 Bayer order covers the same pixels but shows visible structure under motion; STBN is preferred.

**Reprojection**

- The previous-frame position of a cloud pixel is `x_prev = x_cloud − u_wind(h_cloud) · Δt`, reprojected through the previous view-projection. x_cloud is the transmittance-weighted depth.
- History is rejected when |Δdepth| exceeds a threshold or on disocclusion against scene depth. Low-res fallback follows HZD.
- **Thin foreground** (power lines, trees, Boston skyline): checkerboard min/max depth downsample for ray placement plus closest-depth upsample, from RDR2.

**Integration with the renderer**

- **Raster Forward+**: the composite happens before TAA and the upscaler. Sky-pixel motion vectors carry the cloud reprojection vector, not just camera rotation, to avoid smearing under wind.
- **Path tracer / GI**:
  - Clouds are **not** in the BVH.
  - Miss and environment lookups read the sky cubemap, which now includes clouds from P7.
  - Forward shading, froxel fog and sky sun-scatter already sample the per-light cloud-shadow texture (godot `scene_forward_clustered.glsl:1156-1160`, `volumetric_fog_process.glsl:492-494`, `sky.glsl:173-174`).
  - **No ray-traced path reads it today.** DDGI probe rays shade hits through `ray_scene_direct_light` (`ray_scene_inc.glsl:864`, called via `ray_scene_hit_shade_inc.glsl:49`), which has no cloud term. The only cloud hook is the GI light-query mode (`ddgi_trace.glsl:575-576`, inside `MODE_LIGHT_QUERY`), which scales the sun by a caller-supplied scalar for lights flagged at `ray_scene.cpp:1632-1634`; Garden-Engine never issues those queries. ReSTIR GI calls the same function, so it has no cloud term either.
  - New engine work (item 1.10b): bind the cloud-shadow texture and its plane into the ray-scene descriptor set and multiply the directional-light term in `ray_scene_direct_light` (godot `ray_scene_inc.glsl:926-931`). DDGI hit shading reaches it through `gi_hit_direct_light` (`ray_scene_hit_shade_inc.glsl:49`), and ReSTIR GI compiles the same function (`restir_gi.glsl:1070,1073,1452`), so the ReSTIR pipeline must bind the texture as well. Without it, cloud shadows exist on directly lit surfaces but not in GI bounce light.
- **DLSS-RR**: the fork has no DLSS (including 4.5 RR) or NRD integration in source today. If RR is added, feed clouds as already-resolved radiance with correct motion vectors. §3.5 covers what is known.

### 5.7 Standard-tier fallback

- Same pass graph with reduced settings:
  - **Trace**: 960×540 trace at 1/16 update (HZD ratio), ≤ 64 view samples, ≤ 48 in storms.
  - **Light**: light grid only, no near-field taps.
  - **Fields**: C0–C2 at 100/200/400 m (P, T, K, SDF), library at ½ res per axis.
  - **Scattering**: single scatter + 1 octave; cirrus as a thin shell in C1–C2.
- **Storm clamp**: Nubis Evolved's PS4 column ran the superstorm at ≤ 4 ms even at 960×540 with 6 light samples [NubisEvolved-2022]. Standard therefore needs the hard sample cap above, and on-screen Cb beyond 12.8 km use the F column impostor.
- This **replaces Standard's flat 2D cloud layer**, so every tier above Baseline sees the same sky.

### 5.8 Houdini bake pipeline (exporter HDA: `ge_cloud_export`)

1. **Simulate** per genus (Pyro or Sparse Pyro):
   - Moist-buoyancy setup: temperature, vapour, condensate. Use Houdini's cloud tools or a custom microsolver with a saturation adjustment.
   - Domain 1.2× the cloud bounds. Boundaries are open; periodicity is not needed because cells are instanced, not tiled.
   - Simulate long enough to cover birth → decay.
2. **Convert condensate to extinction**:
   - σ_t [km⁻¹] = 1.5 · LWC[g m⁻³] / r_eff[µm] × 10³.
   - Example: LWC 0.5 g m⁻³ at r_eff 10 µm → 75 km⁻¹.
   - r_eff comes from an altitude ramp, about 6 µm at the base to 12 µm near the top. Write r_eff (or the droplet diameter) into the header so the runtime Mie row matches.
   - Today's `92 km⁻¹ per g/kg` constant implies about 16 µm. Keep it only for legacy assets.
3. **Keyframes**: 8–24 per asset, spaced by visual change rather than uniformly. Export a **rest field** and advect it over each interval to produce exact V+ and V−.
4. **Derive channels**:
   - SDF: VDB from Volume → SDF at ε = 0.02 · σ_max.
   - P: from the SDF and smoothed density, as in 5.2A.
   - T: `saturate(0.5 + k·(∂q_c/∂t)/q_c)`. Condensing parcels give billows, evaporating ones give wisps.
   - K: smoothed σ ÷ σ_max, sqrt-encoded.
   - I: from temperature.
   - Optional V±: rest-field advection over each keyframe interval.
5. **Encode**:
   - (P, T, K, I) as BC7 UNORM at 1 B/voxel; SDF as BC4 UNORM at ½ res. Use the high-quality ISPC or Compressonator mode. Fall back to BC6H (P, T, K) + BC4 I if BC7 fails the CI PSNR check.
   - V± as RGBA8.
   - Build the 16³ brick table and the runtime mips (C0-matching mip, mip 1 for far Cb and storms); zstd the pages.
   - Write `.gcl` v2 with the header described in 5.2A.
6. **Validate in CI**: re-render each asset at three sun angles with CloudTracer and with the engine march, then compare with FLIP (see §6). This is how artists get WYSIWYG instead of today's shader re-sculpting (ceiling C4).
7. **Legacy conversion**: a `.ocv4` → `.gcl` converter for the existing storm archetypes, so Phase 2 does not wait on re-simulation:
   - SDF and P from R (σ), using the same derivation as step 4;
   - K from R, smoothed;
   - T from 1 − A (A is erodibility, so high A means wispy);
   - I from G (the anvil weight is a usable ice proxy);
   - V+ from the velocity payload;
   - V− approximated as −V+ of the previous frame until the storms are re-baked;
   - re-grid to ≤ 256×256×160.

---

## 6. Phased roadmap, gates and acceptance plates

Effort is relative: **S** is days, **M** is 1–3 weeks, **L** is 3–6 weeks for one graphics engineer (item 2i is Houdini TD effort). Each phase ends at a gate. A phase is not done until its plates pass and its budget is measured.

### 6.0 Measurement harness (before Phase 1, S–M)

- **G1.0 GPU timing.** Add GPU timestamps around the cloud work in `sky()` and in the reflection/radiance captures. Measure the current High and Reference paths on the 4090/5090 and on the Standard reference GPU (proposed: an RTX 4060 Ti / RX 7600-class card, the class §5.6 budgets; a plain RTX 4060 has about 32 % less texture rate and would put Standard over the §6.5 limits; the team should pick the actual target). This replaces the [est] figures in §4 with real numbers.
- **G1.1 Plate rig.**
  - A scripted camera, time and weather for each plate in §6.4.
  - Each plate is rendered three ways: (a) in engine; (b) in CloudTracer, from a density dump of the same field; (c) against a folder of reference photographs.
  - Metrics:
    - mean and 95th-percentile **FLIP** of engine vs. CloudTracer, per plate;
    - **temporal instability**: the mean absolute luminance delta between consecutive frames of a static-camera, static-sun clip;
    - **halo width** in pixels at foreground silhouettes.

### 6.1 Phase 1: quick wins on the existing pipeline (highest realism per day)

All items are local edits on today's code. They do not need the new architecture and do not conflict with it.

| # | Change | Fixes | Where | Effort |
|---|---|---|---|---|
| 1.1 | Frame-varying jitter: golden-ratio offset on IGN, or STBN. Remove the ×0.08 jitter scale in tiled-bake mode and the fade-to-zero above 100 m steps. Jitter the cubemap pass and slab layers too (remove the dead `0.0 * ign`). | C1 (wood-grain slicing) | `atmosphere_sky.gdshader:229`; `sky_cloud_volume.gdshaderinc:359`; `cloud_volume.gdshaderinc:681`; `sky_mid_clouds.gdshaderinc:373,579,629` | S |
| 1.2 | World-anchored tile hash: hash the **absolute** tile index (offset + world origin, not camera-relative). Wrap advected coordinates instead of clamping them. | C3 (tile pops) | `cloud_live_field.gdshaderinc:40-58`; `vdb_morph.glsl:44-45`; `LiveCloudField.cs:274-276` | S |
| 1.3 | Consistent morph: use the same t for displacement and blend (linear or smoothstep in both, not mixed). Optionally sample frame A's velocity at the midpoint position (semi-Lagrangian). Remove the fixed per-stamp A/B overrides. Make the swirl phase continuous. | C7 (ghosting, keyframe jumps) | `vdb_morph.glsl:36-50,69-70,85`; `VdbCloudSource.cs:389`; `VdbCloudVolume.cs:124-131,429` | S–M |
| 1.4 | Light march on bakes: set Reference to the shader's existing split mode (write `cloud_light_split_km` ≈ 0.3, `cloud_light_far_steps` 6–10, `cloud_light_far_taps` 2–4 from `CloudVolumeHost`, and lower Reference's `CloudLightSamples` from 32 to about 6–8, because split mode uses `cloud_light_steps` as its uniform near-step count, `cloud_volume.gdshaderinc:491,496`; left at 32, the light march grows from 32 to 44–72 taps) and add per-step jitter. Keep the CPU sun-depth table **off** inside bakes: it is built from the procedural `CloudVolume`. A bake-aware light term arrives with 1.10's GPU pass. | C5 (light leaks, banding in cores) | `cloud_volume.gdshaderinc:29-33,403-441,482-516`; `CloudVolumeHost.cs:199,256-260`; `LightingQualitySettings.cs:369-389` | S |
| 1.5 | Multi-scatter thin limit: keep octave 0 at weight 1 and scale octaves i ≥ 1 by (1 − e^{−τ_local}), so thin edges are exactly single scatter and thick cores keep their energy. Leave `cloud_octave_normalise` false except as an A/B: it divides octave 0 too and dims the silver lining. Then fit a, b, c per genus against CloudTracer plates. Fix the ambient term: use sky visibility (τ upward), not sun τ, and replace grey luma with sky SH. | C5 (over-bright edges, flat cores) | `CloudVolumeHost.cs:580-586`; `cloud_volume.gdshaderinc:44,597-614,747-748`; `sky_cloud_volume.gdshaderinc:189-206` | M |
| 1.6 | Keep the procedural field beyond the bake fade. Stop zeroing it whenever a bake outlook is live; drive its coverage and genus from the bake's outlook, so the sky past 6–38 km is not empty. | C2 (empty horizon on Reference) | `cloud_live_field.gdshaderinc:486,504,523,529-541` | M |
| 1.7 | "Bake fidelity" mode, default-on for Reference: bypass the σ threshold and squash, procedural carve, base cut, extinction caps and altitude colour multipliers. Keep the old path behind a toggle for comparison. | C4 (not WYSIWYG) | `cloud_live_field.gdshaderinc:300-463,597-642`; `sky_cloud_volume.gdshaderinc:487-489` | S |
| 1.8 | Slab layers: remove the view-transmittance-as-sun-shadow double multiply, the `max(sun.y, 0.24)` clamp and the hard-coded warm tints. Sunlight already arrives reddened from the transmittance LUT. | C10 (double-reddened sunsets) | `sky_mid_clouds.gdshaderinc:370,375,411,462,525,732`; `sky_cloud_volume.gdshaderinc:579-583,595,620` | S |
| 1.9 | Clamp the pseudo-height to [0, 1] where it is returned, so ground bounce can never go negative. | C5 | `cloud_live_field.gdshaderinc:594` (return); call sites `cloud_volume.gdshaderinc:736-737,750` (and `:754` for variants without `SKY_AIR_SEGMENTS`) | S |
| 1.10 | Shadow from the bakes: add a GPU compute pass that integrates τ through the **same** live field along the sun and writes the texture passed to `light_directional_set_cloud_shadow` (godot `rendering_server.h:343`). R = transmittance pre-raised to 1/`cloud_shadow_exponent`, as `CloudShadowMap.cs:154` does today. Terrain, water and froxel god rays then follow the bakes. If the map becomes camera-centred, switch the three engine consumers from REPEAT to a clamp-to-border sampler with a distance fade. | C6 (bakes cast no shadow) | new `cloud_shadow_bake.glsl`; `WeatherHost.cs:737-748`; godot `scene_forward_clustered.glsl:1156-1160`, `volumetric_fog_process.glsl:492-494`, `sky.glsl:173-174` | M |
| 1.10b | Cloud shadow in ray-traced hit shading (engine fork): bind the cloud-shadow texture and its plane into the ray-scene descriptor set and multiply the directional-light term in `ray_scene_direct_light` (godot `ray_scene_inc.glsl:926-931`, aliased as `gi_hit_direct_light` at `:972` and called from `ray_scene_hit_shade_inc.glsl:49`), so DDGI probes and GI bounce light see clouds. ReSTIR GI compiles the same function (`modules/gi_restir/restir_shim.py:5-8`; `restir_gi.glsl:1070,1073,1452`), so its pipeline must bind the texture in the same change, or the term must sit behind a define. Today no RT path reads it. | C6 (GI ignores clouds) | godot `ray_scene_inc.glsl:864,926-931,972`, `ray_scene.cpp`, `modules/gi_restir/shaders/restir_gi.glsl`, `modules/gi_restir/restir_shim.py` | M |
| 1.11 | sqrt-encode σ in `.ocv4` R (1–10 km⁻¹ goes from about 6 to about 29 codes; step ≈ 15 % at 1 km⁻¹). Add a header flag and a re-export; every reader decodes `R²`. Decoding after hardware filtering thins edges (half-way to empty decodes to σ/4), so check silhouettes on P1. Alternative: decode once in `vdb_morph` and keep its output in R16F (`CloudLiveVdbRgba8Out=false`). | C8 (contouring in wisps and virga) | exporter; `vdb_morph.glsl:49,88` (blend and stamp weight in decoded space); `cloud_live_field.gdshaderinc:205,208,393-398,405-406,513-514,736`; `VdbCloudSource.cs:225` | S |
| 1.12 | CPU hitches:<br>- move the `CloudField` builds off the main thread;<br>- reuse the noise disk cache in all four `new CloudVolume()` sites;<br>- cap `Parallel.For`;<br>- dispose the `ImageTexture3D` per publish;<br>- coarsen the 0.643° sun key grid;<br>- ping-pong the A/B slots instead of re-uploading both on each advance, and upload the new keyframe in slices across frames. | C11, C8 (upload stalls) | `CloudVolumeHost.cs:538-543`; `Volume/CloudVolume.cs:31-32`; `RegionalShapeSampler.cs:17`; `CloudShadowMap.cs:146`; `Optics/CloudSunDepthPublisher.cs:139`; `Core/Cloud/CloudKeyGrid.cs:10-15,55-63`; `VdbCloudSource.cs:636-652` | M |
| 1.13 | Housekeeping:<br>- unregister the CloudBox fallback `[ModuleInitializer]`;<br>- reword the "Simulated clouds" label and give it a cost;<br>- delete or wire `cloud_genera.json` / `cloud_families.json`. | — | `CloudBoxLiveHost.cs:116-131`; `LightingQualitySettings.Weather.cs:93` | S |

**Gate G1.** Plates P1, P3, P6 and P7 at the existing architecture (Reference tier, where the bakes run) must show:
- temporal instability reduced at least 3× against the baseline captured in G1.0;
- no tile re-rotation event in a 10-minute drive;
- shadows under baked storms matching the visible cloud (P7), including in GI bounce light after 1.10b;
- no frame-time regression.

Phase 1 alone does **not** reach budget, because the march still runs in `sky()` at full resolution. That is Phase 2a.

### 6.2 Phase 2: the hybrid architecture (§5)

| # | Work | Depends on | Effort |
|---|---|---|---|
| 2a | **Compute cloud renderer** out of `sky()`:<br>- trace at ¼ resolution with a 2×2 or 4×4 STBN update order;<br>- temporal reconstruction with wind-aware reprojection and a depth-rejecting 3×3 AABB clamp;<br>- checkerboard min/max depth ray placement and a closest-depth upsample;<br>- honour scene depth;<br>- composite under the froxel fog, with froxel injection of cloud density for 0–600 m (P1b).<br>Initially it renders **today's** fields, so it is a drop-in replacement. | G1 | L |
| 2b | `.gcl` v2 format, the `ge_cloud_export` HDA ((P, T, K, I) BC7 + ½-res BC4 SDF, optional V±) and the `.ocv4` → `.gcl` converter | — | M |
| 2c | Nested camera-centred clipmap (C0–C3), instance placement on the absolute world grid with shear-aligned rotation, per-instance real-time lifecycle, brick-dirty splat with K renormalisation | 2b | L |
| 2d | Nubis³ density sampler (P/T/K up-rez), new 4-channel noise, SDF/adaptive step, near/far split | 2a, 2c | M |
| 2e | Light grids LG0/LG1 (τ_sun, τ_up) toward the dominant light, and the cloud shadow map from the composed field; retire the C# `CloudVolume` for rendering | 2c | M |
| 2f | Stratiform genera (St, Sc, As, Ac, Ns) generated into the same clipmap from the weather map plus profile LUT strips; retire the 2.5D slab shaders | 2c | M |
| 2g | Far layer F (1024², column τ plus base, top and anvil-top height) with Cb/storm column impostors for 51–300 km | 2c | M |
| 2h | Standard tier on the same graph (§5.7); retire the flat 2D layer on Standard; Baseline keeps a procedural-only variant | 2a–2g | M |
| 2i | Houdini sim production: 12 Cu variants + 2 Cb incus + 2 mammatus/lenticular patches, each with a full lifecycle; re-grid the 7 storm archetypes to ≤ 256×256×160. 2c can start on converted `.ocv4` storms meanwhile | 2b | L (TD) |

**Gates**
- **G2.1 Performance.** A clear and a stormy plate on each GPU class, at or under the budgets in §6.5.
- **G2.2 Fidelity.** The per-plate limits in §6.4 for P1–P8 and P10, measured on High at 1440p and Standard at 1080p. The Houdini preview HDA and the engine agree on silhouettes, compared on an edge mask.
- **G2.3 Evolution (the novel part).**
  - An A/B blind review of a 20-minute time-lapse: P cross-fade against optional V± advected morph against a frozen keyframe.
  - Ship V± only if reviewers prefer it at least 70 % of the time.
  - Per-instance lifecycle has to read as "clouds growing and dying" with no visible pops: the lifecycle clip's 99th-percentile and maximum frame-to-frame luminance spikes are no higher than a static-weather clip's.

### 6.3 Phase 3: advanced optics, storms and renderer integration

| # | Work | Effort |
|---|---|---|
| 3.1 | Ice-crystal phase LUT (22° and 46° halos, parhelia) driven by I. Retire the overlay optics in `sky_weather_optics.gdshaderinc` | M |
| 3.2 | Physically placed lightning: a point source with an 8-tap τ march and a diffusion broadening factor fitted to CloudTracer. Nubis³'s `pow(1 − d/r, 12)·(1 − sat(5ρ))` glow is the cheap fallback | M |
| 3.3 | Rain shafts and virga as a lit medium, using the bake rain map and σ_rain | M |
| 3.4 | Cloud-shadowed air in-scatter: shadow-map taps inside `SKY_AIR_SEGMENTS`. This gives real crepuscular rays across the distant sky; retire the sin-sum fan | M |
| 3.5 | Path-tracer integration:<br>- the P7 cloud radiance map feeds the miss shader and environment;<br>- confirm that 1.10b's cloud-shadow term reaches ReSTIR GI, whose hit lighting calls the same `ray_scene_direct_light` (`restir_gi.glsl:1070,1073,1452`); the ReSTIR pipeline binds the texture in the same change as 1.10b;<br>- add correct cloud motion vectors for any future DLSS-RR | M |
| 3.6 | Optional 2D coverage driver (§3.3; weak precedent, so the team decides whether it meets the "proven" rule): a 256² temperature/humidity advection map that outputs coverage, genus and birth rate, A/B-tested against the authored synoptic director on P8 | M |
| 3.7 | Multi-scatter calibration v2: a 2D LUT, indexed by (τ_sun, P) per genus, of the ratio of CloudTracer's full multi-scatter to engine single scatter. It replaces hand octaves where it wins FLIP | M |
| 3.8 | Photo mode: progressive in-engine delta tracking over the same clipmap, using CloudTracer's estimator | L |
| 3.9 | Radstorm emission and absorption channel, authored in Houdini (§5.5) | S–M |

**Gate G3.** Plates P4, P5, P9 and P10 pass. The PT reference mode and the raster mode match on sky and sun visibility within FLIP 0.05.

### 6.4 Acceptance plates

Every plate is checked against a CloudTracer render of the same field and against real photographs. FLIP is the mean over the cloud mask unless a percentile is named. Limits apply on High at 1440p and Standard at 1080p; frame-time and VRAM limits are those of §6.5. P1's limits were set first; the others are proposed and should be confirmed against the G1.0 baseline.

| Plate | Setup | Pass criteria | Limits |
|---|---|---|---|
| **P1 Golden-hour cumulus** | Fair Cu field including Cu at 15–30 km, sun 4° above the horizon, camera at ground looking toward the sun and at the anti-solar point | Silver lining from the Mie forward peak on backlit edges; warm tops, blue-grey bases; dark undersides lit by ground bounce; fogbow (~140°) visible on the anti-solar side where droplet clouds are sunlit; edge/crevice contrast matches CloudTracer | FLIP ≤ 0.10; no banding at 8-bit output; instability ≤ 0.5 % |
| **P2 Anvil storm** | Mature Cb at 60, 100 and 150 km, noon and late afternoon | Anvil visible at 150 km with correct planet curvature and aerial perspective; no fade cut at the C3 edge (51 km); overshooting top and anvil shear readable; shadowed flank | FLIP ≤ 0.15; anvil visible ≥ 150 km |
| **P3 Overcast Sc** | Cover 0.9 Sc deck, sun 30° | Rolls and gaps visible; diffuse ground lighting with soft shadow edges | FLIP ≤ 0.08; deck base luminance within ±10 % of CloudTracer |
| **P4 High cirrus** | Ci or Cs at 9 km, sun 25° | Fibrous texture; 22° halo arc where Ci is optically thin, absent under thick Ci | FLIP ≤ 0.12 |
| **P5 Night moonlight** | Full moon at 35°, Cu, overcast deck over a lit FO4 settlement | Moon-lit edges with the forward lobe; settlement-glow bounce on deck bases; no low-luminance noise after reconstruction | FLIP ≤ 0.12; instability ≤ 1 % |
| **P6 Foreground silhouettes** | 30°/s pans past trees, power lines and the Boston skyline against bright Cu, with a 20 m/s cloud-level wind | Halo-free edges; no ghost trails after 4 frames; no flicker at depth edges (RDR2's admitted failure mode); no wind smear | Halo ≤ 1 px; instability ≤ 0.5 % |
| **P7 Terrain cloud shadows** | Broken Cu over the Commonwealth, 1-hour time-lapse | The shadow pattern matches the clouds above, including bakes; god rays under bases in froxel fog; shadow speed matches wind at cloud level; GI bounce darkens under clouds (after 1.10b) | Shadow-mask IoU ≥ 0.9 against the march's τ |
| **P8 Weather time-lapse** | Clear → fair Cu → congestus → Cb → clearing over 20 real minutes (≈ 6.7 game-hours at TimeScale 20) | No pops; no visible repetition (blind review); coverage evolves through growth and decay, not a threshold sweep | Max frame Δluma ≤ the static clip's p99 and max (as G2.3) |
| **P9 Radstorm** | `storm_radstorm_tower` at 5–20 km | Green emission reads as in-cloud light, not a tint; lightning lights the cloud volumetrically | Blind review |
| **P10 Fly-through** | Vertibird from 300 m through a Cu base to above the deck | No seam at the froxel-to-march hand-off (P1b); no pop across the C0–C3 level bands; up-rez detail stays stable (no crawling) | FLIP ≤ 0.15; frame time ≤ the §6.5 fly-through limit |

### 6.5 Budgets (hard limits for the gates)

Estimates behind these limits are in §5.6 (time) and §5.2B (memory).

| | Reference, 1440p (RTX 5090) | High, 1440p (RTX 4090) | High, 1080p | Standard, 1080p (mid-range reference GPU) |
|---|---|---|---|---|
| Clear and fair weather | ≤ 1.0 ms | ≤ 1.0 ms | ≤ 0.7 ms | ≤ 0.45 ms |
| Storm in view | ≤ 1.5 ms | ≤ 1.5 ms | ≤ 1.1 ms | ≤ 0.5 ms (sample cap 48, impostor beyond 12.8 km) |
| Inside a cloud (fly-through) | ≤ 2.0 ms (transient) | ≤ 2.0 ms (transient) | ≤ 1.5 ms | ≤ 0.8 ms |
| VRAM resident | ≤ 220 MB (≤ 200 MB with the library capped at 40 MB) | ≤ 130 MB | ≤ 120 MB | ≤ 50 MB |
| Disk (cloud library) | ≤ 1.1 GB (storms ≤ 256×256×160; brick aprons and page tables measured, not estimated) | same | — | ½-res library ≤ 0.15 GB |
| CPU main thread | ≤ 0.1 ms per frame; no hitch over 2 ms | same | — | — |

---

## 7. What is unverified, and how to close each gap

| Gap | Why it matters | How to close it |
|---|---|---|
| No RTX timing for any proposed pass. Fixed-cost passes are scaled from console talks; P5 comes from a texture-rate model (15 lookups per full sample, 30–50 % of peak) | Every budget in §4–§6 | G1.0 harness; profile Phase 2a on today's fields before 2c |
| Per-cell lifecycle evolution and the optional V± advected morph have no shipped precedent | Core of the "living sky" claim | Gate G2.3: blind A/B time-lapse; fallback is a P cross-fade |
| How Nubis³ builds the dimensional profile from a sim is not in the deck, nor is the body of `ValueErosion` | Channel P derivation (§5.2A), up-rez | Inspect the public Nubis Voxel Cloud Pack (NVDF TGA/VDB) for reference only (no licence stated); validate our derivation with the CloudTracer side-by-side |
| BC7 (P, T, K, I) vs BC6H quality on low-density cloud fields; Vulkan 3D BC support per device | Banding in thin outflow | Engine has `CompressedTexture3D` and BC formats in `texture_storage.cpp`; still query `vkGetPhysicalDeviceImageFormatProperties` and PSNR-test on our assets; fallback 2D-array slices |
| Whether 50 m profile voxels (43–64:1 against the noise, vs Nubis³'s 16:1) read as blocky up close | Near-field silhouettes | P1/P10; Reference can add a 25 m level within 3.2 km (+25 MB) |
| 100–300 km horizon method (far layer F with column impostors) | Plate P2 | Engineering extrapolation of GoT/RDR2/HZD; prove on P2 |
| MSFS, Avatar, GT7, Star Citizen, God of War, Sea of Thieves and AC Shadows internals | Possible precedents (AC Shadows "Atmos" for coverage simulation) | Primary talks not reachable or not published; revisit if GDC Vault material becomes available |
| What HZD's weather-simulation shader solves, and whether it ran during gameplay | Whether the optional 2D coverage driver (§3.3) has a real shipped precedent | The 2015 prototype talk gives only its outputs (coverage, precipitation, type) and art-direction controls; Nubis 2017 says it produced the cloud maps for most of the game but not when it ran. Ask Guerrilla or treat it as unproven; if built, A/B our own on P8 |
| Hillaire 2016 and Wrenninge 2013 primary texts were not fetched | The integration step and octave form are quoted via Toft 2016, RDR2 and UE5 | Read the originals before finalising §5.5 constants |
| Cost and correctness of the new cloud-shadow term in ray-traced hit shading (item 1.10b) | GI bounce light under clouds; today no RT path reads the shadow | Implement, then check P7 with GI on |
| DLSS Ray Reconstruction behaviour with participating media | Future DLSS-RR integration | No official statement found; the fork has no DLSS integration in source |
| Wrenninge a/b/c constants and their energy behaviour | Edge brightness, core darkness | Calibrate per genus against CloudTracer (Phase 1.5) instead of copying constants |

## 8. Sources

Primary sources were fetched and checked during this research unless marked *(not fetched)*.

- **[HZD-2015]** A. Schneider, N. Vos. "The Real-time Volumetric Cloudscapes of Horizon: Zero Dawn." SIGGRAPH 2015 Advances in Real-Time Rendering. https://www.advances.realtimerendering.com/s2015/The%20Real-time%20Volumetric%20Cloudscapes%20of%20Horizon%20-%20Zero%20Dawn%20-%20ARTR.pdf
- **[Nubis-2017]** A. Schneider, N. Vos. "Nubis: Authoring Real-Time Volumetric Cloudscapes with the Decima Engine." SIGGRAPH 2017 Advances. https://advances.realtimerendering.com/s2017/Nubis%20-%20Authoring%20Realtime%20Volumetric%20Cloudscapes%20with%20the%20Decima%20Engine%20-%20Final%20.pdf
- **[NubisEvolved-2022]** A. Schneider. "Nubis, Evolved: Real-Time Volumetric Clouds for Skies, Environments, and VFX." SIGGRAPH 2022 Advances. https://advances.realtimerendering.com/s2022/SIGGRAPH2022-Advances-NubisEvolved-NoVideos.pdf
- **[Nubis3-2023]** A. Schneider. "Nubis³: Methods (and madness) to model and render immersive real-time voxel-based clouds." SIGGRAPH 2023 Advances. https://advances.realtimerendering.com/s2023/Nubis%20Cubed%20(Advances%202023).pdf, course page https://advances.realtimerendering.com/s2023/index.html
- **[RDR2-2019]** F. Bauer. "Creating the Atmospheric World of Red Dead Redemption 2: A Complete and Integrated Solution." SIGGRAPH 2019 Advances. https://advances.realtimerendering.com/s2019/index.htm (slides_public_release.pptx)
- **[GoT-2021]** J. Patry. "Real-Time Samurai Cinema: Lighting, Atmosphere, and Tonemapping in Ghost of Tsushima." SIGGRAPH 2021 Advances. https://advances.realtimerendering.com/s2021/index.html
- **[Hillaire-2016]** S. Hillaire. "Physically Based Sky, Atmosphere and Cloud Rendering in Frostbite." SIGGRAPH 2016 PBS course *(not fetched; cited via [Toft-2016])*. https://media.contentapi.ea.com/content/dam/eacom/frostbite/files/s2016_pbs_frostbite_sky_clouds.pdf
- **[Hillaire-2020]** S. Hillaire. "A Scalable and Production Ready Sky and Atmosphere Rendering Technique." EGSR 2020 *(not fetched)*. https://diglib.eg.org/handle/10.1111/cgf14050
- **[Toft-2016]** A. Toft, H. Bowles, D. Zimmermann. "Optimisations for Real-Time Volumetric Cloudscapes." arXiv:1609.05344. https://arxiv.org/pdf/1609.05344
- **[Wrenninge-2013]** M. Wrenninge, C. Kulla, V. Lundqvist. "Oz: The Great and Volumetric." SIGGRAPH 2013 Talks *(not fetched; the octave form is cited via [RDR2-2019] and [UE-Clouds])*. https://fpsunflower.github.io/ckulla/data/oz_volumes.pdf
- **[JdE-2023]** J. Jendersie, E. d'Eon. "An Approximate Mie Scattering Function for Fog and Cloud Rendering." SIGGRAPH 2023 Talks. https://research.nvidia.com/labs/rtr/approximate-mie
- **[UE-Clouds]** Epic Games. "Volumetric Cloud Component" (UE 5.9 docs). https://dev.epicgames.com/documentation/en-us/unreal-engine/volumetric-cloud-component-in-unreal-engine
- **[UE-SVT]** Epic Games. "Sparse Volume Textures." https://dev.epicgames.com/documentation/unreal-engine/sparse-volume-textures-in-unreal-engine
- **[NanoVDB-2021]** K. Museth. "NanoVDB: A GPU-Friendly and Portable VDB Data Structure." SIGGRAPH 2021 Talks. https://research.nvidia.com/labs/prl/nanovdb/nanovdb2021.pdf
- **[NeuralVDB-2024]** D. Kim, M. Lee, K. Museth. "NeuralVDB." ACM TOG 2024. https://research.nvidia.com/labs/prl/neuralvdb/neuralvdb2024.pdf
- **[Zellmann-2025]** S. Zellmann, M. Jaros, J. Amstutz, I. Wald. "GPU Volume Rendering with Hierarchical Compression Using VDB." EGPGV 2025. https://arxiv.org/html/2504.04564v2
- **[Hofmann-2021]** N. Hofmann, J. Hasselgren, P. Clarberg, J. Munkberg. "Interactive Path Tracing and Reconstruction of Sparse Volumes." PACMCGIT 4(1), 2021. https://research.nvidia.com/publication/2021-03_interactive-path-tracing-and-reconstruction-sparse-volumes
- **[VolReSTIR-2021]** D. Lin, C. Wyman, C. Yuksel. "Fast Volume Rendering with Spatiotemporal Reservoir Resampling." ACM TOG 40(6), 2021. https://graphics.cs.utah.edu/research/projects/volumetric-restir/
- **[RPNN-2017]** S. Kallweit, T. Müller, B. McWilliams, M. Gross, J. Novák. "Deep Scattering: Rendering Atmospheric Clouds with Radiance-Predicting Neural Networks." ACM TOG 36(6), 2017. https://arxiv.org/abs/1709.05418
- **[HaloRT-2026]** L. Leonard, R. Westermann. "Real-Time Volumetric Light Transport Inference without a Path." arXiv 2611.12103 (preprint). https://arxiv.org/html/2611.12103
- **[MRPNN-2023]** J. Hu et al. "Deep Real-time Volumetric Rendering Using Multi-feature Fusion." SIGGRAPH 2023. https://sites.cs.ucsb.edu/~lingqi/publications/paper_mrpnn.pdf. Timings not verified here.
- **[Stormscapes-2020]** T. Hädrich et al. "Stormscapes: Simulating Cloud Dynamics in the Now." ACM TOG 39(6), 2020. https://storage.googleapis.com/pirk.io/papers/Haedrich.etal-2020-Stormscapes.pdf
- **[STBN-2022]** A. Wolfe, N. Morrical, T. Akenine-Möller, R. Ramamoorthi. "Spatiotemporal Blue Noise Masks." EGSR 2022. https://research.nvidia.com/publication/2022-07_spatiotemporal-blue-noise-masks
- **[RTXVol-2025]** NVIDIA. GDC 2025 neural rendering / RTX Volumetrics article. https://developer.nvidia.com/blog/nvidia-rtx-advances-with-neural-rendering-and-digital-human-technologies-at-gdc-2025
- **[CDPR-2023]** Wccftech interview with J. Knapik (CD Projekt Red) on Cyberpunk 2077 path tracing, April 2023. https://wccftech.com/cyberpunk-2077-path-tracing-q-a-plenty-room-improve/
- *(not fetched)* Unity HDRP volumetric clouds blog (2021.2); Ubisoft AC Shadows "Atmos" Tech Q&A; GDC 2026 "Demystifying the Clouds of Borderlands 4"; GDC 2023 GT7 sky talk.
