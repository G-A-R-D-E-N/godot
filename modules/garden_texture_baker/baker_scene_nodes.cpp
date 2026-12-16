/**************************************************************************/
/*  baker_scene_nodes.cpp                                                 */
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

#include "baker_scene_nodes.h"

#include "core/templates/hash_map.h"

namespace GardenBaker {

namespace {

constexpr int32_t PACKED_SCENE_FORMAT_VERSION = 3;
constexpr int32_t MAX_SCENE_NAME_INDEX = (1 << 18) - 1;

struct BundledBuilder {
	HashMap<String, int32_t> name_map;
	PackedStringArray names;
	RsrcValue variants = RsrcValue::make_array();

	int32_t intern_name(const String &p_name) {
		const int32_t *existing = name_map.getptr(p_name);
		if (existing != nullptr) {
			return *existing;
		}
		const int32_t idx = static_cast<int32_t>(names.size());
		name_map[p_name] = idx;
		names.push_back(p_name);
		return idx;
	}

	int32_t push_variant(RsrcValue &&p_val) {
		const int32_t idx = static_cast<int32_t>(variants.array_items.size());
		variants.push_array(std::move(p_val));
		return idx;
	}
};

bool lookup_ref(const std::vector<int32_t> &p_table, int32_t p_idx, const char *p_kind, RsrcValue &r_out, String &r_error) {
	if (p_idx < 0 || static_cast<size_t>(p_idx) >= p_table.size() || p_table[static_cast<size_t>(p_idx)] < 0) {
		r_error = vformat("invalid %s ref index (%d)", p_kind, p_idx);
		return false;
	}
	r_out = RsrcValue::from_ref(RsrcRef::internal(p_table[static_cast<size_t>(p_idx)]));
	return true;
}

bool append_mesh_instance_props(
		const NodeSpec &p_node,
		const EmitIndexMap &p_map,
		BundledBuilder &r_bb,
		std::vector<std::pair<int32_t, int32_t>> &r_props,
		String &r_error) {
	if (p_node.mesh_index >= 0) {
		RsrcValue ref_val;
		if (!lookup_ref(p_map.mesh_int_idx, p_node.mesh_index, "mesh", ref_val, r_error)) {
			return false;
		}
		r_props.emplace_back(r_bb.intern_name("mesh"), r_bb.push_variant(std::move(ref_val)));
	}
	if (p_node.cast_shadow != 1) {
		r_props.emplace_back(r_bb.intern_name("cast_shadow"), r_bb.push_variant(RsrcValue::from_variant(p_node.cast_shadow)));
	}
	if (p_node.layers != 1U) {
		r_props.emplace_back(r_bb.intern_name("layers"), r_bb.push_variant(RsrcValue::from_variant(static_cast<int64_t>(p_node.layers))));
	}
	if (p_node.visibility_range_begin != 0.0f) {
		r_props.emplace_back(r_bb.intern_name("visibility_range_begin"), r_bb.push_variant(RsrcValue::from_variant(p_node.visibility_range_begin)));
	}
	if (p_node.visibility_range_end != 0.0f) {
		r_props.emplace_back(r_bb.intern_name("visibility_range_end"), r_bb.push_variant(RsrcValue::from_variant(p_node.visibility_range_end)));
	}
	if (p_node.visibility_range_begin_margin != 0.0f) {
		r_props.emplace_back(r_bb.intern_name("visibility_range_begin_margin"), r_bb.push_variant(RsrcValue::from_variant(p_node.visibility_range_begin_margin)));
	}
	if (p_node.visibility_range_end_margin != 0.0f) {
		r_props.emplace_back(r_bb.intern_name("visibility_range_end_margin"), r_bb.push_variant(RsrcValue::from_variant(p_node.visibility_range_end_margin)));
	}
	if (p_node.visibility_range_fade_mode != 0) {
		r_props.emplace_back(r_bb.intern_name("visibility_range_fade_mode"), r_bb.push_variant(RsrcValue::from_variant(p_node.visibility_range_fade_mode)));
	}
	if (p_node.extra_cull_margin != 0.0f) {
		r_props.emplace_back(r_bb.intern_name("extra_cull_margin"), r_bb.push_variant(RsrcValue::from_variant(p_node.extra_cull_margin)));
	}
	return true;
}

bool append_physics_node_props(
		const NodeSpec &p_node,
		const EmitIndexMap &p_map,
		BundledBuilder &r_bb,
		std::vector<std::pair<int32_t, int32_t>> &r_props,
		String &r_error) {
	if (p_node.type == "StaticBody3D") {
		if (p_node.collision_layer != 1U) {
			r_props.emplace_back(r_bb.intern_name("collision_layer"), r_bb.push_variant(RsrcValue::from_variant(static_cast<int64_t>(p_node.collision_layer))));
		}
		if (p_node.collision_mask != 1U) {
			r_props.emplace_back(r_bb.intern_name("collision_mask"), r_bb.push_variant(RsrcValue::from_variant(static_cast<int64_t>(p_node.collision_mask))));
		}
		return true;
	}
	if (p_node.type == "CollisionShape3D") {
		if (p_node.shape_index >= 0) {
			RsrcValue ref_val;
			if (!lookup_ref(p_map.shape_int_idx, p_node.shape_index, "shape", ref_val, r_error)) {
				return false;
			}
			r_props.emplace_back(r_bb.intern_name("shape"), r_bb.push_variant(std::move(ref_val)));
		}
		if (p_node.disabled) {
			r_props.emplace_back(r_bb.intern_name("disabled"), r_bb.push_variant(RsrcValue::from_variant(true)));
		}
	}
	return true;
}

bool append_node_properties(
		const NodeSpec &p_node,
		RsrcDocument &r_doc,
		const EmitIndexMap &p_map,
		BundledBuilder &r_bb,
		std::vector<std::pair<int32_t, int32_t>> &r_props,
		String &r_error) {
	if (p_node.has_transform && p_node.transform != Transform3D()) {
		r_props.emplace_back(r_bb.intern_name("transform"), r_bb.push_variant(RsrcValue::from_variant(p_node.transform)));
	}
	if (!p_node.visible) {
		r_props.emplace_back(r_bb.intern_name("visible"), r_bb.push_variant(RsrcValue::from_variant(false)));
	}
	if (p_node.type == "MeshInstance3D" && !append_mesh_instance_props(p_node, p_map, r_bb, r_props, r_error)) {
		return false;
	}
	if (!append_physics_node_props(p_node, p_map, r_bb, r_props, r_error)) {
		return false;
	}
	for (const auto &kv : p_node.properties) {
		RsrcValue val;
		if (!resolve_spec_value(kv.second, r_doc, p_map, val, r_error)) {
			return false;
		}
		r_props.emplace_back(r_bb.intern_name(kv.first), r_bb.push_variant(std::move(val)));
	}
	for (const auto &kv : p_node.meta) {
		RsrcValue val;
		if (!resolve_spec_value(kv.second, r_doc, p_map, val, r_error)) {
			return false;
		}
		r_props.emplace_back(r_bb.intern_name("metadata/" + kv.first), r_bb.push_variant(std::move(val)));
	}
	return true;
}

} // namespace

bool resolve_spec_value(
		const SpecValue &p_src,
		RsrcDocument &r_doc,
		const EmitIndexMap &p_map,
		RsrcValue &r_out,
		String &r_error) {
	switch (p_src.kind) {
		case SpecValue::VARIANT:
			r_out = RsrcValue::from_variant(p_src.variant);
			return true;
		case SpecValue::REF_MESH:
			return lookup_ref(p_map.mesh_int_idx, p_src.ref_index, "$mesh", r_out, r_error);
		case SpecValue::REF_MATERIAL:
			return lookup_ref(p_map.material_int_idx, p_src.ref_index, "$material", r_out, r_error);
		case SpecValue::REF_SHAPE:
			return lookup_ref(p_map.shape_int_idx, p_src.ref_index, "$shape", r_out, r_error);
		case SpecValue::REF_EXT:
			if (p_src.ext_path.is_empty()) {
				r_out = RsrcValue::from_ref(RsrcRef::empty());
				return true;
			}
			r_out = RsrcValue::from_ref(RsrcRef::external(r_doc.add_ext_resource(p_src.ext_type, p_src.ext_path, p_src.ext_uid)));
			return true;
		case SpecValue::ARRAY:
			r_out = RsrcValue::make_array();
			r_out.array_items.reserve(p_src.array_items.size());
			for (const SpecValue &elem : p_src.array_items) {
				RsrcValue resolved;
				if (!resolve_spec_value(elem, r_doc, p_map, resolved, r_error)) {
					return false;
				}
				r_out.push_array(std::move(resolved));
			}
			return true;
		case SpecValue::DICT:
			r_out = RsrcValue::make_dict();
			r_out.dict_items.reserve(p_src.dict_items.size());
			for (const auto &kv : p_src.dict_items) {
				RsrcValue rk;
				RsrcValue rv;
				if (!resolve_spec_value(kv.first, r_doc, p_map, rk, r_error) ||
						!resolve_spec_value(kv.second, r_doc, p_map, rv, r_error)) {
					return false;
				}
				r_out.dict_items.emplace_back(std::move(rk), std::move(rv));
			}
			return true;
	}
	return false;
}

bool emit_packed_scene_resource(
		const SceneSpec &p_spec,
		RsrcDocument &r_doc,
		const EmitIndexMap &p_map,
		String &r_error) {
	BundledBuilder bb;
	PackedInt32Array nodes_blob;
	PackedInt32Array node_ids;
	const int32_t node_count = static_cast<int32_t>(p_spec.nodes.size());
	node_ids.resize(node_count);

	for (int32_t i = 0; i < node_count; i++) {
		const NodeSpec &ns = p_spec.nodes[static_cast<size_t>(i)];
		if (i == 0 && ns.parent != -1) {
			r_error = "root node must have parent -1";
			return false;
		}
		if (i > 0 && (ns.parent < 0 || ns.parent >= i)) {
			r_error = vformat("node '%s' has invalid parent index (%d)", ns.name, ns.parent);
			return false;
		}
		const int32_t type_idx = bb.intern_name(ns.type);
		const int32_t name_idx = bb.intern_name(ns.name);
		if (name_idx > MAX_SCENE_NAME_INDEX) {
			r_error = "scene name table overflow";
			return false;
		}

		std::vector<std::pair<int32_t, int32_t>> props;
		if (!append_node_properties(ns, r_doc, p_map, bb, props, r_error)) {
			return false;
		}

		nodes_blob.push_back(ns.parent);
		nodes_blob.push_back(i == 0 ? -1 : 0); // owner
		nodes_blob.push_back(type_idx);
		nodes_blob.push_back(name_idx);
		nodes_blob.push_back(-1); // instance
		nodes_blob.push_back(static_cast<int32_t>(props.size()));
		for (const auto &pv : props) {
			nodes_blob.push_back(pv.first);
			nodes_blob.push_back(pv.second);
		}
		nodes_blob.push_back(static_cast<int32_t>(ns.groups.size()));
		for (int g = 0; g < ns.groups.size(); g++) {
			nodes_blob.push_back(bb.intern_name(ns.groups[g]));
		}
		node_ids.write[i] = i + 1;
	}

	RsrcValue bundled = RsrcValue::make_dict();
	bundled.push_dict("names", RsrcValue::from_variant(bb.names));
	bundled.push_dict("variants", std::move(bb.variants));
	bundled.push_dict("node_count", RsrcValue::from_variant(node_count));
	bundled.push_dict("nodes", RsrcValue::from_variant(nodes_blob));
	bundled.push_dict("node_ids", RsrcValue::from_variant(node_ids));
	bundled.push_dict("conn_count", RsrcValue::from_variant(0));
	bundled.push_dict("conns", RsrcValue::from_variant(PackedInt32Array()));
	bundled.push_dict("node_paths", RsrcValue::make_array());
	bundled.push_dict("id_paths", RsrcValue::make_array());
	bundled.push_dict("editable_instances", RsrcValue::make_array());
	bundled.push_dict("version", RsrcValue::from_variant(PACKED_SCENE_FORMAT_VERSION));

	const int32_t main_idx = r_doc.add_int_resource(String(), "PackedScene");
	r_doc.int_resources[static_cast<size_t>(main_idx)].add_property("_bundled", std::move(bundled));
	return true;
}

} // namespace GardenBaker
