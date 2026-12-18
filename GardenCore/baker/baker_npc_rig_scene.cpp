/**************************************************************************/
/*  baker_npc_rig_scene.cpp                                               */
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

#include "baker_npc_rig_scene.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/string/string_builder.h"

#include <atomic>
#include <cmath>
#include <unordered_map>

namespace GardenBaker {

namespace {

std::atomic<uint64_t> g_atomic_write_seq{ 1 };

String escape_tscn_string(const String &p_text) {
	return p_text.c_escape();
}

String sanitize_node_name(const String &p_name, const String &p_fallback) {
	String cleaned = p_name.strip_edges();
	if (cleaned.is_empty()) {
		cleaned = p_fallback;
	}
	cleaned = cleaned.replace("/", "_").replace(":", "_").replace("@", "_").replace(".", "_").replace("\"", "_");
	return cleaned.is_empty() ? p_fallback : cleaned;
}

String format_float(float p_val) {
	if (!std::isfinite(p_val)) {
		return "0.0";
	}
	return String::num(p_val, 6);
}

String format_transform3d(const Transform3D &p_xf) {
	const Basis &b = p_xf.basis;
	const Vector3 &o = p_xf.origin;
	return vformat("Transform3D(%s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s)",
			format_float(b.rows[0][0]), format_float(b.rows[0][1]), format_float(b.rows[0][2]),
			format_float(b.rows[1][0]), format_float(b.rows[1][1]), format_float(b.rows[1][2]),
			format_float(b.rows[2][0]), format_float(b.rows[2][1]), format_float(b.rows[2][2]),
			format_float(o.x), format_float(o.y), format_float(o.z));
}

void append_packed_vec3(StringBuilder &r_sb, const PackedVector3Array &p_arr) {
	r_sb.append("PackedVector3Array(");
	for (int i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_sb.append(", ");
		}
		const Vector3 &v = p_arr[i];
		r_sb.append(format_float(v.x));
		r_sb.append(", ");
		r_sb.append(format_float(v.y));
		r_sb.append(", ");
		r_sb.append(format_float(v.z));
	}
	r_sb.append(")");
}

void append_packed_vec2(StringBuilder &r_sb, const PackedVector2Array &p_arr) {
	r_sb.append("PackedVector2Array(");
	for (int i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_sb.append(", ");
		}
		const Vector2 &v = p_arr[i];
		r_sb.append(format_float(v.x));
		r_sb.append(", ");
		r_sb.append(format_float(v.y));
	}
	r_sb.append(")");
}

void append_packed_color(StringBuilder &r_sb, const PackedColorArray &p_arr) {
	r_sb.append("PackedColorArray(");
	for (int i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_sb.append(", ");
		}
		const Color &c = p_arr[i];
		r_sb.append(format_float(c.r));
		r_sb.append(", ");
		r_sb.append(format_float(c.g));
		r_sb.append(", ");
		r_sb.append(format_float(c.b));
		r_sb.append(", ");
		r_sb.append(format_float(c.a));
	}
	r_sb.append(")");
}

void append_packed_float32(StringBuilder &r_sb, const PackedFloat32Array &p_arr) {
	r_sb.append("PackedFloat32Array(");
	for (int i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_sb.append(", ");
		}
		r_sb.append(format_float(p_arr[i]));
	}
	r_sb.append(")");
}

void append_packed_int32(StringBuilder &r_sb, const PackedInt32Array &p_arr) {
	r_sb.append("PackedInt32Array(");
	for (int i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_sb.append(", ");
		}
		r_sb.append(itos(p_arr[i]));
	}
	r_sb.append(")");
}

void emit_skin_subresource(StringBuilder &r_sb, const String &p_id, const NpcPartMeshData &p_part) {
	r_sb.append(vformat("[sub_resource type=\"Skin\" id=\"%s\"]\n", p_id));
	const size_t count = p_part.skin_bone_names.size();
	r_sb.append(vformat("bind_count = %d\n", static_cast<int>(count)));
	for (size_t i = 0; i < count; i++) {
		r_sb.append(vformat("bind/%d/name = &\"%s\"\n", static_cast<int>(i), escape_tscn_string(p_part.skin_bone_names[i])));
		const Transform3D xf = (i < p_part.skin_inverse_binds.size()) ? p_part.skin_inverse_binds[i] : Transform3D();
		r_sb.append(vformat("bind/%d/pose = %s\n", static_cast<int>(i), format_transform3d(xf)));
	}
	r_sb.append("\n");
}

