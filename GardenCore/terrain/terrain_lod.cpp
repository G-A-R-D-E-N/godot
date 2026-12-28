#include "terrain_lod.h"
#include "terrain_lod_math.h"

#include "core/object/class_db.h"
#include "core/templates/hash_set.h"

void GardenTerrainLod::_bind_methods() {
	ClassDB::bind_method(D_METHOD("prepare_v1", "tiles", "external", "bounds", "min_level", "root_level", "width", "height"), &GardenTerrainLod::prepare_v1);
	ClassDB::bind_method(D_METHOD("visible_v1", "planes"), &GardenTerrainLod::visible_v1);
}

PackedByteArray GardenTerrainLod::prepare_v1(const PackedInt32Array &p_tiles, const PackedInt32Array &p_external, const PackedFloat64Array &p_bounds, int p_min_level, int p_root_level, int p_width, int p_height) {
	bounds.clear();
	ERR_FAIL_COND_V(p_tiles.size() % 3 || p_external.size() % 2 || p_bounds.size() / 6 != p_tiles.size() / 3 || p_bounds.size() % 6, PackedByteArray());
	ERR_FAIL_COND_V(p_tiles.size() > INT32_MAX || p_external.size() > INT32_MAX || p_width <= 0 || p_height <= 0, PackedByteArray());
	ERR_FAIL_COND_V(p_min_level < -30 || p_min_level > 0 || p_root_level < 0 || p_root_level > 30, PackedByteArray());

	HashSet<Vector3i> cover;
	HashSet<Vector2i> external;
	const int count = p_tiles.size() / 3;
	cover.reserve(count);
	const int32_t *tiles = p_tiles.ptr();
	for (int i = 0; i < count; ++i) {
		const int32_t *tile = tiles + i * 3;
		ERR_FAIL_COND_V(tile[0] < p_min_level || tile[0] > p_root_level || tile[1] < 0 || tile[2] < 0 || tile[1] >= (1 << 29) || tile[2] >= (1 << 29), PackedByteArray());
		cover.insert(Vector3i(tile[1], tile[2], tile[0]));
	}
	const int ext_count = p_external.size() / 2;
	external.reserve(ext_count);
	const int32_t *ext_ptr = p_external.ptr();
	for (int i = 0; i < ext_count; ++i) {
		external.insert(Vector2i(ext_ptr[i * 2], ext_ptr[i * 2 + 1]));
	}
	auto contains = [&](int level, int x, int y) { return cover.has(Vector3i(x, y, level)); };
	auto pinned = [&](int x, int y) { return external.has(Vector2i(x, y)); };
	PackedByteArray flags;
	flags.resize(count);
	uint8_t *output = flags.ptrw();
	const GardenTerrain::EdgeGrid grid{ p_min_level, p_root_level, p_width, p_height };
	for (int i = 0; i < count; ++i) {
		const int32_t *tile = tiles + i * 3;
		output[i] = GardenTerrain::edge_flags(GardenTerrain::EdgeTile{ tile[0], tile[1], tile[2] }, grid, contains, pinned);
	}
	bounds = p_bounds;
	return flags;
}

PackedInt32Array GardenTerrainLod::visible_v1(const PackedFloat64Array &p_planes) const {
	ERR_FAIL_COND_V(p_planes.size() % 4 || p_planes.size() > INT32_MAX, PackedInt32Array());
	PackedInt32Array visible;
	const int count = bounds.size() / 6;
	visible.resize(count);
	int32_t *output = visible.ptrw();
	const double *boxes = bounds.ptr();
	const double *planes = p_planes.ptr();
	const int plane_count = p_planes.size() / 4;
	int written = 0;
	for (int i = 0; i < count; ++i) {
		if (GardenTerrain::intersects(boxes + int64_t(i) * 6, planes, plane_count)) {
			output[written++] = i;
		}
	}
	visible.resize(written);
	return visible;
}
