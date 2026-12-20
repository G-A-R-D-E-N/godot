/**************************************************************************/
/*  baker_ground_occlusion.cpp                                            */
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

#include "baker_ground_occlusion.h"

#include "baker_ground_occlusion_internal.h"
#include "garden_texture_baker.h"

#include "core/object/worker_thread_pool.h"
#include "core/variant/variant.h"

#include <cstdlib>
#include <cstring>

namespace GardenBaker {
namespace {

using namespace gocc_detail;

struct GroundSpec {
	PackedFloat32Array heights;
	std::vector<TriInput> triangles;
	int quads = GROUND_OCC_DEFAULT_QUADS;
	int samples_per_quad = GROUND_OCC_DEFAULT_SAMPLES_PER_QUAD;
	int height_size = 0;
	int resolution = 0;
	bool border_mode = false;
	int64_t cell_i = 0;
	int64_t cell_j = 0;
	double quad_size = 0.0;
	double radius = GROUND_OCC_DEFAULT_RADIUS;
	double bias = 0.0;
	bool has_bias = false;
	int rays = GROUND_OCC_DEFAULT_RAYS;
	bool surface_area_splits = true;
	int max_threads = 0;
};

struct RowTaskContext {
	const GroundSpec *spec = nullptr;
	const GroundKernel *kernel = nullptr;
	const float *heights = nullptr;
	uint8_t *texels = nullptr;
};

Dictionary make_error(const char *p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = String(p_msg);
	return out;
}

bool read_int_opt(const Dictionary &p_spec, const char *p_key, int64_t &r_out) {
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant val = p_spec.get(p_key, Variant());
	if (val.get_type() != Variant::INT) {
		return false;
	}
	r_out = int64_t(val);
	return true;
}

bool read_num_opt(const Dictionary &p_spec, const char *p_key, double &r_out) {
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant val = p_spec.get(p_key, Variant());
	if (val.get_type() != Variant::FLOAT && val.get_type() != Variant::INT) {
		return false;
	}
	r_out = double(val);
	return true;
}

bool read_bool_opt(const Dictionary &p_spec, const char *p_key, bool &r_out) {
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant val = p_spec.get(p_key, Variant());
	if (val.get_type() != Variant::BOOL) {
		return false;
	}
	r_out = bool(val);
	return true;
}

bool read_ranged_int(const Dictionary &p_spec, const char *p_key, int64_t p_lo, int64_t p_hi, int64_t &r_out, const char *&r_err) {
	if (!read_int_opt(p_spec, p_key, r_out)) {
		r_err = "integer option has wrong type";
		return false;
	}
	if (r_out < p_lo || r_out > p_hi) {
		r_err = "integer option out of range";
		return false;
	}
	return true;
}

bool parse_dimensions(const Dictionary &p_spec, GroundSpec &r_s, const char *&r_err) {
	int64_t quads = GROUND_OCC_DEFAULT_QUADS;
	int64_t spq = GROUND_OCC_DEFAULT_SAMPLES_PER_QUAD;
	int64_t rays = GROUND_OCC_DEFAULT_RAYS;
	int64_t threads = 0;
	const bool ok = read_ranged_int(p_spec, "quads", 1, k_max_quads, quads, r_err) &&
			read_ranged_int(p_spec, "samples_per_quad", 1, k_max_samples_per_quad, spq, r_err) &&
			read_ranged_int(p_spec, "rays", 1, k_max_rays, rays, r_err) &&
			read_ranged_int(p_spec, "max_threads", 0, INT32_MAX, threads, r_err);
	if (!ok) {
		return false;
	}
	r_s.quads = static_cast<int>(quads);
	r_s.samples_per_quad = static_cast<int>(spq);
	r_s.rays = static_cast<int>(rays);
	r_s.max_threads = static_cast<int>(threads);
	return true;
}

bool parse_resolution(const Dictionary &p_spec, GroundSpec &r_s, const char *&r_err) {
	const int64_t default_res = int64_t(r_s.quads) * int64_t(r_s.samples_per_quad) + 1;
	int64_t res = 0;
	if (!read_int_opt(p_spec, "resolution", res)) {
		r_err = "resolution must be an integer";
		return false;
	}
	if (res == 0) {
		res = default_res;
	}
	if (res < 2 || res > k_max_resolution || res * res > k_max_texels) {
		r_err = "resolution out of range or texel count overflow";
		return false;
	}
	r_s.resolution = static_cast<int>(res);
	return true;
}

bool parse_cell_origin(const Dictionary &p_spec, GroundSpec &r_s, const char *&r_err) {
	int64_t gx = 0;
	int64_t gy = 0;
	if (!read_int_opt(p_spec, "grid_x", gx) || !read_int_opt(p_spec, "grid_y", gy)) {
		r_err = "grid_x and grid_y must be integers";
		return false;
	}
	if (std::llabs(gx) > (INT64_MAX / (2 * int64_t(r_s.quads))) || std::llabs(gy) > (INT64_MAX / (2 * int64_t(r_s.quads)))) {
		r_err = "grid coordinates overflow cell indices";
		return false;
	}
	r_s.cell_i = gx * int64_t(r_s.quads);
	r_s.cell_j = gy * int64_t(r_s.quads);
	if (!read_int_opt(p_spec, "cell_i", r_s.cell_i) || !read_int_opt(p_spec, "cell_j", r_s.cell_j)) {
		r_err = "cell_i and cell_j must be integers";
		return false;
	}
	if (std::llabs(r_s.cell_i) > (INT64_MAX / 4) || std::llabs(r_s.cell_j) > (INT64_MAX / 4)) {
		r_err = "cell_i or cell_j out of safe range";
		return false;
	}
	return true;
}

bool parse_world_scale(const Dictionary &p_spec, GroundSpec &r_s, const char *&r_err) {
	double quad_size = 0.0;
	double cell_size = 0.0;
	if (!read_num_opt(p_spec, "quad_size", quad_size) || !read_num_opt(p_spec, "cell_size", cell_size)) {
		r_err = "quad_size and cell_size must be numeric";
		return false;
	}
	if (!std::isfinite(quad_size) || !std::isfinite(cell_size)) {
		r_err = "quad_size and cell_size must be finite";
		return false;
	}
	if (quad_size > 0.0) {
		r_s.quad_size = quad_size;
	} else if (cell_size > 0.0) {
		r_s.quad_size = cell_size / static_cast<double>(r_s.quads);
	}
	if (!(r_s.quad_size > 0.0) || !std::isfinite(r_s.quad_size)) {
		r_err = "quad_size or cell_size must be finite and positive";
		return false;
	}
	return true;
}

bool parse_ray_params(const Dictionary &p_spec, GroundSpec &r_s, const char *&r_err) {
	if (!read_num_opt(p_spec, "radius", r_s.radius) || !(r_s.radius > 0.0) || !std::isfinite(r_s.radius)) {
		r_err = "radius must be finite and positive";
		return false;
	}
	r_s.has_bias = p_spec.has("bias");
	if (r_s.has_bias && (!read_num_opt(p_spec, "bias", r_s.bias) || !(r_s.bias >= 0.0) || !std::isfinite(r_s.bias))) {
		r_err = "bias must be finite and non-negative";
		return false;
	}
	if (!r_s.has_bias) {
		r_s.bias = r_s.radius * static_cast<double>(k_bias_fraction);
	}
	if (!read_bool_opt(p_spec, "surface_area_splits", r_s.surface_area_splits)) {
		r_err = "surface_area_splits must be boolean";
		return false;
	}
	return true;
}

bool parse_scalars(const Dictionary &p_spec, GroundSpec &r_s, const char *&r_err) {
	return parse_world_scale(p_spec, r_s, r_err) && parse_ray_params(p_spec, r_s, r_err);
}

bool validate_height_values(const GroundSpec &p_s, const char *&r_err) {
	const float *h = p_s.heights.ptr();
	const int n = p_s.height_size;
	for (int y = 0; y < n; y++) {
		for (int x = 0; x < n; x++) {
			if (p_s.border_mode && x == n - 1 && y == n - 1) {
				continue;
			}
			if (!std::isfinite(h[static_cast<size_t>(y) * static_cast<size_t>(n) + static_cast<size_t>(x)])) {
				r_err = "heights contains non-finite value";
				return false;
			}
		}
	}
	return true;
}

bool resolve_height_size(const Dictionary &p_spec, int64_t p_count, GroundSpec &r_s, const char *&r_err) {
	int64_t explicit_size = 0;
	if (!read_int_opt(p_spec, "height_size", explicit_size) || explicit_size < 0) {
		r_err = "height_size must be a non-negative integer";
		return false;
	}
	const int64_t border_n = int64_t(r_s.quads) + 2;
	const int64_t clamped_n = int64_t(r_s.quads) + 1;
	if (explicit_size != 0) {
		if (explicit_size != border_n && explicit_size != clamped_n) {
			r_err = "height_size must equal quads + 1 or quads + 2";
			return false;
		}
		r_s.height_size = static_cast<int>(explicit_size);
		return true;
	}
	if (p_count == border_n * border_n || p_count == clamped_n * clamped_n) {
		r_s.height_size = static_cast<int>(p_count == border_n * border_n ? border_n : clamped_n);
		return true;
	}
	r_err = "heights length must match (quads + 1)^2 or (quads + 2)^2";
	return false;
}

bool parse_heights(const Dictionary &p_spec, GroundSpec &r_s, const char *&r_err) {
	if (!p_spec.has("heights") || p_spec.get("heights", Variant()).get_type() != Variant::PACKED_FLOAT32_ARRAY) {
		r_err = "heights PackedFloat32Array is required";
		return false;
	}
	r_s.heights = p_spec.get("heights", PackedFloat32Array());
	const int64_t count = r_s.heights.size();
	if (!resolve_height_size(p_spec, count, r_s, r_err)) {
		return false;
	}
	if (count != int64_t(r_s.height_size) * int64_t(r_s.height_size)) {
		r_err = "heights length does not match height_size^2";
		return false;
	}
	r_s.border_mode = (r_s.height_size == r_s.quads + 2);
	if (r_s.border_mode && r_s.resolution != r_s.quads * r_s.samples_per_quad + 1) {
		r_err = "border height grid requires resolution == quads * samples_per_quad + 1";
		return false;
	}
	return validate_height_values(r_s, r_err);
}

bool read_occluder_attrs(const Dictionary &p_spec, int64_t p_tris, PackedByteArray &r_flags, PackedByteArray &r_op, const char *&r_err) {
	if (p_spec.has("occluder_flags")) {
		if (p_spec.get("occluder_flags", Variant()).get_type() != Variant::PACKED_BYTE_ARRAY) {
			r_err = "occluder_flags must be a PackedByteArray";
			return false;
		}
		r_flags = p_spec.get("occluder_flags", PackedByteArray());
		if (!r_flags.is_empty() && r_flags.size() != p_tris) {
			r_err = "occluder_flags length must match triangle count";
			return false;
		}
	}
	if (p_spec.has("occluder_opacity")) {
		if (p_spec.get("occluder_opacity", Variant()).get_type() != Variant::PACKED_BYTE_ARRAY) {
			r_err = "occluder_opacity must be a PackedByteArray";
			return false;
		}
		r_op = p_spec.get("occluder_opacity", PackedByteArray());
		if (!r_op.is_empty() && r_op.size() != p_tris) {
			r_err = "occluder_opacity length must match triangle count";
			return false;
		}
	}
	return true;
}

inline Vec3f to_vec3f(const Vector3 &p_v) {
	return { float(p_v.x), float(p_v.y), float(p_v.z) };
}

bool copy_occluder_triangles(const PackedVector3Array &p_corners, const PackedByteArray &p_flags, const PackedByteArray &p_opacity, std::vector<TriInput> &r_out, const char *&r_err) {
	const int64_t tri_count = p_corners.size() / 3;
	const Vector3 *cptr = p_corners.ptr();
	const uint8_t *fptr = p_flags.is_empty() ? nullptr : p_flags.ptr();
	const uint8_t *optr = p_opacity.is_empty() ? nullptr : p_opacity.ptr();
	r_out.resize(static_cast<size_t>(tri_count));
	for (int64_t t = 0; t < tri_count; t++) {
		const Vec3f a = to_vec3f(cptr[t * 3 + 0]);
		const Vec3f b = to_vec3f(cptr[t * 3 + 1]);
		const Vec3f c = to_vec3f(cptr[t * 3 + 2]);
		if (!a.is_finite() || !b.is_finite() || !c.is_finite()) {
			r_err = "occluder_corners contains non-finite vertex";
			return false;
		}
		r_out[static_cast<size_t>(t)] = { a, b, c, fptr ? fptr[t] : uint8_t(0), optr ? optr[t] : k_opaque_byte };
	}
	return true;
}

bool parse_occluders(const Dictionary &p_spec, GroundSpec &r_s, const char *&r_err) {
	if (!p_spec.has("occluder_corners")) {
		return true;
	}
	if (p_spec.get("occluder_corners", Variant()).get_type() != Variant::PACKED_VECTOR3_ARRAY) {
		r_err = "occluder_corners must be a PackedVector3Array";
		return false;
	}
	const PackedVector3Array corners = p_spec.get("occluder_corners", PackedVector3Array());
	if ((corners.size() % 3) != 0) {
		r_err = "occluder_corners size must be a multiple of 3";
		return false;
	}
	const int64_t tri_count = corners.size() / 3;
	if (tri_count > k_max_triangles) {
		r_err = "occluder triangle count exceeds maximum";
		return false;
	}
	PackedByteArray flags;
	PackedByteArray opacity;
	if (!read_occluder_attrs(p_spec, tri_count, flags, opacity, r_err)) {
		return false;
	}
	return copy_occluder_triangles(corners, flags, opacity, r_s.triangles, r_err);
}

bool parse_spec(const Dictionary &p_spec, GroundSpec &r_s, const char *&r_err) {
	return parse_dimensions(p_spec, r_s, r_err) &&
			parse_resolution(p_spec, r_s, r_err) &&
			parse_cell_origin(p_spec, r_s, r_err) &&
			parse_scalars(p_spec, r_s, r_err) &&
			parse_heights(p_spec, r_s, r_err) &&
			parse_occluders(p_spec, r_s, r_err);
}

inline Vec3f grid_vertex(const GroundSpec &p_s, const float *p_h, int p_lx, int p_ly) {
	const float y = p_h[static_cast<size_t>(p_ly) * static_cast<size_t>(p_s.height_size) + static_cast<size_t>(p_lx)];
	const double wx = static_cast<double>(p_s.cell_i + p_lx) * p_s.quad_size;
	const double wz = -static_cast<double>(p_s.cell_j + p_ly) * p_s.quad_size;
	return { static_cast<float>(wx), y, static_cast<float>(wz) };
}

inline SurfacePoint interpolate_tri(const Vec3f &p_a, const Vec3f &p_b, const Vec3f &p_c, float p_s, float p_t) {
	const Vec3f ab = p_b - p_a;
	const Vec3f ac = p_c - p_a;
	Vec3f n = ab.cross(ac);
	if (n.y < 0.0f) {
		n = -n;
	}
	return { p_a + ab * p_s + ac * p_t, n.normalized() };
}

SurfacePoint eval_surface_point(const GroundSpec &p_s, const float *p_h, int p_i, int p_j) {
	int lx = 0;
	int ly = 0;
	float fx = 0.0f;
	float fy = 0.0f;
	if (p_s.border_mode) {
		lx = p_i / p_s.samples_per_quad;
		ly = p_j / p_s.samples_per_quad;
		fx = static_cast<float>(p_i - lx * p_s.samples_per_quad) / static_cast<float>(p_s.samples_per_quad);
		fy = static_cast<float>(p_j - ly * p_s.samples_per_quad) / static_cast<float>(p_s.samples_per_quad);
	} else {
		const float scale = static_cast<float>(p_s.quads) / static_cast<float>(p_s.resolution - 1);
		const float gx = static_cast<float>(p_i) * scale;
		const float gy = static_cast<float>(p_j) * scale;
		lx = std::clamp(static_cast<int>(gx), 0, p_s.quads - 1);
		ly = std::clamp(static_cast<int>(gy), 0, p_s.quads - 1);
		fx = gx - static_cast<float>(lx);
		fy = gy - static_cast<float>(ly);
	}
	if (fx + fy <= 1.0f) {
		return interpolate_tri(grid_vertex(p_s, p_h, lx, ly), grid_vertex(p_s, p_h, lx + 1, ly), grid_vertex(p_s, p_h, lx, ly + 1), fx, fy);
	}
	return interpolate_tri(grid_vertex(p_s, p_h, lx + 1, ly + 1), grid_vertex(p_s, p_h, lx, ly + 1), grid_vertex(p_s, p_h, lx + 1, ly), 1.0f - fx, 1.0f - fy);
}

void eval_row(const RowTaskContext &p_ctx, int p_j) {
	const int res = p_ctx.spec->resolution;
	uint8_t *row = p_ctx.texels + static_cast<size_t>(p_j) * static_cast<size_t>(res);
	for (int i = 0; i < res; i++) {
		const SurfacePoint sp = eval_surface_point(*p_ctx.spec, p_ctx.heights, i, p_j);
		const float open = sample_ground_point(*p_ctx.kernel, sp);
		const int64_t q = round_to_even_i64(static_cast<double>(open * 255.0f));
		row[i] = static_cast<uint8_t>(std::clamp<int64_t>(q, 0, 255));
	}
}

void row_task_cb(void *p_ud, uint32_t p_row) {
	eval_row(*static_cast<const RowTaskContext *>(p_ud), static_cast<int>(p_row));
}

bool can_use_worker_pool(int p_rows, int p_max_threads) {
	if (p_max_threads == 1 || p_rows < k_parallel_row_threshold) {
		return false;
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (wtp == nullptr || wtp->get_thread_count() <= 1) {
		return false;
	}
	return wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

bool dispatch_rows(const RowTaskContext &p_ctx, int p_max_threads) {
	const int res = p_ctx.spec->resolution;
	if (can_use_worker_pool(res, p_max_threads)) {
		WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
		const int tasks = p_max_threads > 1 ? std::min(p_max_threads, res) : -1;
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&row_task_cb, const_cast<RowTaskContext *>(&p_ctx), res, tasks, true, "GardenGroundOcc");
		wtp->wait_for_group_task_completion(gid);
		return true;
	}
	for (int j = 0; j < res; j++) {
		eval_row(p_ctx, j);
	}
	return false;
}

Dictionary make_ok_result(const GroundSpec &p_s, const FlatBvh &p_bvh, const PackedByteArray &p_texels, bool p_parallel) {
	Dictionary out;
	out["ok"] = true;
	out["version"] = GROUND_OCC_VERSION;
	out["resolution"] = p_s.resolution;
	out["texels"] = p_texels;
	out["triangle_count"] = static_cast<int64_t>(p_bvh.tris.size());
	out["node_count"] = static_cast<int64_t>(p_bvh.nodes.size());
	out["parallel_used"] = p_parallel;
	return out;
}

} // namespace

Dictionary bake_ground_occlusion_v1(const Dictionary &p_spec) {
	GroundSpec spec;
	const char *err = nullptr;
	if (!parse_spec(p_spec, spec, err)) {
		return make_error(err ? err : "invalid ground occlusion spec");
	}
	const int64_t texel_count = int64_t(spec.resolution) * int64_t(spec.resolution);
	PackedByteArray texels;
	if (texels.resize(texel_count) != OK) {
		return make_error("failed to allocate ground occlusion texel buffer");
	}
	FlatBvh bvh;
	if (spec.triangles.empty()) {
		std::memset(texels.ptrw(), 0xFF, static_cast<size_t>(texel_count));
		return make_ok_result(spec, bvh, texels, false);
	}
	build_ground_bvh(spec.triangles, spec.surface_area_splits, bvh);
	GroundKernel kernel;
	init_ground_kernel(bvh, static_cast<float>(spec.radius), static_cast<float>(spec.bias), spec.rays, kernel);
	RowTaskContext ctx{ &spec, &kernel, spec.heights.ptr(), texels.ptrw() };
	const bool used_parallel = dispatch_rows(ctx, spec.max_threads);
	return make_ok_result(spec, bvh, texels, used_parallel);
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::bake_ground_occlusion_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_ground_occlusion_v1(p_spec);
}
