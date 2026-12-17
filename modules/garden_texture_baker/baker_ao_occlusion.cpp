/**************************************************************************/
/*  baker_ao_occlusion.cpp                                                */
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

#include "baker_ao_occlusion.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace GardenScenery {

namespace {

uint64_t rounded(double v) {
	return static_cast<uint64_t>(to_integer(std::nearbyint(v)));
}

uint64_t mix(uint64_t z) {
	z += 0x9E3779B97F4A7C15ULL;
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
	return z ^ (z >> 31);
}

uint64_t hash_position(Vec p) {
	uint64_t h = mix(rounded(p.x * 1000));
	h = mix(h ^ rounded(p.y * 1000));
	return mix(h ^ rounded(p.z * 1000));
}

} // namespace

Occlusion::Occlusion(const OcclusionScene &p_scene, const AoParams &p_params) :
		scene(p_scene), params(p_params), cos_table(static_cast<std::size_t>(p_params.rays)), sin_table(static_cast<std::size_t>(p_params.rays)) {
	for (int i = 0; i < params.rays; i++) {
		cos_table[i] = std::cos(i * params.golden);
		sin_table[i] = std::sin(i * params.golden);
	}
}

OcclusionOutcome Occlusion::sample(const OcclusionPoint &q) const {
	OcclusionOutcome out;
	const Basis frame = basis(q);
	const Start from = start(q, frame.n, out);
	const Vec t = frame.t, b = frame.b, n = frame.n;

	const Filter filter = make_filter(q.receiver, q.receiver_alpha);
	const uint64_t h = hash_position(q.p);
	const double rotation = (h >> 40) / static_cast<double>(1ULL << 24);
	const double jitter = ((h >> 16) & 0xFFFFFF) / static_cast<double>(1ULL << 24);
	const double cr = std::cos(rotation * 2 * params.pi), sr = std::sin(rotation * 2 * params.pi);

	double open = 0;
	const double back_limit = params.back_face_tolerance * params.rays, near_limit = params.enclosed_fraction * params.rays,
				 escape_limit = params.escape_tolerance * params.rays;
	for (int k = 0; k < params.rays; k++) {
		const double u = (k + jitter) / params.rays, r = std::sqrt(u);
		const double x = r * (cos_table[k] * cr - sin_table[k] * sr);
		const double y = r * (sin_table[k] * cr + cos_table[k] * sr);
		const double z = std::sqrt(std::max(0.0, 1 - u));
		const Vec d{ t.x * x + b.x * y + n.x * z, t.y * x + b.y * y + n.y * z, t.z * x + b.z * y + n.z * z };
		const double ground = ground_hit(from, d, out.callback);
		open += cast(Ray{ from.origin, d }, ground, filter, out);
		if (out.near_hits >= near_limit || (out.back_hits > back_limit && out.escaped + (params.rays - 1 - k) < escape_limit)) {
			out.value = open / (k + 1);
			return out;
		}
	}
	out.value = open / params.rays;
	out.valid = true;
	return out;
}

Occlusion::Basis Occlusion::basis(const OcclusionPoint &q) const {
	Vec n = q.n;
	const double len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
	if (q.skyward || len < 1e-9) {
		n = { 0, 1, 0 };
	} else {
		n = { n.x / len, n.y / len, n.z / len };
	}
	Vec t = std::abs(n.y) < 0.9 ? Vec{ n.z, 0, -n.x } : Vec{ 0, -n.z, n.y };
	const double tl = std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z);
	t = { t.x / tl, t.y / tl, t.z / tl };
	const Vec b{ n.y * t.z - n.z * t.y, n.z * t.x - n.x * t.z, n.x * t.y - n.y * t.x };
	return { t, b, n };
}

Occlusion::Start Occlusion::start(const OcclusionPoint &q, Vec n, OcclusionOutcome &out) const {
	Start result;
	const Vec o{ q.p.x + n.x * params.bias, q.p.y + n.y * params.bias, q.p.z + n.z * params.bias };
	result.origin = o;
	if (scene.ground != nullptr) {
		const double g = height(o.x, o.z, out.callback);
		out.buried = q.p.y < height(q.p.x, q.p.z, out.callback);
		if (result.origin.y < g + params.ground_lift) {
			result.origin.y = g + params.ground_lift;
		}
		result.ground_max = max_near(o.x, o.z);
	}
	return result;
}

bool Occlusion::Filter::accept(int tri) const {
	if (!active) {
		return true;
	}
	const int32_t o = scene->objects[tri];
	if (o == object) {
		return !ignore_own && (!ignore_own_alpha || scene->alpha[tri] == 0);
	}
	if (!by_slot) {
		return true;
	}
	const int32_t *r = scene->slots + static_cast<std::size_t>(o) * 2;
	return r[0] <= own_coarsest && own_finest <= r[1];
}

Occlusion::Filter Occlusion::make_filter(int32_t receiver, bool receiver_alpha) const {
	Filter f;
	f.scene = &scene;
	f.object = receiver;
	if (scene.objects == nullptr || receiver < 0) {
		return f;
	}
	f.ignore_own_alpha = receiver_alpha && scene.alpha != nullptr;
	f.ignore_own = params.ignore_own != 0;
	if (scene.slots != nullptr && receiver < scene.object_count) {
		const int32_t *r = scene.slots + static_cast<std::size_t>(receiver) * 2;
		if (r[0] <= r[1]) {
			f.by_slot = r[0] > scene.min_coarsest || r[1] < scene.max_finest;
			f.own_finest = r[0];
			f.own_coarsest = r[1];
		}
	}
	f.active = f.ignore_own || f.ignore_own_alpha || f.by_slot;
	return f;
}

