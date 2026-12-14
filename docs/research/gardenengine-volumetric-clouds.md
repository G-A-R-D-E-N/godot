# Lifelike real-time volumetric clouds for GardenEngine

**How to use Houdini bakes, measured against shipped and state-of-the-art methods**

*Scope.* This report audits Garden-Engine's cloud stack (`G-A-R-D-E-N/Garden-Engine@10e364f`, `main`, read-only) and the engine fork (`G-A-R-D-E-N/godot`). It compares that stack with shipped and published cloud systems and recommends an architecture.
- **Fixed constraint:** the in-game LES solver is out; Houdini bakes are the content source. Runtime simulation is acceptable only where a shipped game has proven it.
- **Not reachable from this session:** `D:\claude\weather\docs` and the bake files themselves (`res://data/weather/vdb` is not in the repo). Bake sizes are therefore taken from code paths and headers, not from the assets.
- **Evidence labels:**
  - **[shipped]**: a figure measured in a shipped title's talk;
  - **[code]**: Garden-Engine's own labels;
  - **[calc]**: my arithmetic;
  - **[est]**: an engineering estimate.
  
  There is no RTX measurement of any proposed pass yet. Producing one is the first gate (§6.0).

---

## 0. Decision summary

**1. The bakes are the right content. The way they reach the screen is the problem.** The three biggest realism ceilings today (§1.3):
- **C1:** the volumetric march runs per pixel, every frame, inside Godot's `sky()`, with static jitter and no temporal reconstruction. Clouds can never appear in front of distant terrain. The code's own cost labels say 5.5–8.5 ms on High and 16–27 ms on Reference (RTX 5090, 1080p).
- **C2/C3:** the Houdini bakes are *tiled*. Each tile's rotation is re-hashed relative to the camera, so tiles re-rotate when the camera or the drift crosses a tile edge. Bakes also end at a fade radius (4–6.4 km fair weather, 26–38 km Cb), leaving the horizon empty.
- **C4/C5/C6:** the shader re-sculpts the bake (about 40 thresholds, colour multipliers from 0.16 to 1.96). The light march is geometric and the multi-scatter octaves are unnormalised. Bakes cast no shadow: the terrain is shadowed by a different, procedural field.

**2. Recommended architecture (§5): a Nubis³-style Houdini cell library, instanced as a living population and rendered by a temporal compute march.**
- **Bake format.** Bake **per-genus cells**, not skies. Each has lifecycle keyframes storing a smooth *dimensional profile*, a *detail type* and a *density scale* (BC6/BC7, 1 B/voxel), plus an **SDF** (BC1/BC4, 0.5 B/voxel). This is Guerrilla's shipped Burning Shores representation [Nubis3-2023]: 8 m voxels up-rezzed to "0.5 meter precision", 25 MB per cloudscape.
- **Runtime population.** Cells are instanced on an absolute world grid into a camera-centred clipmap. Each cell carries its own birth-to-decay clock, and weather changes the *population* (birth rate, genus mix, lifetime) rather than swapping tiles.
- **Stratiform genera** (St, Sc, As, Ac, Ns, Ci) stay procedural, in the same field. They share one lighting model and one shadow.
- **Rendering.**
  - A ¼-resolution compute march with SDF skipping and temporal reconstruction in the RDR2/UE5 style.
  - Jendersie–d'Eon Mie (already in the code), Wrenninge octaves calibrated against CloudTracer, energy-conserving integration, Nubis³ light grid and profile ambient.
  - A GPU-built cloud shadow fed to the existing `light_directional_set_cloud_shadow` plumbing.
  - A far impostor out to 150–300 km.
- **Budget [est].** 0.7–1.25 ms at 1440p on an RTX 4090, 0.35–0.5 ms on Standard at 1080p. VRAM 120–235 MB (High/Ultra), 55–75 MB (Standard). Disk 0.6–1.2 GB.

**3. Rejected, with evidence (§2, §3, §4):**
- **Full-sky VDB/3D-texture loops:** 2.6 GB per frame at 25 m over 64 km [calc]; tiles repeat about 490× to the horizon [calc]; HZD's own attempt "fell apart when we put the clouds in motion".
- **Runtime fluid simulation:** no shipped game found.
- **Path-traced clouds:** 55–142 ms at 1080p on a 3090.
- **NanoVDB / NeuralVDB as runtime formats:** software filtering; 46–52× slower sampling. Both are kept as disk/interchange formats.

**4. Roadmap (§6).**
- **Phase 1:** 13 local fixes on today's code (frame-varying jitter, world-anchored tiles, consistent morph, fixed-step light march, normalised octaves, a bake-driven shadow map, CPU hitches). Each cites a file and line.
- **Phase 2:** the compute renderer first, as a drop-in for today's fields, then the library, clipmap and up-rez.
- **Phase 3:** ice halos, physical lightning, lit rain shafts, cloud-shadowed air rays, path-tracer integration, photo mode.
- **Ten acceptance plates** with FLIP-against-CloudTracer and stability limits.

**5. The main risk is the novel part.** Per-cell lifecycle evolution has no shipped precedent: Nubis³ voxels are "Pseudomotion Only". It is isolated behind gate G2.3, with a safe fallback: cross-fade the smooth profiles and leave the detail noise to animate.

**Optional input that would sharpen §2 and §5:** actual bake grid sizes, voxel sizes, frame counts and disk sizes per archetype, plus the Standard-tier target GPU. I sized everything from code paths.

---

## 1. Current-state diagnosis (audited on `G-A-R-D-E-N/Garden-Engine@main`, commit `10e364f`)

All paths are relative to the Garden-Engine repo. "Verified" means an adversarial second reader re-opened the cited lines. Shader defaults overridden by C# at runtime are reported with their **runtime** values.

### 1.1 What actually renders, by tier

| Tier | What draws the clouds | Light march | Cost label in code |
|---|---|---|---|
| Standard (default unless NVIDIA desktop RTX 4090/5090 ≥ 20 GB) | Flat 2D `cloud_noise` layer at 2 km (24 km tile). `VolumetricClouds=false` (`OpenCw.World/Lighting/Quality/LightingQualitySettings.cs:284-289`; start tier `LightingStartTier.cs:40-42,97-106`). Players can force volumetrics on (`scripts/UI/GameSettings.cs:80,745`) | — | none |
| High (auto tier on 4090/5090) | Procedural **shaped** noise slab (`atmosphere_sky_shaped.gdshader`, `CloudShapeOptions.Port`) + 2.5D Ac/As/Ci/St/Sc slab layers. **No Houdini bakes**: `LiveClouds=false` (`LightingQualitySettings.cs:323`) | 128 view / 12 light, growth 1.5, plus sun-depth table | "about 5.5 to 8.5 ms more each frame under a clear sky … (RTX 5090, 1080p)" (`LightingQualitySettings.Weather.cs:86`) |
| Reference | Houdini `.ocv4` bakes through `LiveCloudField` + 2.5D layers. Procedural noise is **zeroed** whenever a bake outlook is live (`cloud_live_field.gdshaderinc:538`) | 256 view / 32 light, growth 1.5, sun-depth table **off** (`LightingQualitySettings.cs:382-389`) | "about 16 to 27 ms … clear sky, about 3 to 5 ms when overcast (RTX 5090, 1080p)" (`…Weather.cs:87`) |

The production Houdini path therefore only exists on the tier nobody gets by default, and its label still describes the abandoned LES box ("Simulated clouds: live cumulus within about 6.4 km … Cost not measured yet", `…Weather.cs:93`). The abandoned CloudBox solver is still armed as a fallback provider through a `[ModuleInitializer]` (`Regional/CloudBox/Sim/Runtime/CloudBoxLiveHost.cs:116-131`); it only refuses while `VdbMode && !AllowVdbFallback`.

### 1.2 What is already good and must be kept

- **Phase function.** Octave 0 samples a tabulated Mie log-phase LUT (`opencw/data/weather/cloud_phase_mie.bin`, 512 forward + 128 backward nodes with `u=(1−cosθ)^¼` warping, `Core/Cloud/CloudPhaseTable.cs`, `cloud_volume.gdshaderinc:380-393,590`). Higher octaves use the Jendersie & d'Eon 2023 HG+Draine droplet fit with a glory back-lobe (`Core/Cloud/CloudDropletPhase.cs:3-54`, `cloud_volume.gdshaderinc:91-93,351-378`). This is already state of the art for the single-scatter lobe.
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
- Result: wood-grain slicing through sharp bake gradients that TAA cannot converge, and a cost 5–25× over the 1–1.5 ms target.
- Second consequence: the sky shader only shades background pixels, so clouds can never appear in front of distant terrain or far-LOD buildings, and they have no depth for reprojection or upsampling.

**C2. Baked clouds stop at the fade radius and the rest of the sky goes empty (Reference).**
- The live weight fades at 4.0–6.4 km for fair bakes and 26–38 km for tall Cb (`LiveCloudField.cs:21-26,45-46`; `cloud_live_field.gdshaderinc:181-189`).
- With flow detail on, which is every tier with bakes, procedural noise is zeroed everywhere (`cloud_live_field.gdshaderinc:538`).
- Beyond the fade there is only an 8 % copy of the same tile at 22–58 km (`:504,523`), or a deck if Cover ≥ 0.88 (`:486`). Nothing remains past 58 km except the 2.5D layers.
- Real anvils are visible from 100–200 km. A Cb that ends at 38 km is the single biggest "game sky" tell on the production path.

**C3. Bakes tile periodically with camera-relative re-rotation, so tiles pop.** Verified.
- Each tile's rotation and mirror are hashed from `ci = floor((rel + offset)/extent)`, which is relative to the camera's tile (`cloud_live_field.gdshaderinc:47-56`; offset from `LiveCloudField.cs:274-276`). Every time the camera crosses a tile edge, or the 4 m/s drift wraps (`VdbCloudSource.cs:18,392-394`), every visible tile re-rotates in one frame.
- Advection clamps instead of wrapping (`vdb_morph.glsl:44-45`), so edges break periodicity.
- The world-anchored isolated-cell path has no production writer. `LiveCloudField.IsolatedCell` is set only in tests; `CloudVolumeHost.cs:933` writes a different struct field.

**C4. The shader re-sculpts the Houdini result, so the bake is not WYSIWYG.**
- σ below ~0.8 km⁻¹ is removed and the ramp to 10 km⁻¹ is squashed (`cloud_live_field.gdshaderinc:421-423`).
- Procedural carve erodes the shell wherever 0.42–2 km tiling noise exceeds ~0.55 (`:428-435`).
- Bases are cut to `BaseM + 0.06 km` (`:316-317`), extinction is capped at 280/115 km⁻¹ (`:463`), and roughly 40 thresholds keyed on descriptor Base/Top/Cover switch between cumulus, Cb, stratus and cirrus looks (`:300-463`).
- Lit radiance is then multiplied by altitude-band colour factors from 0.16 to 1.96, independent of sun angle (`sky_cloud_volume.gdshaderinc:487-489`; `cloud_live_field.gdshaderinc:597-642`).
- Artists cannot iterate in Houdini and trust what they see in game.

