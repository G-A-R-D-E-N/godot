/**************************************************************************/
/*  baker_hair_scalp_cap.cpp                                              */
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

#include "baker_hair_scalp_cap.h"
#include "baker_hair_scalp_cap_internal.h"

#include "GardenCore/baker/garden_texture_baker.h"

#include "core/object/worker_thread_pool.h"
#include "core/variant/variant.h"

namespace GardenBaker {

using namespace scalp_cap_detail;

namespace {

int compute_task_count(int p_item_count, int p_max_threads) {
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const bool nested = wtp && (wtp->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID || wtp->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID);
	if (!wtp || nested || p_max_threads == 1 || p_item_count <= 1 || wtp->get_thread_count() <= 1) {
		return 1;
	}
	const int cap = std::max(1, std::min(p_item_count, wtp->get_thread_count()));
	return p_max_threads > 0 ? std::clamp(p_max_threads, 1, cap) : cap;
}

template <typename Job>
void run_group(void (*p_func)(void *, uint32_t), Job *p_job, int p_count, int p_max_threads) {
	if (p_count <= 0) {
		return;
	}
	const int tasks = compute_task_count(p_count, p_max_threads);
	if (tasks <= 1) {
		for (int i = 0; i < p_count; i++) {
			p_func(p_job, uint32_t(i));
		}
		return;
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const WorkerThreadPool::GroupID gid = wtp->add_native_group_task(p_func, p_job, p_count, tasks, true, "GardenBakerHairScalpCap");
	wtp->wait_for_group_task_completion(gid);
}

Dictionary make_result_base(bool p_ok, const String &p_error, const ScalpCapStats &p_stats) {
	Dictionary out;
	out["ok"] = p_ok;
	out["error"] = p_error;
	out["positions"] = PackedFloat32Array();
	out["normals"] = PackedFloat32Array();
	out["uvs"] = PackedFloat32Array();
	out["density"] = PackedFloat32Array();
	out["skin_triangle"] = PackedInt32Array();
	out["skin_bary"] = PackedFloat32Array();
	out["vertex_count"] = int64_t(0);
	out["points_projected"] = p_stats.points_projected;
	out["beyond_reach"] = p_stats.beyond_reach;
	out["off_scalp"] = p_stats.off_scalp;
	out["roots_off_skin"] = p_stats.roots_off_skin;
	out["unbound_count"] = p_stats.unbound_count;
	return out;
}

Dictionary fail_result(const String &p_error) {
	return make_result_base(false, p_error, ScalpCapStats{});
}

bool read_finite_double(const Dictionary &p_spec, const char *p_key, double p_default, double &r_out) {
	r_out = p_spec.has(p_key) ? double(p_spec[p_key]) : p_default;
	return std::isfinite(r_out);
}

bool read_int32(const Dictionary &p_spec, const char *p_key, int32_t p_default, int32_t &r_out) {
	const int64_t val = p_spec.has(p_key) ? int64_t(p_spec[p_key]) : int64_t(p_default);
	if (val < int64_t(std::numeric_limits<int32_t>::min()) || val > int64_t(std::numeric_limits<int32_t>::max())) {
		return false;
	}
	r_out = int32_t(val);
	return true;
}

bool validate_numeric_ranges(const ScalpCapConfig &p_cfg, String &r_error) {
	if (p_cfg.max_strands < 0 || p_cfg.max_threads < 0) {
		r_error = "max_strands and max_threads must be >= 0";
		return false;
	}
	if (!(p_cfg.reach > 0.0) || !(p_cfg.root_reach > 0.0)) {
		r_error = "reach and root_reach must be > 0";
		return false;
	}
	if (!(p_cfg.radius > 0.0) || !(p_cfg.step > 0.0)) {
		r_error = "radius and step must be > 0";
		return false;
	}
	return true;
}

bool validate_config_ranges(const ScalpCapConfig &p_cfg, String &r_error) {
	if (!validate_numeric_ranges(p_cfg, r_error)) {
		return false;
	}
	if (!(p_cfg.bind_cell > 0.0)) {
		r_error = "bind_cell must be > 0";
		return false;
	}
	if (p_cfg.has_bind_reach && !(p_cfg.bind_reach >= 0.0)) {
		r_error = "bind_reach must be >= 0";
		return false;
	}
	return true;
}

bool parse_core_config(const Dictionary &p_spec, ScalpCapConfig &r_cfg) {
	return read_int32(p_spec, "max_strands", 12000, r_cfg.max_strands) &&
			read_int32(p_spec, "max_threads", 0, r_cfg.max_threads) &&
			read_finite_double(p_spec, "reach", 0.01, r_cfg.reach) &&
			read_finite_double(p_spec, "root_reach", 0.03, r_cfg.root_reach) &&
			read_finite_double(p_spec, "up", 0.5, r_cfg.up) &&
			read_finite_double(p_spec, "lift", 0.0006, r_cfg.lift);
}

bool parse_extra_config(const Dictionary &p_spec, ScalpCapConfig &r_cfg) {
	return read_finite_double(p_spec, "radius", 0.004, r_cfg.radius) &&
			read_finite_double(p_spec, "step", 0.002, r_cfg.step) &&
			read_finite_double(p_spec, "fade_mm", 0.0, r_cfg.fade_mm) &&
			read_finite_double(p_spec, "hold_mm", 0.0, r_cfg.hold_mm) &&
			read_finite_double(p_spec, "bind_cell", k_default_bind_cell, r_cfg.bind_cell) &&
			read_finite_double(p_spec, "bind_reach", 0.0, r_cfg.bind_reach);
}

bool parse_config(const Dictionary &p_spec, ScalpCapConfig &r_cfg, String &r_error) {
	r_cfg.has_bind_reach = p_spec.has("bind_reach");
	if (!parse_core_config(p_spec, r_cfg) || !parse_extra_config(p_spec, r_cfg)) {
		r_error = "invalid or non-finite numeric parameter";
		return false;
	}
	return validate_config_ranges(r_cfg, r_error);
}

bool parse_vec3_array(const PackedFloat32Array &p_raw, std::vector<Vec3d> &r_out, String &r_error) {
	if (p_raw.size() % 3 != 0) {
		r_error = "float array length must be a multiple of 3";
		return false;
	}
	const int64_t count = int64_t(p_raw.size()) / 3;
	r_out.resize(size_t(count));
	const float *ptr = p_raw.ptr();
	for (int64_t i = 0; i < count; i++) {
		const Vec3d v{ double(ptr[i * 3]), double(ptr[i * 3 + 1]), double(ptr[i * 3 + 2]) };
		if (!is_finite_v(v)) {
			r_error = "non-finite coordinate in input array";
			return false;
		}
		r_out[size_t(i)] = v;
	}
	return true;
}

bool append_skin_tri(const std::vector<Vec3d> &p_verts, int32_t p_i0, int32_t p_i1, int32_t p_i2, int32_t p_orig, std::vector<SkinTri> &r_tris) {
	const int64_t n = int64_t(p_verts.size());
	if (p_i0 < 0 || p_i1 < 0 || p_i2 < 0 || p_i0 >= n || p_i1 >= n || p_i2 >= n) {
		return false;
	}
	const Vec3d &a = p_verts[size_t(p_i0)];
	const Vec3d &b = p_verts[size_t(p_i1)];
	const Vec3d &c = p_verts[size_t(p_i2)];
	if (length_sq(cross(b - a, c - a)) > k_tri_area_eps_sq) {
		r_tris.push_back({ a, b, c, p_orig });
	}
	return true;
}

bool parse_skin_indexed(const std::vector<Vec3d> &p_verts, const PackedInt32Array &p_idx, std::vector<SkinTri> &r_tris, String &r_error) {
	if (p_idx.size() % 3 != 0 || p_idx.is_empty()) {
		r_error = "skin_indices must be non-empty and a multiple of 3";
		return false;
	}
	const int64_t tri_count = int64_t(p_idx.size()) / 3;
	const int32_t *ip = p_idx.ptr();
	r_tris.reserve(size_t(tri_count));
	for (int64_t t = 0; t < tri_count; t++) {
		if (!append_skin_tri(p_verts, ip[t * 3], ip[t * 3 + 1], ip[t * 3 + 2], int32_t(t), r_tris)) {
			r_error = "skin_indices contains out-of-range vertex index";
			return false;
		}
	}
	return true;
}

bool parse_skin(const Dictionary &p_spec, std::vector<SkinTri> &r_tris, String &r_error) {
	const PackedFloat32Array pos = p_spec.get("skin_positions", PackedFloat32Array());
	if (pos.size() < 9) {
		r_error = "skin_positions must contain at least one triangle";
		return false;
	}
	std::vector<Vec3d> verts;
	if (!parse_vec3_array(pos, verts, r_error)) {
		return false;
	}
	if (p_spec.has("skin_indices")) {
		const PackedInt32Array idx = p_spec.get("skin_indices", PackedInt32Array());
		return parse_skin_indexed(verts, idx, r_tris, r_error);
	}
	const int64_t tri_count = int64_t(verts.size()) / 3;
	r_tris.reserve(size_t(tri_count));
	for (int64_t t = 0; t < tri_count; t++) {
		const int32_t b = int32_t(t * 3);
		append_skin_tri(verts, b, b + 1, b + 2, int32_t(t), r_tris);
	}
	return true;
}

bool parse_strand_rest(const Dictionary &p_spec, const PackedFloat32Array &p_rest, ScalpCapInput &r_in, String &r_error) {
	int32_t pt_count = 0;
	if (!read_int32(p_spec, "strand_point_count", 0, pt_count) || pt_count < 1) {
		r_error = "strand_point_count must be >= 1 when strand_rest is provided";
		return false;
	}
	if (!parse_vec3_array(p_rest, r_in.strand_points, r_error)) {
		return false;
	}
	if (int64_t(r_in.strand_points.size()) % int64_t(pt_count) != 0) {
		r_error = "strand_rest vertex count must be divisible by strand_point_count";
		return false;
	}
	r_in.strand_point_count = pt_count;
	r_in.strand_count = int32_t(int64_t(r_in.strand_points.size()) / int64_t(pt_count));
	return true;
}

bool parse_strands(const Dictionary &p_spec, ScalpCapInput &r_in, String &r_error) {
	const PackedFloat32Array rest = p_spec.get("strand_rest", PackedFloat32Array());
	if (!rest.is_empty()) {
		if (!parse_strand_rest(p_spec, rest, r_in, r_error)) {
			return false;
		}
	} else {
		const PackedFloat32Array roots = p_spec.get("strand_roots", PackedFloat32Array());
		if (!roots.is_empty() && !parse_vec3_array(roots, r_in.strand_points, r_error)) {
			return false;
		}
		r_in.strand_point_count = 1;
		r_in.strand_count = int32_t(r_in.strand_points.size());
	}
	if (r_in.strand_count == 0 || r_in.cfg.max_strands == 0) {
		r_in.take_strands = 0;
	} else {
		const double keep = std::min(1.0, double(r_in.cfg.max_strands) / double(r_in.strand_count));
		r_in.take_strands = int32_t(std::min(double(r_in.strand_count), std::ceil(double(r_in.strand_count) * keep)));
	}
	r_in.proj_per_strand = (r_in.strand_point_count - 1) / 2 + 1;
	return true;
}

struct RootProjResult {
	uint8_t hit = 0;
	Vec3d point;
};

struct RootProjJob {
	const SkinGrid *skin = nullptr;
	const ScalpCapInput *input = nullptr;
	std::vector<RootProjResult> *results = nullptr;
};

void root_proj_worker(void *p_userdata, uint32_t p_idx) {
	auto *job = static_cast<RootProjJob *>(p_userdata);
	const size_t base = size_t(p_idx) * size_t(job->input->strand_point_count);
	const NearestHit hit = job->skin->nearest(job->input->strand_points[base], job->input->cfg.reach);
	(*job->results)[p_idx] = { uint8_t(hit.found ? 1 : 0), hit.point };
}

void build_root_grid(const SkinGrid &p_skin, const ScalpCapInput &p_in, RootCellMap &r_roots, int64_t &r_roots_off) {
	std::vector<RootProjResult> results(size_t(p_in.take_strands));
	RootProjJob job{ &p_skin, &p_in, &results };
	run_group(&root_proj_worker, &job, p_in.take_strands, p_in.cfg.max_threads);
	const double cell = p_in.cfg.root_reach / 3.0;
	for (int32_t s = 0; s < p_in.take_strands; s++) {
		const RootProjResult &res = results[size_t(s)];
		if (!res.hit) {
			r_roots_off++;
			continue;
		}
		CellKey k;
		if (to_cell_key(res.point, cell, k)) {
			RootAcc &acc = r_roots[k];
			acc.sum = acc.sum + res.point;
			acc.count++;
		}
	}
}

struct PointProjResult {
	uint8_t status = 0; // 0=beyond_reach, 1=off_scalp, 2=projected
	Vec3d point;
};

struct PointProjJob {
	const SkinGrid *skin = nullptr;
	const ScalpCapInput *input = nullptr;
	const RootCellMap *roots = nullptr;
	double root_cell = 0.01;
	double root_r_sq = 0.0009;
	std::vector<PointProjResult> *results = nullptr;
};

void point_proj_worker(void *p_userdata, uint32_t p_idx) {
	auto *job = static_cast<PointProjJob *>(p_userdata);
	const int32_t stride = job->input->strand_point_count;
	const int32_t pps = job->input->proj_per_strand;
	for (int32_t j = 0; j < pps; j++) {
		const Vec3d &p = job->input->strand_points[size_t(p_idx) * size_t(stride) + size_t(j)];
		const NearestHit hit = job->skin->nearest(p, job->input->cfg.reach);
		PointProjResult &slot = (*job->results)[size_t(p_idx) * size_t(pps) + size_t(j)];
		if (!hit.found) {
			slot = { 0, {} };
			continue;
		}
		const bool on_scalp = neighbour_root_weight(*job->roots, hit.point, job->root_cell, job->root_r_sq) > 0.0;
		slot = { uint8_t(on_scalp ? 2 : 1), hit.point };
	}
}

void project_points(const SkinGrid &p_skin, const ScalpCapInput &p_in, const RootCellMap &p_roots, std::vector<Vec3d> &r_pts, ScalpCapStats &r_stats) {
	const size_t total = size_t(p_in.take_strands) * size_t(p_in.proj_per_strand);
	std::vector<PointProjResult> results(total);
	const double root_cell = p_in.cfg.root_reach / 3.0;
	PointProjJob job{ &p_skin, &p_in, &p_roots, root_cell, p_in.cfg.root_reach * p_in.cfg.root_reach, &results };
	run_group(&point_proj_worker, &job, p_in.take_strands, p_in.cfg.max_threads);
	r_pts.reserve(total);
	for (const PointProjResult &res : results) {
		if (res.status == 0) {
			r_stats.beyond_reach++;
		} else if (res.status == 1) {
			r_stats.off_scalp++;
		} else {
			r_pts.push_back(res.point);
		}
	}
	r_stats.points_projected = int64_t(r_pts.size());
}

struct CapTriJob {
	const ScalpCapInput *input = nullptr;
	const PointGrid *grid = nullptr;
	Vec3d centre;
	std::vector<std::vector<CapVertex>> *chunks = nullptr;
};

void cap_tri_worker(void *p_userdata, uint32_t p_idx) {
	auto *job = static_cast<CapTriJob *>(p_userdata);
	const SkinTri &tri = job->input->tris[p_idx];
	if (!job->grid->near_triangle(tri)) {
		return;
	}
	const ScalpCapConfig &cfg = job->input->cfg;
	const Vec3d n = tri_oriented_normal(tri, job->centre);
	const double keep = cfg.up < -1.0 ? 1.0 : smoothstep01((n.y - cfg.up + 0.15) / 0.3);
	if (keep <= 0.0) {
		return;
	}
	const double edge = std::max(length(tri.b - tri.a), std::max(length(tri.c - tri.b), length(tri.a - tri.c)));
	const int div = std::clamp(int(std::ceil(edge / cfg.step)), 1, k_max_subdiv);
	const SubdivParams s{ &tri, div, n, keep, cfg.lift, job->grid };
	emit_subdivided_tri(s, (*job->chunks)[p_idx]);
}

void build_cap_vertices(const ScalpCapInput &p_in, const std::vector<Vec3d> &p_pts, std::vector<CapVertex> &r_verts) {
	Vec3d centre;
	for (const Vec3d &p : p_pts) {
		centre = centre + p;
	}
	centre = centre / double(p_pts.size());
	PointGrid grid;
	grid.build(p_pts, p_in.cfg.radius);
	std::vector<std::vector<CapVertex>> chunks(p_in.tris.size());
	CapTriJob job{ &p_in, &grid, centre, &chunks };
	run_group(&cap_tri_worker, &job, int(p_in.tris.size()), p_in.cfg.max_threads);
	size_t total = 0;
	for (const auto &c : chunks) {
		total += c.size();
	}
	r_verts.reserve(total);
	for (const auto &c : chunks) {
		r_verts.insert(r_verts.end(), c.begin(), c.end());
	}
}

struct BindFadeJob {
	const ScalpCapInput *input = nullptr;
	const SkinGrid *skin = nullptr;
	const PointGrid *fade_grid = nullptr;
	double bind_reach = 0.0;
	double fade_m = 0.0;
	double hold_m = 0.0;
	ScalpCapOutput *out = nullptr;
	std::vector<uint8_t> *unbound = nullptr;
};

float eval_fade_weight(const BindFadeJob &p_job, const Vec3d &p_pos) {
	if (!p_job.fade_grid || !(p_job.fade_m > 0.0)) {
		return 1.0f;
	}
	const double best_sq = p_job.fade_grid->nearest_dist_sq(p_pos, p_job.hold_m * p_job.hold_m);
	const double t = std::isfinite(best_sq) ? (std::sqrt(best_sq) - p_job.hold_m) / p_job.fade_m : 1.0;
	return float(1.0 - smoothstep01(t));
}

void bind_fade_worker(void *p_userdata, uint32_t p_idx) {
	auto *job = static_cast<BindFadeJob *>(p_userdata);
	const CapVertex &v = job->out->verts[p_idx];
	job->out->uv_y[p_idx] = float(v.keep) * eval_fade_weight(*job, v.pos);
	const NearestHit hit = job->skin->nearest(v.pos, job->bind_reach);
	if (!hit.found) {
		job->out->skin_tri[p_idx] = -1;
		(*job->unbound)[p_idx] = 1;
		return;
	}
	job->out->skin_tri[p_idx] = hit.orig_tri;
	job->out->skin_bary[size_t(p_idx) * 3] = float(hit.u);
	job->out->skin_bary[size_t(p_idx) * 3 + 1] = float(hit.v);
	job->out->skin_bary[size_t(p_idx) * 3 + 2] = float(hit.w);
}

void populate_fade_and_binding(const ScalpCapInput &p_in, const SkinGrid &p_skin, ScalpCapOutput &r_out) {
	const size_t vc = r_out.verts.size();
	r_out.uv_y.assign(vc, 0.0f);
	r_out.skin_tri.assign(vc, -1);
	r_out.skin_bary.assign(vc * 3, 0.0f);
	std::vector<Vec3d> root_pts;
	PointGrid fade_grid;
	const bool do_fade = p_in.cfg.fade_mm > 0.0 && p_in.take_strands > 0;
	const double fade_m = p_in.cfg.fade_mm * 0.001;
	const double hold_m = std::max(0.0, p_in.cfg.hold_mm) * 0.001;
	if (do_fade) {
		root_pts.reserve(size_t(p_in.take_strands));
		for (int32_t s = 0; s < p_in.take_strands; s++) {
			root_pts.push_back(p_in.strand_points[size_t(s) * size_t(p_in.strand_point_count)]);
		}
		fade_grid.build(root_pts, hold_m + fade_m);
	}
	std::vector<uint8_t> unbound(vc, 0);
	const double bind_reach = p_in.cfg.has_bind_reach ? p_in.cfg.bind_reach : std::max(p_in.cfg.reach, std::fabs(p_in.cfg.lift) + 0.002);
	BindFadeJob job{ &p_in, &p_skin, do_fade ? &fade_grid : nullptr, bind_reach, fade_m, hold_m, &r_out, &unbound };
	run_group(&bind_fade_worker, &job, int(vc), p_in.cfg.max_threads);
	for (uint8_t u : unbound) {
		r_out.stats.unbound_count += int64_t(u);
	}
}

void write_vec3(float *p_dst, int64_t p_i, const Vec3d &p_v) {
	p_dst[p_i * 3] = float(p_v.x);
	p_dst[p_i * 3 + 1] = float(p_v.y);
	p_dst[p_i * 3 + 2] = float(p_v.z);
}

bool resize_output_arrays(int64_t p_vc, PackedFloat32Array &r_pos, PackedFloat32Array &r_norm, PackedFloat32Array &r_uv, PackedFloat32Array &r_dens, PackedInt32Array &r_tri) {
	if (p_vc < 0 || p_vc > int64_t(std::numeric_limits<int32_t>::max()) / 3) {
		return false;
	}
	return r_pos.resize(p_vc * 3) == OK &&
			r_norm.resize(p_vc * 3) == OK &&
			r_uv.resize(p_vc * 2) == OK &&
			r_dens.resize(p_vc) == OK &&
			r_tri.resize(p_vc) == OK;
}

Dictionary pack_output(const ScalpCapOutput &p_out) {
	const int64_t vc = int64_t(p_out.verts.size());
	PackedFloat32Array pos, norm, uv, dens, bary;
	PackedInt32Array tri;
	if (!resize_output_arrays(vc, pos, norm, uv, dens, tri) || bary.resize(vc * 3) != OK) {
		return fail_result("failed to allocate output arrays");
	}
	float *pp = pos.ptrw(), *np = norm.ptrw(), *up = uv.ptrw(), *dp = dens.ptrw(), *bp = bary.ptrw();
	int32_t *tp = tri.ptrw();
	for (int64_t i = 0; i < vc; i++) {
		const CapVertex &v = p_out.verts[size_t(i)];
		write_vec3(pp, i, v.pos);
		write_vec3(np, i, v.normal);
		up[i * 2] = 0.0f;
		up[i * 2 + 1] = p_out.uv_y[size_t(i)];
		dp[i] = float(v.density);
		tp[i] = p_out.skin_tri[size_t(i)];
		bp[i * 3] = p_out.skin_bary[size_t(i) * 3];
		bp[i * 3 + 1] = p_out.skin_bary[size_t(i) * 3 + 1];
		bp[i * 3 + 2] = p_out.skin_bary[size_t(i) * 3 + 2];
	}
	Dictionary out = make_result_base(true, String(), p_out.stats);
	out["positions"] = pos;
	out["normals"] = norm;
	out["uvs"] = uv;
	out["density"] = dens;
	out["skin_triangle"] = tri;
	out["skin_bary"] = bary;
	out["vertex_count"] = vc;
	return out;
}

} // namespace

Dictionary build_scalp_cap_v1(const Dictionary &p_spec) {
	ScalpCapInput input;
	String error;
	if (!parse_config(p_spec, input.cfg, error) || !parse_skin(p_spec, input.tris, error) || !parse_strands(p_spec, input, error)) {
		return fail_result(error);
	}
	ScalpCapOutput output;
	if (input.tris.empty() || input.take_strands == 0) {
		return make_result_base(true, String(), output.stats);
	}
	SkinGrid skin;
	skin.build(input.tris, input.cfg.bind_cell);
	RootCellMap roots;
	build_root_grid(skin, input, roots, output.stats.roots_off_skin);
	std::vector<Vec3d> projected;
	project_points(skin, input, roots, projected, output.stats);
	if (int64_t(projected.size()) < k_min_projected_points) {
		return make_result_base(true, String(), output.stats);
	}
	build_cap_vertices(input, projected, output.verts);
	if (output.verts.empty()) {
		return make_result_base(true, String(), output.stats);
	}
	populate_fade_and_binding(input, skin, output);
	return pack_output(output);
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::build_scalp_cap_v1(const Dictionary &p_spec) {
	return GardenBaker::build_scalp_cap_v1(p_spec);
}
