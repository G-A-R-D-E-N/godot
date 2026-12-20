/**************************************************************************/
/*  baker_air_pockets_core.cpp                                            */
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

float GroundGrid::height_at(float p_x, float p_z) const {
	const float gx = std::clamp(p_x / step, 0.0f, static_cast<float>(quads));
	const float gy = std::clamp(-p_z / step, 0.0f, static_cast<float>(quads));
	const int xi = std::clamp(static_cast<int>(gx), 0, quads - 1);
	const int yi = std::clamp(static_cast<int>(gy), 0, quads - 1);
	const float fx = gx - static_cast<float>(xi);
	const float fy = gy - static_cast<float>(yi);
	const size_t n = static_cast<size_t>(quads) + 1;
	auto at = [&](int p_ix, int p_iy) { return heights[static_cast<size_t>(p_ix) * n + static_cast<size_t>(p_iy)]; };
	float a, b, c, s, t;
	if (fx + fy <= 1.0f) {
		a = at(xi, yi);
		b = at(xi + 1, yi);
		c = at(xi, yi + 1);
		s = fx;
		t = fy;
	} else {
		a = at(xi + 1, yi + 1);
		b = at(xi, yi + 1);
		c = at(xi + 1, yi);
		s = 1.0f - fx;
		t = 1.0f - fy;
	}
	return a + (b - a) * s + (c - a) * t;
}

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

void flood(const Finder &p_f, std::vector<uint8_t> &r_cells, std::vector<int32_t> &r_queue, uint8_t p_wall, uint8_t p_mark) {
	int64_t head = 0;
	int64_t tail = 0;
	const int blocked = p_wall | p_mark;
	const int nx = p_f.nx;
	auto seed = [&](int64_t i) {
		if ((r_cells[static_cast<size_t>(i)] & blocked) != 0) {
			return;
		}
		const int64_t row = i - i % nx;
		while (i > row && (r_cells[static_cast<size_t>(i - 1)] & blocked) == 0) {
			i--;
		}
		r_queue[static_cast<size_t>(tail++)] = static_cast<int32_t>(i);
		do {
			r_cells[static_cast<size_t>(i++)] |= p_mark;
		} while (i < row + nx && (r_cells[static_cast<size_t>(i)] & blocked) == 0);
	};
	for (int z = 0; z < p_f.nz; z++) {
		for (int y = 0; y < p_f.ny; y++) {
			seed(p_f.index(0, y, z));
			seed(p_f.index(nx - 1, y, z));
		}
	}
	for (int z = 0; z < p_f.nz; z++) {
		for (int x = 0; x < nx; x++) {
			seed(p_f.index(x, 0, z));
			seed(p_f.index(x, p_f.ny - 1, z));
		}
	}
	for (int y = 0; y < p_f.ny; y++) {
		for (int x = 0; x < nx; x++) {
			seed(p_f.index(x, y, 0));
			seed(p_f.index(x, y, p_f.nz - 1));
		}
	}
	const int64_t slice = static_cast<int64_t>(nx) * p_f.ny;
	const int64_t total = static_cast<int64_t>(r_cells.size());
	while (head < tail) {
		const int64_t start = r_queue[static_cast<size_t>(head++)];
		const int64_t row = start / nx;
		const int y = static_cast<int>(row % p_f.ny);
		const int64_t end = (row + 1) * nx;
		for (int64_t i = start; i < end && (r_cells[static_cast<size_t>(i)] & p_mark) != 0; i++) {
			if (y > 0) {
				seed(i - nx);
			}
			if (y < p_f.ny - 1) {
				seed(i + nx);
			}
			if (i >= slice) {
				seed(i - slice);
			}
			if (i < total - slice) {
				seed(i + slice);
			}
		}
	}
}

