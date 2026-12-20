/**************************************************************************/
/*  baker_nif_batch_types.h                                               */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "baker_nif_gi.h"
#include "baker_nif_gi_emission.h"
#include "baker_nif_math.h"

#include "core/math/color.h"
#include "core/string/ustring.h"

#include <cstdint>
#include <vector>

namespace GardenBaker {

struct NifPartGlowEnvMeta {
	String glow_texture_path;
	bool has_emission_color = false;
	Color emission_color = Color(0.0f, 0.0f, 0.0f, 1.0f);
	bool has_emission_scale = false;
	float emission_scale = 0.0f;
	bool has_env_map_enabled = false;
	bool env_map_enabled = false;
	bool has_env_map_scale = false;
	float env_map_scale = 0.0f;
	String cube_texture_path;

	bool is_empty() const {
		return glow_texture_path.is_empty() &&
				!has_emission_color &&
				!has_emission_scale &&
				!has_env_map_enabled &&
				!has_env_map_scale &&
				cube_texture_path.is_empty();
	}
};

// A palette piece of a part: its own triangles (and, for an atlas piece, its own vertices and CUSTOM0 uvs) and material.
struct NifPartPiece {
	String id;
	int32_t material_index = -1;
	PackedInt32Array tris;
	bool casts_shadow = true;
	bool double_sided_material = false;
	bool atlas = false;
	PackedInt32Array atlas_vertex;
	PackedFloat32Array atlas_uv;
	GiAlbedoHint gi_hint;
};

struct NifPartSpec {
	int32_t part_index = -1;
	bool hidden = false;
	int32_t material_index = -1;
	bool is_effect = false;
	int32_t alpha_mode = NIF_ALPHA_OPAQUE;
	bool two_sided = false;
	bool decal = false;
	bool casts_shadow = true;
	bool double_sided_material = false;
	bool is_glass_texture = false;
	String surface_name;
	GiAlbedoHint gi_hint;
	GiEmissionHint gi_emission_hint;
	NifPartGlowEnvMeta glow_env;
	std::vector<NifPartPiece> pieces;
};

struct NifConvertStats {
	bool is_marker = false;
	bool is_collision_only = false;
	bool has_collision = false;
	String collision_source = "none";
	uint32_t collision_skipped_shapes = 0;
	uint32_t collision_undecodable_systems = 0;
	int32_t shape_count = 0;
	int32_t vertex_count = 0;
	int32_t occlusion_vertices = 0;
	int32_t skinned_shapes = 0;
	int32_t skin_vertices_moved = 0;
	bool skin_complete = true;
};

} // namespace GardenBaker