void emit_mesh_subresource(StringBuilder &r_sb, const String &p_id, const NpcPartMeshData &p_part) {
	r_sb.append(vformat("[sub_resource type=\"ArrayMesh\" id=\"%s\"]\n", p_id));
	r_sb.append("resource_name = \"");
	r_sb.append(escape_tscn_string(p_part.name));
	r_sb.append("\"\n");

	// Emit standard ArrayMesh surface array payload.
	r_sb.append("_surfaces = [{\n");
	r_sb.append("\"name\": \"");
	r_sb.append(escape_tscn_string(p_part.name));
	r_sb.append("\",\n");
	r_sb.append("\"primitive\": 3,\n");
	r_sb.append(vformat("\"vertex_count\": %d,\n", p_part.positions.size()));
	r_sb.append(vformat("\"index_count\": %d,\n", p_part.indices.size()));
	r_sb.append("\"arrays\": [");
	append_packed_vec3(r_sb, p_part.positions);
	r_sb.append(", ");
	if (!p_part.normals.is_empty()) {
		append_packed_vec3(r_sb, p_part.normals);
	} else {
		r_sb.append("null");
	}
	r_sb.append(", ");
	if (!p_part.tangents.is_empty()) {
		append_packed_float32(r_sb, p_part.tangents);
	} else {
		r_sb.append("null");
	}
	r_sb.append(", ");
	if (!p_part.colors.is_empty()) {
		append_packed_color(r_sb, p_part.colors);
	} else {
		r_sb.append("null");
	}
	r_sb.append(", ");
	if (!p_part.uvs.is_empty()) {
		append_packed_vec2(r_sb, p_part.uvs);
	} else {
		r_sb.append("null");
	}
	r_sb.append(", null, null, null, null, null, ");
	if (!p_part.bone_indices.is_empty()) {
		append_packed_int32(r_sb, p_part.bone_indices);
	} else {
		r_sb.append("null");
	}
	r_sb.append(", ");
	if (!p_part.bone_weights.is_empty()) {
		append_packed_float32(r_sb, p_part.bone_weights);
	} else {
		r_sb.append("null");
	}
	r_sb.append(", ");
	append_packed_int32(r_sb, p_part.indices);
	r_sb.append("]\n}]\n\n");
}

} // namespace

bool emit_npc_rig_tscn(const NpcRigSceneData &p_rig, String &r_tscn, String &r_error) {
	if (p_rig.parts.empty()) {
		r_error = "NPC rig has no drawable parts";
		return false;
	}

	// Collect unique external material resources.
	std::vector<String> ext_materials;
	std::unordered_map<std::string, int> mat_to_ext_id;
	for (const NpcPartMeshData &part : p_rig.parts) {
		const String mat = !part.material_path.is_empty() ? part.material_path : part.bgsm_override;
		if (mat.is_empty()) {
			continue;
		}
		const std::string key = mat.utf8().get_data();
		if (mat_to_ext_id.find(key) == mat_to_ext_id.end()) {
			const int id = static_cast<int>(ext_materials.size()) + 1;
			ext_materials.push_back(mat);
			mat_to_ext_id[key] = id;
		}
	}

	StringBuilder sb;
	sb.append("[gd_scene format=3]\n\n");

	for (size_t i = 0; i < ext_materials.size(); i++) {
		sb.append(vformat("[ext_resource type=\"Material\" path=\"%s\" id=\"mat_%d\"]\n",
				escape_tscn_string(ext_materials[i]), static_cast<int>(i + 1)));
	}
	if (!ext_materials.empty()) {
		sb.append("\n");
	}

	// Emit sub_resources for each part's Skin (if skinned) and ArrayMesh.
	for (size_t i = 0; i < p_rig.parts.size(); i++) {
		const NpcPartMeshData &part = p_rig.parts[i];
		if (!part.skin_bone_names.empty()) {
			emit_skin_subresource(sb, vformat("skin_%d", static_cast<int>(i)), part);
		}
		emit_mesh_subresource(sb, vformat("mesh_%d", static_cast<int>(i)), part);
	}

	// Root Node3D.
	const String root_name = sanitize_node_name(p_rig.npc_key, "NpcRig");
	sb.append(vformat("[node name=\"%s\" type=\"Node3D\"]\n", escape_tscn_string(root_name)));
	if (std::isfinite(p_rig.scale) && std::fabs(p_rig.scale - 1.0f) > 1e-5f && p_rig.scale > 0.0f) {
		const String sc = format_float(p_rig.scale);
		sb.append(vformat("scale = Vector3(%s, %s, %s)\n", sc, sc, sc));
	}
	if (!p_rig.npc_key.is_empty()) {
		sb.append(vformat("metadata/npc_key = \"%s\"\n", escape_tscn_string(p_rig.npc_key)));
	}
	if (!p_rig.race.is_empty()) {
		sb.append(vformat("metadata/race = \"%s\"\n", escape_tscn_string(p_rig.race)));
	}
	sb.append(vformat("metadata/female = %s\n", p_rig.female ? "true" : "false"));
	if (!p_rig.skeleton_path.is_empty()) {
		sb.append(vformat("metadata/skeleton_path = \"%s\"\n", escape_tscn_string(p_rig.skeleton_path)));
	}
	sb.append("\n");

	// Skeleton3D child node.
	sb.append("[node name=\"Skeleton3D\" type=\"Skeleton3D\" parent=\".\"]\n");
	for (size_t b = 0; b < p_rig.bones.size(); b++) {
		const NpcBoneSpec &bone = p_rig.bones[b];
		sb.append(vformat("bones/%d/name = \"%s\"\n", static_cast<int>(b), escape_tscn_string(bone.name)));
		sb.append(vformat("bones/%d/parent = %d\n", static_cast<int>(b), bone.parent));
		sb.append(vformat("bones/%d/rest = %s\n", static_cast<int>(b), format_transform3d(bone.rest_transform)));
	}
	sb.append("\n");

	// MeshInstance3D child nodes under Skeleton3D.
	for (size_t i = 0; i < p_rig.parts.size(); i++) {
		const NpcPartMeshData &part = p_rig.parts[i];
		const String node_name = sanitize_node_name(part.name, vformat("Part_%d", static_cast<int>(i)));
		sb.append(vformat("[node name=\"%s\" type=\"MeshInstance3D\" parent=\"Skeleton3D\"]\n", escape_tscn_string(node_name)));
		sb.append(vformat("mesh = SubResource(\"mesh_%d\")\n", static_cast<int>(i)));
		if (!part.skin_bone_names.empty()) {
			sb.append(vformat("skin = SubResource(\"skin_%d\")\n", static_cast<int>(i)));
		}
		sb.append("skeleton = NodePath(\"..\")\n");
		const String mat = !part.material_path.is_empty() ? part.material_path : part.bgsm_override;
		if (!mat.is_empty()) {
			const auto it = mat_to_ext_id.find(mat.utf8().get_data());
			if (it != mat_to_ext_id.end()) {
				sb.append(vformat("surface_material_override/0 = ExtResource(\"mat_%d\")\n", it->second));
			}
		}
		if (part.is_head_part) {
			sb.append("metadata/is_head_part = true\n");
		}
		if (std::fabs(part.body_weight) > 1e-5f) {
			sb.append(vformat("metadata/body_weight = %s\n", format_float(part.body_weight)));
		}
		sb.append("\n");
	}

	r_tscn = sb.as_string();
	return true;
}

