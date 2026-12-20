/**************************************************************************/
/*  baker_air_pockets_fit.cpp                                             */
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
#include <climits>
#include <cmath>

namespace GardenBaker {
namespace apocket {

using namespace gocc_detail;

namespace {

struct WallFacet {
	Vec3f lo;
	Vec3f hi;
	double cos = 0.0;
	double sin = 0.0;
	double area = 0.0;
};

struct FaceFit {
	double offset = 0.0;
	double thickness = 0.0;
	bool hit = false;
};

std::vector<WallFacet> wall_facets(const std::vector<Vec3f> &p_corners) {
	std::vector<WallFacet> walls;
	for (size_t t = 0; t + 2 < p_corners.size(); t += 3) {
		const Vec3f a = p_corners[t];
		const Vec3f b = p_corners[t + 1];
		const Vec3f c = p_corners[t + 2];
		const Vec3f n = (b - a).cross(c - a);
		const double length = static_cast<double>(n.len());
		if (length < 1e-6 || std::fabs(static_cast<double>(n.y)) > k_wall_normal_tilt * length) {
			continue;
		}
		const double x = n.x;
		const double z = n.z;
		const double r2 = x * x + z * z;
		const double cos2 = (z * z - x * x) / r2;
		const double sin2 = 2.0 * x * z / r2;
		walls.push_back({ Vec3f::vmin(a, Vec3f::vmin(b, c)), Vec3f::vmax(a, Vec3f::vmax(b, c)), cos2 * cos2 - sin2 * sin2, 2.0 * sin2 * cos2, 0.5 * length });
	}
	return walls;
}

bool wall_yaw(const Params &p_params, const std::vector<WallFacet> &p_walls, const Vec3f &p_lo, const Vec3f &p_hi, double &r_yaw) {
	double sx = 0.0;
	double sy = 0.0;
	double total = 0.0;
	for (const WallFacet &w : p_walls) {
		if (w.hi.x < p_lo.x || w.hi.y < p_lo.y || w.hi.z < p_lo.z || w.lo.x > p_hi.x || w.lo.y > p_hi.y || w.lo.z > p_hi.z) {
			continue;
		}
		sx += w.area * w.cos;
		sy += w.area * w.sin;
		total += w.area;
	}
	if (total <= 0.0 || std::sqrt(sx * sx + sy * sy) < p_params.min_wall_agreement * total) {
		return false;
	}
	r_yaw = 0.25 * std::atan2(sy, sx);
	return true;
}

struct Span {
	double u0, u1, v0, v1;
};

Span core_span(const Finder &p_f, const std::vector<int32_t> &p_core, double p_yaw) {
	const double c = std::cos(p_yaw);
	const double s = std::sin(p_yaw);
	Span out = { std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest(), std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest() };
	const int64_t slice = static_cast<int64_t>(p_f.nx) * p_f.ny;
	for (int32_t i : p_core) {
		const double px = static_cast<double>(i % p_f.nx) + 0.5;
		const double pz = static_cast<double>(i / slice) + 0.5;
		const double u = px * c - pz * s;
		const double v = px * s + pz * c;
		out.u0 = std::min(out.u0, u);
		out.u1 = std::max(out.u1, u);
		out.v0 = std::min(out.v0, v);
		out.v1 = std::max(out.v1, v);
	}
	return out;
}

double smallest_yaw(const Finder &p_f, const std::vector<int32_t> &p_core) {
	double best_area = std::numeric_limits<double>::max();
	double best_yaw = 0.0;
	for (int degrees = 0; degrees < 90; degrees++) {
		const double yaw = degrees * 3.14159265358979323846 / 180.0;
		const Span sp = core_span(p_f, p_core, yaw);
		const double area = (sp.u1 - sp.u0 + 1) * (sp.v1 - sp.v0 + 1);
		if (area >= best_area - 1e-9) {
			continue;
		}
		best_area = area;
		best_yaw = yaw;
	}
	return best_yaw;
}

bool cast(const FlatBvh &p_bvh, const Vec3f &p_origin, const Vec3f &p_dir, float p_tmin, float p_tmax, float &r_t, int32_t &r_tri) {
	RayHit hit;
	const bool ok = intersect_ground_bvh(p_bvh, { p_origin, p_dir, p_tmin, p_tmax, 0.0f }, hit);
	r_t = hit.t;
	r_tri = hit.tri;
	return ok;
}

double blocked(const FlatBvh &p_bvh, const Vec3f &p_origin, const Vec3f &p_dir, float p_reach) {
	double through = 1.0;
	float from = 0.0f;
	for (int layer = 0; layer <= k_max_alpha_layers; layer++) {
		float t = 0.0f;
		int32_t tri = -1;
		if (!cast(p_bvh, p_origin, p_dir, from, p_reach, t, tri)) {
			break;
		}
		const BvhTri &hit = p_bvh.tris[static_cast<size_t>(tri)];
		if (hit.transmissive == 0 || layer == k_max_alpha_layers) {
			return 1.0;
		}
		through *= 1.0 - static_cast<double>(hit.resolved_opacity);
		from = t + k_alpha_skip;
	}
	return 1.0 - through;
}

double median(std::vector<double> &r_values) {
	std::sort(r_values.begin(), r_values.end());
	const size_t n = r_values.size();
	return n % 2 == 1 ? r_values[n / 2] : 0.5 * (r_values[n / 2 - 1] + r_values[n / 2]);
}

struct PocketFrame {
	Vec3f min;
	double cy;
	double sy;
	Vec3f axes[3];

