#pragma once

#include "core/object/ref_counted.h"

class GardenTerrainLod : public RefCounted {
	GDCLASS(GardenTerrainLod, RefCounted);

	PackedFloat64Array bounds;

protected:
	static void _bind_methods();

public:
	PackedByteArray prepare_v1(const PackedInt32Array &p_tiles, const PackedInt32Array &p_external, const PackedFloat64Array &p_bounds, int p_min_level, int p_root_level, int p_width, int p_height);
	PackedInt32Array visible_v1(const PackedFloat64Array &p_planes) const;
};
