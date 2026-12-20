/**************************************************************************/
/*  baker_hlod_ao_self_transfer.cpp                                       */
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

#include "baker_hlod_ao_self_internal.h"

#include <algorithm>
#include <cmath>

namespace GardenBaker {
namespace hlod_ao_self_detail {
namespace {

struct TransferSpec {
	PackedFloat64Array src_triangles;
	PackedFloat32Array src_corners;
	PackedByteArray src_alpha;
	PackedFloat32Array src_texels;
	PackedFloat32Array src_light;
	PackedFloat64Array dst_positions;
	PackedFloat64Array dst_normals;
	int64_t src_tri_count = 0;
	int64_t dst_count = 0;
	int light_channels = 0;
	double penalty_weight = k_transfer_normal_weight;
};

struct TransferState {
	OwnedBvh bvh;
	std::vector<double> normals;
	SourceOcclusion occlusion;
	double penalty_scale = 0.0;
};

struct TransferCtx {
	const TransferSpec *spec = nullptr;
	const TransferState *state = nullptr;
	float *values_out = nullptr;
	double *light_out = nullptr;
};

struct MatchSpec {
	PackedFloat64Array areas;
	PackedFloat32Array corners;
	PackedFloat32Array texels;
	PackedFloat32Array raise_in;
	double target_occlusion = 0.0;
	ExponentParams params;
};

double mean_occlusion(const double *p_areas, const float *p_corners, const float *p_texels, int64_t p_count, double p_exp) {
	double total = 0.0;
	double sum = 0.0;
	for (int64_t i = 0; i < p_count; i++) {
		const double a = p_areas[i];
		const double c0 = std::clamp(static_cast<double>(p_corners[i * 3]), 0.0, 1.0);
		const double c1 = std::clamp(static_cast<double>(p_corners[i * 3 + 1]), 0.0, 1.0);
		const double c2 = std::clamp(static_cast<double>(p_corners[i * 3 + 2]), 0.0, 1.0);
		const double open = (std::pow(c0, p_exp) + std::pow(c1, p_exp) + std::pow(c2, p_exp)) / 3.0;
		const double vis = p_texels != nullptr ? static_cast<double>(p_texels[i]) * open : open;
		total += a;
		sum += a * (1.0 - vis);
	}
	return total > 0.0 ? sum / total : 0.0;
}

bool parse_exponent_params(const Dictionary &p_spec, ExponentParams &r_params) {
	int64_t steps = r_params.steps;
	if (!parse_double_opt(p_spec, "min_exponent", r_params.min_exp) ||
			!parse_double_opt(p_spec, "max_exponent", r_params.max_exp) ||
			!parse_int_opt(p_spec, "steps", steps)) {
		return false;
	}
	if (r_params.min_exp <= 0.0 || r_params.max_exp < r_params.min_exp) {
		return false;
	}
	if (steps < 1 || steps > k_max_exponent_steps) {
		return false;
	}
	r_params.steps = static_cast<int>(steps);
	return true;
}

const char *parse_transfer_arrays(const Dictionary &p_spec, TransferSpec &r_ts) {
	r_ts.src_triangles = p_spec.get("source_triangles", PackedFloat64Array());
	r_ts.src_corners = p_spec.get("source_corners", PackedFloat32Array());
	r_ts.src_alpha = p_spec.get("source_alpha", PackedByteArray());
	r_ts.src_texels = p_spec.get("source_texels", PackedFloat32Array());
	r_ts.src_light = p_spec.get("source_light", PackedFloat32Array());
	r_ts.dst_positions = p_spec.get("target_positions", PackedFloat64Array());
	r_ts.dst_normals = p_spec.get("target_normals", PackedFloat64Array());
	if (r_ts.src_triangles.size() % 9 != 0 || r_ts.dst_positions.size() % 3 != 0) {
		return "source_triangles must be a multiple of 9 and target_positions a multiple of 3";
	}
	r_ts.src_tri_count = r_ts.src_triangles.size() / 9;
	r_ts.dst_count = r_ts.dst_positions.size() / 3;
	return nullptr;
}

const char *validate_transfer_sizes(const TransferSpec &p_ts) {
	int64_t expected_corners = 0;
	if (!safe_mul(p_ts.src_tri_count, 3, expected_corners) || p_ts.src_corners.size() != expected_corners) {
		return "source_corners size must equal 3 * source triangle count";
	}
	if (!p_ts.src_alpha.is_empty() && p_ts.src_alpha.size() != p_ts.src_tri_count) {
		return "source_alpha size must match source triangle count";
	}
	if (!p_ts.src_texels.is_empty() && p_ts.src_texels.size() != p_ts.src_tri_count) {
		return "source_texels size must match source triangle count";
	}
	if (!p_ts.dst_normals.is_empty() && p_ts.dst_normals.size() != p_ts.dst_positions.size()) {
		return "target_normals size must match target_positions size";
	}
	return nullptr;
}

const char *validate_transfer_light_and_finite(const Dictionary &p_spec, TransferSpec &r_ts) {
	int64_t ch = 0;
	if (!parse_int_opt(p_spec, "light_channels", ch) || !parse_double_opt(p_spec, "penalty_weight", r_ts.penalty_weight)) {
		return "invalid light_channels or penalty_weight";
	}
	if (r_ts.penalty_weight < 0.0 || ch < 0 || ch > k_max_light_channels) {
		return "penalty_weight must be >= 0 and light_channels in [0, 16]";
	}
	r_ts.light_channels = static_cast<int>(ch);
	if (!r_ts.src_light.is_empty()) {
		int64_t tri_verts = 0;
		int64_t need = 0;
		if (r_ts.light_channels < 1 || !safe_mul(r_ts.src_tri_count, 3, tri_verts) ||
				!safe_mul(tri_verts, r_ts.light_channels, need) || r_ts.src_light.size() != need) {
			return "source_light size must equal 3 * src_tri_count * light_channels";
		}
	}
	const bool ok = all_finite(r_ts.src_triangles.ptr(), r_ts.src_triangles.size()) &&
			all_finite(r_ts.src_corners.ptr(), r_ts.src_corners.size()) &&
			all_finite(r_ts.src_texels.ptr(), r_ts.src_texels.size()) &&
			all_finite(r_ts.src_light.ptr(), r_ts.src_light.size()) &&
			all_finite(r_ts.dst_positions.ptr(), r_ts.dst_positions.size()) &&
			all_finite(r_ts.dst_normals.ptr(), r_ts.dst_normals.size());
	return ok ? nullptr : "transfer input contains non-finite float";
}

void accumulate_src_tri(const TransferSpec &p_ts, int64_t p_i, double *r_normal, SourceOcclusion &r_occ) {
	const double *t = p_ts.src_triangles.ptr() + static_cast<std::size_t>(p_i) * 9;
	const double e1[3] = { t[3] - t[0], t[4] - t[1], t[5] - t[2] };
	const double e2[3] = { t[6] - t[0], t[7] - t[1], t[8] - t[2] };
	const double cx = e1[1] * e2[2] - e1[2] * e2[1];
	const double cy = e1[2] * e2[0] - e1[0] * e2[2];
	const double cz = e1[0] * e2[1] - e1[1] * e2[0];
	const double len = std::sqrt(cx * cx + cy * cy + cz * cz);
	const double area = 0.5 * len;
	const float texel = p_ts.src_texels.is_empty() ? 1.0f : p_ts.src_texels[p_i];
	const float *c = p_ts.src_corners.ptr() + static_cast<std::size_t>(p_i) * 3;
	r_occ.area += area;
	r_occ.texel_sum += area * texel;
	r_occ.sum += area * (1.0 - (static_cast<double>(c[0]) + c[1] + c[2]) / 3.0);
	const double inv = len > 1e-18 ? -1.0 / len : 0.0;
	r_normal[0] = cx * inv;
	r_normal[1] = cy * inv;
	r_normal[2] = cz * inv;
}

bool build_transfer_state(const TransferSpec &p_ts, TransferState &r_state) {
	if (p_ts.src_tri_count == 0) {
		return true;
	}
	int64_t n_len = 0;
	if (!safe_mul(p_ts.src_tri_count, 3, n_len)) {
		return false;
	}
	r_state.normals.resize(static_cast<std::size_t>(n_len));
	double bmin[3] = { std::numeric_limits<double>::max(), std::numeric_limits<double>::max(), std::numeric_limits<double>::max() };
	double bmax[3] = { -std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(), -std::numeric_limits<double>::max() };
	for (int64_t i = 0; i < p_ts.src_tri_count; i++) {
		accumulate_src_tri(p_ts, i, r_state.normals.data() + static_cast<std::size_t>(i) * 3, r_state.occlusion);
		const double *t = p_ts.src_triangles.ptr() + static_cast<std::size_t>(i) * 9;
		for (int c = 0; c < 9; c += 3) {
			for (int k = 0; k < 3; k++) {
				bmin[k] = std::min(bmin[k], t[c + k]);
				bmax[k] = std::max(bmax[k], t[c + k]);
			}
		}
	}
	const double dx = bmax[0] - bmin[0];
	const double dy = bmax[1] - bmin[1];
	const double dz = bmax[2] - bmin[2];
	r_state.penalty_scale = p_ts.penalty_weight * 0.25 * (dx * dx + dy * dy + dz * dz);
	return build_bvh(p_ts.src_triangles.ptr(), p_ts.src_tri_count, r_state.bvh);
}

void write_transferred_vertex(const TransferCtx &p_ctx, int64_t p_idx) {
	const TransferSpec &spec = *p_ctx.spec;
	const TransferState &state = *p_ctx.state;
	const double *pt = spec.dst_positions.ptr() + static_cast<std::size_t>(p_idx) * 3;
	const double fallback_n[3] = { 0.0, 1.0, 0.0 };
	const double *nr = spec.dst_normals.is_empty() ? fallback_n : spec.dst_normals.ptr() + static_cast<std::size_t>(p_idx) * 3;
	NormalPenalty pen;
	pen.normals = state.normals.data();
	pen.alpha = spec.src_alpha.is_empty() ? nullptr : spec.src_alpha.ptr();
	pen.scale = state.penalty_scale;
	pen.x = nr[0];
	pen.y = nr[1];
	pen.z = nr[2];
	PointHit hit;
	if (!bvh_closest(state.bvh, pt, pen, hit)) {
		p_ctx.values_out[p_idx] = static_cast<float>(k_neutral_value);
		return;
	}
	const double w0 = 1.0 - hit.u - hit.v;
	const float *c = spec.src_corners.ptr() + static_cast<std::size_t>(hit.triangle) * 3;
	p_ctx.values_out[p_idx] = static_cast<float>(w0 * c[0] + hit.u * c[1] + hit.v * c[2]);
	if (p_ctx.light_out == nullptr) {
		return;
	}
	const int ch = spec.light_channels;
	const float *lc = spec.src_light.ptr() + static_cast<std::size_t>(hit.triangle) * 3 * ch;
	double *dst = p_ctx.light_out + static_cast<std::size_t>(p_idx) * ch;
	for (int k = 0; k < ch; k++) {
		dst[k] = w0 * lc[k] + hit.u * lc[ch + k] + hit.v * lc[2 * ch + k];
	}
}

void transfer_chunk_worker(void *p_userdata, uint32_t p_chunk) {
	TransferCtx *ctx = static_cast<TransferCtx *>(p_userdata);
	const int64_t first = static_cast<int64_t>(p_chunk) * k_self_chunk;
	const int64_t last = std::min(ctx->spec->dst_count, first + k_self_chunk);
	for (int64_t i = first; i < last; i++) {
		write_transferred_vertex(*ctx, i);
	}
}

bool validate_match_arrays(const PackedFloat64Array &p_areas, const PackedFloat32Array &p_texels, int64_t p_val_size) {
	int64_t need = 0;
	if (!safe_mul(p_areas.size(), 3, need) || p_val_size != need) {
		return false;
	}
	if (!p_texels.is_empty() && p_texels.size() != p_areas.size()) {
		return false;
	}
	return all_nonneg_finite(p_areas.ptr(), p_areas.size()) && all_finite(p_texels.ptr(), p_texels.size());
}

bool compute_optional_match(const Dictionary &p_spec, double p_default_target, PackedFloat32Array &r_values, double &r_exp) {
	r_exp = 1.0;
	if (!p_spec.has("match_areas")) {
		return true;
	}
	const PackedFloat64Array areas = p_spec.get("match_areas", PackedFloat64Array());
	if (areas.is_empty()) {
		return true;
	}
	const PackedFloat32Array texels = p_spec.get("match_texels", PackedFloat32Array());
	if (!validate_match_arrays(areas, texels, r_values.size())) {
		return false;
	}
	double target = p_default_target;
	ExponentParams params;
	if (!parse_double_opt(p_spec, "match_target_occlusion", target) || !parse_exponent_params(p_spec, params)) {
		return false;
	}
	r_exp = match_exponent(areas.ptr(), r_values.ptr(), texels.is_empty() ? nullptr : texels.ptr(), areas.size(), target, params);
	if (bool(p_spec.get("apply_exponent", false))) {
		raise_ao_values(r_values.ptrw(), r_values.size(), r_exp);
	}
	return true;
}

const char *parse_match_spec(const Dictionary &p_spec, MatchSpec &r_ms) {
	r_ms.areas = p_spec.get("areas", PackedFloat64Array());
	r_ms.corners = p_spec.get("corners", PackedFloat32Array());
	r_ms.texels = p_spec.get("texels", PackedFloat32Array());
	r_ms.raise_in = p_spec.get("raise_values", PackedFloat32Array());
	int64_t need = 0;
	if (!safe_mul(r_ms.areas.size(), 3, need) || r_ms.corners.size() != need) {
		return "corners size must equal 3 * areas size";
	}
	if (!r_ms.texels.is_empty() && r_ms.texels.size() != r_ms.areas.size()) {
		return "texels size must match areas size";
	}
	if (!parse_double_opt(p_spec, "target_occlusion", r_ms.target_occlusion) || !parse_exponent_params(p_spec, r_ms.params)) {
		return "invalid target_occlusion or exponent parameters";
	}
	const bool ok = all_nonneg_finite(r_ms.areas.ptr(), r_ms.areas.size()) &&
			all_finite(r_ms.corners.ptr(), r_ms.corners.size()) &&
			all_finite(r_ms.texels.ptr(), r_ms.texels.size()) &&
			all_finite(r_ms.raise_in.ptr(), r_ms.raise_in.size());
	return ok ? nullptr : "match_exponent input contains negative area or non-finite float";
}

} // namespace

double match_exponent(const double *p_areas, const float *p_corners, const float *p_texels, int64_t p_count, double p_target, const ExponentParams &p_params) {
	double total = 0.0;
	for (int64_t i = 0; i < p_count; i++) {
		if (p_areas[i] > 0.0) {
			total += p_areas[i];
		}
	}
	if (total <= 0.0) {
		return 1.0;
	}
	if (std::abs(mean_occlusion(p_areas, p_corners, p_texels, p_count, 1.0) - p_target) < 1e-4) {
		return 1.0;
	}
	double lo = std::log(p_params.min_exp);
	double hi = std::log(p_params.max_exp);
	for (int step = 0; step < p_params.steps; step++) {
		const double mid = 0.5 * (lo + hi);
		if (mean_occlusion(p_areas, p_corners, p_texels, p_count, std::exp(mid)) < p_target) {
			lo = mid;
		} else {
			hi = mid;
		}
	}
	return std::exp(0.5 * (lo + hi));
}

void raise_ao_values(float *p_values, int64_t p_count, double p_exponent) {
	if (p_exponent == 1.0) {
		return;
	}
	for (int64_t i = 0; i < p_count; i++) {
		const double c = std::clamp(static_cast<double>(p_values[i]), 0.0, 1.0);
		p_values[i] = static_cast<float>(std::pow(c, p_exponent));
	}
}

const char *prepare_transfer(const Dictionary &p_spec, TransferSpec &r_ts, TransferState &r_state) {
	if (const char *err = parse_transfer_arrays(p_spec, r_ts)) {
		return err;
	}
	if (const char *err = validate_transfer_sizes(r_ts)) {
		return err;
	}
	if (const char *err = validate_transfer_light_and_finite(p_spec, r_ts)) {
		return err;
	}
	return build_transfer_state(r_ts, r_state) ? nullptr : "failed to build transfer source BVH";
}

const char *execute_transfer(const TransferSpec &p_ts, const TransferState &p_state, int p_max_threads, PackedFloat32Array &r_vals, PackedFloat64Array &r_light) {
	int64_t light_len = 0;
	if (!p_ts.src_light.is_empty() && !safe_mul(p_ts.dst_count, p_ts.light_channels, light_len)) {
		return "transfer light buffer size overflow";
	}
	if (r_vals.resize(p_ts.dst_count) != OK || r_light.resize(light_len) != OK) {
		return "failed to allocate transfer output buffers";
	}
	std::fill_n(r_light.ptrw(), light_len, 0.0);
	if (p_ts.src_tri_count == 0) {
		std::fill_n(r_vals.ptrw(), p_ts.dst_count, static_cast<float>(k_neutral_value));
		return nullptr;
	}
	TransferCtx ctx{ &p_ts, &p_state, r_vals.ptrw(), light_len > 0 ? r_light.ptrw() : nullptr };
	const int64_t chunks = (p_ts.dst_count + k_self_chunk - 1) / k_self_chunk;
	dispatch_chunks(chunks, p_max_threads, &transfer_chunk_worker, &ctx);
	return nullptr;
}

Dictionary run_transfer_mode(const Dictionary &p_spec, int p_max_threads) {
	TransferSpec ts;
	TransferState state;
	if (const char *err = prepare_transfer(p_spec, ts, state)) {
		return make_error(err);
	}
	PackedFloat32Array values;
	PackedFloat64Array light;
	if (const char *err = execute_transfer(ts, state, p_max_threads, values, light)) {
		return make_error(err);
	}
	double exponent = 1.0;
	if (!compute_optional_match(p_spec, state.occlusion.target_occlusion(), values, exponent)) {
		return make_error("invalid optional match_areas parameters");
	}
	Dictionary out;
	out["ok"] = true;
	out["values"] = values;
	out["light"] = light;
	out["target_occlusion"] = state.occlusion.target_occlusion();
	out["penalty_scale"] = state.penalty_scale;
	out["exponent"] = exponent;
	return out;
}

Dictionary run_match_exponent_mode(const Dictionary &p_spec) {
	MatchSpec ms;
	if (const char *err = parse_match_spec(p_spec, ms)) {
		return make_error(err);
	}
	const float *tex = ms.texels.is_empty() ? nullptr : ms.texels.ptr();
	const double exp = match_exponent(ms.areas.ptr(), ms.corners.ptr(), tex, ms.areas.size(), ms.target_occlusion, ms.params);
	PackedFloat32Array raised;
	if (!ms.raise_in.is_empty()) {
		raised = ms.raise_in.duplicate();
		raise_ao_values(raised.ptrw(), raised.size(), exp);
	}
	Dictionary out;
	out["ok"] = true;
	out["exponent"] = exp;
	out["raised"] = raised;
	return out;
}

} // namespace hlod_ao_self_detail
} // namespace GardenBaker
