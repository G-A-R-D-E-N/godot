/**************************************************************************/
/*  baker_scene_spec.h                                                    */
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

#include "baker_mesh_packer.h"

#include "core/math/aabb.h"
#include "core/math/transform_3d.h"
#include "core/string/ustring.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace GardenBaker {

struct SpecValue {
	enum Kind : uint8_t {
		VARIANT = 0,
		REF_MESH = 1,
		REF_MATERIAL = 2,
		REF_SHAPE = 3,
		REF_EXT = 4,
		ARRAY = 5,
		DICT = 6,
	};

	Kind kind = VARIANT;
	Variant variant;
	int32_t ref_index = -1;
	String ext_path;
	String ext_type;
	int64_t ext_uid = -1;
	std::vector<SpecValue> array_items;
	std::vector<std::pair<SpecValue, SpecValue>> dict_items;
};

struct SpecExtRef {
	String param_name;
	String path;
	String type;
	int64_t uid = -1;
};

struct MaterialSpec {
	String type = "ShaderMaterial";
	String shader_path;
	String shader_type = "Shader";
	int64_t shader_uid = -1;
	int32_t render_priority = 0;
	int32_t next_pass = -1;
	std::vector<std::pair<String, SpecValue>> params;
	std::vector<SpecExtRef> textures;
	std::vector<std::pair<String, SpecValue>> properties;
	std::vector<std::pair<String, SpecValue>> meta;
	Vector3 tree_color = Vector3(0.5, 0.5, 0.5);
};

struct MeshSpec {
	std::vector<MeshSurfaceSpec> surfaces;
	bool has_custom_aabb = false;
	AABB custom_aabb;
	bool has_lightmap_size_hint = false;
	Vector2i lightmap_size_hint;
	std::vector<std::pair<String, SpecValue>> meta;
};

struct ShapeSpec {
	String type;
	Vector3 box_size = Vector3(1, 1, 1);
	float radius = 0.5f;
	float height = 2.0f;
	PackedVector3Array points;
	bool backface_collision = false;
};

struct NodeSpec {
	String type;
	String name;
	int32_t parent = -1;
	bool has_transform = false;
	Transform3D transform;
	bool visible = true;
	int32_t mesh_index = -1;
	int32_t cast_shadow = 1;
	uint32_t layers = 1;
	float visibility_range_begin = 0.0f;
	float visibility_range_end = 0.0f;
	float visibility_range_begin_margin = 0.0f;
	float visibility_range_end_margin = 0.0f;
	int32_t visibility_range_fade_mode = 0;
	float extra_cull_margin = 0.0f;
	uint32_t collision_layer = 1;
	uint32_t collision_mask = 1;
	int32_t shape_index = -1;
	bool disabled = false;
	PackedStringArray groups;
	std::vector<std::pair<String, SpecValue>> meta;
	std::vector<std::pair<String, SpecValue>> properties;
};

struct SceneSpec {
	String virtual_path;
	int64_t uid = -1;
	bool compress_resource = false;
	std::vector<MaterialSpec> materials;
	std::vector<MeshSpec> meshes;
	std::vector<ShapeSpec> shapes;
	std::vector<NodeSpec> nodes;
};

struct SceneEmitJob : public SceneSpec {
	bool ok = false;
	bool fallback = false;
	String error;
	uint64_t bytes_written = 0;
	PackedByteArray out_bytes;
};

String infer_ext_resource_type(const String &p_path, const String &p_explicit_type);
bool parse_scene_spec(const Dictionary &p_spec, SceneEmitJob &r_job);

} // namespace GardenBaker