	Vec3f point(double p_u, double p_y, double p_v) const {
		return min + Vec3f{ static_cast<float>(p_u * cy + p_v * sy), static_cast<float>(p_y), static_cast<float>(-p_u * sy + p_v * cy) };
	}
};

FaceFit fit_wall(const Finder &p_f, const FlatBvh &p_bvh, const double *p_lo, const double *p_hi, int p_axis, double p_sign, const PocketFrame &p_frame) {
	static const float taps[5] = { -0.8f, -0.4f, 0.0f, 0.4f, 0.8f };
	const int a1 = (p_axis + 1) % 3;
	const int a2 = (p_axis + 2) % 3;
	const double face = p_sign < 0 ? p_lo[p_axis] : p_hi[p_axis];
	const double inset = std::min(0.5 * (p_hi[p_axis] - p_lo[p_axis]), k_max_wall_search);
	const Vec3f normal = p_frame.axes[p_axis] * static_cast<float>(p_sign);
	std::vector<double> offsets;
	std::vector<double> thicknesses;
	int tap_count = 0;
	for (float s1 : taps) {
		for (float s2 : taps) {
			double q[3];
			q[p_axis] = face - p_sign * inset;
			q[a1] = 0.5 * (p_lo[a1] + p_hi[a1]) + 0.5 * s1 * (p_hi[a1] - p_lo[a1]);
			q[a2] = 0.5 * (p_lo[a2] + p_hi[a2]) + 0.5 * s2 * (p_hi[a2] - p_lo[a2]);
			const Vec3f origin = p_frame.point(q[0], q[1], q[2]);
			tap_count++;
			const float reach = static_cast<float>(inset + k_max_wall_search);
			float t = 0.0f;
			int32_t tri = -1;
			const bool hit = cast(p_bvh, origin, normal, 0.0f, reach, t, tri);
			if (p_f.ground.enabled() && p_axis == 1 && p_sign < 0) {
				const float below = origin.y - p_f.ground.height_at(origin.x, origin.z);
				if (below > 0.0f && below < reach && (!hit || below < t)) {
					offsets.push_back(static_cast<double>(below) - inset);
					continue;
				}
			}
			if (!hit) {
				continue;
			}
			offsets.push_back(static_cast<double>(t) - inset);
			const Vec3f outside = origin + normal * static_cast<float>(static_cast<double>(t) + k_max_wall_thickness);
			float back = 0.0f;
			if (cast(p_bvh, outside, -normal, 0.0f, static_cast<float>(k_max_wall_thickness - k_surface_skip), back, tri) && back > 1e-3f) {
				thicknesses.push_back(k_max_wall_thickness - static_cast<double>(back));
			}
		}
	}
	FaceFit out;
	if (static_cast<double>(offsets.size()) < k_wall_hit_fraction * tap_count) {
		return out;
	}
	out.thickness = static_cast<double>(thicknesses.size()) >= k_wall_hit_fraction * static_cast<double>(offsets.size()) ? std::max(median(thicknesses), k_min_blend) : 0.0;
	out.offset = median(offsets);
	out.hit = true;
	return out;
}

double closure_of(const FlatBvh &p_bvh, const Vec3f &p_origin, const Vec3f &p_center, const Vec3f &p_axis_x, const Vec3f &p_axis_z, const Vec3f &p_size) {
	double hits = 0.0;
	const Vec3f half = p_size * 0.5f;
	const Vec3f local = p_origin - p_center;
	const float l[3] = { local.dot(p_axis_x), local.y, local.dot(p_axis_z) };
	const float he[3] = { half.x, half.y, half.z };
	for (int k = 0; k < k_closure_rays; k++) {
		const double y = (k + 0.5) / k_closure_rays;
		const double r = std::sqrt(1.0 - y * y);
		const double phi = k * 3.14159265358979323846 * (3.0 - std::sqrt(5.0));
		const Vec3f dir = { static_cast<float>(r * std::cos(phi)), static_cast<float>(y), static_cast<float>(r * std::sin(phi)) };
		const float d[3] = { dir.dot(p_axis_x), dir.y, dir.dot(p_axis_z) };
		float exit = std::numeric_limits<float>::max();
		for (int a = 0; a < 3; a++) {
			if (std::fabs(d[a]) < 1e-6f) {
				continue;
			}
			exit = std::min(exit, ((d[a] > 0.0f ? he[a] : -he[a]) - l[a]) / d[a]);
		}
		const float reach = std::max(exit, 0.0f) + static_cast<float>(k_closure_reach);
		hits += blocked(p_bvh, p_origin, dir, reach);
	}
	return hits / k_closure_rays;
}

Vec3f nearest_core_cell(const Finder &p_f, const std::vector<int32_t> &p_core, const Vec3f &p_min, const Vec3f &p_target) {
	const float h = static_cast<float>(p_f.h);
	const int64_t slice = static_cast<int64_t>(p_f.nx) * p_f.ny;
	Vec3f best = p_target;
	float best_distance = std::numeric_limits<float>::max();
	for (int32_t i : p_core) {
		const Vec3f p = p_min + Vec3f{ (static_cast<float>(i % p_f.nx) + 0.5f) * h, (static_cast<float>(i / p_f.nx % p_f.ny) + 0.5f) * h, (static_cast<float>(i / slice) + 0.5f) * h };
		const float d = (p - p_target).len_sq();
		if (d >= best_distance) {
			continue;
		}
		best_distance = d;
		best = p;
	}
	return best;
}

bool fit_region(const Finder &p_f, const Region &p_region, const Vec3f &p_min, const FlatBvh &p_bvh, const std::vector<WallFacet> &p_facets, Pocket &r_pocket) {
	const Params &prm = p_f.params;
	const double h = p_f.h;
	const double grow = p_f.radius * h + 0.5 * h;
	const double grow_y = p_f.radius_y * h + 0.5 * h;
	int x0 = INT_MAX, x1 = INT_MIN, y0 = INT_MAX, y1 = INT_MIN, z0 = INT_MAX, z1 = INT_MIN;
	const int64_t slice = static_cast<int64_t>(p_f.nx) * p_f.ny;
	for (int32_t i : p_region.core) {
		const int x = i % p_f.nx;
		const int y = i / p_f.nx % p_f.ny;
		const int z = static_cast<int>(i / slice);
		x0 = std::min(x0, x);
		x1 = std::max(x1, x);
		y0 = std::min(y0, y);
		y1 = std::max(y1, y);
		z0 = std::min(z0, z);
		z1 = std::max(z1, z);
	}
	const double reach = grow + k_max_wall_search;
	const Vec3f near0 = p_min + Vec3f{ static_cast<float>(x0 * h - reach), static_cast<float>(y0 * h - grow_y), static_cast<float>(z0 * h - reach) };
	const Vec3f near1 = p_min + Vec3f{ static_cast<float>((x1 + 1) * h + reach), static_cast<float>((y1 + 1) * h + grow_y), static_cast<float>((z1 + 1) * h + reach) };
	double best_yaw = 0.0;
	if (!wall_yaw(prm, p_facets, near0, near1, best_yaw)) {
		best_yaw = smallest_yaw(p_f, p_region.core);
	}
	const Span sp = core_span(p_f, p_region.core, best_yaw);
	PocketFrame frame;
	frame.min = p_min;
	frame.cy = std::cos(best_yaw);
	frame.sy = std::sin(best_yaw);
	const Vec3f axis_x = { static_cast<float>(frame.cy), 0.0f, static_cast<float>(-frame.sy) };
	const Vec3f axis_z = { static_cast<float>(frame.sy), 0.0f, static_cast<float>(frame.cy) };
	frame.axes[0] = axis_x;
	frame.axes[1] = { 0.0f, 1.0f, 0.0f };
	frame.axes[2] = axis_z;
	double lo[3] = { sp.u0 * h - grow, y0 * h + 0.5 * h - grow_y, sp.v0 * h - grow };
	double hi[3] = { sp.u1 * h + grow, y1 * h + 0.5 * h + grow_y, sp.v1 * h + grow };
	const double fill = static_cast<double>(p_region.core.size()) / ((sp.u1 - sp.u0 + 1) * (sp.v1 - sp.v0 + 1) * (y1 - y0 + 1));
	const double air_volume = p_f.core_volume(static_cast<int64_t>(p_region.core.size()));
	FaceFit faces[6];
	double thinnest = std::numeric_limits<double>::max();
	int walls = 0;
	for (int f = 0; f < 6; f++) {
		faces[f] = fit_wall(p_f, p_bvh, lo, hi, f / 2, f % 2 == 0 ? -1.0 : 1.0, frame);
		if (faces[f].hit) {
			walls++;
		}
		if (faces[f].thickness > 0.0) {
			thinnest = std::min(thinnest, faces[f].thickness);
		}
	}
	if (walls < k_min_wall_faces) {
		return false;
	}
	const double blend = prm.has_blend_override ? prm.blend_override : std::clamp(thinnest < std::numeric_limits<double>::max() ? thinnest : k_default_wall_thickness, k_min_blend, k_max_blend);
	for (int f = 0; f < 6; f++) {
		const double move = faces[f].offset + std::max(faces[f].thickness > 0.0 ? faces[f].thickness : k_default_wall_thickness, blend);
		if (f % 2 == 0) {
			lo[f / 2] -= move;
		} else {
			hi[f / 2] += move;
		}
	}
	const double width = hi[0] - lo[0];
	const double height = hi[1] - lo[1];
	const double depth = hi[2] - lo[2];
	if (height < prm.min_height || std::min(width, depth) < prm.min_width || width * height * depth < prm.min_volume) {
		return false;
	}
	const Vec3f center = frame.point(0.5 * (lo[0] + hi[0]), 0.5 * (lo[1] + hi[1]), 0.5 * (lo[2] + hi[2]));
	const Vec3f size = { static_cast<float>(width), static_cast<float>(height), static_cast<float>(depth) };
	const double closure = closure_of(p_bvh, nearest_core_cell(p_f, p_region.core, p_min, center), center, axis_x, axis_z, size);
	if (closure < prm.min_closure) {
		return false;
	}
	r_pocket = { center, axis_x, axis_z, size, blend, air_volume, fill, p_region.open, walls, closure };
	return true;
}

} // namespace

void fit_regions(const Finder &p_f, const std::vector<Region> &p_regions, const SceneInput &p_scene, std::vector<Pocket> &r_pockets) {
	const size_t tri_count = p_scene.corners.size() / 3;
	std::vector<TriInput> tris(tri_count);
	for (size_t t = 0; t < tri_count; t++) {
		tris[t] = { p_scene.corners[t * 3], p_scene.corners[t * 3 + 1], p_scene.corners[t * 3 + 2], p_scene.flags.empty() ? uint8_t(0) : p_scene.flags[t], p_scene.opacity.empty() ? k_opaque_byte : p_scene.opacity[t] };
	}
	FlatBvh bvh;
	build_ground_bvh(tris, false, bvh);
	const std::vector<WallFacet> facets = wall_facets(p_scene.corners);
	std::vector<Pocket> fitted(p_regions.size());
	std::vector<uint8_t> ok(p_regions.size(), 0);
	p_f.run(static_cast<int64_t>(p_regions.size()), p_regions.size() > 1, [&](int64_t p_i) {
		const size_t i = static_cast<size_t>(p_i);
		ok[i] = fit_region(p_f, p_regions[i], p_scene.min, bvh, facets, fitted[i]) ? 1 : 0;
	});
	for (size_t i = 0; i < p_regions.size(); i++) {
		if (ok[i] != 0) {
			r_pockets.push_back(fitted[i]);
		}
	}
}

} // namespace apocket
} // namespace GardenBaker
