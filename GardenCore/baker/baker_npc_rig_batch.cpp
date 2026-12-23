/**************************************************************************/
/*  baker_npc_rig_batch.cpp                                               */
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

#include "baker_npc_rig_batch.h"

#include "baker_nif_math.h"
#include "baker_nif_skin.h"
#include "baker_npc_rig_scene.h"
#include "baker_radicle_abi.h"

#include "core/io/file_access.h"
#include "core/os/time.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace GardenBaker {

namespace {

struct NpcPartSpec {
	String name;
	PackedByteArray nif_bytes;
	String material_path;
	String bgsm_override;
	bool is_head_part = false;
	float body_weight = 0.0f;
	bool has_inline_mesh = false;
	NpcPartMeshData inline_mesh;
	std::vector<NpcShapeSpec> shapes;
	bool has_shapes = false;
};

struct NpcRigJob {
	String npc_key;
	String output_path;
	String skeleton_path;
	String race;
	bool female = false;
	float scale = 1.0f;
	bool overwrite = true;
	bool valid = true;
	String parse_error;
	std::vector<std::pair<String, Variant>> node_metadata;
	std::vector<NpcBoneSpec> bones;
	std::vector<NpcPartSpec> parts;
	std::vector<MaterialSpec> materials;
};

struct BatchCounters {
	std::atomic<int> baked{ 0 };
	std::atomic<int> skipped{ 0 };
	std::atomic<int> unbakeable{ 0 };
	std::atomic<int> shape_split_warnings{ 0 };
	std::mutex results_mutex;
	std::vector<String> errors;
	std::vector<String> baked_keys;

	void add_error(const String &p_msg) {
		std::lock_guard<std::mutex> lock(results_mutex);
		errors.push_back(p_msg);
	}

