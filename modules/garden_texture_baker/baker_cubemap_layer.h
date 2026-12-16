#pragma once

#include "core/variant/variant.h"

namespace GardenBaker {

PackedByteArray bake_cubemap_layer(
		const PackedByteArray &p_rgba,
		int p_width,
		int p_height,
		const PackedFloat64Array &p_layer,
		int p_layer_width,
		int p_layer_height,
		bool p_chain);

PackedByteArray bake_cubemap_atlas_layer(
		const PackedByteArray &p_rgba,
		const PackedFloat64Array &p_layer,
		int p_layer_width,
		int p_layer_height,
		int p_diffuse_width,
		int p_atlas_width,
		int p_atlas_height,
		const PackedInt32Array &p_source_levels,
		const PackedFloat32Array &p_source_uvs,
		bool p_clamp);

} // namespace GardenBaker
