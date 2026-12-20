/**************************************************************************/
/*  baker_air_pockets_voxel.cpp                                           */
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


#include "baker_air_pockets_internal.h"

#include <algorithm>
#include <cmath>

namespace GardenBaker {
namespace apocket {

using namespace gocc_detail;

bool triangle_box_overlap(const Vec3f &p_center, const Vec3f &p_half, const Vec3f &p_a, const Vec3f &p_b, const Vec3f &p_c) {
	const Vec3f v0 = p_a - p_center;
	const Vec3f v1 = p_b - p_center;
	const Vec3f v2 = p_c - p_center;
	if (std::max(v0.x, std::max(v1.x, v2.x)) < -p_half.x || std::min(v0.x, std::min(v1.x, v2.x)) > p_half.x) {
		return false;
	}
	if (std::max(v0.y, std::max(v1.y, v2.y)) < -p_half.y || std::min(v0.y, std::min(v1.y, v2.y)) > p_half.y) {
		return false;
	}
	if (std::max(v0.z, std::max(v1.z, v2.z)) < -p_half.z || std::min(v0.z, std::min(v1.z, v2.z)) > p_half.z) {
		return false;
	}
	const Vec3f e0 = v1 - v0;
	const Vec3f e1 = v2 - v1;
	const Vec3f e2 = v0 - v2;
	const Vec3f normal = e0.cross(e1);
	const float reach = p_half.x * std::fabs(normal.x) + p_half.y * std::fabs(normal.y) + p_half.z * std::fabs(normal.z);
	if (std::fabs(normal.dot(v0)) > reach) {
		return false;
	}
	const Vec3f edges[3] = { e0, e1, e2 };
	const Vec3f units[3] = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
	for (const Vec3f &edge : edges) {
		for (const Vec3f &unit : units) {
			const Vec3f axis = unit.cross(edge);
			if (axis.len_sq() < 1e-12f) {
				continue;
			}
			const float q0 = v0.dot(axis);
			const float q1 = v1.dot(axis);
			const float q2 = v2.dot(axis);
			const float r = p_half.x * std::fabs(axis.x) + p_half.y * std::fabs(axis.y) + p_half.z * std::fabs(axis.z);
			if (std::min(q0, std::min(q1, q2)) > r || std::max(q0, std::max(q1, q2)) < -r) {
				return false;
			}
		}
	}
	return true;
}

namespace {

int floor_to_int(float p_v) {
	const double f = std::floor(static_cast<double>(p_v));
	if (!(f > -2e9)) {
		return -2000000000;
	}
	return f > 2e9 ? 2000000000 : static_cast<int>(f);
}

int ceil_to_int(float p_v) {
	const double f = std::ceil(static_cast<double>(p_v));
	if (!(f > -2e9)) {
		return -2000000000;
	}
	return f > 2e9 ? 2000000000 : static_cast<int>(f);
}

struct TriBox {
	int x0, x1, y0, y1, z0, z1;
	Vec3f a, b, c;
};

void mark_tri_cells(const Finder &p_f, const TriBox &p_box, int p_z0, int p_z1, std::vector<uint8_t> &r_cells) {
	const float h = static_cast<float>(p_f.h);
	const Vec3f half = { 0.5f * h, 0.5f * h, 0.5f * h };
	for (int z = p_z0; z <= p_z1; z++) {
		for (int y = p_box.y0; y <= p_box.y1; y++) {
			for (int x = p_box.x0; x <= p_box.x1; x++) {
				const size_t i = static_cast<size_t>(p_f.index(x, y, z));
				if ((r_cells[i] & k_solid) != 0) {
					continue;
				}
				const Vec3f center = { (static_cast<float>(x) + 0.5f) * h, (static_cast<float>(y) + 0.5f) * h, (static_cast<float>(z) + 0.5f) * h };
				if (triangle_box_overlap(center, half, p_box.a, p_box.b, p_box.c)) {
					r_cells[i] = k_solid;
				}
			}
		}
	}
}

} // namespace

void voxelize(const Finder &p_f, const std::vector<Vec3f> &p_corners, const Vec3f &p_min, std::vector<uint8_t> &r_cells) {
	const float h = static_cast<float>(p_f.h);
	const size_t tri_count = p_corners.size() / 3;
	std::vector<TriBox> boxes(tri_count);
	for (size_t t = 0; t < tri_count; t++) {
		TriBox &box = boxes[t];
		box.a = p_corners[t * 3] - p_min;
		box.b = p_corners[t * 3 + 1] - p_min;
		box.c = p_corners[t * 3 + 2] - p_min;
		const Vec3f lo = Vec3f::vmin(box.a, Vec3f::vmin(box.b, box.c));
		const Vec3f hi = Vec3f::vmax(box.a, Vec3f::vmax(box.b, box.c));
		box.x0 = std::max(0, floor_to_int(lo.x / h));
		box.x1 = std::min(p_f.nx - 1, floor_to_int(hi.x / h));
		box.y0 = std::max(0, floor_to_int(lo.y / h));
		box.y1 = std::min(p_f.ny - 1, floor_to_int(hi.y / h));
		box.z0 = std::max(0, floor_to_int(lo.z / h));
		box.z1 = std::min(p_f.nz - 1, floor_to_int(hi.z / h));
	}
	const bool wide = tri_count >= static_cast<size_t>(k_parallel_tri_threshold);
	const int slabs = wide ? std::min(p_f.nz, 64) : 1;
	p_f.run(slabs, wide, [&](int64_t p_slab) {
		const int zs = static_cast<int>(p_slab * p_f.nz / slabs);
		const int ze = static_cast<int>((p_slab + 1) * p_f.nz / slabs);
		for (const TriBox &box : boxes) {
			const int z0 = std::max(box.z0, zs);
			const int z1 = std::min(box.z1, ze - 1);
			mark_tri_cells(p_f, box, z0, z1, r_cells);
		}
	});
}

void fill_ground(const Finder &p_f, const Vec3f &p_min, std::vector<uint8_t> &r_cells) {
	if (!p_f.ground.enabled()) {
		return;
	}
	const float h = static_cast<float>(p_f.h);
	p_f.run(p_f.nz, true, [&](int64_t p_z) {
		const int z = static_cast<int>(p_z);
		for (int x = 0; x < p_f.nx; x++) {
			const float g = p_f.ground.height_at(p_min.x + (static_cast<float>(x) + 0.5f) * h, p_min.z + (static_cast<float>(z) + 0.5f) * h);
			const int top = std::min(p_f.ny, ceil_to_int((g - p_min.y) / h - 0.5f));
			for (int y = 0; y < top; y++) {
				r_cells[static_cast<size_t>(p_f.index(x, y, z))] |= k_solid;
			}
		}
	});
}

namespace {

void dilate_pass(const Finder &p_f, const std::vector<uint8_t> &p_in, std::vector<uint8_t> &r_out, int p_length, int p_stride, int p_r) {
	const int64_t lines = static_cast<int64_t>(p_in.size()) / p_length;
	p_f.run(lines, lines >= k_parallel_line_threshold, [&](int64_t p_line) {
		const int64_t start = p_line % p_stride + p_line / p_stride * p_stride * p_length;
		int count = 0;
		for (int k = 0; k < std::min(p_r, p_length); k++) {
			count += p_in[static_cast<size_t>(start + static_cast<int64_t>(k) * p_stride)];
		}
		for (int k = 0; k < p_length; k++) {
			if (k + p_r < p_length) {
				count += p_in[static_cast<size_t>(start + static_cast<int64_t>(k + p_r) * p_stride)];
			}
			if (k - p_r - 1 >= 0) {
				count -= p_in[static_cast<size_t>(start + static_cast<int64_t>(k - p_r - 1) * p_stride)];
			}
			r_out[static_cast<size_t>(start + static_cast<int64_t>(k) * p_stride)] = count > 0 ? 1 : 0;
		}
	});
}

} // namespace

void dilate(const Finder &p_f, std::vector<uint8_t> &r_cells) {
	const size_t len = r_cells.size();
	std::vector<uint8_t> buf_a(len);
	std::vector<uint8_t> buf_b(len);
	const int64_t slice = static_cast<int64_t>(p_f.nx) * p_f.ny;
	p_f.run(p_f.nz, true, [&](int64_t p_z) {
		for (int64_t i = p_z * slice; i < (p_z + 1) * slice; i++) {
			buf_a[static_cast<size_t>(i)] = r_cells[static_cast<size_t>(i)] & k_solid;
		}
	});
	dilate_pass(p_f, buf_a, buf_b, p_f.nx, 1, p_f.radius);
	dilate_pass(p_f, buf_b, buf_a, p_f.ny, p_f.nx, p_f.radius_y);
	dilate_pass(p_f, buf_a, buf_b, p_f.nz, p_f.nx * p_f.ny, p_f.radius);
	p_f.run(p_f.nz, true, [&](int64_t p_z) {
		for (int64_t i = p_z * slice; i < (p_z + 1) * slice; i++) {
			if (buf_b[static_cast<size_t>(i)] != 0) {
				r_cells[static_cast<size_t>(i)] |= k_closed;
			}
		}
	});
}

} // namespace apocket
} // namespace GardenBaker