**C5. Light transport on bakes is a geometric light march with heuristic ambient and multiple scattering.** Verified.
- **Sun transmittance:** 32 light steps with growth 1.5 (`cloud_volume.gdshaderinc:28,509-516`; never written by C#). For a 22 km sun path the first step is 2.5 cm, about 24 of 32 steps fall inside the first kilometre, and the last step is D/3 ≈ 7 km with one unjittered tap.
  - Cores and anvils at σ 100–280 km⁻¹ get a 6–8-tap optical-depth estimate, which causes light leaks and banding.
  - The sun-depth table is disabled inside the bake (`:470`) and off at Reference (`LightingQualitySettings.cs:382`).
- **Multiple-scattering octaves are unnormalised:** total weight 1.75 for storm/congestus (3 octaves, 0.5/0.5/0.5) and 2.24 for fair weather (4 octaves, a=0.46, b=0.62, c=0.56) (`CloudVolumeHost.cs:580-586`; `cloud_octave_normalise=false`, `cloud_volume.gdshaderinc:44`). Thin edges are over-bright and deep cores are ambient-only.
- **Ambient:** an 8-tap sky-view-LUT average (`sky_cloud_volume.gdshaderinc:189-206`), occluded by `exp(−0.5·τ_sun·max(sun.y,0.25))`, which is the **sun-direction** optical depth, not sky visibility. The occluded part is replaced by grey luma (`cloud_volume.gdshaderinc:747-748`). Height visibility `0.35 + 0.65·h` uses a noise-driven pseudo-height that can leave [0,1], making ground bounce negative (`cloud_live_field.gdshaderinc:547-595`; `cloud_volume.gdshaderinc:754`).
- **Two-stream deck top-up:** reads the *procedural* CPU thickness map, not the bake (`sky_cloud_volume.gdshaderinc:264-306`).

**C6. Baked clouds cast no shadow.** Verified.
- Terrain, water, fog god rays, ground irradiance and DDGI all read `CloudShadowMap`, which is built on the CPU from the procedural `CloudVolume` (`WeatherHost.cs:737-748`; `Volume/CloudShadowMap.cs`). `BuildMedium`/`KeyForMedium` have no callers (`CloudShadowMap.cs:75-87`).
- Under a baked supercell the ground is lit by a different random field.

**C7. Morph artifacts.** Verified.
- `sampleMorph` advects both frames with **frame A's** displacement, linearly in t, while blending with `smoothstep(t)` (`vdb_morph.glsl:36-50`; only slot A uploads velocity, `VdbCloudSource.cs:639`). That gives double images whenever cells grow or rotate.
- Fair-pack stamps carry fixed A/B blend overrides that jump at every keyframe advance (`VdbCloudVolume.cs:124-131`; `vdb_morph.glsl:85`).
- Supercell swirl wraps at 2π (`VdbCloudSource.cs:389`). The lifecycle wraps backward from 1 to 0 with no external phase (`VdbCloudVolume.cs:429`).

**C8. Storage precision and residency.**
- R8 extinction is linear over `MaxExtinction·92` (`cloud_live_field.gdshaderinc:397`; `VdbCloudSource.cs:225`). At MaxExt = 4 that is 1.44 km⁻¹ per code, so thin wisps, anvil outflow and virga (1–10 km⁻¹) get about 7 levels and contour.
- Three dense RGBA8 3D textures are live (12 B/voxel): the 1024×1024×256 cap needs about 3.2 GB VRAM. Every keyframe advance uploads a whole frame on the render thread, for example 134 MB at 512×512×128 (`VdbCloudSource.cs:636-650`). There are no mips.

**C9. Genus-blind procedural sky (High and Standard).** Verified.
- One 1.5–4.0 km slab with edge profile (0, 0.04, 0.08, 1.0) is used for every weather (`Climate/CloudProfileFromWeather.cs:47-62`; `Climate/CloudShapeOptions.cs:7-16`). Weather moves only Coverage and ExtinctionPerKm (`Climate/WeatherBlend.cs:9-16,49-59`).
- `data/weather/cloud_genera.json` and `cloud_families.json` are loaded by nothing.
- The weather map is 256² value noise on a 24 km periodic tile (`Climate/CloudField.cs`), so it repeats about 9× to a 225 km horizon. Shape noise is 128³ RGBA8 with no GPU mips and no curl noise (`Climate/CloudNoise.cs:15-71`; `CloudNoiseTexture.cs:21`).
- `cloud_opacity_curve` zeroes α < 0.2 (`sky_cloud_volume.gdshaderinc:308-312,446`).

**C10. Air, haze and layers are not cloud-shadowed and are hand-tinted.**
- The air in-scatter along the view ray has no cloud shadowing. The sky shows a procedural sin-sum fan instead of shafts (`sky_weather_optics.gdshaderinc:28-96`), and a scalar `sky_cloud_shadow` dims everything (`atmosphere_sky_body.gdshaderinc:22`).
- The 2.5D slab layers use view-ray transmittance as a sun-shadow proxy, then multiply again (`sky_mid_clouds.gdshaderinc:370`; `sky_cloud_volume.gdshaderinc:579-583`). They clamp the sun path at `max(sun.y, 0.24)` and add hard-coded warm tints of about (1.5, 0.8, 0.5) on top of LUT-reddened sunlight (`sky_mid_clouds.gdshaderinc:375,411,462,525,732`). This double-reddens sunsets.
- Rain shafts are never sun-lit: they are ambient luma × 0.14–0.36 (`sky_cloud_volume.gdshaderinc:425,599`).

**C11. CPU hitches and mirror code.**
- Five `CloudField` builds run on the main thread (`CloudVolumeHost.cs:538-543`). `new CloudVolume()` re-bakes the noise without the disk cache in four places (`Volume/CloudVolume.cs:31-32`; `RegionalShapeSampler.cs:17`).
- The shadow map uses an uncapped `Parallel.For` (`CloudShadowMap.cs:146`). The rebuild key grid fires every 0.354° of sun elevation (`Core/Cloud/CloudKeyGrid.cs:8-15`). Each sun-depth publish leaks an `ImageTexture3D` until GC (`Optics/CloudSunDepthPublisher.cs:139`).
- The C# `CloudVolume` is a hand-maintained copy of the shader density, which is why nothing CPU-side can see the bakes.

---

## 2. Houdini bakes: what they can and cannot do

The team already uses Houdini bakes, and the runtime LES was dropped. That is the right call: §3.3 finds no shipped game running a 3D cloud fluid solver at runtime. The question is not *whether* to bake, but **what to bake and how the runtime uses it.** Five options are scored below. Figures marked [calc] are my arithmetic; everything else is cited.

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

**Repetition.** A cloud layer at 2 km is visible to about √(2·6371·2) ≈ **160 km** [calc]. A 12.8 km tile therefore repeats about 12 times along one line of sight and fills the visible disc about **490 times**. Four rotations times two mirrors give only 8 variants, so each variant appears about 60 times in one view [calc]. Today's camera-relative re-hash (ceiling C3) also makes them all re-rotate in a single frame.

**Weather.** A loop is one weather state. Six states (clear, fair Cu, congestus, overcast, storm, radstorm) need 30 directed transitions [calc]. Each is either a multi-GB sequence or a hard swap, which is what the code does today (ceiling C2/C7).

**Precedent.** Guerrilla tried this for HZD in 2015: tiling 3D textures from Houdini sims "fell apart when we put the clouds in motion", and every asset approach failed because "none of the solutions made the clouds evolve over time" [HZD-2015].

**Detail.** Even at 25 m a voxel is about 31 pixels wide at 1 km on a 1440p screen with a 60° vertical field of view (pixel footprint 0.80 m at 1 km [calc]). Raw density is blobby up close no matter what. Nubis³ needed 8 m voxels *plus* noise up-rez to reach "0.5 meter precision".

### 2.3 Option B: Houdini hero-cell library + dimensional-profile up-rez. **Verdict: the winning path.**

This is Nubis³'s shipped representation [Nubis3-2023], extended from one static cloudscape to an instanced population:
- **Bake** a smooth dimensional profile P, a detail type T and a density scale K (BC6, 1 B/voxel), plus an SDF (BC1, 0.5 B/voxel), per genus and per lifecycle keyframe.
- **Up-rez** at runtime with a 128³ 4-channel noise. Nubis³: 8 m voxels reach "0.5 meter precision", and up-rez "avoids a memory bottleneck".
- **Cost** (shipped): 2.2–4 ms at 960×540 for a flyable hero cloudscape; 2.1 ms in 40/60 Hz mode with the near/far split. That is *hero* content seen from inside; an ordinary sky costs far less (Nubis Evolved: 0.33–0.43 ms [NubisEvolved-2022]).
- **Memory**: 25.166 MB per 4 × 4 km cloudscape (shipped). Our library estimate is 0.6–1.2 GB on disk and 48–96 MB resident (§5.2).
- **What it fixes**: it gives the macro silhouette, P keeps erosion inside the authored shape (ceiling C4), and T replaces the ~40 hand-tuned thresholds.
- **What it cannot do**: true evolution. Nubis³ rates the voxel method "Pseudomotion Only". Our answer is **population dynamics** (§5.3): every instance runs its own birth-to-decay keyframe clock, and weather sets birth rate, genus mix and lifetime. **That part has no shipped precedent and is the main risk** (Phase 2 gate G2.3).

Why it beats pure procedural: procedural noise cannot make a Cb anvil or a cumulus congestus tower with a believable shared updraft. Nubis² needed hand-made "envelope" models for its superstorms [NubisEvolved-2022]. With a profile, the same erosion noise makes billows on a growing turret and wisps on a dissipating outflow, because T tells it which.

### 2.4 Option C: sparse VDB / NanoVDB on the GPU. **Verdict: interchange format only.**

- **Compression.** NanoVDB's Fp4/Fp8/Fp16/FpN typically cut memory 4–6×. The format also "rarely exceeds 6×" when low noise is needed [NanoVDB-2021; NeuralVDB-2024].
- **No hardware filtering.** Every trilinear sample is a software tree walk. In the one peer-reviewed comparison against dense hardware textures, NanoVDB path tracing ran **5–26 % fewer fps**; the worst case was 13.2 → 17.9 ms [Zellmann-2025].
- **Our case.** A cloud march spends most samples near surfaces, where trilinear filtering matters. With 230 k rays × ~100 samples per frame, software filtering adds 8 leaf reads per sample, all on the critical path [calc].
- **Better choice.** A hardware-filtered brick atlas plus page table, the UE5 Sparse Volume Texture design (2–3 lookups per sample), or simply a dense camera-centred clipmap like the one in §5.2 is faster on a GPU [UE-SVT].
- **Use NanoVDB/OpenVDB** as the Houdini export format and offline tool format.
- **Hardware RT.** `rayQueryEXT` against VDB brick AABBs gives the same answer as the SDF/brick skip for far more complexity. Clouds stay out of the BVH (§5.6).

NeuralVDB: about 60× smaller (Disney Cloud 1.5 GB → 25 MB), but random access is **46–52× slower than NanoVDB trilinear**, and the authors call faster rendering "a non-goal" [NeuralVDB-2024]. Use it only as a download or archive codec that is decoded at install time.

### 2.5 Option D: baked lighting (multi-scatter, AO, optical depth). **Verdict: bake only the view- and sun-independent part.**

- **Pre-lit volumes fix the time of day.** Lighting baked per instance is also wrong as soon as instances shadow each other or rotate.
- **Precedent.** HZD 2015 tried "polygon clouds from fluid sims with SH-baked lighting" and dropped it [HZD-2015].
- **Directional optical-depth bakes** (for example 6 directions or L1 SH of τ per voxel) would cost 4–9 channels and still miss inter-cloud shadowing [calc].
- **What Nubis³ does instead.** The baked **dimensional profile** serves as a lighting proxy: ambient = `pow(1 − P, 0.5)·exp(−summed_ambient_density)`, and multi-scatter uses P too. Sun-dependent optical depth comes from a runtime light grid of summed density, which costs "0.1 to 0.2ms every 8 frames" and "reduces render time by 40%" [Nubis3-2023].
- **So:** bake P (which serves erosion, ambient and multi-scatter alike) and compute τ_sun and τ_up at runtime from the composed field.

### 2.6 Option E: Houdini flow fields driving procedural density. **Verdict: optional, last.**

- **No verified source** describes shipped velocity-advected in-betweening of baked cloud frames, or baked 3D velocity driving runtime cloud density.
- **What has shipped** is curl-noise distortion "to fake fluid motion" [HZD-2015] and Nubis³ pseudomotion.
- **Our own morph** (`vdb_morph.glsl`) already shows the failure modes: one-sided displacement and a blend weight that does not match the advection weight (ceiling C7).
- **Plan.**
  - Ship a P cross-fade first. Because detail is added after the blend, cross-fading smooth profiles does not double-image the way cross-fading raw density does.
  - Keep the bidirectional V± fields as an A/B experiment (gate G2.3).
  - Use 2D flow, from the synoptic wind and the storm outflow, only to advect the weather map and the instance positions.

### 2.7 What this means for the existing `.ocv4` assets

None of the Houdini work is wasted:
- The nine archetypes (`storm_supercell_lifecycle`, `squall_line`, `hurricane_eyewall`, `summer_pulse`, `noreaster_front`, `radstorm_tower`, `nimbostratus_overcast`, `multicell_cluster`, `fair_cumulus_pack`) convert to `.gcl` v2 offline (§5.8, step 7). P, K and the SDF come from R; T comes from 1 − A; ice comes from G.
- Their lifecycle descriptors (stage windows such as CuCongestus 0.25–0.45 and MatureCbIncus 0.55–0.73) become the instance keyframe tables.
- The real changes are in how bakes reach the screen:
  - stop tiling them;
  - stop re-sculpting them in the shader;
  - stop storing raw linear density in RGBA8;
  - stop gating them to the Reference tier.

Re-simulation is needed only for the cumulus genera, which today are 5 shrunken, max-composited stamps in `fair_cumulus_pack`. Those should be baked as individual cells at 15–30 m with full lifecycles.

---

## 3. Proven and state-of-the-art methods: what is actually known

Unless a line says otherwise, each claim below was fetched from a primary source and passed a 3-vote adversarial check. Where evidence is missing, the gap is stated rather than filled with folklore.

### 3.1 Shipped cloud systems

| System | Representation | Lighting | Reconstruction / cost | Relevance to us |
|---|---|---|---|---|
| **HZD Nubis (2015)** [HZD-2015] | 2.5D: weather map (coverage, precipitation, type) × height-gradient presets; 128³ Perlin-Worley + 32³ Worley + 128² curl; low clouds 1.5–4 km volumetric, alto/cirro as 2D scrolling layers; drawn within 35 km, horizon biased to ~50 % cumulus beyond 15 km | Beer × HG × powder `1 − e^(−2d)`, rain absorption multiplier; 6 cone light samples, last one far | ~20 ms naive → target ~2 ms with ¼-res, 1/16 pixel per frame, reprojection; ~20 MB | Template for the stratiform layers and the horizon trick (bias far coverage toward readable cumulus) |
| **Nubis (2017)** | Same family; 54–96 view samples, 5 LOD-decreasing cone samples | Replaced powder with `max(e^(−d), 0.7·e^(−0.25d))` plus an in-scatter probability term | — | Shows the HZD powder was ad hoc; Schneider himself pointed at Wrenninge for "the physically correct effect" |
| **Nubis Evolved (HFW 2022)** [NubisEvolved-2022] | Vertical-profile method plus **envelope** models for superstorms | Same family | Ordinary sky **0.33–0.43 ms** (profiler capture, probably PS5); superstorm ≤ 4 ms (PS4 settings, 960×540) / ≤ 2–3 ms (PS5) | Budget anchor; storms cost 5–10× an ordinary sky ⇒ need a storm clamp |
| **Nubis³ (Burning Shores 2023)** [Nubis3-2023] | Houdini-simulated voxel cloudscape: NVDF P/T/K BC6 + BC1 SDF, 25.166 MB per 4×4 km; up-rez to 0.5 m | Direct (Mie-like phase) + ambient `pow(1−P,0.5)·e^(−Σρ_amb)` + secondary (P-driven MS); 256×256×32 summed-density light voxels | 10 → 6.1 → 2.2 ms (and 12 → 4.0, 10 → 4.0) at 960×540; near/far split 2.1 ms | **The template for our hero library** (§5) |
| **RDR2 (2019)** [RDR2-2019] | 512² R16G16 cloud map over 32 km (two layers), 1×128 LUT strips blended per weather, 8 km 2D cirrus; procedural noise | Single scatter + 2 Wrenninge octaves; back-scatter clamp "not physically based"; 768² ESM cloud shadow; 32×32 SH sky probes | Half-res, 1 ray per 2×2 tile, 3×3 AABB clamp with depth rejection, checkerboard min/max depth placement, closest-depth upsample; PS4 pass sum ≈ 2.6 ms (raymarch 1.31) | Template for the pass graph, reconstruction and weather LUT blending |
| **Ghost of Tsushima (2020)** [GoT-2021] | Clouds rendered into a **768² paraboloid sky texture** (R11G11B10F: Mie, Rayleigh, transmittance); 3 textures, one re-rendered **time-sliced over 60 frames** | Single HG lobe whose g goes from −0.15 (deep) to 0.85 (edge) by in-cloud depth; back-scatter ×2.16 for multiple scattering | Froxel haze 128×64×64 over 10 cm–100 km, ~0.5 ms async (PS4) | Proves a cheap far-sky/impostor route for Standard; not flyable |
| **UE5 Volumetric Cloud** [UE-Clouds] | Material-driven layer (procedural or texture) | Up to **2** MS octaves, **1 recommended for games**; ray-marched or Beer-shadow-map self shadowing; cloud-bottom sky occlusion; optional ground contribution; aerial perspective from Sky Atmosphere LUTs | `r.VolumetricRenderTarget.Mode 0`: trace ¼ res, reconstruct ½, upsample full (recommended); real-time capture 9-frame time slice | Industry default; same reconstruction ratio we propose. Docs give no ms figure |
| **Frostbite (2016)** [Hillaire-2016] | Procedural, Nubis-style | Energy-conserving analytic per-step integration `(S − S·e^(−σΔ))/σ`; Wrenninge-style octaves | — | Integration formula adopted in §5.5 (Toft et al. 2016 confirm the step-length-dependent brightness bug it fixes) |

**MSFS 2020/2024, Avatar: Frontiers of Pandora, GT7, Star Citizen, Forza Horizon 5, AC Shadows.** Three research passes found no primary technical source with representation or cost data for any of these. Marketing claims ("real weather data", "volumetric clouds") were not usable, so I do not score these titles.

Negative and secondary findings worth knowing:
- **SIGGRAPH Advances 2024 and 2025 had no cloud or sky talk.** Nubis³ (2023) is still the most recent deep dive at that venue.
- **AC Shadows.** Ubisoft's high-level material describes "Atmos", a procedural physics-based weather simulation that propagates temperature, vapour and humidity and *drives cloud cover*. This is the closest thing to a shipped runtime atmosphere simulation found. But it drives coverage, not 3D cloud shape, and it has no published representation or cost. Source: a search summary, not fetched or verified.
- **Unity HDRP** (vendor blog, not fetched): quarter-res ray march with temporal accumulation; about 2 ms on base PS4 and "well under 0.5 ms" on a recent high-end GPU; a separate 2D cloud layer for the far sky.
- **Borderlands 4** (GDC 2026, "Demystifying the Clouds of Borderlands 4"): a UE5 open-world cloud system driven by localized dynamic weather. Only the abstract was found.
- **GT7** (GDC 2023 Advanced Graphics Summit sky talk): could not be fetched. Its approach and cost are unknown here.

### 3.2 Multi-layer sky and the curved-planet horizon

What the verified systems agree on:
- **Separate representations per altitude band.** HZD: volumetric 1.5–4 km, 2D above 4 km. RDR2: two volumetric layers plus 2D cirrus at 8 km. UE5: one layer per component.
- **March through a spherical shell**, so clouds sink below the horizon with curvature [HZD-2015]. Garden-Engine already does this (`cloud_volume.gdshaderinc:291-343`).
- **Cheap far field.** HZD limits volumetrics to 35 km and biases distant coverage toward readable cumulus. GoT renders the whole sky into a time-sliced paraboloid map.

None of the verified sources gives a method for 100–300 km anvils. Our L2 impostor (column τ + base/top, §5.2) is an engineering extrapolation of the GoT/RDR2 ideas, and Phase-2 plate P2 has to prove it.

### 3.3 Runtime fluid / convection simulation

**Verdict: not proven in any shipped game.** In three passes, no verified source shows a shipped title running a 3D (or 2.5D) cloud fluid solver at runtime to drive volumetric sky clouds.
- Guerrilla moved from a custom solver (HZD prototype: "hard for artists to control") to offline Houdini (Aero/Atlas) for Nubis³, and calls the result "Pseudomotion Only".
- HZD fakes fluid motion with curl noise.
- Research solvers such as Stormscapes (Hädrich et al. 2020) take 0.04 s per 1-minute step at 128×48×128 and 0.25 s at 384×192×192 (GTX 1080, double precision). That is 40–250 ms of GPU time per step on grids coarser than our bakes, and the paper's figures are rendered offline in Cycles.

This matches the team's own experience with CloudBox. **Do not revive it.**

A 2D coverage driver is the one simulation idea with a plausible shipped analogue: AC Shadows' "Atmos" (unverified, see §3.1). It would advect temperature and humidity on a 2D map with synoptic wind and orographic lift, and output **coverage, genus and birth rate** for the instancing in §5.3, never shapes. Treat it as an R&D item after Phase 2, gated on a primary source or an in-house A/B that beats the authored synoptic director.

### 3.4 Lighting and scattering models compared

| Model | What it is | Evidence | Use |
|---|---|---|---|
| Beer + HG + powder (HZD 2015) | `e^(−d·r)·HG·(1−e^(−2d))` | Schneider calls it ad hoc and view-dependent; replaced in 2017 | Do not use as the physics; at most an art term |
| Wrenninge octaves (2013) | Σ bⁱ·L·T^{aⁱ}·p(θ; cⁱg): attenuated, less-forward copies of single scattering | Shipped in RDR2 (2 octaves), UE5 (≤ 2, 1 recommended), Disney *Raya* (per research run 1) | **Adopt**, N = 2–3, **constants calibrated against CloudTracer**, with normalisation so the thin limit is single scatter |
| Hillaire energy-conserving step | `S_int = (S − S·e^(−σΔ))/σ` | Frostbite 2016; Toft 2016 shows naive integration makes brightness depend on step length | **Adopt** (cheap, removes a whole class of step-count artifacts) |
| Mie phase (tabulated or HG+Draine) | Jendersie & d'Eon 2023: HG + Draine fit by droplet diameter; at d = 15 µm g_HG ≈ 0.993, g_D ≈ 0.58, α ≈ 25, w_D ≈ 0.49 | Talk shows HG-only and double-HG miss brightness/detail against tabulated Mie | **Already in Garden-Engine** — keep, add sun-disk convolution and per-octave rows |
| Depth-dependent g (GoT) | g from −0.15 deep to 0.85 at edges; ×2.16 back-scatter | Shipped PS4 | Cheap Standard-tier option if octaves are too costly |
| Nubis³ P-driven ambient/MS | `pow(1−P,0.5)·e^(−Σρ_amb)`; MS from P and summed sun density | Shipped 2023 | **Adopt** for ambient; MS only as fallback to calibrated octaves |
| Neural MS (RPNN 2017, MRPNN 2023, HaloRT 2026) | Networks predict multiple scattering or full radiance | RPNN: 1–3 s/spp at 720p. HaloRT: 10.66 ms per 512² image on an RTX 5090, HG only, single volume, no temporal coherence. MRPNN's timings were not verified here | **Not real-time at our budget.** Use only to distil an offline LUT (Phase 3.6) |
| Path tracing (delta/ratio tracking) | Unbiased | Hofmann et al. 2021: Disney cloud, 1080p, RTX 3090, 4 spp: 53.4 ms + 7.3 ms denoise; cost rises 5.6× from albedo 0.25 to 1.0. Volumetric ReSTIR (same GPU and resolution): 55 ms single scattering, 142 ms three-bounce | Reference (CloudTracer) and photo mode only |

**Sky and ground bounce.** UE5 has a cheap cloud-bottom sky-occlusion term and an optional ground-bounce contribution "adding some costs". RDR2 uses 32×32 SH sky probes; GoT projects sky to SH for 60 µs. Our recommendation (§5.5) is L2 sky SH from the sky-view LUT for top-down light, plus ground irradiance × albedo, *including the cloud shadow*, for bottom-up light. That is what makes overcast bases and sunset undersides right.

**Shadows and god rays.** UE5 offers ray-marched self-shadow (sharp, coloured, short range) or Beer shadow maps (far, cheap, grey). RDR2 uses a 768² ESM. The engine fork already routes one cloud-shadow texture into forward lighting, froxel fog and DDGI (`light_directional_set_cloud_shadow`, `rendering_server.h:343`). So the missing piece is generating that texture from the *rendered* clouds (Phase 1.10), not new plumbing.

### 3.5 Path-traced clouds, ReSTIR and DLSS-RR

- **RTX Volumetrics** (NVIDIA, GDC 2025) applies ReSTIR to volumetric *direct* lighting. It shipped inside RTX Remix (Half-Life 2 RTX demo) for light beams, not sky clouds, with no cost figure and no multiple-scattering claim.
- **Cyberpunk 2077's** path tracer renders volumetrics separately from the path-traced domain.
- **No verified source** describes DLSS Ray Reconstruction's treatment of participating media; the fork has no DLSS/NRD integration in source anyway.

Conclusion: render clouds as a dedicated pass and feed the path tracer three things: the cloud shadow (sun visibility), a cloud-inclusive sky radiance map (misses), and correct motion vectors. DDGI already consumes the shadow (`ray_scene.cpp:1632-1634`, `ddgi_trace.glsl:575-576`). The `gi_restir` / `gi_restir_di` modules contain no cloud reference, so check that their sun samples see the cloud shadow (Phase 3.5).

### 3.6 Temporal reconstruction and sampling

| Technique | Evidence | Take |
|---|---|---|
| ¼-res trace + 1/16 update + reprojection | HZD: ~20 ms → ~2 ms target, "10x faster or more" | Standard tier |
| ½-res, 1 ray per 2×2 tile, 3×3 depth-rejecting AABB clamp, checkerboard min/max ray placement, closest-depth upsample | RDR2; admits residual flicker and early thin-geometry failures | High tier (on ¼-res trace) |
| ¼-res trace, ½ reconstruct, full upsample | UE5 Mode 0 (recommended for quality) | Same ratio as ours |
| Jitter + analytic integration + TAA | Toft 2016 (GTX 1080, 1080p): full-res 128 steps 297.7 ms → ¼-res 8 steps + jitter + TAA 2.4 ms; per-pixel jitter cost 2.3 → 7.5 ms from cache misses at ½ res | Jitter is mandatory, but measure its cache cost; STBN / blocked jitter keeps coherence |
| Spatiotemporal blue noise | Wolfe et al. 2022 (STBN) | Use for the 2×2/4×4 update order and per-step jitter |
| Near/far split | Nubis³: < 200 m at 480×270, > 200 m at 960×540, "saves around 50%" | High tier |

**Wind-aware reprojection.** Reproject from the transmittance-weighted cloud depth with the wind at that altitude subtracted; the sky's motion vectors must carry this, otherwise TAA/DLSS smear moving clouds. None of the verified sources gives a formula for this; it is standard practice (RDR2 reprojects but doesn't detail wind), so treat our formula in §5.6 as a design choice to validate on plate P6.

