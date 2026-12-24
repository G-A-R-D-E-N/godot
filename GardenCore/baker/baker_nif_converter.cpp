/**************************************************************************/
/*  baker_nif_converter.cpp                                               */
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

#include "baker_nif_converter.h"

#include "baker_nif_collision.h"
#include "baker_nif_scene_build.h"
#include "baker_nif_skin.h"
#include "baker_nif_skycover.h"
#include "baker_nif_spec_parse.h"
#include "baker_vertex_occlusion.h"

#include "core/io/file_access.h"
#include "core/object/worker_thread_pool.h"
#include "core/templates/hash_set.h"

#include <cmath>
#include <vector>

namespace GardenBaker {

namespace {

using namespace nif_conv_detail;

const NifPartSpec *find_part_spec(const std::vector<NifPartSpec> &p_specs, int32_t p_idx) {
	if (p_idx >= 0 && static_cast<size_t>(p_idx) < p_specs.size() && p_specs[static_cast<size_t>(p_idx)].part_index == p_idx) {
		return &p_specs[static_cast<size_t>(p_idx)];
	}
	for (const NifPartSpec &s : p_specs) {
		if (s.part_index == p_idx) {
			return &s;
		}
	}
	return nullptr;
}

struct PartBounds {
	Vector3 bmin;
	Vector3 bmax;
	bool have_bbox = false;
	bool finite = true;
};

bool is_part_drawable(const radicle_mesh_part &p_raw, const NifPartSpec &p_spec) {
	return !p_spec.hidden && !is_editor_marker_name(p_raw.name) && p_raw.vertex_count != 0 && p_raw.index_count != 0 &&
			p_raw.positions != nullptr && p_raw.indices != nullptr;
}

const float *posed_or_raw(const PosedPartBuffers &p_posed, const std::vector<float> &p_buf, const float *p_raw) {
	return (p_posed.posed && !p_buf.empty()) ? p_buf.data() : p_raw;
}

void copy_part_positions(const float *p_pos, int64_t p_vc, PackedVector3Array &r_verts, PartBounds &r_bounds) {
	r_verts.resize(p_vc);
	Vector3 *vp = r_verts.ptrw();
	for (int64_t i = 0; i < p_vc; i++) {
		const float x = p_pos[i * 3 + 0], y = p_pos[i * 3 + 1], z = p_pos[i * 3 + 2];
		r_bounds.finite &= (std::isfinite(x) && std::isfinite(y) && std::isfinite(z));
		const Vector3 v(x, y, z);
		vp[i] = v;
		r_bounds.bmin = r_bounds.have_bbox ? r_bounds.bmin.min(v) : v;
		r_bounds.bmax = r_bounds.have_bbox ? r_bounds.bmax.max(v) : v;
		r_bounds.have_bbox = true;
	}
}

void fill_part_normals(const float *p_nrm, int64_t p_vc, PreparedPart &r_out) {
	if (p_nrm == nullptr) {
		compute_vertex_normals(r_out.verts, r_out.tris, r_out.normals);
		return;
	}
	r_out.normals.resize(p_vc);
	Vector3 *np = r_out.normals.ptrw();
	for (int64_t i = 0; i < p_vc; i++) {
		np[i] = Vector3(p_nrm[i * 3 + 0], p_nrm[i * 3 + 1], p_nrm[i * 3 + 2]).normalized();
	}
}

void fill_part_uvs_colors(const radicle_mesh_part &p_raw, int64_t p_vc, PreparedPart &r_out) {
	if (p_raw.uv0 != nullptr) {
		r_out.uvs.resize(p_vc);
		Vector2 *uvp = r_out.uvs.ptrw();
		for (int64_t i = 0; i < p_vc; i++) {
			uvp[i] = Vector2(p_raw.uv0[i * 2 + 0], p_raw.uv0[i * 2 + 1]);
		}
	}
	if (p_raw.colors != nullptr) {
		r_out.colors.resize(p_vc);
		Color *cp = r_out.colors.ptrw();
		for (int64_t i = 0; i < p_vc; i++) {
			cp[i] = Color(p_raw.colors[i * 4 + 0], p_raw.colors[i * 4 + 1], p_raw.colors[i * 4 + 2], p_raw.colors[i * 4 + 3]);
		}
	}
}

bool prepare_single_part(
		const radicle_mesh_part &p_raw,
		const PosedPartBuffers &p_posed,
		const NifPartSpec &p_spec,
		int32_t p_idx,
		PreparedPart &r_out,
		PartBounds &r_bounds) {
	if (!is_part_drawable(p_raw, p_spec)) {
		return false;
	}
	const float *pos = posed_or_raw(p_posed, p_posed.positions, p_raw.positions);
	const float *nrm = posed_or_raw(p_posed, p_posed.normals, p_raw.normals);
	const float *tng = posed_or_raw(p_posed, p_posed.tangents, p_raw.tangents);

	r_out.part_index = p_idx;
	r_out.spec = p_spec;
	r_out.name = !p_spec.surface_name.is_empty() ? p_spec.surface_name : String::utf8(p_raw.name != nullptr ? p_raw.name : "");
	flip_winding_nif_to_godot(p_raw.indices, p_raw.index_count, r_out.tris);

	const int64_t vc = static_cast<int64_t>(p_raw.vertex_count);
	copy_part_positions(pos, vc, r_out.verts, r_bounds);
	fill_part_normals(nrm, vc, r_out);
	if (p_posed.posed && p_posed.tangents.size() == static_cast<size_t>(vc) * 4u) {
		r_out.tangents.resize(vc * 4);
		std::copy(p_posed.tangents.begin(), p_posed.tangents.end(), r_out.tangents.ptrw());
	} else {
		build_plain_tangents(nrm, tng, r_out.normals, r_out.tangents);
	}
	fill_part_uvs_colors(p_raw, vc, r_out);
	return true;
}

int32_t run_vertex_occlusion_inline(std::vector<PreparedPart> &r_parts, const Vector3 &p_bmin, const Vector3 &p_bmax) {
	std::vector<size_t> recv_idx;
	Array shapes;
	for (size_t i = 0; i < r_parts.size(); i++) {
		if (r_parts[i].spec.is_effect) {
			continue;
		}
		recv_idx.push_back(i);
		Dictionary sd;
		sd["positions"] = r_parts[i].verts;
		sd["normals"] = r_parts[i].normals;
		sd["indices"] = r_parts[i].tris;
		sd["is_occluder"] = (r_parts[i].spec.alpha_mode != NIF_ALPHA_BLEND) && !r_parts[i].spec.decal;
		const uint8_t flags = (r_parts[i].spec.alpha_mode == NIF_ALPHA_TEST ? OCC_FLAG_ALPHA_TESTED : 0) |
				(r_parts[i].spec.two_sided ? OCC_FLAG_TWO_SIDED : 0);
		sd["flags"] = static_cast<int>(flags);
		shapes.push_back(sd);
	}
	if (recv_idx.empty()) {
		return 0;
	}
	Dictionary mesh_spec;
	mesh_spec["shapes"] = shapes;
	mesh_spec["bbox_min"] = p_bmin;
	mesh_spec["bbox_max"] = p_bmax;
	mesh_spec["output_rgba8"] = true;
	mesh_spec["parallel"] = false;
	Array batch_in;
	batch_in.push_back(mesh_spec);
	const Array batch_out = bake_vertex_occlusion_batch(batch_in);
	if (batch_out.size() != 1 || batch_out[0].get_type() != Variant::ARRAY) {
		return 0;
	}
	const Array res_arr = batch_out[0];
	int32_t total_verts = 0;
	for (size_t i = 0; i < recv_idx.size() && static_cast<int>(i) < res_arr.size(); i++) {
		PreparedPart &p = r_parts[recv_idx[i]];
		p.occlusion = res_arr[static_cast<int>(i)];
		total_verts += static_cast<int32_t>(p.verts.size());
	}
	return total_verts;
}

bool load_job_nif_bytes(const NifBatchJob &p_job, const uint8_t *&r_ptr, size_t &r_len, String &r_error) {
	if (p_job.nif_bytes.is_empty()) {
		r_error = vformat("nif_bytes missing for NIF job: %s", p_job.nif_path);
		return false;
	}
	r_ptr = p_job.nif_bytes.ptr();
	r_len = static_cast<size_t>(p_job.nif_bytes.size());
	return true;
}

bool extract_nif_parts_and_collision(
		const RadicleAbi &p_abi,
		const radicle_nif *p_nif,
		NifBatchJob &r_job,
		std::vector<PreparedPart> &r_kept,
		CollisionBuildOutput &r_col,
		PartBounds &r_bounds) {
	radicle_mesh_options mopts{ r_job.units_per_metre, 0 };
	radicle_mesh *raw_mesh = nullptr;
	const RadicleStatus mesh_st = p_abi.fn_nif_mesh_read(p_nif, &mopts, &raw_mesh);
	if (mesh_st != RADICLE_STATUS_OK || raw_mesh == nullptr) {
		r_job.error = vformat("radicle_nif_mesh_read failed: %s", p_abi.last_error_string(mesh_st));
		return false;
	}
	RadicleMeshGuard mesh_guard(&p_abi, raw_mesh);

	std::vector<PosedPartBuffers> posed(raw_mesh->part_count);
	SkinRestSummary skin_sum;
	if (r_job.apply_skin_rest_pose) {
		apply_skin_rest_pose_for_nif(p_abi, p_nif, raw_mesh, r_job.units_per_metre, posed, skin_sum);
	}
	r_job.stats.skinned_shapes = skin_sum.skinned_shapes;
	r_job.stats.skin_vertices_moved = skin_sum.vertices_moved;
	r_job.stats.skin_complete = skin_sum.complete;

	if (r_job.read_collision && !extract_nif_collision(p_abi, p_nif, r_job.pick_rule, r_job.layer_filter, r_col, r_job.error)) {
		return false;
	}
	r_job.stats.has_collision = r_col.any();
	r_job.stats.collision_source = r_col.source_name();
	r_job.stats.collision_skipped_shapes = r_col.skipped_shapes;
	r_job.stats.collision_undecodable_systems = r_col.undecodable_systems;

	r_kept.reserve(raw_mesh->part_count);
	for (size_t i = 0; i < raw_mesh->part_count; i++) {
		const NifPartSpec *ps = find_part_spec(r_job.parts, static_cast<int32_t>(i));
		NifPartSpec def_ps;
		def_ps.part_index = static_cast<int32_t>(i);
		PreparedPart pp;
		if (prepare_single_part(raw_mesh->parts[i], posed[i], ps != nullptr ? *ps : def_ps, static_cast<int32_t>(i), pp, r_bounds)) {
			if (!pp.spec.pieces.empty() && !validate_part_pieces(pp, r_job.error)) {
				r_job.fallback = true;
				return false;
			}
			r_job.stats.vertex_count += static_cast<int32_t>(pp.verts.size());
			r_kept.push_back(std::move(pp));
		}
	}
	r_job.stats.shape_count = static_cast<int32_t>(r_kept.size());
	return true;
}

#if GARDEN_NIF_HAS_SCENE_EMITTER
std::vector<uint8_t> detect_kept_sky_cover(const std::vector<PreparedPart> &p_kept) {
	std::vector<SkyCoverSurfaceInput> sc_in;
	sc_in.reserve(p_kept.size());
	for (const PreparedPart &p : p_kept) {
		sc_in.push_back({ &p.verts, &p.tris, &p.normals,
				p.spec.alpha_mode == NIF_ALPHA_OPAQUE && !p.spec.is_effect && !p.spec.decal,
				p.spec.alpha_mode == NIF_ALPHA_TEST, p.spec.two_sided, p.spec.is_glass_texture });
	}
	return find_sky_cover_flags(sc_in);
}

bool build_nif_job_scene(const RadicleAbi &p_abi, NifBatchJob &r_job, SceneSpec &r_scene) {
	const uint8_t *nif_ptr = nullptr;
	size_t nif_len = 0;
	if (!load_job_nif_bytes(r_job, nif_ptr, nif_len, r_job.error)) {
		return false;
	}

	radicle_nif *raw_nif = nullptr;
	const RadicleStatus nif_st = p_abi.fn_nif_read(nif_ptr, nif_len, &raw_nif);
	if (nif_st != RADICLE_STATUS_OK || raw_nif == nullptr) {
		r_job.error = vformat("radicle_nif_read failed: %s", p_abi.last_error_string(nif_st));
		return false;
	}
	RadicleNifGuard nif_guard(&p_abi, raw_nif);

	std::vector<PreparedPart> kept;
	CollisionBuildOutput col;
	PartBounds bounds;
	if (!extract_nif_parts_and_collision(p_abi, raw_nif, r_job, kept, col, bounds)) {
		return false;
	}

	r_job.unwrap_active = nif_unwrap_applies(r_job.unwrap_texel_size > 0.0f && nif_geometry_passes_supported(), bounds.finite, bounds.have_bbox,
			bounds.bmin, bounds.bmax, r_job.stats.vertex_count);
	if (r_job.bake_vertex_occlusion && bounds.finite && !kept.empty() && !r_job.unwrap_active) {
		r_job.stats.occlusion_vertices = run_vertex_occlusion_inline(kept, bounds.bmin, bounds.bmax);
	}
	std::vector<uint8_t> sky_flags;
	if (r_job.detect_sky_cover && !kept.empty()) {
		sky_flags = detect_kept_sky_cover(kept);
	}
	build_scene_spec_from_parts(r_job, kept, sky_flags, col, r_scene, r_job.stats);
	return true;
}

bool store_nif_scene_bytes(NifBatchJob &r_job, PackedByteArray &&p_bytes, GpakWriter *p_writer) {
	r_job.bytes_written = static_cast<uint64_t>(p_bytes.size());
	if (p_writer == nullptr) {
		r_job.out_bytes = std::move(p_bytes);
		return true;
	}
	const Error werr = p_writer->add_bytes(r_job.virtual_path, p_bytes, GpakWriter::COMPRESSION_ZSTD);
	if (werr != OK) {
		r_job.error = vformat("gpak add_bytes failed (%d)", static_cast<int>(werr));
		r_job.bytes_written = 0;
		return false;
	}
	return true;
}
#endif

void process_single_nif_job(const RadicleAbi &p_abi, NifBatchJob &r_job, GpakWriter *p_writer, const ClusterTreeOutput &p_cluster_trees) {
	if (r_job.fallback || !r_job.error.is_empty()) {
		return;
	}
#if !GARDEN_NIF_HAS_SCENE_EMITTER
	(void)p_abi;
	(void)p_writer;
	(void)p_cluster_trees;
	r_job.fallback = true;
	r_job.error = "baker_scene_emitter not linked in this build";
	return;
#else
	if (p_writer != nullptr && r_job.virtual_path.is_empty()) {
		r_job.error = "empty virtual_path with GpakWriter";
		return;
	}
	SceneSpec scene;
	if (!build_nif_job_scene(p_abi, r_job, scene)) {
		return;
	}
	PackedByteArray scn_bytes;
	if (!emit_scene_rsrc_bytes(scene, scn_bytes, r_job.error)) {
		return;
	}
	r_job.ok = store_nif_scene_bytes(r_job, std::move(scn_bytes), p_writer);
	r_job.wants_cluster_trees = p_cluster_trees.is_wanted();
	if (r_job.ok && r_job.wants_cluster_trees && !build_cluster_trees(scene, p_cluster_trees.names_root, r_job.cluster_trees, r_job.cluster_tree_error)) {
		r_job.cluster_trees.clear();
	}
#endif
}

struct NifPoolCtx {
	const RadicleAbi *abi = nullptr;
	NifBatchJob *jobs = nullptr;
	GpakWriter *writer = nullptr;
	const ClusterTreeOutput *cluster_trees = nullptr;
};

void nif_pool_cb(void *p_ud, uint32_t p_idx) {
	NifPoolCtx *ctx = static_cast<NifPoolCtx *>(p_ud);
	process_single_nif_job(*ctx->abi, ctx->jobs[p_idx], ctx->writer, *ctx->cluster_trees);
}

bool can_use_nif_worker_pool(int p_count) {
	WorkerThreadPool *wtp = p_count > 1 ? WorkerThreadPool::get_singleton() : nullptr;
	if (wtp == nullptr || wtp->get_thread_count() <= 1) {
		return false;
	}
	return wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

void store_cluster_trees(std::vector<NifBatchJob> &r_jobs, const String &p_path) {
	std::vector<ClusterTree> trees;
	for (NifBatchJob &job : r_jobs) {
		for (ClusterTree &tree : job.cluster_trees) {
			trees.push_back(std::move(tree));
		}
	}
	const Error error = write_cluster_tree_pack(p_path, trees);
	if (error == OK) {
		return;
	}
	for (NifBatchJob &job : r_jobs) {
		job.cluster_trees.clear();
		job.cluster_tree_error = vformat("cluster tree pack cannot be written (%d)", static_cast<int>(error));
	}
}

void reject_duplicate_nif_paths(std::vector<NifBatchJob> &r_jobs) {
	HashSet<String> seen;
	for (NifBatchJob &j : r_jobs) {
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

Array execute_nif_batch_to_gpak(
		const String &p_radicle_lib_path,
		const Array &p_specs,
		const Ref<GpakWriter> &p_writer,
		const ClusterTreeOutput &p_cluster_trees) {
	const int count = p_specs.size();
	Array out;
	if (count == 0) {
		return out;
	}

	const RadicleAbi *abi = nullptr;
	String abi_error;
	const bool abi_ok = acquire_radicle_abi(p_radicle_lib_path, abi, abi_error);

	std::vector<NifBatchJob> jobs(static_cast<size_t>(count));
	for (int i = 0; i < count; i++) {
		NifBatchJob &j = jobs[static_cast<size_t>(i)];
		if (p_specs[i].get_type() != Variant::DICTIONARY) {
			j.error = "NIF spec entry must be a Dictionary";
			continue;
		}
		const Dictionary d = p_specs[i];
		if (!abi_ok) {
			j.virtual_path = String(d.get("virtual_path", String()));
			j.fallback = true;
			j.error = abi_error;
			continue;
		}
		parse_nif_job(d, j);
	}

	GpakWriter *writer_ptr = p_writer.is_valid() ? p_writer.ptr() : nullptr;
	if (writer_ptr != nullptr) {
		reject_duplicate_nif_paths(jobs);
	}
	if (abi_ok) {
		if (can_use_nif_worker_pool(count)) {
			NifPoolCtx ctx{ abi, jobs.data(), writer_ptr, &p_cluster_trees };
			WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
			WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&nif_pool_cb, &ctx, count, -1, true, "GardenNifBake");
			wtp->wait_for_group_task_completion(gid);
		} else {
			for (int i = 0; i < count; i++) {
				process_single_nif_job(*abi, jobs[static_cast<size_t>(i)], writer_ptr, p_cluster_trees);
			}
		}
	}

	if (p_cluster_trees.is_wanted()) {
		store_cluster_trees(jobs, p_cluster_trees.pack_path);
	}

	out.resize(count);
	for (int i = 0; i < count; i++) {
		out[i] = make_result_dict(jobs[static_cast<size_t>(i)], writer_ptr == nullptr);
	}
	return out;
}

} // namespace GardenBaker
