# Direct shadows: half-resolution trace on the resampled path

### `servers/rendering/rendering_server.cpp`

- `rendering/global_illumination/direct/trace_resolution_resampled` (Full, Half; default Full) and
  `rendering/global_illumination/direct/half_res_miss` (Rest Ratio, Unshadowed; default Rest Ratio).
- `rendering/global_illumination/direct/half_res_donor_plane` (float, 0.001 to 0.04, default 0.004): how far a block's
  surface may sit off a pixel's plane, as a share of the pixel's depth, and still count as the same surface. Read in
  `DirectShadows::get_project_settings` next to `half_res_miss`, so every named knob stays a setting.

### `servers/rendering/renderer_rd/environment/direct_shadows.cpp`

#### DirectShadows::process

- With resampled entries, `quarter` follows `trace_resolution_resampled`; without them it follows `trace_resolution` as
  before. Reference mode and history cap 0 still force Full.
- Emitter gate: with resampled emitters on and `resampled/emitters/visibility` off or `resampled/emitters/spatial` on,
  each full pixel has its own emitter sample point and the trace casts its emitter ray from it, so one ray per block
  cannot stand for the other three pixels. That case stays Full and prints one line. Spatial counts here because a
  spatially reused pick was never visibility-tested at this pixel, so the trace tests it (`params.pad[0]` bit 1 clear).
  With visibility on and spatial off, the trace writes no emitter factor that the opaque pass reads: full `factors`
  keeps its create-time 1.0 in layer `entries + 2`, as the Full path writes.
- Half traces `2 * rays_per_pixel` rays per block (0.5 per pixel at the default), because each block's history now
  stands for four pixels.
- `params.pad[0]` bit 2 is the miss policy (Unshadowed when set). Params stays 416 bytes.
- `params.pad[0]` bits 8 to 19 carry the donor plane scale as `round(half_res_donor_plane * 10000)` clamped to 10..400,
  so a zero tolerance cannot be sent. Bits 0 to 2 are the emitter and miss flags; bits 3 to 7 and 20 to 31 are unused.
  `pad0` is read only by `direct_shadows.glsl`, `direct_shadows_resolve.glsl` and `direct_donor_plane` in the shared
  include; the filter never reads it.
- `COUNTER_WORDS` is 64. Words 62 and 63 are `resolve_weak` and `resolve_pulled`; the report written by
  `serve_dump_request` names them next to `resolve_cut`. The trace and resolve `Counters` blocks both declare all 64
  words (the resolve names words 13 to 61 as `skip`).
- The settings print used to read `direct/block_resolve`, which is defined nowhere and printed a "Property not found"
  warning once per run. It now prints `half_resampled`.

#### DirectShadows::_ensure_half, DirectShadows::_ensure_quarter_hw, DirectShadows::_filter, DirectShadows::_resolve

- The Half variants live in their own shader objects (`half_shader`, `half_shader_hw`, `half_filter_shader`,
  `half_resolve_shader`) with their own flags (`half_valid`, `quarter_hw_valid[true]`). The Quarter shaders keep only
  their pre-Half variants and set `quarter_valid` and `quarter_hw_valid[false]` alone, so a Half variant that fails to
  compile or build a pipeline turns off only Half, never Quarter. Half also uses the own-entries clamp and first filter
  modes, so it is made only when `quarter_valid` holds. The quarter trace and resolve pipeline arrays have two slots,
  indexed by `external`; slot 1 and the `QUARTER_FIRST_FINAL_EXTERNAL` and `QUARTER_SECOND_EXTERNAL` filter modes take
  their shader from the Half object.
- The Half shaders are made lazily, on the first frame that has resampled entries, the setting at Half and the emitter
  gate open: `_ensure_half` builds the software trace, the two filter modes and the external resolve, and
  `_ensure_quarter_hw(true)` builds the Half hardware trace on hardware rays. Each tries once (`half_tried`,
  `quarter_hw_tried[true]`) and warns once on failure; the Half hardware warning names `_ensure_quarter_hw`. The
  constructor builds none of them and `_ensure_hw` calls only `_ensure_quarter_hw(false)`, so a project left at Full
  compiles no Half variant.
