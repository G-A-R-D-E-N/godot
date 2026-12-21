/**************************************************************************/
/*  baker_exterior_static_nodes.h                                         */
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


#pragma once

#include "GardenCore/baker/baker_radicle_abi.h"

#include "core/math/basis.h"
#include "core/math/vector3.h"
#include "core/string/ustring.h"
#include "core/templates/hash_set.h"
#include "core/variant/dictionary.h"
#include "scene/resources/packed_scene.h"

class Node3D;

namespace GardenBaker {

struct StaticBuildSettings {
	String meshes_dir;
	float fo4_to_godot = 0.0f;
	float origin_x = 0.0f;
	float origin_y = 0.0f;
	bool fade_enabled = false;
	double fade_projection_scale = 0.0;
	double fade_pixels = 1.0;
	double fade_min_end = 0.0;
	double fade_max_end = 0.0;
	double fade_margin_fraction = 0.0;
};

struct StaticFade {
	double range_end = 0.0;
	double margin = 0.0;
};

enum StaticSkip {
	STATIC_PLAIN,
	STATIC_SKIP_NOT_OBJECT,
	STATIC_SKIP_NO_BASE,
	STATIC_SKIP_NOT_STATIC,
	STATIC_SKIP_NO_MODEL,
	STATIC_SKIP_EDITOR_MARKER,
	STATIC_SKIP_DECAL,
	STATIC_SKIP_COLLECTION,
	STATIC_SKIP_LOD_MODEL,
	STATIC_SKIP_EFFECT_MODEL,
	STATIC_SKIP_DISABLED,
	STATIC_SKIP_COUNT,
};

StaticSkip classify_static_reference(const radicle_cell_reference &p_ref);
const char *static_skip_name(StaticSkip p_skip);
String sanitize_node_name(const String &p_name);
String baked_scene_path(const String &p_model_path, const String &p_meshes_dir);
String static_base_name(const radicle_cell_reference &p_ref);
String unique_node_name(HashSet<String> &r_used, const String &p_wanted);
Basis placed_basis(float p_rx, float p_ry, float p_rz, float p_scale);
Vector3 placed_origin(const float p_position[3], float p_origin_x, float p_origin_y, float p_fo4_to_godot);
bool static_fade(float p_radius_fo4, float p_scale, const StaticBuildSettings &p_settings, StaticFade &r_fade);
Node3D *build_static_node(const radicle_cell_reference &p_ref, const Ref<PackedScene> &p_scene, const String &p_name, float p_fade_radius_fo4, const StaticBuildSettings &p_settings);
Dictionary build_exterior_static_nodes_v1(const Dictionary &p_spec);

} // namespace GardenBaker
