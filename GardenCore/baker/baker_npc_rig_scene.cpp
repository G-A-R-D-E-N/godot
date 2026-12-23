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

#include "baker_mesh_packer.h"
#include "baker_scene_emitter.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/string/string_builder.h"
#include "core/templates/hash_set.h"
#include "core/variant/variant_parser.h"

#include <atomic>
#include <cmath>
#include <string>

#ifdef WINDOWS_ENABLED
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#endif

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

String format_vector3(const Vector3 &p_v) {
	return vformat("Vector3(%s, %s, %s)", format_float(p_v.x), format_float(p_v.y), format_float(p_v.z));
}

String format_quaternion(const Quaternion &p_q) {
	return vformat("Quaternion(%s, %s, %s, %s)", format_float(p_q.x), format_float(p_q.y), format_float(p_q.z), format_float(p_q.w));
}

String make_unique_node_name(const String &p_base, HashSet<String> &r_used) {
	if (!r_used.has(p_base)) {
		r_used.insert(p_base);
		return p_base;
	}
	int suffix = 2;
	while (true) {
		const String candidate = vformat("%s_%d", p_base, suffix);
		if (!r_used.has(candidate)) {
			r_used.insert(candidate);
			return candidate;
		}
		suffix++;
	}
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

void append_rsrc_value(StringBuilder &r_sb, const RsrcValue &p_val, const RsrcDocument &p_doc) {
	if (p_val.kind == RsrcValue::VARIANT) {
		String encoded;
		VariantWriter::write_to_string(p_val.variant, encoded, false);
		r_sb.append(encoded);
		return;
	}
	if (p_val.kind == RsrcValue::REF) {
		if (p_val.ref.kind == RsrcRef::EXTERNAL) {
			r_sb.append(vformat("ExtResource(\"mat_%d\")", p_val.ref.index + 1));
		} else if (p_val.ref.kind == RsrcRef::INTERNAL) {
			r_sb.append(vformat("SubResource(\"%s\")", p_doc.int_resources[static_cast<size_t>(p_val.ref.index)].local_id));
		} else {
			r_sb.append("null");
		}
		return;
	}
	if (p_val.kind == RsrcValue::ARRAY) {
		r_sb.append("[");
		for (size_t i = 0; i < p_val.array_items.size(); i++) {
			if (i > 0) {
				r_sb.append(", ");
			}
			append_rsrc_value(r_sb, p_val.array_items[i], p_doc);
		}
		r_sb.append("]");
		return;
	}
	r_sb.append("{\n");
	for (size_t i = 0; i < p_val.dict_items.size(); i++) {
		if (i > 0) {
			r_sb.append(",\n");
		}
		append_rsrc_value(r_sb, p_val.dict_items[i].first, p_doc);
		r_sb.append(": ");
		append_rsrc_value(r_sb, p_val.dict_items[i].second, p_doc);
	}
	r_sb.append("\n}");
}

RsrcRef part_material_ref(const NpcPartMeshData &p_part, const EmitIndexMap &p_map, RsrcDocument &r_doc) {
	const int32_t idx = p_part.shape.material_index;
	if (idx >= 0 && static_cast<size_t>(idx) < p_map.material_int_idx.size()) {
		return RsrcRef::internal(p_map.material_int_idx[static_cast<size_t>(idx)]);
	}
	const String mat = !p_part.material_path.is_empty() ? p_part.material_path : p_part.bgsm_override;
	return mat.is_empty() ? RsrcRef::empty() : RsrcRef::external(r_doc.add_ext_resource("Material", mat));
}

void emit_ext_resources(StringBuilder &r_sb, const RsrcDocument &p_doc) {
	for (size_t i = 0; i < p_doc.ext_resources.size(); i++) {
		const RsrcExtResource &ext = p_doc.ext_resources[i];
		r_sb.append(vformat("[ext_resource type=\"%s\" path=\"%s\" id=\"mat_%d\"]\n",
				escape_tscn_string(ext.type), escape_tscn_string(ext.path), static_cast<int>(i + 1)));
	}
	if (!p_doc.ext_resources.empty()) {
		r_sb.append("\n");
	}
}

void emit_material_subresources(StringBuilder &r_sb, const RsrcDocument &p_doc) {
	for (const RsrcIntResource &res : p_doc.int_resources) {
		r_sb.append(vformat("[sub_resource type=\"%s\" id=\"%s\"]\n", res.type, res.local_id));
		for (const auto &prop : res.properties) {
			r_sb.append(prop.first);
			r_sb.append(" = ");
			append_rsrc_value(r_sb, prop.second, p_doc);
			r_sb.append("\n");
		}
		r_sb.append("\n");
	}
}

void append_metadata(StringBuilder &r_sb, const std::vector<std::pair<String, Variant>> &p_metadata) {
	for (const auto &kv : p_metadata) {
		if (kv.first.is_empty()) {
			continue;
		}
		String encoded;
		VariantWriter::write_to_string(kv.second, encoded, false);
		r_sb.append(vformat("metadata/%s = %s\n", kv.first, encoded));
	}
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

bool emit_mesh_subresource(
		StringBuilder &r_sb,
		const String &p_id,
		const NpcPartMeshData &p_part,
		const RsrcRef &p_mat_ref,
		const RsrcDocument &p_doc,
		String &r_error) {
	MeshSurfaceSpec surf;
	surf.primitive = 3;
	surf.vertices = p_part.positions;
	surf.normals = p_part.normals;
	surf.tangents = p_part.tangents;
	surf.colors = p_part.colors;
	surf.uvs = p_part.uvs;
	surf.bones = p_part.bone_indices;
	surf.weights = p_part.bone_weights;
	surf.indices = p_part.indices;
	surf.name = p_part.name;

	RsrcValue surf_dict;
	if (!pack_array_mesh_surface(surf, p_mat_ref, surf_dict, r_error)) {
		return false;
	}

	r_sb.append(vformat("[sub_resource type=\"ArrayMesh\" id=\"%s\"]\n", p_id));
	r_sb.append("resource_name = \"");
	r_sb.append(escape_tscn_string(p_part.name));
	r_sb.append("\"\n_surfaces = [");
	append_rsrc_value(r_sb, surf_dict, p_doc);
	r_sb.append("]\n\n");
	return true;
}

void emit_root_node(StringBuilder &r_sb, const NpcRigSceneData &p_rig) {
	const String root_name = sanitize_node_name(p_rig.npc_key, "NpcRig");
	r_sb.append(vformat("[node name=\"%s\" type=\"Node3D\"]\n", escape_tscn_string(root_name)));
	if (std::isfinite(p_rig.scale) && std::fabs(p_rig.scale - 1.0f) > 1e-5f && p_rig.scale > 0.0f) {
		const String sc = format_float(p_rig.scale);
		r_sb.append(vformat("scale = Vector3(%s, %s, %s)\n", sc, sc, sc));
	}
	if (!p_rig.npc_key.is_empty()) {
		r_sb.append(vformat("metadata/npc_key = \"%s\"\n", escape_tscn_string(p_rig.npc_key)));
	}
	if (!p_rig.race.is_empty()) {
		r_sb.append(vformat("metadata/race = \"%s\"\n", escape_tscn_string(p_rig.race)));
	}
	r_sb.append(vformat("metadata/female = %s\n", p_rig.female ? "true" : "false"));
	if (!p_rig.skeleton_path.is_empty()) {
		r_sb.append(vformat("metadata/skeleton_path = \"%s\"\n", escape_tscn_string(p_rig.skeleton_path)));
	}
	append_metadata(r_sb, p_rig.node_metadata);
	r_sb.append("\n");
}

void emit_skeleton_node(StringBuilder &r_sb, const std::vector<NpcBoneSpec> &p_bones) {
	r_sb.append("[node name=\"Skeleton3D\" type=\"Skeleton3D\" parent=\".\"]\n");
	for (size_t b = 0; b < p_bones.size(); b++) {
		const NpcBoneSpec &bone = p_bones[b];
		const int idx = static_cast<int>(b);
		const Vector3 pos = bone.rest_transform.origin;
		const Quaternion rot = bone.rest_transform.basis.get_rotation_quaternion();
		const Vector3 scl = bone.rest_transform.basis.get_scale();
		r_sb.append(vformat("bones/%d/name = \"%s\"\n", idx, escape_tscn_string(bone.name)));
		r_sb.append(vformat("bones/%d/parent = %d\n", idx, bone.parent));
		r_sb.append(vformat("bones/%d/rest = %s\n", idx, format_transform3d(bone.rest_transform)));
		r_sb.append(vformat("bones/%d/position = %s\n", idx, format_vector3(pos)));
		r_sb.append(vformat("bones/%d/rotation = %s\n", idx, format_quaternion(rot)));
		r_sb.append(vformat("bones/%d/scale = %s\n", idx, format_vector3(scl)));
	}
	r_sb.append("\n");
}

void emit_part_mesh_instance(
		StringBuilder &r_sb,
		size_t p_index,
		const NpcPartMeshData &p_part,
		const RsrcRef &p_mat_ref,
		const RsrcDocument &p_doc,
		HashSet<String> &r_used_names) {
	const String base_name = sanitize_node_name(p_part.name, vformat("Part_%d", static_cast<int>(p_index)));
	const String node_name = make_unique_node_name(base_name, r_used_names);
	r_sb.append(vformat("[node name=\"%s\" type=\"MeshInstance3D\" parent=\"Skeleton3D\"]\n", escape_tscn_string(node_name)));
	r_sb.append(vformat("mesh = SubResource(\"mesh_%d\")\n", static_cast<int>(p_index)));
	if (!p_part.skin_bone_names.empty()) {
		r_sb.append(vformat("skin = SubResource(\"skin_%d\")\n", static_cast<int>(p_index)));
	}
	r_sb.append("skeleton = NodePath(\"..\")\n");
	if (p_mat_ref.kind != RsrcRef::EMPTY) {
		r_sb.append("surface_material_override/0 = ");
		append_rsrc_value(r_sb, RsrcValue::from_ref(p_mat_ref), p_doc);
		r_sb.append("\n");
	}
	if (p_part.shape.dismember_cap) {
		r_sb.append("visible = false\nmetadata/dismember_cap = true\n");
	}
	if (p_part.is_head_part) {
		r_sb.append("metadata/is_head_part = true\n");
	}
	if (std::fabs(p_part.body_weight) > 1e-5f) {
		r_sb.append(vformat("metadata/body_weight = %s\n", format_float(p_part.body_weight)));
	}
	append_metadata(r_sb, p_part.shape.node_metadata);
	r_sb.append("\n");
}

bool atomic_replace_file(
		const String &p_tmp_path,
		const String &p_output_path,
		bool p_overwrite,
		bool &r_skipped,
		String &r_error) {
	r_skipped = false;
#ifdef WINDOWS_ENABLED
	const Char16String tmp_u16 = p_tmp_path.utf16();
	const Char16String dst_u16 = p_output_path.utf16();
	const DWORD flags = MOVEFILE_WRITE_THROUGH | (p_overwrite ? MOVEFILE_REPLACE_EXISTING : 0);
	if (!MoveFileExW(
				reinterpret_cast<LPCWSTR>(tmp_u16.get_data()),
				reinterpret_cast<LPCWSTR>(dst_u16.get_data()),
				flags)) {
		const DWORD err = GetLastError();
		if (!p_overwrite && (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS)) {
			r_skipped = true;
			return true;
		}
		r_error = vformat("MoveFileExW failed '%s' -> '%s' (winerr=%d)", p_tmp_path, p_output_path, static_cast<int64_t>(err));
		return false;
	}
	return true;
#else
	const CharString tmp_u8 = p_tmp_path.utf8();
	const CharString dst_u8 = p_output_path.utf8();
	if (p_overwrite) {
		if (::rename(tmp_u8.get_data(), dst_u8.get_data()) != 0) {
			const int err = errno;
			r_error = vformat("rename failed '%s' -> '%s' (errno=%d)", p_tmp_path, p_output_path, err);
			return false;
		}
		return true;
	}
	if (::link(tmp_u8.get_data(), dst_u8.get_data()) != 0) {
		const int err = errno;
		if (err == EEXIST) {
			r_skipped = true;
			return true;
		}
		r_error = vformat("link failed '%s' -> '%s' (errno=%d)", p_tmp_path, p_output_path, err);
		return false;
	}
	::unlink(tmp_u8.get_data());
	return true;
#endif
}

} // namespace

bool emit_npc_rig_tscn(const NpcRigSceneData &p_rig, String &r_tscn, String &r_error) {
	if (p_rig.parts.empty()) {
		r_error = "NPC rig has no drawable parts";
		return false;
	}

	SceneSpec material_spec;
	material_spec.materials = p_rig.materials;
	RsrcDocument doc;
	EmitIndexMap map;
	if (!emit_material_resources(material_spec, doc, map, r_error)) {
		return false;
	}
	std::vector<RsrcRef> mat_refs;
	mat_refs.reserve(p_rig.parts.size());
	for (const NpcPartMeshData &part : p_rig.parts) {
		mat_refs.push_back(part_material_ref(part, map, doc));
	}

	StringBuilder sb;
	sb.append("[gd_scene format=3]\n\n");
	emit_ext_resources(sb, doc);
	emit_material_subresources(sb, doc);

	for (size_t i = 0; i < p_rig.parts.size(); i++) {
		const NpcPartMeshData &part = p_rig.parts[i];
		if (!part.skin_bone_names.empty()) {
			emit_skin_subresource(sb, vformat("skin_%d", static_cast<int>(i)), part);
		}
		if (!emit_mesh_subresource(sb, vformat("mesh_%d", static_cast<int>(i)), part, mat_refs[i], doc, r_error)) {
			return false;
		}
	}

	emit_root_node(sb, p_rig);
	emit_skeleton_node(sb, p_rig.bones);
	HashSet<String> used_part_names;
	for (size_t i = 0; i < p_rig.parts.size(); i++) {
		emit_part_mesh_instance(sb, i, p_rig.parts[i], mat_refs[i], doc, used_part_names);
	}

	r_tscn = sb.as_string();
	return true;
}

bool write_npc_rig_file_atomic(
		const String &p_output_path,
		const String &p_content,
		bool p_overwrite,
		bool &r_skipped,
		String &r_error) {
	r_skipped = false;
	if (p_output_path.is_empty()) {
		r_error = "output_path is empty";
		return false;
	}
	const String resolved_path = ProjectSettings::get_singleton()
			? ProjectSettings::get_singleton()->globalize_path(p_output_path)
			: p_output_path;
	const String parent_dir = resolved_path.get_base_dir();
	if (!parent_dir.is_empty()) {
		const Error mk_err = DirAccess::make_dir_recursive_absolute(parent_dir);
		if (mk_err != OK && mk_err != ERR_ALREADY_EXISTS) {
			r_error = vformat("failed to create output directory '%s' (err=%d)", parent_dir, static_cast<int>(mk_err));
			return false;
		}
	}

	const int64_t pid = OS::get_singleton() ? static_cast<int64_t>(OS::get_singleton()->get_process_id()) : 0;
	const uint64_t seq = g_atomic_write_seq.fetch_add(1, std::memory_order_relaxed);
	const String tmp_path = vformat("%s.tmp.%d.%d", resolved_path, pid, static_cast<int64_t>(seq));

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
			r_error = vformat("failed writing temp file '%s' (err=%d)", tmp_path, static_cast<int>(fa->get_error()));
			fa.unref();
			DirAccess::remove_absolute(tmp_path);
			return false;
		}
	}

	if (!atomic_replace_file(tmp_path, resolved_path, p_overwrite, r_skipped, r_error)) {
		DirAccess::remove_absolute(tmp_path);
		return false;
	}
	if (r_skipped) {
		DirAccess::remove_absolute(tmp_path);
	}
	return true;
}

} // namespace GardenBaker