- Quarter filter modes gain `FIRST_FINAL + EXTERNAL_ENTRIES` and `SECOND + EXTERNAL_ENTRIES`. `_filter` now indexes the
  quarter enum on the quarter path; before, `FILTER_SECOND_EXTERNAL` (3) would have run `QUARTER_FIRST_FINAL` (3).
- Resolve modes: own entries and `EXTERNAL_ENTRIES`. The external mode also binds the lamp buffer (3), the resampler's
  entry image (23) and the new full guide (24).

#### DirectShadows::_ensure_textures, DirectShadows::get_history

- `guide_full` (RG32_UINT, full size, cleared to 0) exists only when the quarter pass runs on resampled entries (Half); plain Quarter on own entries keeps its old textures and history guide. The external resolve writes it as float
  depth bits and the packed octahedral normal, with no phase bits, and zeroes it wherever it writes no entries.
- `get_history` returns `guide_full` in Half, so the resampler's history read, which works at full-pixel
  coordinates and reads the depth as a plain float, sees a full-size guide. Slots (`slots_resolved`) and factors were
  already full size.

### `servers/rendering/renderer_rd/shaders/environment/direct_shadows.glsl`

- Quarter external trace only: the tail slot layers of the block slots hold the tail lamp's slot when the representative
  saw that lamp, so the resolve can match donor tail visibility by slot. The Full path still writes 0 there. Nothing else
  reads block slot layers between the heads and the rest layer.

### `servers/rendering/renderer_rd/shaders/environment/direct_shadows.glsl:pick_representative`

- With `EXTERNAL_ENTRIES` (Half) a pixel counts as on the nearest pixel's surface when `direct_donor_weight` is 0.25 or
  more, the same test the resolve uses for donors. A block that mixes two surfaces is then not smooth and alternates its
  representative by block parity, so both surfaces get same-surface donors. Plain Quarter keeps
  `direct_surface_weight`.

### `servers/rendering/renderer_rd/shaders/environment/direct_shadows.glsl:main`

- Half trace only (`EXTERNAL_ENTRIES` and `TRACE_QUARTER`), filter off (`params.filter_on == 0`): head and rest block
  factors go through `direct_pack_known`. A head counts as known when its lamp was used and its accumulator has samples;
  the rest layers when `rest_accum.a` is above 0; a `force_factor_one` value counts as known. Tail layers are written as
  before. With the filter on, the filter writes the block factors and does the same marking.
- Full, Full with external entries and plain Quarter write the factors as before.

### `servers/rendering/renderer_rd/shaders/environment/direct_shadows_params_inc.glsl:direct_donor_weight`

- Half only. Weight of a nearby surface point for a pixel: the plane distance term uses `direct_donor_plane() * depth`
  (the plane scale from `pad0` bits 8 to 19, default 0.004, against the 0.01 of `direct_surface_weight`), and the
  facing term is the normal dot product to the eighth power (a 33 degree tilt scores 0.25, a 60 degree tilt about
  0.004). The accept line stays 0.25. `direct_surface_weight` is unchanged and still serves plain Quarter.

### `servers/rendering/renderer_rd/shaders/environment/direct_shadows_params_inc.glsl:direct_pack_known`

- Block factor sentinel. A value with evidence is stored as at most 65534/65535 and a value with no evidence as exactly
  1.0, which is 65535 in the 16-bit storage. The error on a lit value is 1.5e-5. Only head layers and the three rest
  layers are marked: the filter passes tail layers through unmarked, and a fully lit tail is exactly 1.0, so a tail
  can never carry the sentinel. Both the trace and the filter apply it only in Half variants.
- The resolve snaps any head factor or rest colour at or above 65534/65535 back to exactly 1.0 before it stores it,
  so lit pixels and force_factor_one stay bit-exact in Half.

### `servers/rendering/renderer_rd/shaders/environment/direct_shadows_filter.glsl:main`

- Half variants only (`EXTERNAL_ENTRIES`, `QUARTER`, and `MODE_SECOND` or `FIRST_FINAL`): after the tail and
  `force_factor_one` lines, every layer outside `own_limit..rest_layer-1` is stored through `direct_pack_known` with
  `total[i] > 0.0` as the evidence test. `own_limit` is `params.head_entries` here, the same value as the resolve's
  `head_limit`, because `params.entries - 1` always exceeds `head_entries` (at least one tail sample).

