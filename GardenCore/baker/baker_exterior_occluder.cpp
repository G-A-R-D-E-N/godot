/**************************************************************************/
/*  baker_exterior_occluder.cpp                                           */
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

#include "baker_exterior_occluder.h"

#include "GardenCore/baker/garden_texture_baker.h"

#include "core/string/ustring.h"
#include "core/variant/variant.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <utility>

#if defined(__clang__)
#pragma clang fp contract(off) // C# parity: no fused multiply-add in area and weld math
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off") // C# parity: no fused multiply-add in area and weld math
#endif

namespace GardenBaker {

namespace {

struct Candidate {
	int tri = 0;
	float area = 0.0f;
};

// Descending by area, same result as C# `y.Area.CompareTo(x.Area)`.
int compare_area_desc(const Candidate &p_x, const Candidate &p_y) {
	const float a = p_y.area;
	const float b = p_x.area;
	if (a < b) {
		return -1;
	}
	if (a > b) {
		return 1;
	}
	if (a == b) {
		return 0;
	}
	if (std::isnan(a)) {
		return std::isnan(b) ? 0 : -1;
	}
	return 1;
}

// Port of .NET ArraySortHelper<T>.IntrospectiveSort: List<T>.Sort is unstable, so equal areas keep its exact order.
struct IntroSorter {
	Candidate *keys;

	void swap_if_greater(int p_i, int p_j) {
		if (compare_area_desc(keys[p_i], keys[p_j]) > 0) {
			std::swap(keys[p_i], keys[p_j]);
		}
	}

	void insertion_sort(int p_n) {
		for (int i = 0; i < p_n - 1; i++) {
			const Candidate t = keys[i + 1];
			int j = i;
			while (j >= 0 && compare_area_desc(t, keys[j]) < 0) {
				keys[j + 1] = keys[j];
				j--;
			}
			keys[j + 1] = t;
		}
	}

	void down_heap(int p_i, int p_n) {
		const Candidate d = keys[p_i - 1];
		while (p_i <= (p_n >> 1)) {
			int child = 2 * p_i;
			if (child < p_n && compare_area_desc(keys[child - 1], keys[child]) < 0) {
				child++;
			}
			if (!(compare_area_desc(d, keys[child - 1]) < 0)) {
				break;
			}
			keys[p_i - 1] = keys[child - 1];
			p_i = child;
		}
		keys[p_i - 1] = d;
	}

	void heap_sort(int p_n) {
		for (int i = p_n >> 1; i >= 1; i--) {
			down_heap(i, p_n);
		}
		for (int i = p_n; i > 1; i--) {
			std::swap(keys[0], keys[i - 1]);
			down_heap(1, i - 1);
		}
	}

	int pick_pivot_and_partition(int p_n) {
		const int hi = p_n - 1;
		const int middle = hi >> 1;
		swap_if_greater(0, middle);
		swap_if_greater(0, hi);
		swap_if_greater(middle, hi);
		const Candidate pivot = keys[middle];
		std::swap(keys[middle], keys[hi - 1]);
		int left = 0;
		int right = hi - 1;
		while (left < right) {
			while (compare_area_desc(keys[++left], pivot) < 0) {
			}
			while (compare_area_desc(pivot, keys[--right]) < 0) {
			}
			if (left >= right) {
				break;
			}
			std::swap(keys[left], keys[right]);
		}
		if (left != hi - 1) {
			std::swap(keys[left], keys[hi - 1]);
		}
		return left;
	}

