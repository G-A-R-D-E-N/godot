/**************************************************************************/
/*  garden_baker_navmesh_internal.h                                       */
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

#include "core/variant/variant.h"

#include <cstdint>
#include <string>

namespace GardenBakerWorldExtras {

struct NavSettings {
	std::string root_name;
	std::string cover_root_name;
	std::string version_meta;
	std::string plugins_meta;
	std::string navmesh_meta;
	std::string door_meta;
	std::string link_target_meta;
	std::string cover_meta;
	std::string plugins;
	int64_t version = 0;
	bool has_plugins = false;
	uint32_t layers_all = 0;
	uint32_t layers_both = 0;
	uint32_t large_forbidden = 0;
	uint32_t flag_preferred = 0;
	uint32_t flag_water = 0;
	float cost_standard = 1.0f;
	float cost_preferred = 1.0f;
	float cost_water = 1.0f;
	float max_climb = 0.0f;
	float max_drop = 0.0f;
	float shift_x = 0.0f;
	float shift_y = 0.0f;
	float shift_z = 0.0f;
};

struct NavMeshInput {
	std::string form_key;
	std::string node_key;
	PackedFloat32Array vertices;
	PackedFloat32Array link_coords;
	PackedFloat32Array cover_coords;
	PackedInt32Array triangles;
	PackedInt32Array door_tris;
	PackedInt32Array door_ids;
	PackedInt32Array tri_class;
	PackedInt32Array tri_flags;
	PackedInt32Array link_tris;
	PackedInt32Array link_target_tris;
	PackedInt32Array link_target_edges;
	PackedInt32Array cover_tris;
	PackedStringArray door_names;
	PackedStringArray door_node_names;
	PackedStringArray link_targets;
	PackedStringArray cover_meta;
	bool has_class = false;
	bool has_flags = false;
};

bool read_navmesh_settings(const Dictionary &p_spec, NavSettings &r_out, std::string &r_err);
bool read_navmesh_input(const Dictionary &p_d, NavMeshInput &r_out, std::string &r_err);

} // namespace GardenBakerWorldExtras
