# Volumetric fog precision and path length

### `servers/rendering/renderer_rd/shaders/environment/volumetric_fog.glsl`

**Density scale.** `volumetric_fog.glsl:DENSITY_SCALE` sums density in signed 32-bit fixed point at 2^20 counts per unit (per meter).
- Stock used 1024, which made every density a multiple of 9.77e-4 and truncated toward zero, so 1.5e-3 read 35 % low.
- At 2^20 a step is 9.5e-7, and rounding error is at most half of that. That matches the fp16 density map's own half-ulp at 1e-3, so nothing finer would survive the next stage.
- `volumetric_fog_process.glsl` uses the same constant, and the two must change together.

**Density limit.** `DENSITY_LIMIT` clamps each volume's density to ±32 per meter before it is quantised.
- Positive density and negative carve-out magnitude are accumulated in separate unsigned 32-bit words (`DENSITY_WORDS = 2`) with atomic read-modify-write saturating compare-and-swap into `[0, 0xFFFFFFFF]` (just under 4096 per meter per sign, 127 volumes at ±32 before saturation). Because positive and negative sums accumulate independently, overlapping positive and negative volumes below the cap cancel to exact zero regardless of dispatch order (even 65 or more pairs at ±32), and saturating unsigned CAS never wraps negative or zero.
- The 4096 per meter per-sign ceiling is an intentional clamp cap: if either sign channel saturates past 4096 per meter, extra density on that sign is clamped and does not carry residual past the ceiling (for example, 129 volumes at +32 and 128 at -32 both saturate at 4096 per meter and decode to 0).
- When 3D texture depth limits prevent 2x depth on the image path, the shader falls back automatically to a single signed saturating 32-bit word (±2048 per meter, 63 volumes at ±32 before saturation), which clamps cleanly without wrapping but is dispatch-order-dependent once saturated.
- 32 per meter makes 1 cm of fog 27 % opaque, and FogMaterial's own range is ±8, so nothing real is cut.
- Values are rounded with `floor(x + 0.5)`, the same on every driver and in the CPU tests. Above 8 per meter (2^23 counts) a float32 tie rounds to even, which moves the result by one count (9.5e-7 per meter).

**Density gate.** In exact-color mode the gate is `abs(density) > 0.0`. In default packed mode it stays `abs(density) > 0.001` so extinction and packed scattering/emission share the exact same threshold and thin fog below 0.001 cannot write dark extinction without scattering. Both gates are false for NaN, keeping stock's implicit NaN guard.

**Exact colour.** The setting `rendering/environment/volumetric_fog/exact_volume_color` allocates the light map 4x deep and the emission map 3x deep.
- The shaders read the mode from the map itself, `imageSize(light_only_map).z > fog_volume_size.z`, so they always agree with what was allocated.
- Params, ParamsUBO and the bindings do not change, so every variant built from the same source follows without an edit, the DDGI fog variant included.

Layout:
- Channel c of froxel (x, y, z) is texel (x, y, 4z + c) in the light map and (x, y, 3z + c) in the emission map.
- Light words 0 to 2 hold clamp(albedo, 0, 1) × density per channel.
- Light word 3 holds the positive density sum. It is written for every volume whose density rounds to a positive count, whether or not the material uses albedo, and it is the same count the density word gets. The colour words are written only for those volumes too, so a froxel never holds colour without the density that carries it.
- Emission words hold max(emission, 0) × density per channel, clamped to 64 per volume.
- Each colour channel is added only when its amount is above 0, which skips black channels and is false for NaN.
- All six color words and the positive-density word are accumulated with saturating unsigned 32-bit compare-and-swap into `[0, 0xFFFFFFFF]` (just under 4096 per meter), so 64 or more emission-heavy volumes saturate cleanly instead of wrapping to zero.

There is no density clamp to 0..1, no emission cap of 4 and no packing, so the blue-into-green carry of the packed format cannot happen.

**Exact colour off.** The stock packed path runs as stock text.
- Both density and packed light/emission share the `abs(density) > 0.001` gate, so thin volumes below 0.001 never write extinction without matching scattering or emission.
- Clamping density to ±32 first changes nothing there, because the packed path clamps to 0..1 anyway.

**Buffer path.** Exact colour needs image atomics.
- The NO_IMAGE_ATOMICS buffer path, used only by Metal on older OS versions, keeps packed colour.
- Godot's Metal driver binds no buffer-size buffer, so a `.length()` mode test would have nothing to read there.

### `servers/rendering/renderer_rd/shaders/environment/volumetric_fog_process.glsl`