	void sort(int p_n, int p_depth_limit) {
		while (p_n > 1) {
			if (p_n <= 16) {
				if (p_n == 2) {
					swap_if_greater(0, 1);
				} else if (p_n == 3) {
					swap_if_greater(0, 1);
					swap_if_greater(0, 2);
					swap_if_greater(1, 2);
				} else {
					insertion_sort(p_n);
				}
				return;
			}
			if (p_depth_limit == 0) {
				heap_sort(p_n);
				return;
			}
			p_depth_limit--;
			const int p = pick_pivot_and_partition(p_n);
			IntroSorter upper{ keys + p + 1 };
			upper.sort(p_n - (p + 1), p_depth_limit);
			p_n = p;
		}
	}
};

void sort_candidates_desc(std::vector<Candidate> &r_candidates) {
	const uint32_t n = uint32_t(r_candidates.size());
	if (n < 2) {
		return;
	}
	int log2 = 0;
	for (uint32_t v = n; v > 1; v >>= 1) {
		log2++;
	}
	IntroSorter sorter{ r_candidates.data() };
	sorter.sort(int(n), 2 * (log2 + 1));
}

bool is_finite(const OccluderVec3 &p_v) {
	return std::isfinite(p_v.x) && std::isfinite(p_v.y) && std::isfinite(p_v.z);
}

float triangle_area(const OccluderVec3 &p_a, const OccluderVec3 &p_b, const OccluderVec3 &p_c) {
	const float ux = p_b.x - p_a.x;
	const float uy = p_b.y - p_a.y;
	const float uz = p_b.z - p_a.z;
	const float vx = p_c.x - p_a.x;
	const float vy = p_c.y - p_a.y;
	const float vz = p_c.z - p_a.z;
	const float cx = uy * vz - uz * vy;
	const float cy = uz * vx - ux * vz;
	const float cz = ux * vy - uy * vx;
	return 0.5f * std::sqrt((cx * cx + cy * cy) + cz * cz);
}

std::vector<Candidate> select_candidates(const std::vector<OccluderVec3> &p_corners, int p_raw_tri_count, int p_max_triangles, float p_min_area) {
	std::vector<Candidate> candidates;
	candidates.reserve(size_t(std::min(p_raw_tri_count, p_max_triangles)));
	for (int t = 0; t < p_raw_tri_count; t++) {
		const OccluderVec3 &a = p_corners[size_t(t) * 3];
		const OccluderVec3 &b = p_corners[size_t(t) * 3 + 1];
		const OccluderVec3 &c = p_corners[size_t(t) * 3 + 2];
		if (!is_finite(a) || !is_finite(b) || !is_finite(c)) {
			continue;
		}
		const float area = triangle_area(a, b, c);
		if (area >= p_min_area) {
			candidates.push_back({ t, area });
		}
	}
	if (int(candidates.size()) > p_max_triangles) {
		sort_candidates_desc(candidates);
		candidates.resize(size_t(p_max_triangles));
	}
	return candidates;
}

struct WeldKey {
	int32_t x = 0;
	int32_t y = 0;
	int32_t z = 0;
	bool operator==(const WeldKey &p_o) const { return x == p_o.x && y == p_o.y && z == p_o.z; }
};

struct WeldKeyHash {
	size_t operator()(const WeldKey &p_k) const {
		uint64_t h = uint32_t(p_k.x) * 0x9E3779B1ull;
		h = (h ^ uint32_t(p_k.y)) * 0x85EBCA6Bull;
		h = (h ^ uint32_t(p_k.z)) * 0xC2B2AE35ull;
		return size_t(h ^ (h >> 29));
	}
};

using WeldMap = std::unordered_map<WeldKey, int32_t, WeldKeyHash>;

// C# `(int)MathF.Round(x)`: ties to even; out-of-range follows x64 cvttss2si.
int32_t round_to_int(float p_value) {
	const float r = std::nearbyint(p_value);
	if (!(r >= -2147483648.0f && r < 2147483648.0f)) {
		return INT32_MIN;
	}
	return int32_t(r);
}

WeldKey weld_key(const OccluderVec3 &p_v, float p_inv_quantum) {
	return { round_to_int(p_v.x * p_inv_quantum), round_to_int(p_v.y * p_inv_quantum), round_to_int(p_v.z * p_inv_quantum) };
}

bool measure_added_verts(const WeldMap &p_map, const OccluderVec3 &p_a, const OccluderVec3 &p_b, const OccluderVec3 &p_c, float p_inv_quantum, int &r_new) {
	if (p_inv_quantum <= 0.0f) {
		r_new = 3;
		return true;
	}
	const WeldKey ka = weld_key(p_a, p_inv_quantum);
	const WeldKey kb = weld_key(p_b, p_inv_quantum);
	const WeldKey kc = weld_key(p_c, p_inv_quantum);
	if (ka == kb || kb == kc || kc == ka) {
		r_new = 0;
		return false;
	}
	r_new = (p_map.find(ka) == p_map.end() ? 1 : 0) + (p_map.find(kb) == p_map.end() ? 1 : 0) + (p_map.find(kc) == p_map.end() ? 1 : 0);
	return true;
}

int32_t intern_vertex(WeldMap &r_map, std::vector<OccluderVec3> &r_vertices, const OccluderVec3 &p_v, float p_inv_quantum) {
	if (p_inv_quantum <= 0.0f) {
		const int32_t next = int32_t(r_vertices.size());
		r_vertices.push_back(p_v);
		return next;
	}
	const WeldKey key = weld_key(p_v, p_inv_quantum);
	const auto it = r_map.find(key);
	if (it != r_map.end()) {
		return it->second;
	}
	const int32_t idx = int32_t(r_vertices.size());
	r_vertices.push_back(p_v);
	r_map[key] = idx;
	return idx;
}

void append_int(std::string &r_out, int32_t p_value) {
	char buf[16];
	const int len = std::snprintf(buf, sizeof(buf), "%d", int(p_value));
	r_out.append(buf, size_t(len));
}

} // namespace

void occluder_add_terrain_shell(const float *p_heights, int p_cols, int p_rows, float p_cell_size, int p_stride, std::vector<OccluderVec3> &r_corners) {
	if (p_rows < 2 || p_cols < 2 || p_stride < 1) {
		return;
	}
	float min_h = std::numeric_limits<float>::max();
	float max_h = std::numeric_limits<float>::lowest();
	for (int y = 0; y < p_rows; y++) {
		for (int x = 0; x < p_cols; x++) {
			const float h = p_heights[size_t(x) * size_t(p_rows) + size_t(y)];
			if (h < min_h) {
				min_h = h;
			}
			if (h > max_h) {
				max_h = h;
			}
		}
	}
	if (max_h - min_h < OCCLUDER_TERRAIN_RELIEF_THRESHOLD) {
		return;
	}
	const float step_x = p_cell_size / float(p_cols - 1);
	const float step_z = p_cell_size / float(p_rows - 1);
	const float bias = OCCLUDER_TERRAIN_VERTICAL_BIAS;
	auto height_at = [&](int p_x, int p_y) { return p_heights[size_t(p_x) * size_t(p_rows) + size_t(p_y)] + bias; };
	for (int y = 0; y < p_rows - 1; y += p_stride) {
		const int y1 = std::min(y + p_stride, p_rows - 1);
		for (int x = 0; x < p_cols - 1; x += p_stride) {
			const int x1 = std::min(x + p_stride, p_cols - 1);
			const OccluderVec3 p00{ float(x) * step_x, height_at(x, y), float(-y) * step_z };
			const OccluderVec3 p10{ float(x1) * step_x, height_at(x1, y), float(-y) * step_z };
			const OccluderVec3 p01{ float(x) * step_x, height_at(x, y1), float(-y1) * step_z };
			const OccluderVec3 p11{ float(x1) * step_x, height_at(x1, y1), float(-y1) * step_z };
			r_corners.push_back(p00);
			r_corners.push_back(p10);
			r_corners.push_back(p11);
			r_corners.push_back(p00);
			r_corners.push_back(p11);
			r_corners.push_back(p01);
		}
	}
}

ExteriorOccluderMesh occluder_build(const std::vector<OccluderVec3> &p_corners, int p_max_triangles, int p_max_vertices, float p_min_triangle_area, float p_weld_quantum) {
	ExteriorOccluderMesh mesh;
	const int raw_tri_count = int(p_corners.size() / 3);
	if (raw_tri_count < OCCLUDER_MIN_TRIANGLES_TO_EMIT || p_max_triangles <= 0 || p_max_vertices < 3) {
		return mesh;
	}
	const std::vector<Candidate> candidates = select_candidates(p_corners, raw_tri_count, p_max_triangles, p_min_triangle_area);
	if (int(candidates.size()) < OCCLUDER_MIN_TRIANGLES_TO_EMIT) {
		return mesh;
	}

	const float inv_quantum = std::isfinite(p_weld_quantum) && p_weld_quantum > 0.0f ? 1.0f / p_weld_quantum : 0.0f;
	WeldMap vertex_map;
	vertex_map.reserve(size_t(std::min(int(candidates.size()) * 2, p_max_vertices)));
	std::vector<OccluderVec3> vertices;
	std::vector<int32_t> indices;
	vertices.reserve(size_t(std::min(int(candidates.size()) * 2, p_max_vertices)));
	indices.reserve(candidates.size() * 3);

	for (const Candidate &cand : candidates) {
		const OccluderVec3 &a = p_corners[size_t(cand.tri) * 3];
		const OccluderVec3 &b = p_corners[size_t(cand.tri) * 3 + 1];
		const OccluderVec3 &c = p_corners[size_t(cand.tri) * 3 + 2];
		int new_verts = 0;
		if (!measure_added_verts(vertex_map, a, b, c, inv_quantum, new_verts)) {
			continue;
		}
		if (int(vertices.size()) + new_verts > p_max_vertices) {
			break;
		}
		const int32_t ia = intern_vertex(vertex_map, vertices, a, inv_quantum);
		const int32_t ib = intern_vertex(vertex_map, vertices, b, inv_quantum);
		const int32_t ic = intern_vertex(vertex_map, vertices, c, inv_quantum);
		if (ia == ib || ib == ic || ic == ia) {
			continue;
		}
		indices.push_back(ia);
		indices.push_back(ib);
		indices.push_back(ic);
	}

	if (int(indices.size() / 3) >= OCCLUDER_MIN_TRIANGLES_TO_EMIT) {
		mesh.vertices = std::move(vertices);
		mesh.indices = std::move(indices);
	}
	return mesh;
}

static int occluder_round_digits(char (&r_digits)[8], int p_pos, int &r_scale) {
	if (p_pos < 0) {
		return 0;
	}
	if (p_pos >= 7 || r_digits[p_pos] < '5') {
		return std::min(p_pos, 7);
	}
	int i = p_pos;
	while (i > 0 && r_digits[i - 1] == '9') {
		i--;
	}
	if (i > 0) {
		r_digits[i - 1]++;
		return i;
	}
	r_scale++;
	r_digits[0] = '1';
	return 1;
}

static void occluder_append_decimal(std::string &r_out, const char (&p_digits)[8], int p_count, int p_scale) {
	if (p_scale > 0) {
		for (int k = 0; k < p_scale; k++) {
			r_out.push_back(k < p_count ? p_digits[k] : '0');
		}
	} else {
		r_out.push_back('0');
	}
	char frac[3];
	int frac_len = 0;
	for (int k = 0; k < 3; k++) {
		const int idx = p_scale + k;
		frac[k] = idx >= 0 && idx < p_count ? p_digits[idx] : '0';
		if (frac[k] != '0') {
			frac_len = k + 1;
		}
	}
	if (frac_len > 0) {
		r_out.push_back('.');
		r_out.append(frac, size_t(frac_len));
	}
}

// C# `float.ToString("0.###", InvariantCulture)`: 7 significant digits, then half-up at the third decimal; a zero result keeps the sign of a negative input ("-0").
std::string occluder_format_float(float p_value) {
	if (!std::isfinite(p_value)) {
		return "0";
	}
	if (p_value == 0.0f) {
		return std::signbit(p_value) ? "-0" : "0";
	}
	char buf[40];
	std::snprintf(buf, sizeof(buf), "%.6e", double(p_value));
	const bool negative = buf[0] == '-';
	const char *p = buf + (negative ? 1 : 0);
	char digits[8] = { p[0], p[2], p[3], p[4], p[5], p[6], p[7], '\0' };
	int scale = std::atoi(std::strchr(p, 'e') + 1) + 1;
	int count = occluder_round_digits(digits, scale + 3, scale);
	while (count > 0 && digits[count - 1] == '0') {
		count--;
	}
	if (count == 0) {
		return negative ? "-0" : "0";
	}
	std::string out;
	if (negative) {
		out.push_back('-');
	}
	occluder_append_decimal(out, digits, count, scale);
	return out;
}

std::string occluder_format_sub_resource(const ExteriorOccluderMesh &p_mesh, const std::string &p_id) {
	std::string out;
	out.reserve(p_mesh.vertices.size() * 24 + p_mesh.indices.size() * 6 + 128);
	out.append("[sub_resource type=\"ArrayOccluder3D\" id=\"");
	out.append(p_id);
	out.append("\"]\nvertices = PackedVector3Array(");
	for (size_t i = 0; i < p_mesh.vertices.size(); i++) {
		if (i > 0) {
			out.append(", ");
		}
		const OccluderVec3 &v = p_mesh.vertices[i];
		out.append(occluder_format_float(v.x));
		out.append(", ");
		out.append(occluder_format_float(v.y));
		out.append(", ");
		out.append(occluder_format_float(v.z));
	}
	out.append(")\nindices = PackedInt32Array(");
	for (size_t i = 0; i < p_mesh.indices.size(); i++) {
		if (i > 0) {
			out.append(", ");
		}
		append_int(out, p_mesh.indices[i]);
	}
	out.append(")\n\n");
	return out;
}

namespace {

Dictionary make_error(const char *p_message) {
	Dictionary result;
	result["ok"] = false;
	result["error"] = String(p_message);
	return result;
}

} // namespace

Dictionary build_exterior_occluder_v1(const Dictionary &p_spec) {
	if (p_spec.get("corners", Variant()).get_type() != Variant::PACKED_FLOAT32_ARRAY) {
		return make_error("corners PackedFloat32Array is required");
	}
	const PackedFloat32Array corner_floats = p_spec.get("corners", PackedFloat32Array());
	if (corner_floats.size() % 9 != 0) {
		return make_error("corners must hold whole triangles of xyz floats");
	}
	std::vector<OccluderVec3> corners(size_t(corner_floats.size() / 3));
	const float *src = corner_floats.ptr();
	for (size_t i = 0; i < corners.size(); i++) {
		corners[i] = { src[i * 3], src[i * 3 + 1], src[i * 3 + 2] };
	}

	if (p_spec.has("heights")) {
		if (p_spec.get("heights", Variant()).get_type() != Variant::PACKED_FLOAT32_ARRAY) {
			return make_error("heights must be a PackedFloat32Array");
		}
		const PackedFloat32Array heights = p_spec.get("heights", PackedFloat32Array());
		const int cols = p_spec.get("heights_cols", 0);
		const int rows = p_spec.get("heights_rows", 0);
		if (cols < 0 || rows < 0 || int64_t(cols) * int64_t(rows) != int64_t(heights.size())) {
			return make_error("heights size does not match heights_cols * heights_rows");
		}
		occluder_add_terrain_shell(heights.ptr(), cols, rows, float(double(p_spec.get("cell_size", 0.0))), int(p_spec.get("terrain_stride", 1)), corners);
	}

	const ExteriorOccluderMesh mesh = occluder_build(corners);
	Dictionary result;
	result["ok"] = true;
	if (mesh.triangle_count() < OCCLUDER_MIN_TRIANGLES_TO_EMIT) {
		result["triangles"] = 0;
		result["text"] = String();
		return result;
	}
	const CharString id = String(p_spec.get("sub_resource_id", "ExteriorOccluder_0")).utf8();
	result["triangles"] = mesh.triangle_count();
	result["text"] = String::utf8(occluder_format_sub_resource(mesh, std::string(id.get_data(), size_t(id.length()))).c_str());
	return result;
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::build_exterior_occluder_v1(const Dictionary &p_spec) {
	return GardenBaker::build_exterior_occluder_v1(p_spec);
}