### 3.7 Compressed and neural representations

| Option | Evidence | Verdict |
|---|---|---|
| BC6/BC1 on cloud fields | **Shipped** (Nubis³) | Adopt |
| NanoVDB Fp4–FpN | 4–6× smaller; software filtering; 5–26 % fewer fps than dense textures in one study | Interchange / tools |
| UE5 Sparse Volume Textures | Page table + brick atlas; frames "larger than 30–50 MB" stream poorly; Experimental | Design reference for our brick tables |
| NeuralVDB | ~60× smaller; 46–52× slower random access; "non-goal" to speed rendering | Disk/archive codec only |
| Neural texture compression (our GNMP2/NTC decoders) | No verified cloud-volume result in any research pass | Possible future experiment for the *library on disk*; not on the critical path. Decoding per sample at march rates is the same trap as NeuralVDB |
| 3D Gaussian splatting for clouds | No verified real-time dynamic-lighting cloud result | Immature for relightable, evolving clouds; skip |

---

## 4. Comparison matrix

Scores run from 1 to 5, where 5 is best. GPU times are for the whole cloud pass on an RTX 4090.

They come in three kinds:
- **[shipped]**: a measured console figure from the cited talk;
- **[est]**: my estimate, scaled from those figures;
- **[code]**: the cost label in Garden-Engine today.