bool write_npc_rig_file_atomic(const String &p_output_path, const String &p_content, String &r_error) {
	if (p_output_path.is_empty()) {
		r_error = "output_path is empty";
		return false;
	}
	const String parent_dir = p_output_path.get_base_dir();
	if (!parent_dir.is_empty()) {
		const Error mk_err = DirAccess::make_dir_recursive_absolute(parent_dir);
		if (mk_err != OK && mk_err != ERR_ALREADY_EXISTS) {
			r_error = vformat("failed to create output directory '%s' (err=%d)", parent_dir, static_cast<int>(mk_err));
			return false;
		}
	}

	const uint64_t seq = g_atomic_write_seq.fetch_add(1, std::memory_order_relaxed);
	const String tmp_path = vformat("%s.tmp.%d", p_output_path, static_cast<int64_t>(seq));

	{
		Error open_err = OK;
		Ref<FileAccess> fa = FileAccess::open(tmp_path, FileAccess::WRITE, &open_err);
		if (fa.is_null() || open_err != OK) {
			r_error = vformat("failed to open temp file '%s' (err=%d)", tmp_path, static_cast<int>(open_err));
			return false;
		}
		const CharString utf8 = p_content.utf8();
		fa->store_buffer(reinterpret_cast<const uint8_t *>(utf8.get_data()), utf8.length());
		fa->flush();
		if (fa->get_error() != OK) {
			r_error = vformat("failed writing temp file '%s'", tmp_path);
			fa.unref();
			DirAccess::remove_absolute(tmp_path);
			return false;
		}
	}

	// Replace existing target if present (needed on Windows where rename fails if target exists).
	if (FileAccess::exists(p_output_path)) {
		DirAccess::remove_absolute(p_output_path);
	}
	const Error ren_err = DirAccess::rename_absolute(tmp_path, p_output_path);
	if (ren_err != OK) {
		DirAccess::remove_absolute(tmp_path);
		r_error = vformat("failed to rename '%s' to '%s' (err=%d)", tmp_path, p_output_path, static_cast<int>(ren_err));
		return false;
	}
	return true;
}

} // namespace GardenBaker
