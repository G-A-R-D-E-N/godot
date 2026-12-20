# Placement dedupe code notes

GardenCore/baker/baker_placement_dedupe.cpp, `placement_dedupe_pairs`: Ported from the pairing core of C# `DuplicatePlacements.Group<T>` (opencw/OpenCw.World/References/DuplicatePlacements.cs). The caller builds the grouping key and KeepOrder (plugin index, form id) in C#; this function only sorts and pairs.

GardenCore/baker/baker_placement_dedupe.cpp, `placement_dedupe_pairs`: Sort order is (plugin_order, form_id, input index). The input index is the final tie-break, matching the C# comparator, so the order is total and deterministic.

GardenCore/baker/baker_placement_dedupe.cpp, `placement_dedupe_pairs`: Output pairs are in the same order as the C# drops: for each kept item in sorted order, every later same-matrix, non-layer-blocked item.

GardenCore/baker/baker_placement_dedupe.cpp, `placement_matrices_same`: Same as C# `DuplicatePlacements.Same`: any non-finite element means not the same; otherwise each element must differ by at most `PLACEMENT_DEDUPE_TOLERANCE` (1e-4).

GardenCore/baker/baker_placement_dedupe.cpp, `placement_layers_block`: Same as C# `LayersBlock`. Two absent layers count as equal. Blocks only when the layers differ and at least one side has a code layer (LayerEditorId starts with Video or WorkshopBorder, computed in C#).

GardenCore/baker/baker_placement_dedupe.cpp, `ascii_equal_nocase`: Ceiling: ASCII-only case folding. .NET `OrdinalIgnoreCase` also folds non-ASCII, so non-ASCII layer names could compare differently. Layer names in game data are ASCII in practice (UNVERIFIED for mods).

GardenCore/baker/tests/test_garden_placement_dedupe.h, `TEST_CASE` (3000 seeded cases): Parity check. A scratch C# harness runs the verbatim C# `DuplicatePlacements.Group` on the same seeded case set (LCG seed 20261219, same draw order). Expected: 4938 drops over 2035 cases, FNV-1a digest 0x458674108201AB0F. The C++ side must reproduce it. Harness is scratch, not in the repo.