### `servers/rendering/renderer_rd/shaders/environment/direct_shadows_resolve.glsl`

- `EXTERNAL_ENTRIES`: each full pixel keeps its own resampler lists: heads from entry layers `0..head-1`, tail `k` from
  layer `head + 3k`. Head slots go to slot layers `0..head-1`; tail slot layers stay 0, as in Full, since the opaque pass
  matches tails by position from the record.
- Donors are the bracketing blocks on the same surface, scored by `direct_donor_weight` and accepted at 0.25 (same
  distance weights as the own-entries resolve, then the wide ring). A weak donor is any block above 0.02 that was not
  accepted into the donor list, including accepted-g blocks whose distance weight is 0 (beyond the wide ring); the list
  of weak donors restarts for each ring and holds at most 16, each block entered once.
- `direct_shadows_resolve.glsl:weak_only`: when no block is accepted in either ring, the weak donors replace the donor
  list, with their score as weight, and the pixel is counted in `resolve_tier3` and `resolve_weak`. They feed the rest
  vote, the per-slot minimum and the rest layer minimum, never a weighted mean, so the old full-weight last-resort donor
  is gone: the darkest weak donor sets each listed slot's factor and each rest colour channel. A pixel is still lit when
  every weak donor is lit; a single lit weak donor among shadowed ones cannot light it. A lit-only weak set cannot be
  fixed without a new lit fallback, which this path does not add. With no weak donor either, the lists are still written,
  so a real head never gets slot 0 (the opaque pass would drop that lamp); those pixels are `resolve_tier3` minus
  `resolve_weak`, and their lamps take the miss value.
- `direct_shadows_resolve.glsl:tile_known`: a donor's head factor or rest factor that reads 65535 (see
  `direct_pack_known`) had no evidence. In the rest vote and in the per-slot scan such a donor does not hold the lamp.
  The check is made only for head layers (`r < head_limit`) and the rest layers; tail layers are read as before.
- A slot's factor is built from the donors that hold it. For a head, donors' heads are searched first; donors' tails are
  used only when no donor holds the lamp as a head, since a block's tail factor is one frame's rays with no history and
  would make a filtered head flicker where head choices differ between neighbours. For a tail, donors' heads and tails
  are searched together. `held` is the weighted mean of the holders' factors, or their smallest factor in a weak-only
  pixel. `trust` is `smoothstep(0.3, 0.6, holder weight / max(total donor weight, 0.5))`, 0 in a weak-only pixel. The
  factor is `mix(min(held, miss_value), held, trust)`, so a minority holder cannot brighten the pixel past the miss
  value. `miss_value` is the donors' rest ratio dotted with the lamp's mean colour (the estimator the trace uses for a
  seen but untraced tail), or 1.0 under Unshadowed or with no rest data. When no donor holds the lamp the factor is
  `miss_value`. Under Unshadowed `miss_value` is 1.0, so the minimum does nothing and the lit holders decide, as that
  setting asks.
- A pixel whose head and tail slots are all 0 gets the empty state: rest slot 0, rest factors 1.0 and `guide_full` 0,
  as the Full trace's empty write. The resampler then finds no history there, as in Full, instead of reading the
  donors' rest ratio as this pixel's history.
- The emitter position among the tails and the emitter factor layer are written as 1.0 or left at 1.0.
- The early exit for tiles with no lit block is skipped in this mode, so pixels whose own lists are not empty still get
  slots.
- Counters in this mode: `resolve_tier3` counts pixels with no donor passing the surface test; `resolve_cut` counts
  pixels where at least one lamp took the miss policy; `resolve_weak` counts pixels served by weak donors only;
  `resolve_pulled` counts pixels where at least one lamp's factor was held down by the miss value because too small a
  share of the donors held it.

### `servers/rendering/renderer_rd/environment/direct_shadows.cpp`

#### DirectShadows::serve_dump_request

- Not changed. It and the CPU mirror of the resolve (`direct_quarter.h` and its test) know only the own-entries
  resolve. A dump in Half mode still writes the resolved and block textures but not `guide_full`.