No row has an RTX measurement yet; Phase 1 gate G1.0 produces the first one.

| | 1. Full-sky Houdini VDB loops | **2. Houdini hero-cell library + profile up-rez (recommended)** | 3. Pure procedural (Nubis¹/², RDR2) | 4. Runtime GPU convection sim | 5. Stochastic / path-traced clouds | 6. Neural / NTC-compressed VDB |
|---|---|---|---|---|---|---|
| **Silhouette and macro structure** | 4: true sim shapes, but blobby up close and periodic | **5**: sim shapes, with up-rez to sub-metre detail inside them | 3: cotton-ball look on convective genera; good for St/Sc/As/Ci | n/a: drives coverage, not shape | n/a: the renderer; the shape comes from 1–3 | 4: same shapes as row 1 |
| **Lighting and multiple scattering** | 3: live lighting possible, but expensive at dense resolution | **4**: profile-driven ambient and multi-scatter plus light grid, calibrated to CloudTracer | 4: same lighting model | n/a | **5**: unbiased reference | 3 |
| **Golden hour, storm drama, horizon depth** | 2: a loop ends at its tile; nothing on the horizon | **4**: Cb impostor to 150–300 km; anvils | 3: needs envelopes for storms [NubisEvolved-2022] | n/a | 5 (offline) | 2 |
| **Dynamic weather and time of day** | 1: one loop per state; hard swaps; "fell apart … in motion" [HZD-2015] | **4**: population dynamics; full live time of day. Per-cell evolution is our extension, unproven | **5**: weather map plus LUT-strip blends [RDR2-2019] | 5 in principle, **not proven in any shipped game** | 5 | 1 |
| **VRAM / disk** | 1: 2.6 GB per frame at 25 m over 64 km (BC7) [calc]; 3.2 GB VRAM today [code] | **4**: 120–235 MB VRAM; 0.6–1.2 GB disk [est] | **5**: about 20 MB [shipped, HZD] | 4: a few MB in 2D; CloudBox LES was about 0.5–0.7 GB [code] | 5 if procedural | **5 on disk**: about 60× [NeuralVDB-2024] |
| **GPU ms, High at 1440p / 1080p** | 1: 16–27 ms today on Reference at 1080p on a 5090 [code]; dense sampling 30+ ms [shipped] | **4**: 0.7–1.25 / 0.55–1.0 [est]. Hero storms close up are 2.2–4 ms at 960×540 [shipped], so they need the storm clamp | **5**: 0.5–1.0 / 0.4–0.8 [est]; ordinary sky 0.33–0.43 ms [shipped, Nubis Evolved] | 2: a 3D LES was "too expensive" by the team's own test | **1**: 55 ms (single scattering) to 142 ms (three bounces) at 1080p on a 3090 for volumetric ReSTIR [VolReSTIR-2021] | **1**: samples 46–52× slower than trilinear [NeuralVDB-2024] |
| **GPU ms, Standard at 1080p** | — | **4**: 0.35–0.5 [est] | 5: 0.3–0.45 [est] | — | — | — |
| **Authoring and iteration** | 3: Houdini as today, but every weather state is a sim | **3**: one HDA exports P/T/K/SDF per genus; WYSIWYG preview in Houdini; a CloudTracer plate in CI | 4: tweak curves and LUTs; poor at hero shapes | 1: hard to art-direct (the HZD custom solver was "hard for artists to control") | 4 | 2: minutes-long encode per volume |
| **Fit with Forward+ and the path-traced renderer** | 2 | **5**: one field feeds the march, the shadow map, the light grid and the PT miss/sun term; reuses `light_directional_set_cloud_shadow` | 5 | 3: only as a weather-map source | 3: photo mode or reference only; CloudTracer already exists | 1 at runtime; 3 as a disk codec |
| **Overall** | **Reject** | **Adopt (#1)** | **Adopt as the fallback tier and for the stratiform layers** | **Reject for rendering.** A 2D coverage driver is a later R&D option only | **Reference / photo mode only** | **Disk codec only** |

**Why #2 beats #3 even though #3 is cheaper.** The user-visible gap between them is entirely in convective structure: Cu congestus, Cb towers and anvils, squall shelves. Those are exactly the plates FO4's weather leans on (radstorms, thunderstorms). Row 2 *contains* row 3: stratiform layers stay procedural in the same field. So the Standard fallback is row 3 with the library instances turned into the far impostor.

**Why not path tracing on a 5090.**
- Unbiased volume path tracing of the Disney cloud at 4 spp took 60.7 ms at 1080p on an RTX 3090, including denoising [NeuralAdaptive].
- Volumetric ReSTIR took 55 ms for single scattering and 142 ms for three bounces on its Bunny Cloud, and its bias grows with camera motion or volume deformation [VolReSTIR-2021].
- A 5090 is perhaps 2–3× a 3090 [est]. That still leaves 10–30 ms, 10–20× over budget.
- Cyberpunk 2077's path tracer renders volumetrics outside the path-tracing domain [CDPR-2023].
- So clouds should stay a dedicated ray-marched pass. The path tracer *consumes* them through the shadow map and the sky radiance map (§5.6).

---

## 5. Recommended architecture: "Houdini cell library → world-anchored cloudscape clipmap → procedural up-rez → temporal compute march"

### 5.1 Design principles (each traceable to evidence)

1. **Bake only what fluid dynamics uniquely produce.** That means convective silhouettes: turrets, cauliflower billows, flat condensation bases, sheared and overshooting anvils, mammatus, and supercell structure.
   - Statistically homogeneous genera (St, Ns, As, Sc decks, Ci) stay procedural. A Houdini bake of a stratus deck buys nothing a weather map plus a profile LUT cannot. Shipped precedent: RDR2's procedural multi-layer setup [RDR2-2019].
2. **Never store the whole sky.** Dense explicit density at about 1 m costs 4.29 GB in BC4 for a single 4 × 4 km map, and dense grid sampling costs 30+ ms at 960×540 [Nubis3-2023]. Store coarse authored fields, add sub-voxel detail procedurally, and use an SDF for skipping. This is the only shipped Houdini-in-the-loop cloud method [Nubis3-2023].
3. **Animate by population, not by playback.** Nubis3 voxel clouds are "pseudomotion only" [Nubis3-2023]. We beat that limit by giving every instanced cell its own lifecycle clock: it is born, grows through its Houdini keyframes, matures and decays. Weather changes the birth rate, genus mix and lifetime, so coverage changes the way real cumulus fields change.
   - This is **our extension**: no shipped title has documented it. Nubis3 shipped one authored cloudscape per region.
4. **Render clouds once, at reduced resolution, with history.** HZD went from about 20 ms to a roughly 2 ms target with quarter-res plus 1/16 temporal updates [HZD-2015]. RDR2 shipped half-res with 1 ray per 2×2 tile and a depth-aware clamp [RDR2-2019]. A full-res per-pixel march in `sky()` (ceiling C1) cannot reach budget.
5. **One density source of truth on the GPU.** Shadow maps, the light grid, ambient visibility, reflection captures and the far impostor are all derived from the same composed field. The C# `CloudVolume` mirror is retired for rendering, which fixes ceilings C6 and C11.

### 5.2 Data representation

#### A. Offline: the Houdini Cloud Library (`.gcl` v2; replaces `.ocv4` and absorbs `CloudAsset`/GCA1)

**Assets**

| Asset | Extent (x × z × y) | Grid | Voxel | Keyframes | Source |
|---|---|---|---|---|---|
| Cu humilis ×4 seeds | 1.5 × 1.5 × 1.0 km | 96×96×64 | 15.6 m | 8 (birth → decay, ~15 game-min) | Pyro + Cloud FX noise, moist-buoyancy setup |
| Cu mediocris ×4 | 2.5 × 2.5 × 2.0 km | 128×128×96 | 19.5–21 m | 10 | Pyro |
| Cu congestus / towering ×4 | 4 × 4 × 6 km | 128×128×192 | 31 m | 12 | Pyro, sheared |
| Cb incus (single cell) ×2 | 24 × 24 × 14 km | 256×256×160 | 94 × 87 m | 16–24 | Pyro, with anvil |
| Storm archetypes (supercell, squall line, eyewall, radstorm, multicell, nor'easter front) | as today's `.ocv4` | ≤ 512×512×160 | ~100–200 m | 16–32 | Existing bakes, re-exported |
| Mammatus / lenticular patches | 6 × 6 × 1.5 km | 192×192×48 | 31 m | 4 | Pyro / SOP |

**Channels per keyframe.** These follow the shipped Nubis³ split [Nubis3-2023]. The deck stores a smooth **dimensional profile** plus **detail type** plus **density scale** as one NVDF texture (512×512×64, BC6, 1 B/texel, 16.777 MB), and a separate **SDF** (BC1, 0.5 B/texel).
- Detail below the voxel comes from a runtime "up-rez" with 4-channel noise. The deck claims "0.5 meter precision" from 8 m profile voxels.
- We do **not** store raw density. Raw sim density at 15–100 m voxels is blobby up close, contours in 8 bits (ceiling C8), and ghosts when two keyframes are blended (ceiling C7). A smooth profile does none of those.
- Brick-sparse storage keeps only 16³ bricks whose padded SDF is below the skip threshold, plus an indirection table.

| Ch | Meaning | Encoding | Res | Why baked, not procedural |
|---|---|---|---|---|
| **P** | Dimensional profile: 0 at the cloud boundary, rising smoothly to 1 in the core | NVDF triplet (P, T, K) in BC6H as shipped, or BC7 (both 1 B/voxel; pick by PSNR on our assets) | full | This **is** the sim silhouette: turrets, flat base, anvil. Erosion is applied *to* P, so noise can never carve outside the authored shape (fixes ceiling C4). |
| **T** | Detail type: 0 = wispy, 1 = billowy (Nubis convention: `noise_composite = lerp(wispy, billowy, T)`) | triplet | full | From the sim's condensation tendency: growing condensate gives billows, evaporating condensate gives wisps. The deck's own cue is "Decreasing Density = Curly Layered Wisps / Increasing Density = Layered Billows". This replaces today's ~40 hand thresholds. |
| **K** | Density scale: smoothed sim extinction ÷ σ_max(asset) | triplet, sqrt-encoded | full | Carries the physical optical thickness, so cores are dense and outflow is thin. It also drives the deck's sharpening exponent `pow(d, lerp(0.3, 0.6, K⁴))`. |
| **SDF** | Signed distance to the P > 0 surface | BC1 with the deck's RGB-packing decode `dot(rgb, (1, 0.0353, 0.00069))`, or BC4 (0.5 B/voxel) | full or ½ | Empty-space skipping, with step = max(SDF, max(1, 0.08·√dist)) + jitter. This took Nubis³ from 6.1 to 2.2 ms. SDFs also **union by `min`**, so instance composition is exact. |
| **I** | Ice fraction (optional per asset) | BC4 | ¼ | From the Houdini temperature field: 0 above −5 °C, 1 below −38 °C (homogeneous freezing), smooth in between. Drives the ice-phase LUT on anvils and tops, and so whether halos can appear. |
| **V+**, **V−** (optional) | Displacement to the next and previous keyframe, from Houdini **rest-field** advection | RGBA8 or BC6H (signed), `0.5 + 0.5·d/maxDisp` | ¼ | **Our extension; no shipped precedent. Nubis³ voxel clouds are "Pseudomotion Only".** Blending smooth P fields with a plain cross-fade already removes most double-imaging, because detail is added *after* the blend. Ship V± only if the Phase-2 prototype shows a visible win over a P cross-fade. |

**How to derive P in Houdini.** The deck shows P but not how it was built, so this is our proposal, to be validated:
```
sdf_in  = −SDF(σ_sim, iso = 0.02·σ_max)                     // depth inside the cloud, metres
P       = saturate(sdf_in / R_core(genus)) blurred over 2 voxels
P      *= saturate(σ_sim_smoothed / σ_lo)                     // keeps thin outflow low
R_core  ≈ 150 m (Cu humilis) … 600 m (Cb core)
```
The acceptance test is a side-by-side render: up-rezzed P/T/K against the raw sim density, both in CloudTracer at the same sun angle.

**Header per asset**

- Extent (km), base altitude, σ_max, keyframe times.
- **Lifecycle stage per keyframe**: the existing `.ocv4` descriptor idea is kept.
- Genus id and a nominal lifetime.
- Mean column optical depth and cover fraction per keyframe, used for the far impostor and for statistics.

**Sizes** (my arithmetic, labelled estimates)

- Cu mediocris keyframe at 128×128×96 = 1.57 M voxels:
  - P/T/K triplet at 1 B/voxel: 1.57 MB.
  - SDF at full resolution, 0.5 B/voxel: 0.79 MB (0.1 MB at ½).
  - I at ¼: 0.01 MB. Optional V± at ¼ in RGBA8: 0.2 MB.
  - About 2.4–2.6 MB dense. Brick-sparse with ~35 % occupancy: **about 0.9 MB**.
- Cb keyframe at 256×256×160 = 10.5 M voxels: about 16 MB dense, **about 5–6 MB sparse**.
- Sanity check against the shipped numbers: Nubis³'s whole flyable cloudscape is 25.166 MB (NVDF 16.777 MB plus SDF). Our per-keyframe sizes sit in the same order of magnitude.
- Whole library with 12 genus variants × ~10 keyframes plus 2 Cb × 20 keyframes plus 6 storms × 24 keyframes:
  - **About 0.6–1.2 GB on disk** after zstd over the BC blocks.
  - For comparison: one 1024×1024×256 RGBA8 `.ocv4` frame is **1 GiB raw**, and three such textures stay resident (12 B/voxel, about 3.2 GB VRAM at the cap; ceiling C8).

**Disk-only option**: NeuralVDB compresses about 60× but samples 46–52× slower than trilinear NanoVDB [NeuralVDB-2024]. Use it only as a download codec that decodes to BC4 at install or load time, never at runtime.

#### B. Runtime, GPU-resident, camera-centred

| Resource | Size and format | Coverage | VRAM | Update |
|---|---|---|---|---|
| **Weather/placement map** | 512² RGBA16 | 64 km, 125 m/texel, world-anchored and toroidal | 2 MB | Every frame, 0.02 ms async |
| **Profile LUT strip** | 1×128 RGBA8 per layer | — | — | Blended per frame from an atlas [RDR2-2019] |
| **Instance buffer** | ≤ 4096 × 64 B | — | 0.26 MB | Spawn and kill on the 1 km world-anchored jittered grid |
| **Clipmap L0**: composed (P, T, K, SDF) | 384×384×128 RGBA8 | 19.2 km × 0.5–8.5 km; 50 × 50 × 62.5 m | 75.5 MB | Toroidal scroll; re-splat 1/16 of bricks per frame. Composition: P = max, K = max, T weighted by P, SDF = min. Ice goes in a ¼-res side volume. |
| **Clipmap L1** | 256×256×64 RGBA8 | 76.8 km × 0–12.8 km; 300 × 300 × 200 m | 16.8 MB | Same, at 1/32 |
| **Occupancy bricks** | 8³ bits per level | — | < 0.3 MB | With each re-splat |
| **Far impostor L2** | 512² RGBA16F: base, top, τ_column, ice | 256 km, 500 m | 2 MB | Columns of L1 + storm impostors + procedural layers |
| **Light grid** | 256×256×32 RG16F: τ_sun, τ_up (summed density toward the sun and toward the sky) | L0 extent | 8.4 MB | 1/8 of slices per frame. The Nubis³ lighting figures label a 256×256×32 voxel grid, at "0.1 to 0.2ms every 8 frames", "reduces render time by 40%" [Nubis3-2023]. |
| **Cloud shadow map** | 1024² RG16F: τ, transmittance-weighted depth; 6 mips | 40 km along the sun | 4 MB | 1/16 time-sliced [RDR2: 768² ESM, 1/16 rays] |
| **Noise** | 128³, 4 channels: low/high-frequency "curly-alligator" (wisps) and low/high-frequency alligator (billows), **with mips**. Nubis³ ships the same layout at 2 B/texel = 4.194 MB. Plus 128² curl for the procedural layers. | tiles every ~100–150 m | 4.2–8.4 MB | Static. Generate it ourselves with Houdini's alligator noise (SideFX HDK example). The Nubis Voxel Cloud Pack states no license. |
| **Phase LUTs** | Mie (existing) **convolved with the 0.53° sun disk**, one row per octave; ice-crystal row | — | < 0.1 MB | Static |
| **Trace and history** | trace RGBA16F (in-scatter, T) + R16F depth, double-buffered | 1280×720 at 1440p | 18.4 MB | Per frame |
| **Cloud radiance octahedral map** | 256² RGBA16F ×2 | sky | 1 MB | 1/16 per frame |
| **Library residency** | BC4 pages | — | 48–96 MB | Streamed by lifecycle phase |

**Totals (estimate)**: about **185–235 MB at Ultra**.
- **High**: L0 at 256×256×96 (75 m) and history at 960×540 for 1080p, about 120–170 MB.
- **Standard**: L0 at 192×192×64 (100 m) in RGBA8 (P, T, K, SDF; no ice volume), half-LOD library, about **55–75 MB**.

### 5.3 Runtime composition (what makes Houdini bakes dynamic)

**1. Placement**

- A world-anchored jittered grid holds one candidate per 1 km cell for cumulus genera and one per 8 km for Cb. Storm archetypes are placed by the existing `SynopticWeatherDirector` and storm population code.
- Each candidate hashes on its **absolute** world cell index. The hash sets:
  - spawn probability from the weather map's coverage channel for that genus;
  - variant;
  - rotation in steps of 90° or free;
  - uniform scale 0.85–1.15. Scale stays uniform, unlike today's 0.32/0.28 anisotropic squash.
  - birth time.
- This fixes ceiling C3 (camera-relative hashes) and removes periodic tiling.

**2. Lifecycle**

- `phase = (t − t_birth) / lifetime(genus, CAPE proxy, shear)`. Instances fade in at their first keyframe, which is cloudlet-sized, and dissipate through their last.
- The weather state drives birth rate and lifetime, so clear → Cu → Cb is a growth sequence, not a uniform erosion threshold.
- Transitions never hard-swap assets (ceiling C2/C7 "hard swap"). Outgoing-genus instances simply stop spawning and live out their lifecycle.

**3. Splat**

- A compute pass extending today's `vdb_morph.glsl` evaluates each instance's keyframe pair.
- Default morph, which is shippable: a cross-fade of the smooth fields, `P = mix(P_A, P_B, t)`, and likewise for T and K. The SDF is re-bounded conservatively as `min(SDF_A, SDF_B)`.
- Optional advected morph, behind the prototype gate:
  - pA = uvw − V+_A · t
  - pB = uvw + V−_B · (1 − t)
  - P = mix(P_A(pA), P_B(pB), t), with the **same** linear t in both places. Today's code mixes displacement-linear with blend-smoothstep, which is ceiling C7.
- Results go into the toroidal clipmap with the per-channel rules in 5.2B (P max, SDF min). Brick-granular dirty tracking means only bricks touched by changing instances are re-splatted.
- The current 16-stamp limit becomes an instance budget per tile.

**4. Procedural layers in the same field**

- St/Ns/Sc/As/Ac are generated into the same clipmap channels from the weather map plus the profile LUT. P comes from the height profile × coverage (Nubis² "vertical profile method"), T is low for fibrous decks and high for Sc rolls, and K comes from the genus optical-depth table.
- Every layer therefore shares one lighting model and one shadow, fixing ceilings C9 and C10. The hand-tinted 2.5D slab shaders (`sky_mid_clouds.gdshaderinc`) are retired.

**5. Cirrus**

- A 2D layer at 8–11 km: procedural `CirrusGenerators` or a painted or Houdini-baked 2D tile. It is marched as a thin ice shell with the ice phase LUT and lit and shadowed by the same light grid and shadow map. Precedent: RDR2's 8 km 2D cirrus lookup.

### 5.4 Up-rez (procedural detail under the voxel)

At each sample, use the Nubis³ density sampler. The lines marked ✓ are transcribed from the deck [Nubis3-2023]. The body of `ValueErosion` is not in the deck; we use the HZD-2015 remap-erosion form.

```
P, T, K = clipmap.rgb;  K = K*K                                    // sqrt-decoded density scale
if (P <= 0) return 0                                                // ✓ only up-rez inside the profile
mip   = log2(1 + abs(dist * kMipScale))                             // ✓ noise mip by distance
n     = noise128(p_m * 0.01 − wind_offset * kAnimSpeed, mip)        // ✓ RGBA = curly-alligator lo/hi, alligator lo/hi
wispy   = lerp(n.r, n.g, P)                                         // ✓
billowy = lerp(n.b*0.3, n.a*0.3, pow(P, 0.25))                      // ✓
nc      = lerp(wispy, billowy, T)                                   // ✓
d       = saturate((P − nc) / (1 − nc))                             //   ValueErosion(P, nc): HZD remap form
d      *= K                                                         // ✓
d       = pow(d, lerp(0.3, 0.6, max(ε, pow(saturate(K), 4))))       // ✓ sharpen
σ_t     = d * σ_max(level)
```

- Beyond about 30 km, where one 50 m voxel is under 2 px, the march uses `P·K` at a coarse noise mip.
- The same function runs in the Houdini preview HDA (a VEX port), so artists see the up-rezzed result while authoring. This is the WYSIWYG fix for ceiling C4.
- The pixel footprint at 1440p and 60° vertical FOV is 0.80 m at 1 km, 4.0 m at 5 km and 16 m at 20 km [calc]. Profile voxels of 15–50 m plus a noise that tiles every ~100–150 m with mips cover that range, which is the Nubis³ ratio of 8 m profile to 0.5 m precision.

### 5.5 Lighting and scattering math

Per view sample *x*, with σ_s ≈ σ_t (single-scatter albedo about 0.9999 in the visible):

**Direct light (sun or moon)**

```
T_sun(x) = exp(−τ_near(x) − τ_grid(x))
```
- τ_near is 4–6 jittered, **fixed-length** steps over the first 150–300 m with full detail noise. This keeps crisp self-shadowing of procedural billows.
- τ_grid comes from the Nubis3-style light grid, which stores summed density from that point to the cloud top along the sun direction. Today's geometric 1.5× march (ceiling C5) is removed.

**Multiple scattering**: Wrenninge-style octaves, shipped in RDR2 with 2 octaves and in UE5:

```
L_ms(x) = Σ_{i=0}^{N−1}  b_i · σ_s · L_sun · T_sun(x)^{a_i} · p_i(θ)
p_i(θ)  = MieLUT_i(θ)    // row i: Jendersie–d'Eon fit with g scaled by c^i, convolved with sun disk
```

- **N = 3 on High, N = 2 on Standard.**
- **a_i, b_i and c are calibrated, not guessed.** Least-squares fit per genus against CloudTracer renders of the *same* composed density field, which the private `Garden-Probes` repo already supports via `RefMediumComponent`.
- Constraint for energy conservation in the thin limit: as τ → 0 the sum must collapse to single scattering. Either normalise Σ b_i, or ramp b_{i>0} by (1 − e^{−τ_local}).
- Today's unnormalised sums of 1.75 and 2.24 violate that (ceiling C5).

**Ambient (sky above, ground below)**, isotropic phase:

```
L_amb(x) = SH_sky_top · V_up(x) + E_ground/π · ρ_ground · V_down(x)
V_up     = pow(1 − P(x), 0.5) · exp(−k_a · τ_up(x))   // Nubis3 ambient term; τ_up from light grid
V_down   = exp(−k_a · (τ_column − τ_up(x)))
```

- P is the baked dimensional profile. In the Nubis³ ambient term, `pow(1 − P, 0.5)` darkens cloud interiors.
- SH_sky_top is L2 SH of the sky-view LUT, recomputed each frame for less than 0.01 ms.
- E_ground is ground irradiance **including the cloud shadow map**. ρ_ground comes from a terrain albedo map, plus a night term for city or radiation glow in FO4.
- This replaces the sun-direction AO and grey-luma substitution (ceiling C5).

**Integration**: use the energy-conserving analytic step from Hillaire's Frostbite work:

```
S_int = (S − S · e^{−σ_t Δt}) / σ_t
L    += T · S_int
T    *= e^{−σ_t Δt}
```

**Ice**: σ samples with I > 0 blend the Mie LUT with an ice-crystal LUT (22° and 46° halo peaks plus a strong forward peak). Halos and sundogs then appear where cirrus actually is. The optics overlays in `sky_weather_optics.gdshaderinc` become a fallback.

**Lightning**: a flash at position f inside the cloud adds

```
L_l = I_f · exp(−τ(x→f)) / (4π|x−f|²) · p(θ) · M(τ)
```
- τ(x→f) is an 8-tap march, run only during a flash.
- M is a diffusion-broadening factor calibrated against CloudTracer.
- This replaces the screen-direction glow and cavity tint (`sky_cloud_volume.gdshaderinc:8-43`).

**Rain shafts and virga**: march the bake's rain map as a medium with σ_rain (Marshall–Palmer-style) and a near-isotropic phase. They are lit by T_sun from the shadow map, so sunlit virga and backlit shafts appear. Today shafts are ambient luma × 0.14–0.36 (ceiling C10).

**Aerial perspective**

- Near field: the cloud result at its transmittance-weighted depth is attenuated by the Hillaire-2020 aerial-perspective froxel LUT.
- Far field: the existing `SKY_AIR_SEGMENTS` segment integration is kept (it is principled). It runs at trace resolution and gains 8–16 taps of the cloud shadow map along each air segment. That gives real crepuscular rays across the distant sky, replacing the procedural fan in `sky_weather_optics.gdshaderinc:28-96`.

**Radstorm**: an emissive and absorptive tint channel for FO4's radstorm archetype (`storm_radstorm_tower`). It is authored in Houdini as a scalar "rad" field, mapped through a single art LUT, and applied as emission plus extra absorption. It is never applied as a post-lighting radiance multiplier, which is what ceiling C4 forbids.

### 5.6 GPU pass graph and frame budget

All passes are compute, in the engine's RenderingDevice graph, scheduled on the async queue where possible. The ms figures are **estimates** scaled from RDR2's PS4 table [RDR2-2019] and Nubis's PS5 captures [NubisEvolved-2022, Nubis3-2023]; there is no RTX measurement yet.

| # | Pass | Resolution / work | High/Ultra 1440p (4090/5090) | Standard 1080p (mid-range) | Anchor |
|---|---|---|---|---|---|
| P0 | Weather/placement map; instance spawn and kill | 512², ≤ 4096 instances | 0.02 | 0.02 | RDR2 cloud map 0.04 ms (PS4) |
| P1 | Instance morph and splat into clipmap (dirty bricks only) | ~1/16 of L0 per frame | 0.05–0.10 | 0.02–0.04 | extension of `vdb_morph.glsl` |
| P2 | Light grid τ_sun and τ_up, 1/8 slices | 256×256×32 | 0.02–0.05 | 0.01–0.03 (1/16) | Nubis3 0.1–0.2 ms per 8 frames |
| P3 | Cloud shadow map, 1/16 time-sliced, plus mip/blur | 1024² | 0.02–0.04 | 0.01–0.02 (512²) | RDR2 cloud ESM 0.156 ms (PS4) |
| P4 | Sky SH and ground irradiance | — | < 0.01 | < 0.01 | — |
| P5 | **Raymarch** | 1280×720 trace, 1 of 4 pixels per frame (2×2, STBN order) = 230 k rays; ≤ 128 view samples with SDF/brick skipping | **0.45–0.80** | **0.25–0.35** (960×540 at 1/16) | RDR2 1.31 ms (PS4); Nubis Evolved ordinary sky 0.33–0.43 ms |
| P6 | Temporal reconstruction (reprojection with wind; 3×3 AABB clamp with depth rejection) and depth-aware 4-tap upsample to output | full res | 0.08–0.15 | 0.05–0.08 | RDR2 0.232 ms (PS4) |
| P7 | Cloud radiance octahedral map for the sky cubemap, GI miss and reflections | 256², 1/16 per frame, 32 steps | 0.02–0.05 | 0.01–0.02 | RDR2 reflection cubemap 0.15 ms (PS4) |
| P8 | Composite under froxel fog, aerial perspective | full res | 0.02–0.03 | 0.02 | — |
| | **Total** | | **≈ 0.7–1.25 ms** | **≈ 0.35–0.5 ms** | — |

For comparison, today's in-code labels are 5.5–8.5 ms on High and 16–27 ms on Reference (RTX 5090, 1080p).

**Ray setup**

- Start rays at max(froxel fog far plane, cloud shell entry); the RDR2 handoff starts them where the froxel volume ends.
- End rays at min(scene depth, shell exit, L2 hand-off). **Opaque scene depth is honoured**, so clouds appear in front of distant terrain and buildings (ceiling C1).
- Beyond L1 (about 38 km radius) a single analytic slab evaluation of the L2 impostor stands in for the march, with two-stream transmission and the same phase LUT. That keeps anvils visible to 150–300 km (ceiling C2).

**Sampling**

- Two march phases, as in HZD:
  - **Cheap phase**: 1 fetch of the bricks and the SDF.
  - **Full phase**: clipmap, then noise, then the light grid.
- Step length = `max(SDF, max(1 m, 0.08·√dist_m)) + jitter` [Nubis3-2023]. Jitter is animated within 250 m and static beyond in the deck. We animate it everywhere, because our reprojection needs it.
- **Near/far split**: Nubis³ renders samples under 200 m at 480×270 and beyond 200 m at 960×540, which "saves around 50%". We adopt the split on High: near at ¼ of the trace resolution, far at the trace resolution.
- Steps re-coarsen after about 10 empty samples.
- Rays exit early at T < 0.01. Jitter uses STBN [Wolfe-2022] or the existing IGN with a golden-ratio frame offset, at full amplitude.

**Reprojection**

- The previous-frame position of a cloud pixel is `x_prev = x_cloud − u_wind(h_cloud) · Δt`, reprojected through the previous view-projection. x_cloud is the transmittance-weighted depth.
- History is rejected when |Δdepth| exceeds a threshold or on disocclusion against scene depth. Low-res fallback follows HZD.
- **Thin foreground** (power lines, trees, Boston skyline): checkerboard min/max depth downsample for ray placement plus closest-depth upsample, from RDR2.

**Integration with the renderer**

- **Raster Forward+**: the composite happens before TAA and the upscaler. Sky-pixel motion vectors carry the cloud reprojection vector, not just camera rotation, to avoid smearing under wind.
- **Path tracer / GI**:
  - Clouds are **not** in the BVH.
  - Miss and environment lookups read the sky cubemap, which now includes clouds from P7.
  - Sun visibility at hit points multiplies by the cloud shadow map, as forward shading already does via `directional_cloud_shadow` (godot `scene_forward_clustered.glsl:1156-1160`). DDGI already does this: `ray_scene.cpp:1632-1634` marks cloud-mapped lights and `ddgi_trace.glsl:575-576` scales the sun by them. `modules/gi_restir*` contain no cloud reference, so check `ray_scene_hit_shade_inc.glsl` for the ReSTIR/PT path (Phase 3.5).
- **DLSS-RR**: the fork has no DLSS or NRD integration in source today. If RR is added, feed clouds as already-resolved radiance with correct motion vectors. §3.5 covers what is known.

### 5.7 Standard-tier fallback

- Same pass graph with reduced settings:
  - **Trace**: 960×540 trace at 1/16 update (HZD ratio), 64 view samples.
  - **Light**: light grid only, no near-field taps.
  - **Fields**: L0 at 100 m (P, T, K, SDF), half-LOD library.
  - **Scattering**: 2 octaves, 2D cirrus.
- **Storm clamp**: Nubis Evolved's PS4 column ran the superstorm at ≤ 4 ms even at 960×540 with 6 light samples [NubisEvolved-2022]. Standard therefore needs a hard cap on hero-storm march length and sample count, and the Cb impostor is used for on-screen storms beyond 20 km.
- This **replaces Standard's flat 2D cloud layer**, so every tier finally sees the same sky.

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
   - (P, T, K) as BC6H or BC7 at 1 B/voxel; SDF as BC1 (Nubis packing) or BC4. Use the high-quality ISPC or Compressonator mode.
   - V± as RGBA8 or BC6H.
   - Build the 16³ brick table and zstd the pages.
   - Write `.gcl` v2 with the header described in 5.2A.
6. **Validate in CI**: re-render each asset at three sun angles with CloudTracer and with the engine march, then compare with FLIP (see §6). This is how artists get WYSIWYG instead of today's shader re-sculpting (ceiling C4).
7. **Legacy conversion**: a `.ocv4` → `.gcl` converter for the existing storm archetypes, so Phase 2 does not wait on re-simulation:
   - SDF and P from R (σ), using the same derivation as step 4;
   - K from R, smoothed;
   - T from 1 − A (A is erodibility, so high A means wispy);
   - I from G (the anvil weight is a usable ice proxy);
   - V+ from the velocity payload;
   - V− approximated as −V+ of the previous frame until the storms are re-baked.

---

## 6. Phased roadmap, gates and acceptance plates

Effort is relative: **S** is days, **M** is 1–3 weeks, **L** is 3–6 weeks for one graphics engineer. Each phase ends at a gate. A phase is not done until its plates pass and its budget is measured.

### 6.0 Measurement harness (before Phase 1, S–M)

- **G1.0 GPU timing.** Add GPU timestamps around the cloud work in `sky()` and in the reflection/radiance captures. Measure the current High and Reference paths on the 4090/5090 and on the Standard reference GPU (proposed: an RTX 4060 / RX 7600-class card; the team should pick the actual target). This replaces the [est] figures in §4 with real numbers.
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
| 1.3 | Consistent morph: upload slot B's velocity and use the same t for displacement and blend (linear or smoothstep in both, not mixed). Remove the fixed per-stamp A/B overrides. Make the swirl phase continuous. | C7 (ghosting, keyframe jumps) | `vdb_morph.glsl:36-50,85`; `VdbCloudSource.cs:389,639`; `VdbCloudVolume.cs:124-131,429` | S–M |
| 1.4 | Light march on bakes: replace growth 1.5 with 2–3 fixed-length near steps plus 6–10 uniform jittered far steps over the remaining path. Turn the sun-depth table back on for bakes. | C5 (light leaks, banding in cores) | `cloud_volume.gdshaderinc:28,470,500-530`; `LightingQualitySettings.cs:382` | S |
| 1.5 | Normalise multi-scatter octaves (`cloud_octave_normalise = true`), then fit a, b, c per genus against CloudTracer plates. Fix the ambient term: use sky visibility (τ upward), not sun τ, and replace grey luma with sky SH. | C5 (over-bright edges, flat cores) | `CloudVolumeHost.cs:580-586`; `cloud_volume.gdshaderinc:44,747-748`; `sky_cloud_volume.gdshaderinc:189-206` | M |
| 1.6 | Keep the procedural field beyond the bake fade. Stop zeroing it whenever a bake outlook is live; drive its coverage and genus from the bake's outlook, so the sky past 6–38 km is not empty. | C2 (empty horizon on Reference) | `cloud_live_field.gdshaderinc:486,504,523,529-541` | M |
| 1.7 | "Bake fidelity" mode, default-on for Reference: bypass the σ threshold and squash, procedural carve, base cut, extinction caps and altitude colour multipliers. Keep the old path behind a toggle for comparison. | C4 (not WYSIWYG) | `cloud_live_field.gdshaderinc:300-463,597-642`; `sky_cloud_volume.gdshaderinc:487-489` | S |
| 1.8 | Slab layers: remove the view-transmittance-as-sun-shadow double multiply, the `max(sun.y, 0.24)` clamp and the hard-coded warm tints. Sunlight already arrives reddened from the transmittance LUT. | C10 (double-reddened sunsets) | `sky_mid_clouds.gdshaderinc:370,375,411,462,525,732`; `sky_cloud_volume.gdshaderinc:579-583` | S |
| 1.9 | Clamp the pseudo-height to [0, 1] in the ambient height visibility, so ground bounce can never go negative. | C5 | `cloud_volume.gdshaderinc:754`; `cloud_live_field.gdshaderinc:547-595` | S |
| 1.10 | Shadow from the bakes: add a GPU compute pass that integrates τ through the **same** live field along the sun and writes the texture passed to `light_directional_set_cloud_shadow` (godot `rendering_server.h:343`). Terrain, water, froxel god rays and DDGI (`ray_scene.cpp:1632-1634`, `ddgi_trace.glsl:575-576`) then follow the bakes. | C6 (bakes cast no shadow) | new `cloud_shadow_bake.glsl`; `WeatherHost.cs:737-748` | M |
| 1.11 | sqrt-encode σ in `.ocv4` R. Add a header flag and a re-export; the shader decodes `R²`. | C8 (contouring in wisps and virga) | exporter; `cloud_live_field.gdshaderinc:397`; `VdbCloudSource.cs:225` | S |
| 1.12 | CPU hitches:<br>- move the `CloudField` builds off the main thread;<br>- reuse the noise disk cache in all four `new CloudVolume()` sites;<br>- cap `Parallel.For`;<br>- dispose the `ImageTexture3D` per publish;<br>- coarsen the 0.354° key grid;<br>- upload keyframes in slices across frames. | C11, C8 (upload stalls) | `CloudVolumeHost.cs:538-543`; `Volume/CloudVolume.cs:31-32`; `RegionalShapeSampler.cs:17`; `CloudShadowMap.cs:146`; `Optics/CloudSunDepthPublisher.cs:139`; `Core/Cloud/CloudKeyGrid.cs:8-15`; `VdbCloudSource.cs:636-650` | M |
| 1.13 | Housekeeping:<br>- unregister the CloudBox fallback `[ModuleInitializer]`;<br>- fix the stale "Simulated clouds … LES" label;<br>- delete or wire `cloud_genera.json` / `cloud_families.json`. | — | `CloudBoxLiveHost.cs:116-131`; `LightingQualitySettings.Weather.cs:93` | S |

**Gate G1.** Plates P1, P3, P6 and P7 at the existing architecture must show:
- temporal instability reduced at least 3× against the baseline captured in G1.0;
- no tile re-rotation event in a 10-minute drive;
- shadows under baked storms matching the visible cloud (P7);
- no frame-time regression.

Phase 1 alone does **not** reach budget, because the march still runs in `sky()` at full resolution. That is Phase 2a.

### 6.2 Phase 2: the hybrid architecture (§5)

| # | Work | Depends on | Effort |
|---|---|---|---|
| 2a | **Compute cloud renderer** out of `sky()`:<br>- trace at ¼ resolution with a 2×2 or 4×4 STBN update order;<br>- temporal reconstruction with wind-aware reprojection and a depth-rejecting 3×3 AABB clamp;<br>- checkerboard min/max depth ray placement and a closest-depth upsample;<br>- honour scene depth;<br>- composite under the froxel fog.<br>Initially it renders **today's** fields, so it is a drop-in replacement. | G1 | L |
| 2b | `.gcl` v2 format, the `ge_cloud_export` HDA (P, T, K, SDF, I, optional V±) and the `.ocv4` → `.gcl` converter | — | M |
| 2c | Camera-centred clipmap (L0, L1), instance placement on the absolute world grid, per-instance lifecycle, brick-dirty splat | 2b | L |
| 2d | Nubis³ density sampler (P/T/K up-rez), new 4-channel noise, SDF/adaptive step, near/far split | 2a, 2c | M |
| 2e | Light grid (τ_sun, τ_up) and cloud shadow map from the composed field; retire the C# `CloudVolume` for rendering | 2c | M |
| 2f | Stratiform genera (St, Sc, As, Ac, Ns) generated into the same clipmap from the weather map plus profile LUT strips; retire the 2.5D slab shaders | 2c | M |
| 2g | Far impostor L2 (column τ plus base and top) and the Cb impostor for 38–300 km | 2c | M |
| 2h | Standard tier on the same graph (§5.7); retire the flat 2D layer | 2a–2g | M |

**Gates**
- **G2.1 Performance.** A clear and a stormy plate on each GPU class, at or under the budgets in §6.5.
- **G2.2 Fidelity.** The P1 to P8 FLIP limits in §6.4. The Houdini preview HDA and the engine agree on silhouettes, compared on an edge mask.
- **G2.3 Evolution (the novel part).**
  - An A/B blind review of a 20-minute time-lapse: P cross-fade against optional V± advected morph against a frozen keyframe.
  - Ship V± only if reviewers prefer it at least 70 % of the time.
  - Per-instance lifecycle has to read as "clouds growing and dying" with no visible pops: frame-to-frame luminance spikes stay under the 99th percentile of a static-weather clip.

### 6.3 Phase 3: advanced optics, storms and renderer integration

| # | Work | Effort |
|---|---|---|
| 3.1 | Ice-crystal phase LUT (22° and 46° halos, parhelia) driven by I. Retire the overlay optics in `sky_weather_optics.gdshaderinc` | M |
| 3.2 | Physically placed lightning: a point source with an 8-tap τ march and a diffusion broadening factor fitted to CloudTracer. Nubis³'s `pow(1 − d/r, 12)·(1 − sat(5ρ))` glow is the cheap fallback | M |
| 3.3 | Rain shafts and virga as a lit medium, using the bake rain map and σ_rain | M |
| 3.4 | Cloud-shadowed air in-scatter: shadow-map taps inside `SKY_AIR_SEGMENTS`. This gives real crepuscular rays across the distant sky; retire the sin-sum fan | M |
| 3.5 | Path-tracer integration:<br>- the P7 cloud radiance map feeds the miss shader and environment;<br>- confirm sun visibility with the cloud shadow in `ray_scene_hit_shade_inc.glsl` and `gi_restir`. Today only DDGI applies `cloud_mapped_mask`;<br>- add correct cloud motion vectors for any future DLSS-RR | M |
| 3.6 | Multi-scatter calibration v2: a 2D LUT, indexed by (τ_sun, P) per genus, of the ratio of CloudTracer's full multi-scatter to engine single scatter. It replaces hand octaves where it wins FLIP | M |
| 3.7 | Photo mode: progressive in-engine delta tracking over the same clipmap, using CloudTracer's estimator | L |
| 3.8 | Radstorm emission and absorption channel, authored in Houdini (§5.5) | S–M |

**Gate G3.** Plates P4, P5, P9 and P10 pass. The PT reference mode and the raster mode match on sky and sun visibility within FLIP 0.05.

### 6.4 Acceptance plates

Every plate is checked against a CloudTracer render of the same field and against real photographs. FLIP is the mean over the cloud mask.

| Plate | Setup | Pass criteria |
|---|---|---|
| **P1 Golden-hour cumulus** | Fair Cu field, sun 4° above the horizon, camera at ground looking toward and away from the sun | Silver lining from the Mie forward peak on backlit edges; warm tops, blue-grey bases; dark undersides lit by ground bounce. FLIP ≤ 0.10 against CloudTracer; no banding at 8-bit output; instability ≤ 0.5 % |
| **P2 Anvil storm** | Mature Cb at 60, 100 and 150 km, noon and late afternoon | Anvil visible at 150 km with correct planet curvature and aerial perspective; no fade cut at 38 km; overshooting top and anvil shear readable; shadowed flank |
| **P3 Overcast Sc** | Cover 0.9 Sc deck, sun 30° | Rolls and gaps visible; deck base luminance within ±10 % of CloudTracer; diffuse ground lighting with soft shadow edges |
| **P4 High cirrus** | Ci or Cs at 9 km, sun 25° | Fibrous texture; 22° halo arc where Ci is optically thin, absent under thick Ci |
| **P5 Night moonlight** | Full moon at 35°, Cu, FO4 settlement or city glow | Moon-lit edges with the forward lobe; ground-glow bounce on bases; no low-luminance noise after reconstruction |
| **P6 Foreground silhouettes** | 30°/s pans past trees, power lines and the Boston skyline against bright Cu | Halo ≤ 1 px; no ghost trails after 4 frames; no flicker at depth edges (RDR2's admitted failure mode) |
| **P7 Terrain cloud shadows** | Broken Cu over the Commonwealth, 1-hour time-lapse | The shadow pattern matches the clouds above, including bakes; god rays under bases in froxel fog; shadow speed matches wind at cloud level |
| **P8 Weather time-lapse** | Clear → fair Cu → congestus → Cb → clearing over 20 game-minutes | No pops; no visible repetition (blind review); coverage evolves through growth and decay, not a threshold sweep |
| **P9 Radstorm** | `radstorm_tower` at 5–20 km | Green emission reads as in-cloud light, not a tint; lightning lights the cloud volumetrically |
| **P10 Fly-through** | Vertibird from 300 m through a Cu base to above the deck | No seam at the froxel-to-march hand-off; no LOD pop in the clipmap; up-rez detail stays stable (no crawling) |

### 6.5 Budgets (hard limits for the gates)

| | High/Ultra, 1440p (RTX 4090) | High, 1080p | Standard, 1080p (mid-range reference GPU) |
|---|---|---|---|
| Clear and fair weather | ≤ 1.0 ms | ≤ 0.8 ms | ≤ 0.4 ms |
| Storm in view | ≤ 1.5 ms | ≤ 1.2 ms | ≤ 0.5 ms (storm clamp, impostor beyond 20 km) |
| Inside a cloud (fly-through) | ≤ 2.0 ms (transient) | ≤ 1.6 ms | ≤ 0.8 ms |
| VRAM resident | ≤ 235 MB (Ultra) / ≤ 170 MB (High) | ≤ 170 MB | ≤ 75 MB |
| Disk (cloud library) | ≤ 1.2 GB | — | half-LOD ≤ 0.4 GB |
| CPU main thread | ≤ 0.1 ms per frame; no hitch over 2 ms | — | — |

---

## 7. What is unverified, and how to close each gap

| Gap | Why it matters | How to close it |
|---|---|---|
| No RTX timing for any proposed pass. Every High/Standard ms figure is scaled from PS4/PS5 talks | Budgets in §4–§6 | G1.0 harness; profile Phase 2a before 2c |
| Per-cell lifecycle evolution and the optional V± advected morph have no shipped precedent | Core of the "living sky" claim | Gate G2.3: blind A/B time-lapse; fallback is a P cross-fade |
| How Nubis³ builds the dimensional profile from a sim is not in the deck | Channel P derivation (§5.2A) | Inspect the public Nubis Voxel Cloud Pack (NVDF TGA/VDB) for reference only (no licence stated); validate our derivation with the CloudTracer side-by-side |
| BC6H vs BC7 vs BC4 quality on low-density cloud fields; Vulkan 3D BC support per device | Banding in thin outflow | Engine has `CompressedTexture3D` and BC formats in `texture_storage.cpp`; still query `vkGetPhysicalDeviceImageFormatProperties` and PSNR-test on our assets; fallback 2D-array slices |
| 100–300 km horizon method (L2 impostor) | Plate P2 | Engineering extrapolation of GoT/RDR2; prove on P2 |
| MSFS, Avatar, GT7, Star Citizen, AC Shadows internals | Possible precedents (AC Shadows "Atmos" for coverage simulation) | Primary talks not reachable or not published; revisit if GDC Vault material becomes available |
| Whether ReSTIR/PT hit shading applies the cloud shadow | Sun leaks in PT mode | Only DDGI is confirmed (`ray_scene.cpp:1632-1634`, `ddgi_trace.glsl:575-576`); `gi_restir*` have no cloud reference; check `ray_scene_hit_shade_inc.glsl` |
| DLSS Ray Reconstruction behaviour with participating media | Future DLSS-RR integration | No official statement found; the fork has no DLSS integration in source |
| Wrenninge a/b/c constants and their energy behaviour | Edge brightness, core darkness | Calibrate per genus against CloudTracer (Phase 1.5) instead of copying constants |

## 8. Sources

Primary sources were fetched and checked during this research unless marked *(not fetched)*.

- **[HZD-2015]** A. Schneider, N. Vos. "The Real-time Volumetric Cloudscapes of Horizon: Zero Dawn." SIGGRAPH 2015 Advances in Real-Time Rendering. https://www.advances.realtimerendering.com/s2015/The%20Real-time%20Volumetric%20Cloudscapes%20of%20Horizon%20-%20Zero%20Dawn%20-%20ARTR.pdf
- **[Nubis-2017]** A. Schneider. "Nubis: Authoring Real-Time Volumetric Cloudscapes with the Decima Engine." SIGGRAPH 2017 Advances. https://advances.realtimerendering.com/s2017/Nubis%20-%20Authoring%20Realtime%20Volumetric%20Cloudscapes%20with%20the%20Decima%20Engine%20-%20Final%20.pdf
- **[NubisEvolved-2022]** A. Schneider. "Nubis, Evolved: Real-Time Volumetric Clouds for Skies, Environments, and VFX." SIGGRAPH 2022 Advances. https://advances.realtimerendering.com/s2022/SIGGRAPH2022-Advances-NubisEvolved-NoVideos.pdf
- **[Nubis3-2023]** A. Schneider. "Nubis³: Methods (and madness) to model and render immersive real-time voxel-based clouds." SIGGRAPH 2023 Advances. https://advances.realtimerendering.com/s2023/Nubis%20Cubed%20(Advances%202023).pdf, course page https://advances.realtimerendering.com/s2023/index.html
- **[RDR2-2019]** F. Bauer. "Creating the Atmospheric World of Red Dead Redemption 2: A Complete and Integrated Solution." SIGGRAPH 2019 Advances. https://advances.realtimerendering.com/s2019/index.htm (slides_public_release.pptx)
- **[GoT-2021]** J. Patry. "Real-Time Samurai Cinema: Lighting, Atmosphere, and Tonemapping in Ghost of Tsushima." SIGGRAPH 2021 Advances. https://advances.realtimerendering.com/s2021/index.html
- **[Hillaire-2016]** S. Hillaire. "Physically Based Sky, Atmosphere and Cloud Rendering in Frostbite." SIGGRAPH 2016 PBS course. https://media.contentapi.ea.com/content/dam/eacom/frostbite/files/s2016_pbs_frostbite_sky_clouds.pdf
- **[Hillaire-2020]** S. Hillaire. "A Scalable and Production Ready Sky and Atmosphere Rendering Technique." EGSR 2020. https://diglib.eg.org/handle/10.1111/cgf14050
- **[Toft-2016]** A. Toft, H. Bowles, D. Zimmermann. "Optimisations for Real-Time Volumetric Cloudscapes." arXiv:1609.05344. https://arxiv.org/pdf/1609.05344
- **[Wrenninge-2013]** M. Wrenninge, C. Kulla, V. Lundqvist. "Oz: The Great and Volumetric." SIGGRAPH 2013 Talks. https://fpsunflower.github.io/ckulla/data/oz_volumes.pdf
- **[JdE-2023]** J. Jendersie, E. d'Eon. "An Approximate Mie Scattering Function for Fog and Cloud Rendering." SIGGRAPH 2023 Talks. https://research.nvidia.com/labs/rtr/approximate-mie
- **[UE-Clouds]** Epic Games. "Volumetric Cloud Component" (UE 5.9 docs). https://dev.epicgames.com/documentation/en-us/unreal-engine/volumetric-cloud-component-in-unreal-engine
- **[UE-SVT]** Epic Games. "Sparse Volume Textures." https://dev.epicgames.com/documentation/unreal-engine/sparse-volume-textures-in-unreal-engine
- **[NanoVDB-2021]** K. Museth. "NanoVDB: A GPU-Friendly and Portable VDB Data Structure." SIGGRAPH 2021 Talks. https://research.nvidia.com/labs/prl/nanovdb/nanovdb2021.pdf
- **[NeuralVDB-2024]** D. Kim, M. Lee, K. Museth. "NeuralVDB." ACM TOG 2024. https://research.nvidia.com/labs/prl/neuralvdb/neuralvdb2024.pdf
- **[Zellmann-2025]** S. Zellmann, M. Jaros, J. Amstutz, I. Wald. EGPGV 2025. https://arxiv.org/html/2504.04564v2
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
