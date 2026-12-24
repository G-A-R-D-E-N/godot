/**************************************************************************/
/*  baker_scene_spec.cpp                                                  */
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

#include "baker_scene_spec.h"

namespace GardenBaker {

namespace {

constexpr int MAX_SPEC_NEST_DEPTH = 32;
constexpr size_t MAX_SPEC_VALUES_PER_SCENE = 1U << 20;

int32_t spec_index(const Variant &p_value) {
	return static_cast<int32_t>(CLAMP(static_cast<int64_t>(p_value), static_cast<int64_t>(INT32_MIN), static_cast<int64_t>(INT32_MAX)));
}

bool is_supported_value_variant(Variant::Type p_type) {
	return p_type != Variant::OBJECT &&
			p_type != Variant::RID &&
			p_type != Variant::CALLABLE &&
			p_type != Variant::SIGNAL;
}

bool is_supported_node_type(const String &p_type) {
	return p_type == "Node3D" ||
			p_type == "MeshInstance3D" ||
			p_type == "StaticBody3D" ||
			p_type == "CollisionShape3D" ||
			p_type == "Marker3D" ||
			p_type == "Skeleton3D";
}

bool is_supported_shape_type(const String &p_type) {
	return p_type == "BoxShape3D" ||
			p_type == "SphereShape3D" ||
			p_type == "CapsuleShape3D" ||
			p_type == "ConvexPolygonShape3D" ||
			p_type == "ConcavePolygonShape3D";
}

bool is_supported_material_type(const String &p_type) {
	return p_type == "ShaderMaterial" || p_type == "StandardMaterial3D";
}

bool parse_ref_dict(const Dictionary &p_dict, SpecValue &r_out) {
	if (p_dict.size() == 1 && p_dict.has("$mesh")) {
		r_out.kind = SpecValue::REF_MESH;
		r_out.ref_index = spec_index(p_dict["$mesh"]);
		return true;
	}
	if (p_dict.size() == 1 && p_dict.has("$material")) {
		r_out.kind = SpecValue::REF_MATERIAL;
		r_out.ref_index = spec_index(p_dict["$material"]);
		return true;
	}
	if (p_dict.size() == 1 && p_dict.has("$shape")) {
		r_out.kind = SpecValue::REF_SHAPE;
		r_out.ref_index = spec_index(p_dict["$shape"]);
		return true;
	}
	if (p_dict.has("$ext_path")) {
		r_out.kind = SpecValue::REF_EXT;
		r_out.ext_path = String(p_dict["$ext_path"]);
		r_out.ext_type = infer_ext_resource_type(r_out.ext_path, String(p_dict.get("$ext_type", String())));
		r_out.ext_uid = int64_t(p_dict.get("$ext_uid", int64_t(-1)));
		return true;
	}
	return false;
}

bool parse_spec_value(const Variant &p_var, int p_depth, SpecValue &r_out, SceneEmitJob &r_job, size_t &r_budget) {
	if (p_depth > MAX_SPEC_NEST_DEPTH) {
		r_job.fallback = true;
		r_job.error = "spec nesting depth exceeded";
		return false;
	}
	if (r_budget == 0U) {
		r_job.fallback = true;
		r_job.error = "spec value budget exceeded";
		return false;
	}
	r_budget--;
	const Variant::Type vt = p_var.get_type();
	if (vt == Variant::ARRAY) {
		const Array arr = p_var;
		if (static_cast<size_t>(arr.size()) > r_budget) {
			r_job.fallback = true;
			r_job.error = "spec value budget exceeded";
			return false;
		}
		r_out.kind = SpecValue::ARRAY;
		r_out.array_items.resize(static_cast<size_t>(arr.size()));
		for (int i = 0; i < arr.size(); i++) {
			if (!parse_spec_value(arr[i], p_depth + 1, r_out.array_items[static_cast<size_t>(i)], r_job, r_budget)) {
				return false;
			}
		}
		return true;
	}
	if (vt == Variant::DICTIONARY) {
		const Dictionary dict = p_var;
		if (parse_ref_dict(dict, r_out)) {
			return true;
		}
		if (static_cast<size_t>(dict.size()) > r_budget) {
			r_job.fallback = true;
			r_job.error = "spec value budget exceeded";
			return false;
		}
		r_out.kind = SpecValue::DICT;
		r_out.dict_items.reserve(static_cast<size_t>(dict.size()));
		for (const KeyValue<Variant, Variant> &kv : dict) {
			SpecValue k_val;
			SpecValue v_val;
			if (!parse_spec_value(kv.key, p_depth + 1, k_val, r_job, r_budget) ||
					!parse_spec_value(kv.value, p_depth + 1, v_val, r_job, r_budget)) {
				return false;
			}
			r_out.dict_items.emplace_back(std::move(k_val), std::move(v_val));
		}
		return true;
	}
	if (!is_supported_value_variant(vt)) {
		r_job.fallback = true;
		r_job.error = vformat("unsupported variant type (%d)", static_cast<int>(vt));
		return false;
	}
	r_out.kind = SpecValue::VARIANT;
	r_out.variant = p_var;
	return true;
}

bool parse_kv_dict(const Dictionary &p_dict, std::vector<std::pair<String, SpecValue>> &r_out, SceneEmitJob &r_job, size_t &r_budget) {
	r_out.reserve(static_cast<size_t>(p_dict.size()));
	for (const KeyValue<Variant, Variant> &kv : p_dict) {
		SpecValue val;
		if (!parse_spec_value(kv.value, 0, val, r_job, r_budget)) {
			return false;
		}
		r_out.emplace_back(String(kv.key), std::move(val));
	}
	return true;
}

bool parse_material_spec(const Dictionary &p_d, MaterialSpec &r_mat, SceneEmitJob &r_job, size_t &r_budget) {
	r_mat.type = String(p_d.get("type", String("ShaderMaterial")));
	if (!is_supported_material_type(r_mat.type)) {
		r_job.fallback = true;
		r_job.error = "unsupported material type: " + r_mat.type;
		return false;
	}
	r_mat.shader_path = String(p_d.get("shader_path", String()));
	const Variant tree_color = p_d.get("tree_color", Variant());
	if (tree_color.get_type() == Variant::ARRAY && Array(tree_color).size() == 3) {
		const Array color = tree_color;
		r_mat.tree_color = Vector3(double(color[0]), double(color[1]), double(color[2]));
	}
	r_mat.shader_type = String(p_d.get("shader_type", String("Shader")));
	r_mat.shader_uid = int64_t(p_d.get("shader_uid", int64_t(-1)));
	r_mat.render_priority = int32_t(p_d.get("render_priority", 0));
	r_mat.next_pass = spec_index(p_d.get("next_pass", -1));

	if (p_d.has("params") && !parse_kv_dict(Dictionary(p_d["params"]), r_mat.params, r_job, r_budget)) {
		return false;
	}
	if (p_d.has("properties") && !parse_kv_dict(Dictionary(p_d["properties"]), r_mat.properties, r_job, r_budget)) {
		return false;
	}
	if (p_d.has("meta") && !parse_kv_dict(Dictionary(p_d["meta"]), r_mat.meta, r_job, r_budget)) {
		return false;
	}
	if (p_d.has("textures")) {
		const Dictionary texs = p_d["textures"];
		r_mat.textures.reserve(static_cast<size_t>(texs.size()));
		for (const KeyValue<Variant, Variant> &kv : texs) {
			SpecExtRef tref;
			tref.param_name = String(kv.key);
			if (kv.value.get_type() == Variant::DICTIONARY) {
				const Dictionary td = kv.value;
				tref.path = String(td.get("path", String()));
				tref.type = infer_ext_resource_type(tref.path, String(td.get("type", String())));
				tref.uid = int64_t(td.get("uid", int64_t(-1)));
			} else if (kv.value.get_type() == Variant::STRING || kv.value.get_type() == Variant::STRING_NAME) {
				tref.path = String(kv.value);
				tref.type = infer_ext_resource_type(tref.path, String());
			} else if (kv.value.get_type() == Variant::NIL) {
				continue;
			} else {
				r_job.fallback = true;
				r_job.error = vformat("unsupported texture descriptor for '%s'", tref.param_name);
				return false;
			}
			if (!tref.path.is_empty()) {
				r_mat.textures.push_back(std::move(tref));
			}
		}
	}
	return true;
}

void parse_surface_custom_channels(const Dictionary &p_sd, MeshSurfaceSpec &r_surf) {
	static const char *data_keys[4] = { "custom0", "custom1", "custom2", "custom3" };
	static const char *fmt_keys[4] = { "custom0_format", "custom1_format", "custom2_format", "custom3_format" };
	for (int c = 0; c < 4; c++) {
		if (!p_sd.has(data_keys[c])) {
			continue;
		}
		const Variant val = p_sd[data_keys[c]];
		if (val.get_type() == Variant::PACKED_BYTE_ARRAY) {
			r_surf.custom[c].present = true;
			r_surf.custom[c].bytes = PackedByteArray(val);
			r_surf.custom[c].format = int32_t(p_sd.get(fmt_keys[c], 0));
		} else if (val.get_type() == Variant::PACKED_FLOAT32_ARRAY) {
			r_surf.custom[c].present = true;
			r_surf.custom[c].floats = PackedFloat32Array(val);
			r_surf.custom[c].format = int32_t(p_sd.get(fmt_keys[c], 4));
		}
	}
}

void parse_surface_spec(const Dictionary &p_sd, MeshSurfaceSpec &r_surf) {
	r_surf.primitive = int32_t(p_sd.get("primitive", 3));
	r_surf.vertices = PackedVector3Array(p_sd.get("vertices", PackedVector3Array()));
	r_surf.normals = PackedVector3Array(p_sd.get("normals", PackedVector3Array()));
	r_surf.tangents = PackedFloat32Array(p_sd.get("tangents", PackedFloat32Array()));
	r_surf.colors = PackedColorArray(p_sd.get("colors", PackedColorArray()));
	r_surf.uvs = PackedVector2Array(p_sd.get("uvs", PackedVector2Array()));
	r_surf.uv2s = PackedVector2Array(p_sd.get("uv2s", PackedVector2Array()));
	parse_surface_custom_channels(p_sd, r_surf);
	r_surf.bones = PackedInt32Array(p_sd.get("bones", PackedInt32Array()));
	r_surf.weights = PackedFloat32Array(p_sd.get("weights", PackedFloat32Array()));
	r_surf.indices = PackedInt32Array(p_sd.get("indices", PackedInt32Array()));
	if (p_sd.has("aabb")) {
		r_surf.has_aabb = true;
		r_surf.aabb = AABB(p_sd["aabb"]);
	}
	r_surf.material_index = spec_index(p_sd.get("material", -1));
	r_surf.name = String(p_sd.get("name", String()));
	if (p_sd.has("lods")) {
		const Array lods = p_sd["lods"];
		r_surf.lods.reserve(static_cast<size_t>(lods.size()));
		for (int i = 0; i < lods.size(); i++) {
			const Dictionary ld = lods[i];
			MeshLodSpec lspec;
			lspec.edge_length = float(ld.get("edge_length", 0.0f));
			lspec.indices = PackedInt32Array(ld.get("indices", PackedInt32Array()));
			r_surf.lods.push_back(std::move(lspec));
		}
	}
}

bool parse_mesh_spec(const Dictionary &p_d, MeshSpec &r_mesh, SceneEmitJob &r_job, size_t &r_budget) {
	const Array surfs = p_d.get("surfaces", Array());
	r_mesh.surfaces.resize(static_cast<size_t>(surfs.size()));
	for (int i = 0; i < surfs.size(); i++) {
		parse_surface_spec(Dictionary(surfs[i]), r_mesh.surfaces[static_cast<size_t>(i)]);
	}
	if (p_d.has("custom_aabb")) {
		r_mesh.has_custom_aabb = true;
		r_mesh.custom_aabb = AABB(p_d["custom_aabb"]);
	}
	if (p_d.has("lightmap_size_hint")) {
		r_mesh.has_lightmap_size_hint = true;
		r_mesh.lightmap_size_hint = Vector2i(p_d["lightmap_size_hint"]);
	}
	if (p_d.has("meta") && !parse_kv_dict(Dictionary(p_d["meta"]), r_mesh.meta, r_job, r_budget)) {
		return false;
	}
	return true;
}

bool parse_shape_spec(const Dictionary &p_d, ShapeSpec &r_shape, SceneEmitJob &r_job) {
	r_shape.type = String(p_d.get("type", String()));
	if (!is_supported_shape_type(r_shape.type)) {
		r_job.fallback = true;
		r_job.error = "unsupported shape type: " + r_shape.type;
		return false;
	}
	if (p_d.has("size")) {
		r_shape.box_size = Vector3(p_d["size"]);
	}
	r_shape.radius = float(p_d.get("radius", 0.5f));
	r_shape.height = float(p_d.get("height", 2.0f));
	if (p_d.has("points")) {
		r_shape.points = PackedVector3Array(p_d["points"]);
	} else if (p_d.has("faces")) {
		r_shape.points = PackedVector3Array(p_d["faces"]);
	} else if (p_d.has("data")) {
		r_shape.points = PackedVector3Array(p_d["data"]);
	}
	r_shape.backface_collision = bool(p_d.get("backface_collision", false));
	return true;
}

bool parse_node_spec(const Dictionary &p_d, int p_idx, NodeSpec &r_node, SceneEmitJob &r_job, size_t &r_budget) {
	r_node.type = String(p_d.get("type", String()));
	if (!is_supported_node_type(r_node.type)) {
		r_job.fallback = true;
		r_job.error = "unsupported node type: " + r_node.type;
		return false;
	}
	r_node.name = String(p_d.get("name", String()));
	if (r_node.name.is_empty()) {
		r_job.error = "node name must not be empty";
		return false;
	}
	r_node.parent = spec_index(p_d.get("parent", p_idx == 0 ? -1 : 0));
	if (p_d.has("transform")) {
		r_node.has_transform = true;
		r_node.transform = Transform3D(p_d["transform"]);
	}
	r_node.visible = bool(p_d.get("visible", true));
	r_node.mesh_index = spec_index(p_d.get("mesh", -1));
	r_node.cast_shadow = int32_t(p_d.get("cast_shadow", 1));
	r_node.layers = static_cast<uint32_t>(int64_t(p_d.get("layers", 1)));
	r_node.visibility_range_begin = float(p_d.get("visibility_range_begin", 0.0f));
	r_node.visibility_range_end = float(p_d.get("visibility_range_end", 0.0f));
	r_node.visibility_range_begin_margin = float(p_d.get("visibility_range_begin_margin", 0.0f));
	r_node.visibility_range_end_margin = float(p_d.get("visibility_range_end_margin", 0.0f));
	r_node.visibility_range_fade_mode = int32_t(p_d.get("visibility_range_fade_mode", 0));
	r_node.extra_cull_margin = float(p_d.get("extra_cull_margin", 0.0f));
	r_node.collision_layer = static_cast<uint32_t>(int64_t(p_d.get("collision_layer", 1)));
	r_node.collision_mask = static_cast<uint32_t>(int64_t(p_d.get("collision_mask", 1)));
	r_node.shape_index = spec_index(p_d.get("shape", -1));
	r_node.disabled = bool(p_d.get("disabled", false));
	r_node.groups = PackedStringArray(p_d.get("groups", PackedStringArray()));

	if (p_d.has("meta") && !parse_kv_dict(Dictionary(p_d["meta"]), r_node.meta, r_job, r_budget)) {
		return false;
	}
	if (p_d.has("properties") && !parse_kv_dict(Dictionary(p_d["properties"]), r_node.properties, r_job, r_budget)) {
		return false;
	}
	return true;
}

} // namespace

String infer_ext_resource_type(const String &p_path, const String &p_explicit_type) {
	if (!p_explicit_type.is_empty()) {
		return p_explicit_type;
	}
	const String ext = p_path.get_extension().to_lower();
	if (ext == "stex") {
		return "StreamedTexture2D";
	}
	if (ext == "gdshader") {
		return "Shader";
	}
	return "Texture2D";
}

bool parse_scene_spec(const Dictionary &p_spec, SceneEmitJob &r_job) {
	r_job.virtual_path = String(p_spec.get("virtual_path", String()));
	r_job.uid = int64_t(p_spec.get("uid", int64_t(-1)));
	r_job.compress_resource = bool(p_spec.get("compress_resource", false));
	size_t budget = MAX_SPEC_VALUES_PER_SCENE;

	const Array mats = p_spec.get("materials", Array());
	r_job.materials.resize(static_cast<size_t>(mats.size()));
	for (int i = 0; i < mats.size(); i++) {
		if (!parse_material_spec(Dictionary(mats[i]), r_job.materials[static_cast<size_t>(i)], r_job, budget)) {
			return false;
		}
	}

	const Array meshes = p_spec.get("meshes", Array());
	r_job.meshes.resize(static_cast<size_t>(meshes.size()));
	for (int i = 0; i < meshes.size(); i++) {
		if (!parse_mesh_spec(Dictionary(meshes[i]), r_job.meshes[static_cast<size_t>(i)], r_job, budget)) {
			return false;
		}
	}

	const Array shapes = p_spec.get("shapes", Array());
	r_job.shapes.resize(static_cast<size_t>(shapes.size()));
	for (int i = 0; i < shapes.size(); i++) {
		if (!parse_shape_spec(Dictionary(shapes[i]), r_job.shapes[static_cast<size_t>(i)], r_job)) {
			return false;
		}
	}

	const Array nodes = p_spec.get("nodes", Array());
	if (nodes.is_empty()) {
		r_job.error = "scene spec has no nodes";
		return false;
	}
	r_job.nodes.resize(static_cast<size_t>(nodes.size()));
	for (int i = 0; i < nodes.size(); i++) {
		if (!parse_node_spec(Dictionary(nodes[i]), i, r_job.nodes[static_cast<size_t>(i)], r_job, budget)) {
			return false;
		}
	}
	return true;
}

} // namespace GardenBaker