double Occlusion::height(double x, double z, bool &outside) const {
	const AoLattice &g = *scene.ground;
	const double si = x / g.scale / g.spacing, sj = -z / g.scale / g.spacing;
	// Constraint: a saturated or NaN coordinate is outside; the lattice offsets are range-checked in int64.
	const double fc = std::floor(si), fr = std::floor(sj);
	constexpr double k_limit = 1e15;
	if (!(std::abs(fc) < k_limit && std::abs(fr) < k_limit)) {
		outside = true;
		return 0;
	}
	const int64_t c = static_cast<int64_t>(fc), r = static_cast<int64_t>(fr);
	const int64_t li = c - g.i0, lj = r - g.j0;
	if (li < 0 || lj < 0 || li >= static_cast<int64_t>(g.columns) - 1 || lj >= static_cast<int64_t>(g.rows) - 1) {
		outside = true;
		return 0;
	}
	const double tu = si - static_cast<double>(c), tv = sj - static_cast<double>(r);
	const int64_t at = lj * g.columns + li;
	const double h10 = g.lattice[at + 1], h01 = g.lattice[at + g.columns];
	if (tu + tv <= 1) {
		const double h00 = g.lattice[at];
		return (h00 + tu * (h10 - h00) + tv * (h01 - h00)) * g.scale;
	}
	const double h11 = g.lattice[at + g.columns + 1];
	return (h11 + (1 - tu) * (h01 - h11) + (1 - tv) * (h10 - h11)) * g.scale;
}

double Occlusion::max_near(double x, double z) const {
	const AoLattice &g = *scene.ground;
	const double r = params.radius;
	const double lo_i = (x - r) / g.scale / g.spacing - static_cast<double>(g.i0),
				 hi_i = (x + r) / g.scale / g.spacing - static_cast<double>(g.i0);
	const double lo_j = (-z - r) / g.scale / g.spacing - static_cast<double>(g.j0),
				 hi_j = (-z + r) / g.scale / g.spacing - static_cast<double>(g.j0);
	// Constraint: written as a negated conjunction so a NaN bound takes this branch.
	// An inverted range (negative scale or radius) also takes this branch.
	if (!(lo_i >= 0 && lo_j >= 0 && lo_i <= hi_i && lo_j <= hi_j && hi_i + 1 < g.columns && hi_j + 1 < g.rows)) {
		return std::numeric_limits<double>::infinity();
	}
	// The upper index includes the positive-side interpolation vertex (floor(hi) + 1) on both axes.
	const int bx0 = static_cast<int>(lo_i) / g.block_samples, bx1 = static_cast<int>(hi_i + 1.0) / g.block_samples;
	const int by0 = static_cast<int>(lo_j) / g.block_samples, by1 = static_cast<int>(hi_j + 1.0) / g.block_samples;
	float highest = -std::numeric_limits<float>::max();
	for (int by = by0; by <= by1; by++) {
		for (int bx = bx0; bx <= bx1; bx++) {
			highest = std::max(highest, g.block_max[static_cast<std::size_t>(by) * g.blocks_x + bx]);
		}
	}
	return highest * g.scale;
}

double Occlusion::ground_hit(const Start &from, Vec d, bool &outside) const {
	const Vec o = from.origin;
	if (scene.ground == nullptr || o.y + std::min(0.0, d.y) * params.radius > from.ground_max) {
		return std::numeric_limits<double>::infinity();
	}
	double prev_t = 0, prev_d = o.y - height(o.x, o.z, outside);
	for (int s = 1; s <= params.terrain_steps; s++) {
		const double f = static_cast<double>(s) / params.terrain_steps;
		const double t = params.radius * f * f;
		const double dd = o.y + d.y * t - height(o.x + d.x * t, o.z + d.z * t, outside);
		if (dd < 0) {
			return prev_d <= 0 ? prev_t : prev_t + (t - prev_t) * prev_d / (prev_d - dd);
		}
		prev_t = t;
		prev_d = dd;
	}
	return std::numeric_limits<double>::infinity();
}

double Occlusion::cast(const Ray &ray, double ground, const Filter &filter, OcclusionOutcome &tally) const {
	const auto accept = [&filter](int tri) { return filter.accept(tri); };
	double transmit = 1, stopped = 0;
	Ray step{ ray.origin, ray.direction, 0, std::min(params.radius, ground), params.coplanar_slack };
	for (int layer = 0; layer <= params.max_alpha_layers; layer++) {
		Hit hit;
		if (!trace(scene.occluders, step, accept, hit)) {
			if (ground < params.radius) {
				return stopped + transmit * openness(ground);
			}
			tally.escaped++;
			return stopped + transmit;
		}
		step.slack = 0;
		if (scene.alpha != nullptr && scene.alpha[hit.tri] != 0) {
			if (layer == params.max_alpha_layers) {
				return stopped + transmit * openness(hit.t);
			}
			stopped += transmit * params.alpha_opacity * openness(hit.t);
			transmit *= 1 - params.alpha_opacity;
			step.t_min = hit.t + params.alpha_skip;
			continue;
		}
		if (hit.back) {
			tally.back_hits++;
		}
		if (hit.t < params.enclosed_distance) {
			tally.near_hits++;
		}
		return stopped + transmit * openness(hit.t);
	}
	return 0;
}

double Occlusion::openness(double t) const {
	return std::clamp(t / params.radius, 0.0, 1.0);
}

} // namespace GardenScenery
