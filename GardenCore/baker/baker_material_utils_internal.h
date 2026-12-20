/**************************************************************************/
/*  baker_material_utils_internal.h                                       */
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

#pragma once

#include "core/object/worker_thread_pool.h"
#include "core/string/ustring.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace GardenBaker {
namespace mat_utils {

constexpr double k_max_reduced_albedo = 1.0 - 1e-6;
constexpr double k_diag = 1.4142135623730951;
constexpr double k_weld_uv_steps = 65536.0;
constexpr double k_weld_pos_steps = 1e5;
constexpr double k_radius_floor_mm = 0.01;
constexpr int k_table_size = 1024;
constexpr int k_max_image_dim = 16384;

inline Dictionary make_fail(const String &p_msg) {
	Dictionary d;
	d["ok"] = false;
	d["error"] = p_msg;
	return d;
}

inline bool safe_mul_size(size_t p_a, size_t p_b, size_t &r_out) {
	if (p_a == 0 || p_b == 0) {
		r_out = 0;
		return true;
	}
	if (p_a > std::numeric_limits<size_t>::max() / p_b) {
		return false;
	}
	r_out = p_a * p_b;
	return true;
}

inline bool safe_mul_i64(int64_t p_a, int64_t p_b, int64_t &r_out) {
	if (p_a < 0 || p_b < 0) {
		return false;
	}
	if (p_a == 0 || p_b == 0) {
		r_out = 0;
		return true;
	}
	if (p_a > std::numeric_limits<int64_t>::max() / p_b) {
		return false;
	}
	r_out = p_a * p_b;
	return true;
}

inline bool valid_dims(int p_w, int p_h, int64_t &r_pixels) {
	if (p_w <= 0 || p_h <= 0 || p_w > k_max_image_dim || p_h > k_max_image_dim) {
		return false;
	}
	return safe_mul_i64(p_w, p_h, r_pixels);
}

inline double srgb_to_linear_d(double p_v) {
	return p_v <= 0.04045 ? p_v / 12.92 : std::pow((p_v + 0.055) / 1.055, 2.4);
}

inline double linear_to_srgb_d(double p_v) {
	return p_v <= 0.0031308 ? p_v * 12.92 : 1.055 * std::pow(p_v, 1.0 / 2.4) - 0.055;
}

inline double smoothstep_d(double p_e0, double p_e1, double p_x) {
	const double u = std::clamp((p_x - p_e0) / (p_e1 - p_e0), 0.0, 1.0);
	return u * u * (3.0 - 2.0 * u);
}

inline double sq_d(double p_x) {
	return p_x * p_x;
}

template <typename F>
inline void run_task_item(void *p_ud, uint32_t p_idx) {
	(*static_cast<F *>(p_ud))(static_cast<int>(p_idx));
}

inline bool can_use_pool(WorkerThreadPool *p_wtp, int p_count, int p_max_threads) {
	if (p_max_threads == 1 || p_count <= 1 || p_wtp == nullptr) {
		return false;
	}
	if (p_wtp->get_thread_count() <= 1) {
		return false;
	}
	return p_wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			p_wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

template <typename F>
inline void parallel_for(int p_count, int p_max_threads, F &p_body) {
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (!can_use_pool(wtp, p_count, p_max_threads)) {
		for (int i = 0; i < p_count; i++) {
			p_body(i);
		}
		return;
	}
	const WorkerThreadPool::GroupID gid = wtp->add_native_group_task(
			&run_task_item<F>, &p_body, p_count, -1, true, "GardenMaterialUtils");
	wtp->wait_for_group_task_completion(gid);
}

struct ScatterSettings {
	double weight = 0.5;
	double ior = 1.4;
	std::array<double, 3> ref_albedo = { 0.296, 0.178, 0.130 };
	std::array<double, 3> ref_var_mm2 = { 1.383, 0.0681, 0.0248 };
	double mark_scale = 2.0;
	double mark_low = 0.0;
	double mark_high = 0.0;
	double skin_chroma_low = 0.10;
	double skin_chroma_high = 0.20;
};

struct WeldSettings {
	double band_mm = 2.0;
	double band_floor_texels = 1.5;
	double spacing = 0.25;
	int iterations = 14;
	double cap_k = 2.0;
	int pad_rings = 4;
};

struct WeldMeshInput {
	std::vector<double> uvs;
	std::vector<double> positions;
	std::vector<int32_t> tris;
	int vert_count = 0;
	bool valid = false;
};

struct WeldStats {
	bool applied = false;
	int pairs = 0;
	int side_edges = 0;
	int constraints = 0;
	int band_texels = 0;
	double error_before = 0.0;
	double error_after = 0.0;
};

struct ScatterGrid {
	int w = 0;
	int h = 0;
	int factor = 1;
	int max_threads = 0;
	double texels_per_mm = 0.0;
};

struct ScatterField {
	std::vector<double> linear;
	std::vector<double> weight;
	std::vector<double> sigma;
	std::vector<double> skin;
};

struct ScatterArgs {
	int src_w = 0;
	int src_h = 0;
	int factor = 1;
	int max_threads = 0;
	bool seam_weld = true;
	double density = 0.0;
	std::vector<float> srgb_rgba;
	std::vector<double> coverage;
	std::vector<double> rim_distance;
	WeldMeshInput mesh;
	ScatterSettings settings;
	WeldSettings weld_settings;
};

using Key2 = std::array<int64_t, 2>;
using Key3 = std::array<int64_t, 3>;
using Key5 = std::array<int64_t, 5>;

template <size_t N>
struct TupleHash {
	size_t operator()(const std::array<int64_t, N> &p_k) const noexcept {
		size_t h = 14695981039346656037ULL;
		for (size_t i = 0; i < N; i++) {
			h ^= static_cast<size_t>(p_k[i]) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
		}
		return h;
	}
};

struct PairGraph {
	std::vector<int32_t> canon;
	std::vector<int32_t> parent;
	std::vector<std::vector<int32_t>> groups;
	std::unordered_map<int32_t, int32_t> group_of;
	std::vector<uint8_t> nodes;
	int pairs = 0;
};

struct BoundaryInfo {
	std::unordered_set<Key2, TupleHash<2>> edges;
	std::unordered_map<Key2, int32_t, TupleHash<2>> edge_tri;
};

// Implemented in baker_skin_scatter_parse.cpp
bool parse_scatter_args(const Dictionary &p_spec, ScatterArgs &r_a, String &r_err);

// Implemented in baker_skin_weld_geom.cpp
int32_t uf_find(std::vector<int32_t> &r_p, int32_t p_a);
void uf_union(std::vector<int32_t> &r_p, int32_t p_a, int32_t p_b);
Key2 make_edge_key(int32_t p_a, int32_t p_b);
bool build_canonical(const WeldMeshInput &p_mesh, std::vector<int32_t> &r_canon);
std::vector<int32_t> weld_triangles(const WeldMeshInput &p_mesh, const std::vector<int32_t> &p_canon);
std::vector<int32_t> island_components(const std::vector<int32_t> &p_canon, const std::vector<int32_t> &p_tris, int p_verts);
void rasterize_tri_label(const double *p_uvs, const int32_t *p_t, const int32_t *p_dims, std::vector<int32_t> &r_labels, int32_t p_id);
bool compute_coverage(const WeldMeshInput &p_mesh, const std::vector<int32_t> &p_welded, const int32_t p_dims[2], std::vector<double> &r_cov, int &r_islands);
bool compute_rim_distance(const WeldMeshInput &p_mesh, const std::vector<int32_t> &p_welded, const int32_t p_dims[2], std::vector<double> &r_dist);
int count_islands(const std::vector<double> &p_coverage);
bool build_pair_graph(const WeldMeshInput &p_mesh, PairGraph &r_pg);
std::vector<int32_t> pad_labels(const std::vector<int32_t> &p_labels, int p_w, int p_h, int p_rings);
BoundaryInfo find_boundary_edges(const std::vector<int32_t> &p_canon, const std::vector<int32_t> &p_tris);
std::vector<Key2> find_side_edges(const BoundaryInfo &p_b, const PairGraph &p_pg);

// Implemented in baker_skin_weld.cpp
WeldStats apply_skin_weld(ScatterField &r_field, const ScatterGrid &p_grid, const WeldMeshInput &p_mesh, const WeldSettings &p_settings);

// Implemented in baker_skin_scatter.cpp
double fdr(double p_eta);
Dictionary run_skin_scatter_v1(const Dictionary &p_spec);

} // namespace mat_utils
} // namespace GardenBaker
