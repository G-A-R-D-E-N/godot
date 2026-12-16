/**************************************************************************/
/*  baker_nif_skycover.h                                                  */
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

#include "core/math/aabb.h"
#include "core/math/vector3.h"
#include "core/variant/variant.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace GardenBaker {

// Exact port of OpenCommonwealth.Services.SkyCover.
struct SkyCoverSurfaceInput {
	const PackedVector3Array *verts = nullptr;
	const PackedInt32Array *tris = nullptr;
	const PackedVector3Array *normals = nullptr;
	bool opaque = false;
	bool alpha_tested = false;
	bool two_sided = false;
	bool is_glass_texture = false;
};

namespace sky_cover_detail {

constexpr double MAX_PLANARITY = 0.01;
constexpr double MIN_FACING = 0.95;
constexpr double MIN_GLASS_GAP = -0.02;
constexpr double MAX_GLASS_GAP = 0.5;
constexpr double MIN_OVERLAP = 0.5;
constexpr double SLAB_DEPTH = 0.4;
constexpr double MAX_LID_HEIGHT = 1.0;
constexpr double MIN_COVER_LIFT = 0.05;
constexpr double SLAB_COVERED = 0.5;
constexpr int SAMPLES = 16;

struct DescribedShape {
	bool valid = false;
	AABB box;
	Vector3 normal;
	double planarity = std::numeric_limits<double>::max();
	bool flat() const { return planarity < MAX_PLANARITY; }
};

inline bool tri_in_range(const int32_t *p_tri, int64_t p_vertex_count) {
	return p_tri[0] >= 0 && p_tri[1] >= 0 && p_tri[2] >= 0 &&
			p_tri[0] < p_vertex_count && p_tri[1] < p_vertex_count && p_tri[2] < p_vertex_count;
}

inline double overlap_xz(const AABB &p_p, const AABB &p_g) {
	const double ox = std::max(0.0, static_cast<double>(std::min(p_p.get_end().x, p_g.get_end().x) - std::max(p_p.position.x, p_g.position.x)));
	const double oz = std::max(0.0, static_cast<double>(std::min(p_p.get_end().z, p_g.get_end().z) - std::max(p_p.position.z, p_g.position.z)));
	return ox * oz / std::max(1e-6, static_cast<double>(p_p.size.x) * static_cast<double>(p_p.size.z));
}

inline double height_at(const Vector3 &p_a, const Vector3 &p_b, const Vector3 &p_c, double p_x, double p_z) {
	const double d = static_cast<double>(p_b.z - p_c.z) * static_cast<double>(p_a.x - p_c.x) +
			static_cast<double>(p_c.x - p_b.x) * static_cast<double>(p_a.z - p_c.z);
	if (std::fabs(d) < 1e-12) {
		return std::numeric_limits<double>::quiet_NaN();
	}
	const double u = (static_cast<double>(p_b.z - p_c.z) * (p_x - static_cast<double>(p_c.x)) +
							 static_cast<double>(p_c.x - p_b.x) * (p_z - static_cast<double>(p_c.z))) /
			d;
	const double v = (static_cast<double>(p_c.z - p_a.z) * (p_x - static_cast<double>(p_c.x)) +
							 static_cast<double>(p_a.x - p_c.x) * (p_z - static_cast<double>(p_c.z))) /
			d;
	const double w = 1.0 - u - v;
	constexpr double EPS = -1e-6;
	if (u < EPS || v < EPS || w < EPS) {
		return std::numeric_limits<double>::quiet_NaN();
	}
	return u * static_cast<double>(p_a.y) + v * static_cast<double>(p_b.y) + w * static_cast<double>(p_c.y);
}

inline DescribedShape describe(const SkyCoverSurfaceInput &p_s) {
	DescribedShape out;
	if (p_s.verts == nullptr || p_s.tris == nullptr || p_s.verts->is_empty() || p_s.tris->size() < 3) {
		return out;
	}
	out.valid = true;
	const Vector3 *vp = p_s.verts->ptr();
	const int64_t vc = p_s.verts->size();
	out.box = AABB(vp[0], Vector3());
	Vector3 centroid;
	for (int64_t i = 0; i < vc; i++) {
		out.box.expand_to(vp[i]);
		centroid += vp[i];
	}
	centroid /= static_cast<real_t>(vc);

	const int32_t *tp = p_s.tris->ptr();
	const int64_t tc = p_s.tris->size();
	Vector3 sum;
	for (int64_t i = 0; i + 2 < tc; i += 3) {
		if (!tri_in_range(tp + i, vc)) {
			continue;
		}
		sum += (vp[tp[i + 1]] - vp[tp[i]]).cross(vp[tp[i + 2]] - vp[tp[i]]);
	}
	Vector3 facing;
	if (p_s.normals != nullptr) {
		const Vector3 *np = p_s.normals->ptr();
		for (int64_t i = 0; i < p_s.normals->size(); i++) {
			facing += np[i];
		}
	}
	if (sum.dot(facing) < 0) {
		sum = -sum;
	}
	if (sum.length_squared() == 0) {
		return out;
	}
	out.normal = sum.normalized();
	double max_p = 0.0;
	for (int64_t i = 0; i < vc; i++) {
		max_p = std::max(max_p, std::fabs(static_cast<double>((vp[i] - centroid).dot(out.normal))));
	}
	out.planarity = max_p;
	return out;
}

inline double covered_fraction(
		size_t p_plate_idx,
		const std::vector<SkyCoverSurfaceInput> &p_surfs,
		const std::vector<DescribedShape> &p_shapes) {
	struct FlatTri {
		Vector3 a, b, c;
	};
	std::vector<FlatTri> flat;
	for (size_t i = 0; i < p_surfs.size(); i++) {
		if (i == p_plate_idx || !p_shapes[i].valid || !p_surfs[i].opaque) {
			continue;
		}
		const Vector3 *vp = p_surfs[i].verts->ptr();
		const int64_t vc = p_surfs[i].verts->size();
		const int32_t *tp = p_surfs[i].tris->ptr();
		for (int64_t t = 0; t + 2 < p_surfs[i].tris->size(); t += 3) {
			if (!tri_in_range(tp + t, vc)) {
				continue;
			}
			const Vector3 n = (vp[tp[t + 1]] - vp[tp[t]]).cross(vp[tp[t + 2]] - vp[tp[t]]);
			if (n.length_squared() > 0 && std::fabs(static_cast<double>(n.normalized().y)) > 0.3) {
				flat.push_back({ vp[tp[t]], vp[tp[t + 1]], vp[tp[t + 2]] });
			}
		}
	}
	const DescribedShape &plate = p_shapes[p_plate_idx];
	const Vector3 *pv = p_surfs[p_plate_idx].verts->ptr();
	const int64_t pvc = p_surfs[p_plate_idx].verts->size();
	const int32_t *pt = p_surfs[p_plate_idx].tris->ptr();
	const int64_t ptc = p_surfs[p_plate_idx].tris->size();
	int inside = 0, hit = 0;
	for (int ix = 0; ix < SAMPLES; ix++) {
		for (int iz = 0; iz < SAMPLES; iz++) {
			const double x = static_cast<double>(plate.box.position.x) + (ix + 0.5) / SAMPLES * static_cast<double>(plate.box.size.x);
			const double z = static_cast<double>(plate.box.position.z) + (iz + 0.5) / SAMPLES * static_cast<double>(plate.box.size.z);
			double py = std::numeric_limits<double>::quiet_NaN();
			for (int64_t t = 0; t + 2 < ptc && std::isnan(py); t += 3) {
				if (!tri_in_range(pt + t, pvc)) {
					continue;
				}
				py = height_at(pv[pt[t]], pv[pt[t + 1]], pv[pt[t + 2]], x, z);
			}
			if (std::isnan(py)) {
				continue;
			}
			inside++;
			for (const FlatTri &ft : flat) {
				const double y = height_at(ft.a, ft.b, ft.c, x, z);
				if (!std::isnan(y) && y > py + MIN_COVER_LIFT && y <= py + SLAB_DEPTH) {
					hit++;
					break;
				}
			}
		}
	}
	return inside == 0 ? 0.0 : static_cast<double>(hit) / static_cast<double>(inside);
}

inline bool is_plate(const SkyCoverSurfaceInput &p_s, const DescribedShape &p_d) {
	return p_d.valid && p_s.opaque && !p_s.two_sided && p_d.flat() && static_cast<double>(p_d.normal.y) < -MIN_FACING;
}

inline bool is_glass_under(const SkyCoverSurfaceInput &p_gs, const DescribedShape &p_gd, const DescribedShape &p_plate) {
	if (!p_gd.valid || !p_gs.alpha_tested || !p_gs.is_glass_texture) {
		return false;
	}
	const double gap = static_cast<double>(p_plate.box.position.y - p_gd.box.get_end().y);
	return gap >= MIN_GLASS_GAP && gap <= MAX_GLASS_GAP && overlap_xz(p_plate.box, p_gd.box) >= MIN_OVERLAP;
}

inline bool is_lid(const SkyCoverSurfaceInput &p_s, const DescribedShape &p_d, const DescribedShape &p_plate) {
	if (!p_d.valid || !p_s.opaque || p_s.two_sided || !p_d.flat() || static_cast<double>(p_d.normal.y) <= MIN_FACING) {
		return false;
	}
	const double lift = static_cast<double>(p_d.box.position.y - p_plate.box.get_end().y);
	return lift > SLAB_DEPTH && lift <= MAX_LID_HEIGHT && overlap_xz(p_plate.box, p_d.box) >= MIN_OVERLAP;
}

} // namespace sky_cover_detail

