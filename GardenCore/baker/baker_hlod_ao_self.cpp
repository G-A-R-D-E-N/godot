/**************************************************************************/
/*  baker_hlod_ao_self.cpp                                                */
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

#include "baker_hlod_ao_self.h"

#include "baker_hlod_ao_self_internal.h"
#include "garden_texture_baker.h"

#include "core/object/worker_thread_pool.h"

#include <algorithm>

namespace GardenBaker {
namespace hlod_ao_self_detail {
namespace {

struct SelfSpec {
	PackedFloat32Array positions;
	PackedFloat32Array normals;
	PackedInt32Array indices;
	PackedByteArray vertex_alpha;
	PackedByteArray tri_alpha;
	PackedInt32Array twins;
	GardenScenery::AoParams ao;
	int64_t vertex_count = 0;
	int64_t tri_count = 0;
	int max_threads = 0;
};

struct SelfTaskCtx {
	const GardenScenery::OcclusionScene *scene = nullptr;
	const GardenScenery::AoParams *params = nullptr;
	const double *positions = nullptr;
	const double *normals = nullptr;
	const uint8_t *alphas = nullptr;
	const std::vector<int32_t> *roots = nullptr;
	std::vector<GardenScenery::OcclusionOutcome> *samples = nullptr;
};

bool can_dispatch_parallel(WorkerThreadPool *p_pool, int64_t p_chunks, int p_max_threads) {
	if (p_chunks <= 1 || p_max_threads == 1 || p_pool == nullptr || p_pool->get_thread_count() <= 1) {
		return false;
	}
	return p_pool->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			p_pool->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

GardenScenery::AoParams default_ao_params() {
	GardenScenery::AoParams p;
	p.radius = k_default_radius;
	p.bias = k_default_bias;
	p.enclosed_distance = k_default_enclosed_dist;
	p.rays = k_default_rays;
	p.ignore_own = 0;
	p.golden = k_golden;
	p.pi = k_pi;
	p.ground_lift = k_ground_lift;
	p.alpha_opacity = k_alpha_opacity;
	p.alpha_skip = k_alpha_skip;
	p.back_face_tolerance = k_back_face_tol;
	p.escape_tolerance = k_escape_tol;
	p.enclosed_fraction = k_enclosed_frac;
	p.coplanar_slack = k_coplanar_slack;
	p.max_alpha_layers = k_max_alpha_layers;
	p.terrain_steps = k_terrain_steps;
	return p;
}

const char *parse_self_params(const Dictionary &p_spec, SelfSpec &r_s) {
	r_s.ao = default_ao_params();
	int64_t rays = r_s.ao.rays;
	if (!parse_int_opt(p_spec, "rays", rays) ||
			!parse_double_opt(p_spec, "radius", r_s.ao.radius) ||
			!parse_double_opt(p_spec, "bias", r_s.ao.bias) ||
			!parse_double_opt(p_spec, "enclosed_distance", r_s.ao.enclosed_distance)) {
		return "invalid AO scalar parameter";
	}
	if (rays < 1 || rays > GardenScenery::AO_MAX_RAYS || r_s.ao.radius <= 0.0 || r_s.ao.bias < 0.0 || r_s.ao.enclosed_distance < 0.0) {
		return "AO scalar parameter out of range";
	}
	r_s.ao.rays = static_cast<int32_t>(rays);
	return nullptr;
}

const char *parse_self_arrays(const Dictionary &p_spec, SelfSpec &r_s) {
	r_s.positions = p_spec.get("positions", PackedFloat32Array());
	r_s.normals = p_spec.get("normals", PackedFloat32Array());
	r_s.indices = p_spec.get("indices", PackedInt32Array());
	r_s.vertex_alpha = p_spec.get("vertex_alpha", PackedByteArray());
	r_s.tri_alpha = p_spec.get("tri_alpha", PackedByteArray());
	r_s.twins = p_spec.get("twins", PackedInt32Array());
	if (r_s.positions.size() % 3 != 0 || r_s.indices.size() % 3 != 0) {
		return "positions and indices sizes must be multiples of 3";
	}
	r_s.vertex_count = r_s.positions.size() / 3;
	r_s.tri_count = r_s.indices.size() / 3;
	if (!r_s.normals.is_empty() && r_s.normals.size() != r_s.positions.size()) {
		return "normals size must match positions size";
	}
	if (!r_s.vertex_alpha.is_empty() && r_s.vertex_alpha.size() != r_s.vertex_count) {
		return "vertex_alpha size must match vertex count";
	}
	if (!r_s.tri_alpha.is_empty() && r_s.tri_alpha.size() != r_s.tri_count) {
		return "tri_alpha size must match triangle count";
	}
	return nullptr;
}

const char *validate_self_indices_and_twins(const SelfSpec &p_s) {
	if (!all_finite(p_s.positions.ptr(), p_s.positions.size()) || !all_finite(p_s.normals.ptr(), p_s.normals.size())) {
		return "positions or normals contain non-finite float";
	}
	for (int64_t i = 0; i < p_s.indices.size(); i++) {
		const int32_t v = p_s.indices[i];
		if (v < 0 || v >= p_s.vertex_count) {
			return "triangle index out of range";
		}
	}
	if (p_s.twins.is_empty()) {
		return nullptr;
	}
	if (p_s.twins.size() != p_s.vertex_count) {
		return "twins size must match vertex count";
	}
	for (int64_t k = 0; k < p_s.vertex_count; k++) {
		const int32_t t = p_s.twins[k];
		if (t < 0 || t >= p_s.vertex_count || p_s.twins[t] != t) {
			return "twins entry must reference a valid root vertex";
		}
	}
	return nullptr;
}

bool build_self_triangles(const SelfSpec &p_s, std::vector<double> &r_tris) {
	int64_t len = 0;
	if (!safe_mul(p_s.tri_count, 9, len)) {
		return false;
	}
	r_tris.resize(static_cast<std::size_t>(len));
	const float *pos = p_s.positions.ptr();
	const int32_t *idx = p_s.indices.ptr();
	for (int64_t t = 0; t < p_s.tri_count; t++) {
		double *dst = r_tris.data() + static_cast<std::size_t>(t) * 9;
		for (int c = 0; c < 3; c++) {
			const int32_t v = idx[t * 3 + c];
			dst[c * 3] = pos[static_cast<std::size_t>(v) * 3];
			dst[c * 3 + 1] = pos[static_cast<std::size_t>(v) * 3 + 1];
			dst[c * 3 + 2] = pos[static_cast<std::size_t>(v) * 3 + 2];
		}
	}
	return true;
}

void prepare_self_vertices(const SelfSpec &p_s, std::vector<double> &r_pos, std::vector<double> &r_nrm, std::vector<uint8_t> &r_alp, std::vector<int32_t> &r_roots) {
	const std::size_t vc = static_cast<std::size_t>(p_s.vertex_count);
	r_pos.resize(vc * 3);
	r_nrm.resize(vc * 3);
	r_alp.resize(vc, 0);
	r_roots.reserve(vc);
	const float *pos = p_s.positions.ptr();
	const float *nrm = p_s.normals.is_empty() ? nullptr : p_s.normals.ptr();
	for (int64_t k = 0; k < p_s.vertex_count; k++) {
		r_pos[k * 3] = pos[k * 3];
		r_pos[k * 3 + 1] = pos[k * 3 + 1];
		r_pos[k * 3 + 2] = pos[k * 3 + 2];
		r_nrm[k * 3] = nrm != nullptr ? nrm[k * 3] : 0.0;
		r_nrm[k * 3 + 1] = nrm != nullptr ? nrm[k * 3 + 1] : 1.0;
		r_nrm[k * 3 + 2] = nrm != nullptr ? nrm[k * 3 + 2] : 0.0;
		r_alp[k] = p_s.vertex_alpha.is_empty() ? 0 : (p_s.vertex_alpha[k] != 0 ? 1 : 0);
		if (p_s.twins.is_empty() || p_s.twins[k] == k) {
			r_roots.push_back(static_cast<int32_t>(k));
		}
	}
}

void self_chunk_worker(void *p_userdata, uint32_t p_chunk) {
	SelfTaskCtx *ctx = static_cast<SelfTaskCtx *>(p_userdata);
	const int64_t first = static_cast<int64_t>(p_chunk) * k_self_chunk;
	const int64_t last = std::min(static_cast<int64_t>(ctx->roots->size()), first + k_self_chunk);
	const GardenScenery::Occlusion occ(*ctx->scene, *ctx->params);
	for (int64_t i = first; i < last; i++) {
		const int32_t v = (*ctx->roots)[static_cast<std::size_t>(i)];
		GardenScenery::OcclusionPoint q;
		q.p = { ctx->positions[v * 3], ctx->positions[v * 3 + 1], ctx->positions[v * 3 + 2] };
		q.n = { ctx->normals[v * 3], ctx->normals[v * 3 + 1], ctx->normals[v * 3 + 2] };
		q.receiver = 0;
		q.receiver_alpha = ctx->alphas[v] != 0;
		q.skyward = false;
		(*ctx->samples)[static_cast<std::size_t>(v)] = occ.sample(q);
	}
}

void resolve_self_outputs(const SelfSpec &p_s, const std::vector<GardenScenery::OcclusionOutcome> &p_samples, float *r_vals, uint8_t *r_valid) {
	for (int64_t k = 0; k < p_s.vertex_count; k++) {
		const int32_t src = (!p_s.twins.is_empty() && p_s.twins[k] != k) ? p_s.twins[k] : static_cast<int32_t>(k);
		const GardenScenery::OcclusionOutcome &s = p_samples[static_cast<std::size_t>(src)];
		r_vals[k] = static_cast<float>(s.value);
		r_valid[k] = s.valid ? 1 : 0;
	}
}

bool execute_self_trace(const SelfSpec &p_s, PackedFloat32Array &r_values, int64_t &r_traced, int64_t &r_neutral) {
	std::vector<double> tris;
	OwnedBvh bvh;
	if (!build_self_triangles(p_s, tris) || !build_bvh(tris.data(), p_s.tri_count, bvh)) {
		return false;
	}
	std::vector<int32_t> objects(static_cast<std::size_t>(p_s.tri_count), 0);
	GardenScenery::OcclusionScene scene;
	scene.occluders = bvh.view();
	scene.alpha = p_s.tri_alpha.is_empty() ? nullptr : p_s.tri_alpha.ptr();
	scene.objects = objects.data();
	scene.object_count = 1;
	std::vector<double> pos_d;
	std::vector<double> nrm_d;
	std::vector<uint8_t> alp_v;
	std::vector<int32_t> roots;
	prepare_self_vertices(p_s, pos_d, nrm_d, alp_v, roots);
	std::vector<GardenScenery::OcclusionOutcome> samples(static_cast<std::size_t>(p_s.vertex_count));
	SelfTaskCtx ctx{ &scene, &p_s.ao, pos_d.data(), nrm_d.data(), alp_v.data(), &roots, &samples };
	const int64_t chunks = (static_cast<int64_t>(roots.size()) + k_self_chunk - 1) / k_self_chunk;
	dispatch_chunks(chunks, p_s.max_threads, &self_chunk_worker, &ctx);
	std::vector<uint8_t> valid(static_cast<std::size_t>(p_s.vertex_count), 0);
	resolve_self_outputs(p_s, samples, r_values.ptrw(), valid.data());
	r_traced = static_cast<int64_t>(roots.size());
	r_neutral = fill_invalid_idw(pos_d.data(), r_values.ptrw(), valid.data(), p_s.vertex_count);
	return true;
}

Dictionary run_self_mode(const Dictionary &p_spec, int p_max_threads) {
	SelfSpec s;
	s.max_threads = p_max_threads;
	if (const char *err = parse_self_params(p_spec, s)) {
		return make_error(err);
	}
	if (const char *err = parse_self_arrays(p_spec, s)) {
		return make_error(err);
	}
	if (const char *err = validate_self_indices_and_twins(s)) {
		return make_error(err);
	}
	PackedFloat32Array values;
	if (values.resize(s.vertex_count) != OK) {
		return make_error("failed to allocate self-occlusion output");
	}
	int64_t traced = 0;
	int64_t neutral = 0;
	if (s.tri_count == 0 || s.vertex_count == 0) {
		std::fill_n(values.ptrw(), s.vertex_count, static_cast<float>(k_neutral_value));
	} else if (!execute_self_trace(s, values, traced, neutral)) {
		return make_error("failed to build self-occlusion BVH");
	}
	Dictionary out;
	out["ok"] = true;
	out["values"] = values;
	out["traced"] = traced;
	out["neutral"] = neutral;
	return out;
}

} // namespace

void dispatch_chunks(int64_t p_chunks, int p_max_threads, void (*p_fn)(void *, uint32_t), void *p_ctx) {
	if (p_chunks <= 0) {
		return;
	}
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (p_chunks > std::numeric_limits<int>::max() || !can_dispatch_parallel(pool, p_chunks, p_max_threads)) {
		for (int64_t c = 0; c < p_chunks; c++) {
			p_fn(p_ctx, static_cast<uint32_t>(c));
		}
		return;
	}
	const int cap = std::max(1, std::min(static_cast<int>(p_chunks), pool->get_thread_count()));
	const int tasks = p_max_threads > 0 ? std::clamp(p_max_threads, 1, cap) : cap;
	const WorkerThreadPool::GroupID gid = pool->add_native_group_task(p_fn, p_ctx, static_cast<int>(p_chunks), tasks, true, "GardenBakerHlodAoSelf");
	pool->wait_for_group_task_completion(gid);
}

} // namespace hlod_ao_self_detail

Dictionary bake_hlod_ao_self_v1(const Dictionary &p_spec) {
	int64_t max_threads = 0;
	if (!hlod_ao_self_detail::parse_int_opt(p_spec, "max_threads", max_threads) || max_threads < 0 || max_threads > std::numeric_limits<int>::max()) {
		return hlod_ao_self_detail::make_error("max_threads must be in [0, INT32_MAX]");
	}
	String mode = "self";
	if (p_spec.has("mode")) {
		const Variant mv = p_spec["mode"];
		if (mv.get_type() != Variant::STRING) {
			return hlod_ao_self_detail::make_error("mode must be a string");
		}
		mode = static_cast<String>(mv);
	}
	if (mode == "self") {
		return hlod_ao_self_detail::run_self_mode(p_spec, static_cast<int>(max_threads));
	}
	if (mode == "transfer") {
		return hlod_ao_self_detail::run_transfer_mode(p_spec, static_cast<int>(max_threads));
	}
	if (mode == "match_exponent") {
		return hlod_ao_self_detail::run_match_exponent_mode(p_spec);
	}
	return hlod_ao_self_detail::make_error("unknown mode (expected self, transfer, or match_exponent)");
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::bake_hlod_ao_self_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_hlod_ao_self_v1(p_spec);
}