std::vector<Region> find_regions(const Finder &p_f, std::vector<uint8_t> &r_cells, std::vector<int32_t> &r_queue) {
	std::vector<Region> regions;
	int64_t tail = 0;
	const int64_t slice = static_cast<int64_t>(p_f.nx) * p_f.ny;
	const uint8_t skip = k_closed | k_outside_closed | k_visited;
	auto visit = [&](int64_t j) {
		if ((r_cells[static_cast<size_t>(j)] & skip) != 0) {
			return;
		}
		r_cells[static_cast<size_t>(j)] |= k_visited;
		r_queue[static_cast<size_t>(tail++)] = static_cast<int32_t>(j);
	};
	const int64_t total = static_cast<int64_t>(r_cells.size());
	for (int64_t start = 0; start < total; start++) {
		if ((r_cells[static_cast<size_t>(start)] & skip) != 0) {
			continue;
		}
		int64_t head = 0;
		tail = 0;
		bool open = false;
		visit(start);
		while (head < tail) {
			const int64_t i = r_queue[static_cast<size_t>(head++)];
			if ((r_cells[static_cast<size_t>(i)] & k_outside_open) != 0) {
				open = true;
			}
			const int x = static_cast<int>(i % p_f.nx);
			const int y = static_cast<int>(i / p_f.nx % p_f.ny);
			const int z = static_cast<int>(i / slice);
			if (x > 0) {
				visit(i - 1);
			}
			if (x < p_f.nx - 1) {
				visit(i + 1);
			}
			if (y > 0) {
				visit(i - p_f.nx);
			}
			if (y < p_f.ny - 1) {
				visit(i + p_f.nx);
			}
			if (z > 0) {
				visit(i - slice);
			}
			if (z < p_f.nz - 1) {
				visit(i + slice);
			}
		}
		if (p_f.core_volume(tail) < p_f.params.min_core_volume) {
			continue;
		}
		Region region;
		region.core.assign(r_queue.begin(), r_queue.begin() + tail);
		region.open = open;
		regions.push_back(std::move(region));
	}
	return regions;
}

} // namespace

bool find_air_pockets(const SceneInput &p_scene, const Params &p_params, const GroundGrid &p_ground, const ParallelFor &p_parallel, Result &r_result) {
	r_result = Result();
	if (!(p_params.cell_size > 0.0) || !std::isfinite(p_params.cell_size) || !(p_params.opening_size > 0.0) || !(p_params.vertical_opening_size > 0.0)) {
		return false;
	}
	const Vec3f &p_min = p_scene.min;
	const Vec3f extent = Vec3f::vmax(p_scene.max - p_min, { 1e-3f, 1e-3f, 1e-3f });
	if (!extent.is_finite()) {
		return false;
	}
	Finder f(p_params, p_ground, p_parallel);
	double used = p_params.cell_size;
	while (std::ceil(extent.x / used) * std::ceil(extent.y / used) * std::ceil(extent.z / used) > static_cast<double>(p_params.max_cells)) {
		used *= 1.25;
	}
	f.h = used;
	f.nx = std::max(1, static_cast<int>(std::ceil(extent.x / used)));
	f.ny = std::max(1, static_cast<int>(std::ceil(extent.y / used)));
	f.nz = std::max(1, static_cast<int>(std::ceil(extent.z / used)));
	f.radius = std::max(1, static_cast<int>(std::nearbyint(p_params.opening_size / (2.0 * used))));
	f.radius_y = std::max(1, static_cast<int>(std::nearbyint(p_params.vertical_opening_size / (2.0 * used))));
	r_result.nx = f.nx;
	r_result.ny = f.ny;
	r_result.nz = f.nz;
	r_result.radius = f.radius;
	r_result.radius_y = f.radius_y;
	r_result.used_cell_size = used;

	std::vector<uint8_t> cells(static_cast<size_t>(f.nx) * static_cast<size_t>(f.ny) * static_cast<size_t>(f.nz), 0);
	voxelize(f, p_scene.corners, p_min, cells);
	fill_ground(f, p_min, cells);
	dilate(f, cells);
	std::vector<int32_t> queue(cells.size());
	flood(f, cells, queue, k_closed, k_outside_closed);
	flood(f, cells, queue, k_solid, k_outside_open);
	const std::vector<Region> regions = find_regions(f, cells, queue);
	queue = std::vector<int32_t>();
	r_result.region_count = static_cast<int64_t>(regions.size());
	if (p_params.keep_cells) {
		r_result.cells = cells;
	}
	if (regions.empty()) {
		return true;
	}
	fit_regions(f, regions, p_scene, r_result.pockets);
	return true;
}

} // namespace apocket
} // namespace GardenBaker