	void add_baked_key(const String &p_key) {
		std::lock_guard<std::mutex> lock(results_mutex);
		baked_keys.push_back(p_key);
	}
};

Transform3D parse_bone_transform(const Dictionary &p_dict) {
	if (p_dict.has("rest_transform") && p_dict["rest_transform"].get_type() == Variant::TRANSFORM3D) {
		return Transform3D(p_dict["rest_transform"]);
	}
	Vector3 pos;
	if (p_dict.has("rest_pos") && p_dict["rest_pos"].get_type() == Variant::VECTOR3) {
		pos = Vector3(p_dict["rest_pos"]);
	}
	Basis basis;
	if (p_dict.has("rest_rot")) {
		const Variant rot = p_dict["rest_rot"];
		if (rot.get_type() == Variant::QUATERNION) {
			basis = Basis(Quaternion(rot));
		} else if (rot.get_type() == Variant::BASIS) {
			basis = Basis(rot);
		}
	}
	if (p_dict.has("rest_scale") && p_dict["rest_scale"].get_type() == Variant::VECTOR3) {
		basis.scale(Vector3(p_dict["rest_scale"]));
	}
	return Transform3D(basis, pos);
}

void parse_skeleton_bones(const Array &p_bones_arr, std::vector<NpcBoneSpec> &r_bones) {
	r_bones.reserve(static_cast<size_t>(p_bones_arr.size()));
	std::unordered_map<std::string, int32_t> name_to_idx;
	std::vector<String> pending_parent_names;
	pending_parent_names.resize(static_cast<size_t>(p_bones_arr.size()));

	for (int i = 0; i < p_bones_arr.size(); i++) {
		if (p_bones_arr[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary bd = p_bones_arr[i];
		NpcBoneSpec bone;
		bone.name = String(bd.get("name", vformat("Bone_%d", i)));
		bone.rest_transform = parse_bone_transform(bd);
		const Variant parent_v = bd.get("parent", -1);
		if (parent_v.get_type() == Variant::INT) {
			bone.parent = int32_t(parent_v);
		} else if (parent_v.get_type() == Variant::STRING || parent_v.get_type() == Variant::STRING_NAME) {
			bone.parent = -1;
			pending_parent_names[r_bones.size()] = String(parent_v);
		}
		name_to_idx[bone.name.utf8().get_data()] = static_cast<int32_t>(r_bones.size());
		r_bones.push_back(bone);
	}

	for (size_t i = 0; i < r_bones.size(); i++) {
		if (!pending_parent_names[i].is_empty()) {
			const auto it = name_to_idx.find(pending_parent_names[i].utf8().get_data());
			if (it != name_to_idx.end()) {
				r_bones[i].parent = it->second;
			}
		}
	}
}

void parse_inline_mesh_arrays(const Dictionary &p_dict, NpcPartMeshData &r_mesh) {
	r_mesh.positions = PackedVector3Array(p_dict["positions"]);
	if (p_dict.has("normals")) {
		r_mesh.normals = PackedVector3Array(p_dict["normals"]);
	}
	if (p_dict.has("tangents")) {
		r_mesh.tangents = PackedFloat32Array(p_dict["tangents"]);
	}
	if (p_dict.has("uvs")) {
		r_mesh.uvs = PackedVector2Array(p_dict["uvs"]);
	}
	if (p_dict.has("colors")) {
		r_mesh.colors = PackedColorArray(p_dict["colors"]);
	}
	if (p_dict.has("indices")) {
		r_mesh.indices = PackedInt32Array(p_dict["indices"]);
	}
}

void parse_inline_mesh_skin(const Dictionary &p_dict, NpcPartMeshData &r_mesh) {
	if (p_dict.has("bone_indices")) {
		r_mesh.bone_indices = PackedInt32Array(p_dict["bone_indices"]);
	}
	if (p_dict.has("bone_weights")) {
		r_mesh.bone_weights = PackedFloat32Array(p_dict["bone_weights"]);
	}
	if (p_dict.has("skin_bone_names") && p_dict["skin_bone_names"].get_type() == Variant::PACKED_STRING_ARRAY) {
		const PackedStringArray names = p_dict["skin_bone_names"];
		r_mesh.skin_bone_names.reserve(static_cast<size_t>(names.size()));
		for (int i = 0; i < names.size(); i++) {
			r_mesh.skin_bone_names.push_back(names[i]);
		}
	}
	if (p_dict.has("skin_inverse_binds") && p_dict["skin_inverse_binds"].get_type() == Variant::ARRAY) {
		const Array binds = p_dict["skin_inverse_binds"];
		r_mesh.skin_inverse_binds.reserve(static_cast<size_t>(binds.size()));
		for (int i = 0; i < binds.size(); i++) {
			r_mesh.skin_inverse_binds.push_back(Transform3D(binds[i]));
		}
	}
}

bool holds_object(const Variant &p_value, int p_depth = 0) {
	const Variant::Type type = p_value.get_type();
	if (type == Variant::OBJECT || type == Variant::CALLABLE || type == Variant::SIGNAL || p_depth > 32) {
		return true;
	}
	if (type == Variant::DICTIONARY) {
		const Dictionary dict = p_value;
		const Array keys = dict.keys();
		for (int i = 0; i < keys.size(); i++) {
			if (holds_object(keys[i], p_depth + 1) || holds_object(dict[keys[i]], p_depth + 1)) {
				return true;
			}
		}
		return false;
	}
	if (type == Variant::ARRAY) {
		const Array values = p_value;
		for (int i = 0; i < values.size(); i++) {
			if (holds_object(values[i], p_depth + 1)) {
				return true;
			}
		}
	}
	return false;
}

bool parse_node_metadata(const Dictionary &p_spec, std::vector<std::pair<String, Variant>> &r_meta) {
	if (!p_spec.has("node_metadata") || p_spec["node_metadata"].get_type() != Variant::DICTIONARY) {
		return true;
	}
	const Dictionary meta = p_spec["node_metadata"];
	if (holds_object(meta)) {
		return false;
	}
	const Array keys = meta.keys();
	r_meta.reserve(static_cast<size_t>(keys.size()));
	for (int i = 0; i < keys.size(); i++) {
		const String key = String(keys[i]).strip_edges();
		if (!key.is_empty()) {
			r_meta.emplace_back(key, meta[keys[i]]);
		}
	}
	return true;
}

bool parse_shape_spec(const Variant &p_value, Array &r_materials, NpcShapeSpec &r_shape) {
	if (p_value.get_type() == Variant::NIL) {
		return true;
	}
	if (p_value.get_type() != Variant::DICTIONARY) {
		return false;
	}
	const Dictionary dict = p_value;
	r_shape.hidden = bool(dict.get("hidden", false));
	r_shape.dismember_cap = bool(dict.get("dismember_cap", false));
	if (!parse_node_metadata(dict, r_shape.node_metadata)) {
		return false;
	}
	const Variant material = dict.get("material", Variant());
	if (r_shape.hidden || material.get_type() == Variant::NIL) {
		return true;
	}
	if (material.get_type() != Variant::DICTIONARY) {
		return false;
	}
	r_shape.material_index = static_cast<int32_t>(r_materials.size());
	r_materials.push_back(material);
	return true;
}

bool parse_shape_materials(const Array &p_materials, std::vector<MaterialSpec> &r_materials, String &r_error) {
	Dictionary root;
	root["type"] = "Node3D";
	root["name"] = "R";
	Array nodes;
	nodes.push_back(root);
	Dictionary wrap;
	wrap["materials"] = p_materials;
	wrap["nodes"] = nodes;
	SceneEmitJob parsed;
	if (!parse_scene_spec(wrap, parsed)) {
		r_error = parsed.error;
		return false;
	}
	for (const MaterialSpec &material : parsed.materials) {
		bool next_pass_property = false;
		for (const auto &property : material.properties) {
			next_pass_property = next_pass_property || property.first == "next_pass";
		}
		if (material.next_pass >= 0 || next_pass_property) {
			r_error = "next_pass is not supported on a rig shape material";
			return false;
		}
	}
	r_materials = std::move(parsed.materials);
	return true;
}

bool parse_part_spec(const Dictionary &p_dict, int p_idx, Array &r_materials, NpcPartSpec &r_part) {
	r_part.name = String(p_dict.get("name", vformat("Part_%d", p_idx)));
	if (p_dict.has("nif_bytes") && p_dict["nif_bytes"].get_type() == Variant::PACKED_BYTE_ARRAY) {
		r_part.nif_bytes = PackedByteArray(p_dict["nif_bytes"]);
	}
	r_part.material_path = String(p_dict.get("material_path", ""));
	r_part.bgsm_override = String(p_dict.get("bgsm_override", ""));
	r_part.is_head_part = bool(p_dict.get("is_head_part", false));
	r_part.body_weight = float(p_dict.get("body_weight", 0.0f));

	if (p_dict.has("positions") && p_dict["positions"].get_type() == Variant::PACKED_VECTOR3_ARRAY) {
		r_part.has_inline_mesh = true;
		NpcPartMeshData &m = r_part.inline_mesh;
		m.name = r_part.name;
		m.material_path = r_part.material_path;
		m.bgsm_override = r_part.bgsm_override;
		m.is_head_part = r_part.is_head_part;
		m.body_weight = r_part.body_weight;
		parse_inline_mesh_arrays(p_dict, m);
		parse_inline_mesh_skin(p_dict, m);
		return parse_shape_spec(p_dict, r_materials, m.shape);
	}
	if (!p_dict.has("shapes")) {
		return true;
	}
	if (p_dict["shapes"].get_type() != Variant::ARRAY) {
		return false;
	}
	const Array shapes = p_dict["shapes"];
	r_part.has_shapes = true;
	r_part.shapes.resize(static_cast<size_t>(shapes.size()));
	for (int i = 0; i < shapes.size(); i++) {
		if (!parse_shape_spec(shapes[i], r_materials, r_part.shapes[static_cast<size_t>(i)])) {
			return false;
		}
	}
	return true;
}

NpcRigJob parse_rig_job(const Dictionary &p_spec, int p_index, bool &r_needs_radicle) {
	NpcRigJob job;
	job.npc_key = String(p_spec.get("npc_key", vformat("npc_%d", p_index)));
	job.output_path = String(p_spec.get("output_path", "")).strip_edges();
	job.skeleton_path = String(p_spec.get("skeleton_path", ""));
	job.race = String(p_spec.get("race", ""));
	job.female = bool(p_spec.get("female", false));
	job.scale = float(p_spec.get("scale", 1.0f));
	job.overwrite = bool(p_spec.get("overwrite", true));
	if (!parse_node_metadata(p_spec, job.node_metadata)) {
		job.valid = false;
		job.parse_error = vformat("[%s] node_metadata holds an object", job.npc_key);
		return job;
	}

	if (job.output_path.is_empty()) {
		job.valid = false;
		job.parse_error = vformat("[%s] missing output_path", job.npc_key);
		return job;
	}

	if (p_spec.has("skeleton_bones") && p_spec["skeleton_bones"].get_type() == Variant::ARRAY) {
		parse_skeleton_bones(Array(p_spec["skeleton_bones"]), job.bones);
	}

	if (!p_spec.has("parts") || p_spec["parts"].get_type() != Variant::ARRAY) {
		job.valid = false;
		job.parse_error = vformat("[%s] missing parts array", job.npc_key);
		return job;
	}
	const Array parts_arr = p_spec["parts"];
	if (parts_arr.is_empty()) {
		job.valid = false;
		job.parse_error = vformat("[%s] parts array is empty", job.npc_key);
		return job;
	}

	job.parts.reserve(static_cast<size_t>(parts_arr.size()));
	Array materials;
	for (int i = 0; i < parts_arr.size(); i++) {
		if (parts_arr[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		NpcPartSpec part;
		if (!parse_part_spec(Dictionary(parts_arr[i]), i, materials, part)) {
			job.valid = false;
			job.parse_error = vformat("[%s] part '%s' has an invalid shape spec", job.npc_key, part.name);
			return job;
		}
		if (!part.has_inline_mesh && !part.nif_bytes.is_empty()) {
			r_needs_radicle = true;
		}
		job.parts.push_back(std::move(part));
	}
	if (job.parts.empty()) {
		job.valid = false;
		job.parse_error = vformat("[%s] no valid part dictionaries", job.npc_key);
		return job;
	}
	String material_error;
	if (!materials.is_empty() && !parse_shape_materials(materials, job.materials, material_error)) {
		job.valid = false;
		job.parse_error = vformat("[%s] %s", job.npc_key, material_error);
	}
	return job;
}

Transform3D transform_from_radicle(const radicle_mesh_transform &p_xf) {
	Basis b;
	b.rows[0] = Vector3(p_xf.basis[0], p_xf.basis[1], p_xf.basis[2]);
	b.rows[1] = Vector3(p_xf.basis[3], p_xf.basis[4], p_xf.basis[5]);
	b.rows[2] = Vector3(p_xf.basis[6], p_xf.basis[7], p_xf.basis[8]);
	return Transform3D(b, Vector3(p_xf.origin[0], p_xf.origin[1], p_xf.origin[2]));
}

bool load_nif_bytes(
		const NpcPartSpec &p_part,
		const uint8_t *&r_ptr,
		size_t &r_len,
		String &r_error) {
	if (p_part.nif_bytes.is_empty()) {
		r_error = vformat("part '%s' has no nif_bytes", p_part.name);
		return false;
	}
	r_ptr = p_part.nif_bytes.ptr();
	r_len = static_cast<size_t>(p_part.nif_bytes.size());
	return true;
}

void copy_part_geometry(const radicle_mesh_part &p_rp, const PosedPartBuffers *p_posed, NpcPartMeshData &r_out) {
	const bool use_posed = (p_posed != nullptr && p_posed->posed && !p_posed->positions.empty());
	const float *pos = use_posed ? p_posed->positions.data() : p_rp.positions;
	const float *nrm = (use_posed && !p_posed->normals.empty()) ? p_posed->normals.data() : p_rp.normals;

	const int64_t vc = static_cast<int64_t>(p_rp.vertex_count);
	r_out.positions.resize(vc);
	Vector3 *vp = r_out.positions.ptrw();
	for (int64_t v = 0; v < vc; v++) {
		vp[v] = Vector3(pos[v * 3 + 0], pos[v * 3 + 1], pos[v * 3 + 2]);
	}

	flip_winding_nif_to_godot(p_rp.indices, p_rp.index_count, r_out.indices);

	if (nrm != nullptr) {
		r_out.normals.resize(vc);
		Vector3 *np = r_out.normals.ptrw();
		for (int64_t v = 0; v < vc; v++) {
			np[v] = Vector3(nrm[v * 3 + 0], nrm[v * 3 + 1], nrm[v * 3 + 2]).normalized();
		}
	} else {
		compute_vertex_normals(r_out.positions, r_out.indices, r_out.normals);
	}

	if (use_posed && p_posed->tangents.size() == static_cast<size_t>(vc) * 4u) {
		r_out.tangents.resize(vc * 4);
		std::copy(p_posed->tangents.begin(), p_posed->tangents.end(), r_out.tangents.ptrw());
	} else {
		const float *tng = (use_posed && !p_posed->tangents.empty()) ? p_posed->tangents.data() : p_rp.tangents;
		build_plain_tangents(nrm, tng, r_out.normals, r_out.tangents);
	}

	if (p_rp.uv0 != nullptr) {
		r_out.uvs.resize(vc);
		Vector2 *uvp = r_out.uvs.ptrw();
		for (int64_t v = 0; v < vc; v++) {
			uvp[v] = Vector2(p_rp.uv0[v * 2 + 0], p_rp.uv0[v * 2 + 1]);
		}
	}
	if (p_rp.colors != nullptr) {
		r_out.colors.resize(vc);
		Color *cp = r_out.colors.ptrw();
		for (int64_t v = 0; v < vc; v++) {
			cp[v] = Color(p_rp.colors[v * 4 + 0], p_rp.colors[v * 4 + 1], p_rp.colors[v * 4 + 2], p_rp.colors[v * 4 + 3]);
		}
	}
}

void copy_part_skin(const radicle_mesh_part &p_rp, int64_t p_vc, NpcPartMeshData &r_out) {
	if (p_rp.skin == nullptr || p_rp.skin->bone_count == 0) {
		return;
	}
	r_out.skin_bone_names.reserve(p_rp.skin->bone_count);
	r_out.skin_inverse_binds.reserve(p_rp.skin->bone_count);
	for (size_t b = 0; b < p_rp.skin->bone_count; b++) {
		const char *bn = (p_rp.skin->bone_names != nullptr && p_rp.skin->bone_names[b] != nullptr) ? p_rp.skin->bone_names[b] : "";
		r_out.skin_bone_names.push_back(String::utf8(bn));
		if (p_rp.skin->inverse_binds != nullptr) {
			r_out.skin_inverse_binds.push_back(transform_from_radicle(p_rp.skin->inverse_binds[b]));
		} else {
			r_out.skin_inverse_binds.push_back(Transform3D());
		}
	}
	if (p_rp.skin->bone_indices != nullptr && p_rp.skin->bone_weights != nullptr) {
		r_out.bone_indices.resize(p_vc * 4);
		r_out.bone_weights.resize(p_vc * 4);
		int32_t *bip = r_out.bone_indices.ptrw();
		float *bwp = r_out.bone_weights.ptrw();
		for (int64_t k = 0; k < p_vc * 4; k++) {
			bip[k] = static_cast<int32_t>(p_rp.skin->bone_indices[k]);
			bwp[k] = p_rp.skin->bone_weights[k];
		}
	}
}

void append_nif_shape(
		const NpcPartSpec &p_part,
		const radicle_mesh_part &p_rp,
		size_t p_index,
		const PosedPartBuffers *p_posed,
		std::vector<NpcPartMeshData> &r_out_parts) {
	if (p_rp.vertex_count == 0 || p_rp.index_count == 0 || p_rp.positions == nullptr || p_rp.indices == nullptr || is_editor_marker_name(p_rp.name)) {
		return;
	}
	NpcPartMeshData out;
	if (p_part.has_shapes) {
		if (p_part.shapes[p_index].hidden) {
			return;
		}
		out.shape = p_part.shapes[p_index];
	}
	out.name = (p_rp.name != nullptr && p_rp.name[0] != '\0') ? String::utf8(p_rp.name) : vformat("%s_%d", p_part.name, static_cast<int>(p_index));
	out.material_path = p_part.material_path;
	out.bgsm_override = p_part.bgsm_override;
	out.is_head_part = p_part.is_head_part;
	out.body_weight = p_part.body_weight;

	copy_part_geometry(p_rp, p_posed, out);
	copy_part_skin(p_rp, static_cast<int64_t>(p_rp.vertex_count), out);
	r_out_parts.push_back(std::move(out));
}

bool decode_nif_part(
		const RadicleAbi *p_abi,
		const NpcPartSpec &p_part,
		std::vector<NpcPartMeshData> &r_out_parts,
		BatchCounters &r_counters,
		String &r_error) {
	const uint8_t *ptr = nullptr;
	size_t len = 0;
	if (!load_nif_bytes(p_part, ptr, len, r_error)) {
		return false;
	}

	if (p_abi == nullptr) {
		r_error = vformat("Radicle ABI not loaded for part '%s'", p_part.name);
		return false;
	}

	radicle_nif *raw_nif = nullptr;
	const RadicleStatus nst = p_abi->fn_nif_read(ptr, len, &raw_nif);
	if (nst != RADICLE_STATUS_OK || raw_nif == nullptr) {
		r_error = vformat("radicle nif_read failed for '%s': %s", p_part.name, p_abi->last_error_string(nst));
		return false;
	}
	RadicleNifGuard nif_guard(p_abi, raw_nif);

	radicle_mesh_options opts;
	opts.units_per_metre = NIF_DEFAULT_UNITS_PER_METRE;
	opts.flags = RADICLE_MESH_FLIP_WINDING;
	radicle_mesh *raw_mesh = nullptr;
	const RadicleStatus mst = p_abi->fn_nif_mesh_read(raw_nif, &opts, &raw_mesh);
	if (mst != RADICLE_STATUS_OK || raw_mesh == nullptr) {
		r_error = vformat("radicle nif_mesh_read failed for '%s': %s", p_part.name, p_abi->last_error_string(mst));
		return false;
	}
	RadicleMeshGuard mesh_guard(p_abi, raw_mesh);

	if (p_part.has_shapes && p_part.shapes.size() != raw_mesh->part_count) {
		r_error = vformat("part '%s' has %d shape specs for %d shapes", p_part.name, static_cast<int>(p_part.shapes.size()), static_cast<int>(raw_mesh->part_count));
		return false;
	}

	std::vector<PosedPartBuffers> posed;
	SkinRestSummary skin_summary;
	apply_skin_rest_pose_for_nif(*p_abi, raw_nif, raw_mesh, NIF_DEFAULT_UNITS_PER_METRE, posed, skin_summary);

	for (size_t i = 0; i < raw_mesh->part_count; i++) {
		const radicle_mesh_part &rp = raw_mesh->parts[i];
		if (rp.warning != nullptr && rp.warning[0] != '\0') {
			r_counters.shape_split_warnings.fetch_add(1, std::memory_order_relaxed);
		}
		append_nif_shape(p_part, rp, i, (i < posed.size()) ? &posed[i] : nullptr, r_out_parts);
	}
	return true;
}

void process_single_rig_job(const NpcRigJob &p_job, const RadicleAbi *p_abi, BatchCounters &r_counters) {
	if (!p_job.valid) {
		r_counters.unbakeable.fetch_add(1, std::memory_order_relaxed);
		r_counters.add_error(p_job.parse_error);
		return;
	}

	if (!p_job.overwrite && FileAccess::exists(p_job.output_path)) {
		r_counters.skipped.fetch_add(1, std::memory_order_relaxed);
		return;
	}

	NpcRigSceneData scene;
	scene.npc_key = p_job.npc_key;
	scene.output_path = p_job.output_path;
	scene.skeleton_path = p_job.skeleton_path;
	scene.race = p_job.race;
	scene.female = p_job.female;
	scene.scale = p_job.scale;
	scene.node_metadata = p_job.node_metadata;
	scene.bones = p_job.bones;
	scene.materials = p_job.materials;

	bool any_part_failed = false;
	for (const NpcPartSpec &part : p_job.parts) {
		if (part.has_inline_mesh) {
			if (!part.inline_mesh.shape.hidden && !part.inline_mesh.positions.is_empty() && !part.inline_mesh.indices.is_empty()) {
				scene.parts.push_back(part.inline_mesh);
			}
			continue;
		}
		String part_err;
		if (!decode_nif_part(p_abi, part, scene.parts, r_counters, part_err)) {
			any_part_failed = true;
			r_counters.add_error(vformat("[%s] %s", p_job.npc_key, part_err));
		}
	}

	if (any_part_failed || scene.parts.empty()) {
		r_counters.unbakeable.fetch_add(1, std::memory_order_relaxed);
		if (!any_part_failed) {
			r_counters.add_error(vformat("[%s] no bakeable mesh parts produced", p_job.npc_key));
		}
		return;
	}

	String tscn_text;
	String emit_err;
	if (!emit_npc_rig_tscn(scene, tscn_text, emit_err)) {
		r_counters.unbakeable.fetch_add(1, std::memory_order_relaxed);
		r_counters.add_error(vformat("[%s] %s", p_job.npc_key, emit_err));
		return;
	}

	bool skipped_existing = false;
	String write_err;
	if (!write_npc_rig_file_atomic(p_job.output_path, tscn_text, p_job.overwrite, skipped_existing, write_err)) {
		r_counters.unbakeable.fetch_add(1, std::memory_order_relaxed);
		r_counters.add_error(vformat("[%s] %s", p_job.npc_key, write_err));
		return;
	}
	if (skipped_existing) {
		r_counters.skipped.fetch_add(1, std::memory_order_relaxed);
		return;
	}

	r_counters.baked.fetch_add(1, std::memory_order_relaxed);
	r_counters.add_baked_key(p_job.npc_key);
}

PackedStringArray to_packed_string_array(const std::vector<String> &p_items) {
	PackedStringArray out;
	out.resize(static_cast<int64_t>(p_items.size()));
	for (size_t i = 0; i < p_items.size(); i++) {
		out.write[static_cast<int64_t>(i)] = p_items[i];
	}
	return out;
}

} // namespace

Dictionary execute_npc_rigs_batch(
		const String &p_radicle_lib_path,
		const TypedArray<Dictionary> &p_specs,
		int p_max_threads) {
	const uint64_t start_ms = Time::get_singleton() ? Time::get_singleton()->get_ticks_msec() : 0;

	Dictionary result;
	if (p_specs.is_empty()) {
		result["baked"] = 0;
		result["skipped"] = 0;
		result["unbakeable"] = 0;
		result["shape_split_warnings"] = 0;
		result["baked_keys"] = PackedStringArray();
		result["errors"] = PackedStringArray();
		result["elapsed_ms"] = int64_t(0);
		result["threads_used"] = 0;
		return result;
	}

	std::vector<NpcRigJob> jobs;
	jobs.reserve(static_cast<size_t>(p_specs.size()));
	bool needs_radicle = false;
	for (int i = 0; i < p_specs.size(); i++) {
		jobs.push_back(parse_rig_job(p_specs[i], i, needs_radicle));
	}

	BatchCounters counters;
	const RadicleAbi *abi = nullptr;
	if (needs_radicle) {
		String abi_err;
		if (!acquire_radicle_abi(p_radicle_lib_path, abi, abi_err)) {
			counters.add_error(vformat("Radicle ABI unavailable: %s", abi_err));
			abi = nullptr;
		}
	}

	const unsigned int hw = std::max(1u, std::thread::hardware_concurrency());
	const size_t requested = (p_max_threads > 0) ? static_cast<size_t>(p_max_threads) : static_cast<size_t>(hw);
	const size_t worker_count = std::max<size_t>(1u, std::min<size_t>(requested, jobs.size()));

	if (worker_count <= 1u) {
		for (const NpcRigJob &job : jobs) {
			process_single_rig_job(job, abi, counters);
		}
	} else {
		std::atomic<size_t> next_index{ 0 };
		std::vector<std::thread> workers;
		workers.reserve(worker_count);
		for (size_t t = 0; t < worker_count; t++) {
			workers.emplace_back([&]() {
				while (true) {
					const size_t idx = next_index.fetch_add(1, std::memory_order_relaxed);
					if (idx >= jobs.size()) {
						break;
					}
					process_single_rig_job(jobs[idx], abi, counters);
				}
			});
		}
		for (std::thread &w : workers) {
			if (w.joinable()) {
				w.join();
			}
		}
	}

	const uint64_t end_ms = Time::get_singleton() ? Time::get_singleton()->get_ticks_msec() : start_ms;
	result["baked"] = counters.baked.load(std::memory_order_relaxed);
	result["skipped"] = counters.skipped.load(std::memory_order_relaxed);
	result["unbakeable"] = counters.unbakeable.load(std::memory_order_relaxed);
	result["shape_split_warnings"] = counters.shape_split_warnings.load(std::memory_order_relaxed);
	result["baked_keys"] = to_packed_string_array(counters.baked_keys);
	result["errors"] = to_packed_string_array(counters.errors);
	result["elapsed_ms"] = int64_t(end_ms - start_ms);
	result["threads_used"] = static_cast<int>(worker_count);
	return result;
}

} // namespace GardenBaker