inline std::vector<uint8_t> find_sky_cover_flags(const std::vector<SkyCoverSurfaceInput> &p_surfs) {
	using namespace sky_cover_detail;
	std::vector<uint8_t> found(p_surfs.size(), 0);
	bool any_glass = false;
	for (const SkyCoverSurfaceInput &s : p_surfs) {
		any_glass |= (s.alpha_tested && s.is_glass_texture);
	}
	if (!any_glass) {
		return found;
	}
	std::vector<DescribedShape> shapes(p_surfs.size());
	for (size_t i = 0; i < p_surfs.size(); i++) {
		shapes[i] = describe(p_surfs[i]);
	}
	for (size_t p = 0; p < shapes.size(); p++) {
		if (!is_plate(p_surfs[p], shapes[p])) {
			continue;
		}
		bool under = false;
		for (size_t g = 0; g < shapes.size() && !under; g++) {
			under = is_glass_under(p_surfs[g], shapes[g], shapes[p]);
		}
		if (!under || covered_fraction(p, p_surfs, shapes) >= SLAB_COVERED) {
			continue;
		}
		found[p] = 1;
		for (size_t l = 0; l < shapes.size(); l++) {
			if (l != p && is_lid(p_surfs[l], shapes[l], shapes[p])) {
				found[l] = 1;
			}
		}
	}
	return found;
}

} // namespace GardenBaker
