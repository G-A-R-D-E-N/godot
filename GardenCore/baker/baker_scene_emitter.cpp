/**************************************************************************/
/*  baker_scene_emitter.cpp                                               */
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

#include "baker_scene_emitter.h"

#include "baker_mesh_packer.h"
#include "baker_rsrc_writer.h"
#include "baker_scene_nodes.h"
#include "baker_scene_spec.h"

#include "core/object/worker_thread_pool.h"
#include "core/templates/hash_set.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace GardenBaker {

namespace {

bool append_resolved_kv_list(
		const std::vector<std::pair<String, SpecValue>> &p_items,
		const String &p_prefix,
		RsrcDocument &r_doc,
		const EmitIndexMap &p_map,
		RsrcIntResource &r_res,
		String &r_error) {
	for (const auto &kv : p_items) {
		RsrcValue val;
		if (!resolve_spec_value(kv.second, r_doc, p_map, val, r_error)) {
			return false;
		}
		r_res.add_property(p_prefix.is_empty() ? kv.first : (p_prefix + kv.first), std::move(val));
	}
	return true;
}

struct EmitCtx {
	const SceneSpec &spec;
	RsrcDocument &doc;
	EmitIndexMap &map;
	std::vector<uint8_t> mat_visit;
	std::vector<uint8_t> mesh_visit;
	int depth = 0;
};

constexpr int MAX_EMIT_DEPTH = 256;

struct EmitDepthGuard {
	int &depth;
	explicit EmitDepthGuard(int &p_depth) :
			depth(p_depth) { depth++; }
	~EmitDepthGuard() { depth--; }
};

bool emit_material(EmitCtx &p_ctx, size_t p_mat_idx, String &r_error);
bool emit_mesh(EmitCtx &p_ctx, size_t p_mesh_idx, String &r_error);

bool emit_value_deps(EmitCtx &p_ctx, const SpecValue &p_val, String &r_error) {
	switch (p_val.kind) {
		case SpecValue::REF_MESH:
			if (p_val.ref_index >= 0 && static_cast<size_t>(p_val.ref_index) < p_ctx.spec.meshes.size()) {
				return emit_mesh(p_ctx, static_cast<size_t>(p_val.ref_index), r_error);
			}
			return true;
		case SpecValue::REF_MATERIAL:
			if (p_val.ref_index >= 0 && static_cast<size_t>(p_val.ref_index) < p_ctx.spec.materials.size()) {
				return emit_material(p_ctx, static_cast<size_t>(p_val.ref_index), r_error);
			}
			return true;
		case SpecValue::ARRAY:
			for (const SpecValue &item : p_val.array_items) {
				if (!emit_value_deps(p_ctx, item, r_error)) {
					return false;
				}
			}
			return true;
		case SpecValue::DICT:
			for (const auto &kv : p_val.dict_items) {
				if (!emit_value_deps(p_ctx, kv.first, r_error) || !emit_value_deps(p_ctx, kv.second, r_error)) {
					return false;
				}
			}
			return true;
		default:
			return true;
	}
}

bool emit_kv_deps(EmitCtx &p_ctx, const std::vector<std::pair<String, SpecValue>> &p_items, String &r_error) {
	for (const auto &kv : p_items) {
		if (!emit_value_deps(p_ctx, kv.second, r_error)) {
			return false;
		}
	}
	return true;
}

bool emit_material(EmitCtx &p_ctx, size_t p_mat_idx, String &r_error) {
	if (p_ctx.mat_visit[p_mat_idx] == 2) {
		return true;
	}
	if (p_ctx.mat_visit[p_mat_idx] == 1) {
		r_error = "cyclic material reference";
		return false;
	}
	p_ctx.mat_visit[p_mat_idx] = 1;
	const EmitDepthGuard guard(p_ctx.depth);
	if (p_ctx.depth > MAX_EMIT_DEPTH) {
		r_error = "resource reference chain too deep";
		return false;
	}

	const MaterialSpec &ms = p_ctx.spec.materials[p_mat_idx];
	if (ms.next_pass >= 0) {
		if (static_cast<size_t>(ms.next_pass) >= p_ctx.spec.materials.size()) {
			r_error = vformat("material next_pass out of range (%d)", ms.next_pass);
			return false;
		}
		if (!emit_material(p_ctx, static_cast<size_t>(ms.next_pass), r_error)) {
			return false;
		}
	}
	if (!emit_kv_deps(p_ctx, ms.properties, r_error) || !emit_kv_deps(p_ctx, ms.params, r_error) || !emit_kv_deps(p_ctx, ms.meta, r_error)) {
		return false;
	}

	RsrcDocument &r_doc = p_ctx.doc;
	EmitIndexMap &r_map = p_ctx.map;
	const int32_t int_idx = r_doc.add_int_resource(vformat("%s_%d", ms.type, static_cast<int>(p_mat_idx)), ms.type);
	r_map.material_int_idx[p_mat_idx] = int_idx;
	RsrcIntResource &res = r_doc.int_resources[static_cast<size_t>(int_idx)];

	if (ms.render_priority != 0) {
		res.add_property("render_priority", RsrcValue::from_variant(ms.render_priority));
	}
	if (ms.next_pass >= 0) {
		res.add_property("next_pass", RsrcValue::from_ref(RsrcRef::internal(r_map.material_int_idx[static_cast<size_t>(ms.next_pass)])));
	}
	const bool is_shader_mat = (ms.type == "ShaderMaterial");
	if (is_shader_mat && !ms.shader_path.is_empty()) {
		// Shader MUST be written before any shader_parameter/* properties so ShaderMaterial::_set accepts them.
		const int32_t shader_ext = r_doc.add_ext_resource(ms.shader_type, ms.shader_path, ms.shader_uid);
		res.add_property("shader", RsrcValue::from_ref(RsrcRef::external(shader_ext)));
	}
	const String param_prefix = is_shader_mat ? String("shader_parameter/") : String();
	if (!append_resolved_kv_list(ms.properties, String(), r_doc, r_map, res, r_error) ||
			!append_resolved_kv_list(ms.params, param_prefix, r_doc, r_map, res, r_error)) {
		return false;
	}
	for (const SpecExtRef &tref : ms.textures) {
		const int32_t tex_ext = r_doc.add_ext_resource(tref.type, tref.path, tref.uid);
		res.add_property(param_prefix.is_empty() ? tref.param_name : (param_prefix + tref.param_name), RsrcValue::from_ref(RsrcRef::external(tex_ext)));
	}
	if (!append_resolved_kv_list(ms.meta, String("metadata/"), r_doc, r_map, res, r_error)) {
		return false;
	}
	p_ctx.mat_visit[p_mat_idx] = 2;
	return true;
}

bool emit_mesh(EmitCtx &p_ctx, size_t p_mesh_idx, String &r_error) {
	if (p_ctx.mesh_visit[p_mesh_idx] == 2) {
		return true;
	}
	if (p_ctx.mesh_visit[p_mesh_idx] == 1) {
		r_error = "cyclic mesh reference";
		return false;
	}
	p_ctx.mesh_visit[p_mesh_idx] = 1;
	const EmitDepthGuard guard(p_ctx.depth);
	if (p_ctx.depth > MAX_EMIT_DEPTH) {
		r_error = "resource reference chain too deep";
		return false;
	}

	const MeshSpec &ms = p_ctx.spec.meshes[p_mesh_idx];
	for (const MeshSurfaceSpec &surf : ms.surfaces) {
		if (surf.material_index < 0) {
			continue;
		}
		if (static_cast<size_t>(surf.material_index) >= p_ctx.map.material_int_idx.size()) {
			r_error = vformat("surface material index out of range (%d)", surf.material_index);
			return false;
		}
		if (!emit_material(p_ctx, static_cast<size_t>(surf.material_index), r_error)) {
			return false;
		}
	}
	if (!emit_kv_deps(p_ctx, ms.meta, r_error)) {
		return false;
	}

	RsrcDocument &r_doc = p_ctx.doc;
	EmitIndexMap &r_map = p_ctx.map;
	const int32_t int_idx = r_doc.add_int_resource(vformat("ArrayMesh_%d", static_cast<int>(p_mesh_idx)), "ArrayMesh");
	r_map.mesh_int_idx[p_mesh_idx] = int_idx;
	RsrcIntResource &res = r_doc.int_resources[static_cast<size_t>(int_idx)];

	RsrcValue surfaces_arr = RsrcValue::make_array();
	surfaces_arr.array_items.reserve(ms.surfaces.size());
	for (const MeshSurfaceSpec &surf : ms.surfaces) {
		RsrcRef mat_ref = RsrcRef::empty();
		if (surf.material_index >= 0) {
			mat_ref = RsrcRef::internal(r_map.material_int_idx[static_cast<size_t>(surf.material_index)]);
		}
		RsrcValue surf_dict;
		if (!pack_array_mesh_surface(surf, mat_ref, surf_dict, r_error)) {
			return false;
		}
		surfaces_arr.push_array(std::move(surf_dict));
	}
	res.add_property("_surfaces", std::move(surfaces_arr));
	if (ms.has_custom_aabb) {
		res.add_property("custom_aabb", RsrcValue::from_variant(ms.custom_aabb));
	}
	if (ms.has_lightmap_size_hint) {
		res.add_property("lightmap_size_hint", RsrcValue::from_variant(ms.lightmap_size_hint));
	}
	if (!append_resolved_kv_list(ms.meta, String("metadata/"), r_doc, r_map, res, r_error)) {
		return false;
	}
	p_ctx.mesh_visit[p_mesh_idx] = 2;
	return true;
}

void emit_shapes(const SceneSpec &p_spec, RsrcDocument &r_doc, EmitIndexMap &r_map) {
	for (size_t s = 0; s < p_spec.shapes.size(); s++) {
		const ShapeSpec &sh = p_spec.shapes[s];
		const int32_t int_idx = r_doc.add_int_resource(vformat("%s_%d", sh.type, static_cast<int>(s)), sh.type);
		r_map.shape_int_idx[s] = int_idx;
		RsrcIntResource &res = r_doc.int_resources[static_cast<size_t>(int_idx)];

		if (sh.type == "BoxShape3D") {
			res.add_property("size", RsrcValue::from_variant(sh.box_size));
		} else if (sh.type == "SphereShape3D") {
			res.add_property("radius", RsrcValue::from_variant(sh.radius));
		} else if (sh.type == "CapsuleShape3D") {
			res.add_property("radius", RsrcValue::from_variant(sh.radius));
			res.add_property("height", RsrcValue::from_variant(std::max(sh.height, sh.radius * 2.0f)));
		} else if (sh.type == "ConvexPolygonShape3D") {
			res.add_property("points", RsrcValue::from_variant(sh.points));
		} else if (sh.type == "ConcavePolygonShape3D") {
			res.add_property("data", RsrcValue::from_variant(sh.points));
			if (sh.backface_collision) {
				res.add_property("backface_collision", RsrcValue::from_variant(true));
			}
		}
	}
}

void emit_single_scene_job(SceneEmitJob &r_job, GpakWriter *p_writer) {
	if (r_job.fallback || !r_job.error.is_empty()) {
		return;
	}
	if (p_writer != nullptr && r_job.virtual_path.is_empty()) {
		r_job.error = "empty virtual_path with GpakWriter";
		return;
	}

	PackedByteArray bytes;
	if (!emit_scene_rsrc_bytes(r_job, bytes, r_job.error)) {
		return;
	}
	r_job.bytes_written = static_cast<uint64_t>(bytes.size());

	if (p_writer != nullptr) {
		// GpakWriter::add_bytes runs SHA-256, Zstd compression, and CRC32 lock-free outside its mutex.
		const Error err = p_writer->add_bytes(r_job.virtual_path, bytes, GpakWriter::COMPRESSION_ZSTD);
		if (err != OK) {
			r_job.error = vformat("gpak add_bytes failed (%d)", static_cast<int>(err));
			r_job.bytes_written = 0;
			return;
		}
	} else {
		r_job.out_bytes = std::move(bytes);
	}
	r_job.ok = true;
}

struct EmitPoolContext {
	SceneEmitJob *jobs = nullptr;
	GpakWriter *writer = nullptr;
};

void emit_pool_cb(void *p_ud, uint32_t p_idx) {
	EmitPoolContext *ctx = static_cast<EmitPoolContext *>(p_ud);
	emit_single_scene_job(ctx->jobs[p_idx], ctx->writer);
}

bool can_use_worker_pool(int p_count) {
	if (p_count <= 1) {
		return false;
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (wtp == nullptr || wtp->get_thread_count() <= 1) {
		return false;
	}
	return wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

void reject_duplicate_scene_paths(std::vector<SceneEmitJob> &r_jobs) {
	HashSet<String> seen;
	for (SceneEmitJob &j : r_jobs) {
		if (j.virtual_path.is_empty()) {
			continue;
		}
		const CharString utf8 = j.virtual_path.utf8();
		if (!gpak_validate_virtual_path_utf8(reinterpret_cast<const uint8_t *>(utf8.get_data()), static_cast<size_t>(utf8.length()))) {
			j.ok = false;
			j.fallback = false;
			j.error = vformat("invalid virtual_path: %s", j.virtual_path);
			continue;
		}
		if (seen.has(j.virtual_path)) {
			j.ok = false;
			j.fallback = false;
			j.error = vformat("duplicate virtual_path: %s", j.virtual_path);
		} else {
			seen.insert(j.virtual_path);
		}
	}
}

} // namespace

bool emit_material_resources(const SceneSpec &p_spec, RsrcDocument &r_doc, EmitIndexMap &r_map, String &r_error) {
	r_map.material_int_idx.assign(p_spec.materials.size(), -1);
	EmitCtx ctx{ p_spec, r_doc, r_map, std::vector<uint8_t>(p_spec.materials.size(), 0), std::vector<uint8_t>(p_spec.meshes.size(), 0), 0 };
	for (size_t i = 0; i < p_spec.materials.size(); i++) {
		if (!emit_material(ctx, i, r_error)) {
			return false;
		}
	}
	return true;
}

bool emit_scene_rsrc_bytes(const SceneSpec &p_spec, std::vector<uint8_t> &r_out, String &r_error) {
	if (p_spec.nodes.empty()) {
		r_error = "scene spec has no nodes";
		return false;
	}
	RsrcDocument doc;
	doc.main_type = "PackedScene";
	doc.uid = p_spec.uid;
	doc.compress_resource = p_spec.compress_resource;

	EmitIndexMap map;
	map.material_int_idx.assign(p_spec.materials.size(), -1);
	map.mesh_int_idx.assign(p_spec.meshes.size(), -1);
	map.shape_int_idx.assign(p_spec.shapes.size(), -1);

	emit_shapes(p_spec, doc, map);
	EmitCtx ctx{ p_spec, doc, map, std::vector<uint8_t>(p_spec.materials.size(), 0), std::vector<uint8_t>(p_spec.meshes.size(), 0), 0 };
	for (size_t i = 0; i < p_spec.materials.size(); i++) {
		if (!emit_material(ctx, i, r_error)) {
			return false;
		}
	}
	for (size_t i = 0; i < p_spec.meshes.size(); i++) {
		if (!emit_mesh(ctx, i, r_error)) {
			return false;
		}
	}
	if (!emit_packed_scene_resource(p_spec, doc, map, r_error)) {
		return false;
	}
	return serialize_rsrc_document(doc, r_out, r_error);
}

bool emit_scene_rsrc_bytes(const SceneSpec &p_spec, PackedByteArray &r_out, String &r_error) {
	std::vector<uint8_t> raw;
	if (!emit_scene_rsrc_bytes(p_spec, raw, r_error)) {
		return false;
	}
	if (r_out.resize(static_cast<int64_t>(raw.size())) != OK) {
		r_error = "out of memory allocating scene byte buffer";
		return false;
	}
	if (!raw.empty()) {
		std::memcpy(r_out.ptrw(), raw.data(), raw.size());
	}
	return true;
}

Array execute_mesh_scenes_batch(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	const int count = p_specs.size();
	Array out;
	if (count == 0) {
		return out;
	}

	std::vector<SceneEmitJob> jobs(static_cast<size_t>(count));
	for (int i = 0; i < count; i++) {
		if (p_specs[i].get_type() != Variant::DICTIONARY) {
			jobs[static_cast<size_t>(i)].error = "scene spec entry must be a Dictionary";
			continue;
		}
		parse_scene_spec(Dictionary(p_specs[i]), jobs[static_cast<size_t>(i)]);
	}

	GpakWriter *writer_ptr = p_writer.is_valid() ? p_writer.ptr() : nullptr;
	if (writer_ptr != nullptr) {
		reject_duplicate_scene_paths(jobs);
	}
	if (can_use_worker_pool(count)) {
		EmitPoolContext ctx{ jobs.data(), writer_ptr };
		WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&emit_pool_cb, &ctx, count, -1, true, "GardenSceneEmit");
		wtp->wait_for_group_task_completion(gid);
	} else {
		for (int i = 0; i < count; i++) {
			emit_single_scene_job(jobs[static_cast<size_t>(i)], writer_ptr);
		}
	}

	out.resize(count);
	for (int i = 0; i < count; i++) {
		const SceneEmitJob &job = jobs[static_cast<size_t>(i)];
		Dictionary d;
		d["ok"] = job.ok;
		d["fallback"] = job.fallback;
		d["error"] = job.error;
		d["bytes_written"] = static_cast<int64_t>(job.bytes_written);
		d["virtual_path"] = job.virtual_path;
		if (writer_ptr == nullptr) {
			d["scn_bytes"] = job.out_bytes;
		}
		out[i] = d;
	}
	return out;
}

} // namespace GardenBaker