**Carve fraction.** In the MODE_DENSITY decode, exact colour scales scattering and emission by `carve = min(1, total_density / (base_density + positive_density))`. That is the fraction of the medium left after negative volumes carve it.
- total_density is already max(0, base + net).
- With no negative volumes, net and positive are the same integer sum, so the fraction is exactly 1.
- A carve-out therefore removes light in proportion and keeps the albedo, base fog included. Stock left the scattering in, so a carved region could exceed albedo 1.

**Light gate.** The light loop runs for `total_density > 1e-6`.
- Stock used 5e-5, which left thin fade shells with extinction but no light.
- One density step is 9.5e-7, so a single rounding remnant still skips the loop.

**Path factor.** In MODE_FOG, `path_scale` turns the view-depth step between slice centres into the path length. Stock used the depth step, so off-axis extinction was low by cos(theta). If `fog_frustum_end <= 0.0` (e.g. `volumetric_fog_length` set to 0 via scripting), `MODE_FOG` short-circuits directly to a transparent fog map `(0, 0, 0, 1)` without dividing by zero.
- A froxel column is a straight line in view space whatever the detail spread: x = n × (begin + (end - begin) t), z = -fog_end × t.
- So each column has one exact factor, `sqrt(1 + |n × (end - begin) / fog_end|^2)`, taken at the column centre.
- At the 16:9 corners it is 1.380, 1.545 and 1.857 for vertical FOV 50, 60 and 75 degrees. Orthographic cameras have begin = end, so it is 1.
- For perspective it is within 0.06 % of the eye ray's factor for fog length 64 m or more with a near plane of 0.05 m, because the grid starts at the near-plane size, not at the eye.
- The density pass does not use it: that pass works on jittered positions and feeds the history.
- The sky reads the same fog map, so it gets the factor with no change. The scene reader is depth-indexed and needs none.

**In-scatter weight.** `in_scatter` replaces stock's divide by `max(a, 1e-5)`, which made the in-scatter low by a / 1e-5 below 1e-5 per meter.
- For tau above 0.05 it is the exact `(1 - T) / a`, written as stock's expression.
- Below that it is the series `d (1 - tau/2 + tau^2/6 - tau^3/24)`. At the switch the series is off by about tau^4/120 = 5.2e-8, while the direct form's float32 error is about 1.2e-6.
- It is 0 when a is 0, as in stock, so emission in empty air adds nothing.
- The accumulated transmittance from before the step is used, as in stock.

### `servers/rendering/renderer_rd/environment/fog.cpp`

**`Fog::VolumetricFog::init`** keeps requested and active apart.
- `exact_color_requested` is what the validate check in `RenderForwardClustered::_update_volumetric_fog` compares with the setting, so changing the setting re-creates the volume once.
- `exact_color_active` is decided here. It is false on the buffer path, or when 4 times the depth exceeds `LIMIT_MAX_TEXTURE_SIZE_3D`. So a fallback warns once and does not re-create the volume every frame.
- The density map gets `DENSITY_WORDS` (2x) depth when `2 * depth <= LIMIT_MAX_TEXTURE_SIZE_3D` (and 2x storage buffer size on the buffer path) to separate positive density and negative carve sums; light and emission maps get 4x and 3x depth when `exact_color_active` is true, and the history clamp map stays 2D.

**`Fog::volumetric_fog_update`** guards `volumetric_fog_length <= 0` up front before local-volume froxel bounds, reprojection, and compute dispatches: it clears `fog_map` to transparent `(0, 0, 0, 1)`, clears the temporal light-density history maps to `(0, 0, 0, 0)`, and marks `fog->reset_history = true` so the first frame after length becomes positive skips temporal blending (`temporal_blend = 0`) instead of fading in from cleared zeros. `_point_get_position_in_froxel_volume` and `MODE_FOG` keep defensive `fog_end > 0` checks as well.

### `servers/rendering/renderer_rd/environment/fog_precision.h`

**`RendererRD::FogPrecision`** is the CPU form of the shader math, used by `tests/servers/rendering/test_fog_precision.cpp`. It covers:
- quantising and decoding with the same rounding;
- the carve fraction;
- the light gate;
- the path factor;
- the in-scatter weight.

The word counts for the deeper maps come from here too. The shaders cannot include it, so any change to one must be mirrored in the other.

### `fog.cpp:Fog::volumetric_fog_update` fog volume transform

The per-volume push constant maps view space to volume space: inverse volume transform times camera transform, composed on the CPU in double precision. Going through world space in shader floats loses small camera motion far from the origin. `WORLD_POSITION` still comes from the camera transform.
