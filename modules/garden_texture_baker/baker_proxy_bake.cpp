/**************************************************************************/
/*  baker_proxy_bake.cpp                                                  */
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

#include "baker_proxy_bake.h"

#include "baker_ao_occlusion.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <vector>

namespace GardenScenery {

namespace {

constexpr double FAR_VIEW_FLAT = 0.3;
constexpr double FAR_VIEW_WALL = 0.6;
constexpr double MIN_COVER_NORMAL = 1e-6;
constexpr double COPLANAR = 1e-3;

AoParams proxy_occlusion_params(const ProxyParams &params) {
	AoParams ao;
	ao.radius = params.ao_reach;
	ao.bias = params.ao_bias;
	ao.rays = params.ao_rays;
	ao.golden = 2.399963229728653;
	ao.pi = 3.14159265358979323846;
	ao.alpha_opacity = 0.5;
	ao.alpha_skip = 1e-3;
	ao.back_face_tolerance = 0.2;
	ao.escape_tolerance = 0.25;
	ao.enclosed_fraction = 0.6;
	ao.coplanar_slack = 1e-3;
	ao.max_alpha_layers = 6;
	return ao;
}

struct Corners {
	int a, b, c;
};

Vec lerp(const float *data, int stride, Corners k, double w1, double w2) {
	const double w0 = 1 - w1 - w2;
	const float *p0 = data + static_cast<std::ptrdiff_t>(k.a) * stride;
	const float *p1 = data + static_cast<std::ptrdiff_t>(k.b) * stride;
	const float *p2 = data + static_cast<std::ptrdiff_t>(k.c) * stride;
	return { w0 * p0[0] + w1 * p1[0] + w2 * p2[0], w0 * p0[1] + w1 * p1[1] + w2 * p2[1], w0 * p0[2] + w1 * p1[2] + w2 * p2[2] };
}

Vec far_view(Vec n) {
	const double s = std::sqrt(n.x * n.x + n.z * n.z);
	double w = std::clamp((s - FAR_VIEW_FLAT) / (FAR_VIEW_WALL - FAR_VIEW_FLAT), 0.0, 1.0);
	w = w * w * (3 - 2 * w);
	return w > 0 ? normalized(Vec{ n.x / s, 0, n.z / s } * w + n * (1 - w)) : n;
}

struct UvTriangle {
	int first_index{ 0 };
	Corners corners{};
	double ax{ 0 }, ay{ 0 }, bx{ 0 }, by{ 0 }, cx{ 0 }, cy{ 0 }, det{ 0 };
	Vec front;

	void bary(double px, double py, double &w1, double &w2) const {
		w1 = ((px - ax) * (cy - ay) - (cx - ax) * (py - ay)) / det;
		w2 = ((bx - ax) * (py - ay) - (px - ax) * (by - ay)) / det;
	}
};

struct Probe {
	std::size_t texel{ 0 };
	double u1{ 0 }, u2{ 0 };
	Vec pos, normal, tangent, binormal, view;
	bool found{ false };
};

class ProxyRun {
public:
	ProxyRun(const ProxySource &p_source, const ProxyMesh &p_mesh, const ProxyParams &p_params, ProxyOutput &p_out);

	void run();

private:
	void clear();
	bool setup(int first_index, UvTriangle &tri) const;
	void rasterize(const UvTriangle &tri);
	void bake_texel(const UvTriangle &tri, int i, int j);
	void bake_sample(const UvTriangle &tri, Probe &probe);
	void frame(const UvTriangle &tri, Probe &probe) const;
	bool blocks(Vec pos, Vec d) const;
	void add_coverage(const UvTriangle &tri, const Probe &probe);
	void add_occlusion(const Probe &probe, const Hit &hit);
	void add_surface(const Probe &probe, const Hit &shaded, const Layers &layers);

	const ProxySource &source;
	const ProxyMesh &mesh;
	const ProxyParams &params;
	ProxyOutput &out;
	Surface full;
	std::optional<Occlusion> occlusion;
	std::vector<uint8_t> covered;
};

ProxyRun::ProxyRun(const ProxySource &p_source, const ProxyMesh &p_mesh, const ProxyParams &p_params, ProxyOutput &p_out) :
		source(p_source), mesh(p_mesh), params(p_params), out(p_out), full(p_source) {
	if (params.ao_rays > 0) {
		OcclusionScene scene;
		scene.occluders = source.occluders;
		scene.alpha = source.occluder_alpha;
		occlusion.emplace(scene, proxy_occlusion_params(params));
	}
}

void ProxyRun::clear() {
	const std::size_t count = static_cast<std::size_t>(params.size) * params.size;
	std::fill_n(out.sums, count * PROXY_CHANNELS, 0.0);
	std::fill_n(out.hits, count, 0);
	std::fill_n(out.ao_sums, count, 0.0);
	std::fill_n(out.ao_counts, count, 0);
	std::fill_n(out.cover, count * 2, 0.0);
	std::fill_n(out.samples, count, 0);
	if (out.emission != nullptr) {
		std::fill_n(out.emission, count * 3, 0.0);
	}
	out.rays = out.ao_rays = out.decal_hits = 0;
	out.texels = out.hit_texels = out.ao_invalid = 0;
	covered.assign(count, 0);
}

void ProxyRun::run() {
	clear();
	for (int t = 0; t + 2 < mesh.index_count; t += 3) {
		UvTriangle tri;
		if (setup(t, tri)) {
			rasterize(tri);
		}
	}
	out.decal_hits = full.decal_hits();
}

bool ProxyRun::setup(int first_index, UvTriangle &tri) const {
	const int size = params.size;
	const int a = mesh.indices[first_index], b = mesh.indices[first_index + 1], c = mesh.indices[first_index + 2];
	tri.first_index = first_index;
	tri.corners = { a, b, c };
	tri.ax = static_cast<double>(mesh.uvs[static_cast<std::size_t>(a) * 2] * static_cast<float>(size));
	tri.ay = static_cast<double>(mesh.uvs[static_cast<std::size_t>(a) * 2 + 1] * static_cast<float>(size));
	tri.bx = static_cast<double>(mesh.uvs[static_cast<std::size_t>(b) * 2] * static_cast<float>(size));
	tri.by = static_cast<double>(mesh.uvs[static_cast<std::size_t>(b) * 2 + 1] * static_cast<float>(size));
	tri.cx = static_cast<double>(mesh.uvs[static_cast<std::size_t>(c) * 2] * static_cast<float>(size));
	tri.cy = static_cast<double>(mesh.uvs[static_cast<std::size_t>(c) * 2 + 1] * static_cast<float>(size));
	tri.det = (tri.bx - tri.ax) * (tri.cy - tri.ay) - (tri.cx - tri.ax) * (tri.by - tri.ay);
	if (!(std::abs(tri.det) >= 1e-12)) {
		return false;
	}
	const Vec pa = lerp(mesh.positions, 3, tri.corners, 0, 0);
	tri.front = cross(lerp(mesh.positions, 3, tri.corners, 0, 1) - pa, lerp(mesh.positions, 3, tri.corners, 1, 0) - pa);
	return true;
}

void ProxyRun::rasterize(const UvTriangle &tri) {
	const int size = params.size;
	const auto bound = [size](double v) { return static_cast<int>(std::clamp<int64_t>(to_integer(v), -1, size)); };
	const int x0 = std::max(0, bound(std::floor(std::min(tri.ax, std::min(tri.bx, tri.cx)))));
	const int x1 = std::min(size - 1, bound(std::ceil(std::max(tri.ax, std::max(tri.bx, tri.cx)))));
	const int y0 = std::max(0, bound(std::floor(std::min(tri.ay, std::min(tri.by, tri.cy)))));
	const int y1 = std::min(size - 1, bound(std::ceil(std::max(tri.ay, std::max(tri.by, tri.cy)))));
	for (int j = y0; j <= y1; j++) {
		for (int i = x0; i <= x1; i++) {
			bake_texel(tri, i, j);
		}
	}
}

void ProxyRun::bake_texel(const UvTriangle &tri, int i, int j) {
	const std::size_t texel = static_cast<std::size_t>(j) * params.size + i;
	if (covered[texel]) {
		return;
	}
	double w1 = 0, w2 = 0;
	tri.bary(i + 0.5, j + 0.5, w1, w2);
	if (w1 < -1e-9 || w2 < -1e-9 || w1 + w2 > 1 + 1e-9) {
		return;
	}
	covered[texel] = 1;
	out.texels++;
	const int n = params.samples_per_axis;
	for (int sy = 0; sy < n; sy++) {
		for (int sx = 0; sx < n; sx++) {
			Probe probe;
			probe.texel = texel;
			tri.bary(i + (sx + 0.5) / n, j + (sy + 0.5) / n, probe.u1, probe.u2);
			bake_sample(tri, probe);
		}
	}
	if (out.hits[texel] > 0) {
		out.hit_texels++;
	}
}

void ProxyRun::frame(const UvTriangle &tri, Probe &probe) const {
	probe.pos = lerp(mesh.positions, 3, tri.corners, probe.u1, probe.u2);
	probe.normal = normalized(lerp(mesh.normals, 3, tri.corners, probe.u1, probe.u2));
	Vec tangent = lerp(mesh.tangents, 4, tri.corners, probe.u1, probe.u2);
	tangent = normalized(tangent - probe.normal * dot(probe.normal, tangent));
	if (length(tangent) < 0.5) {
		tangent = perpendicular(probe.normal);
	}
	probe.tangent = tangent;
	probe.binormal = cross(probe.normal, tangent) * (mesh.tangents[static_cast<std::size_t>(tri.corners.a) * 4 + 3] < 0 ? -1.0 : 1.0);
	probe.view = (params.flags & BAKE_FAR_VIEW_BIT) != 0 ? far_view(probe.normal) : probe.normal;
}

void ProxyRun::bake_sample(const UvTriangle &tri, Probe &probe) {
	frame(tri, probe);
	out.rays += 2;
	Layers layers;
	const double reach = params.reach / std::max(dot(probe.view, probe.normal), 0.5);
	const Vec origin = probe.pos + probe.view * reach;
	const Vec inward = probe.view * -1;
	Hit hit, shaded;
	probe.found = full.front(origin, inward, 2 * reach, hit);
	if (probe.found) {
		full.layers(origin, inward, hit.t + COPLANAR, layers);
		shaded = full.shaded(origin, inward, hit);
	}
	if ((params.flags & BAKE_COVERAGE_BIT) != 0) {
		add_coverage(tri, probe);
	}
	if (!probe.found) {
		return;
	}
	out.hits[probe.texel]++;
	if (occlusion) {
		add_occlusion(probe, hit);
	}
	add_surface(probe, shaded, layers);
}

bool ProxyRun::blocks(Vec pos, Vec d) const {
	Hit ignored;
	return full.front(pos - d * params.span, d, 2 * params.span, ignored);
}

void ProxyRun::add_coverage(const UvTriangle &tri, const Probe &probe) {
	const int t = tri.first_index;
	const Vec along = mesh.cover_normals != nullptr ? lerp(mesh.cover_normals, 3, Corners{ t, t + 1, t + 2 }, probe.u1, probe.u2) : probe.normal;
	const Vec line = length(along) > MIN_COVER_NORMAL ? normalized(along) : probe.normal;
	const bool flipped = dot(tri.front, line) < 0;
	const Vec facing = flipped ? line * -1 : line;
	const bool outside = (params.flags & BAKE_FROM_OUTSIDE_BIT) != 0 && !flipped;
	out.rays += outside ? 1 : 2;
	out.samples[probe.texel]++;
	if (outside ? probe.found : blocks(probe.pos, facing * -1)) {
		out.cover[probe.texel * 2]++;
	}
	if (blocks(probe.pos, facing)) {
		out.cover[probe.texel * 2 + 1]++;
	}
}

void ProxyRun::add_occlusion(const Probe &probe, const Hit &hit) {
	const Vec point = full.point(hit.tri, hit.u, hit.v);
	Vec face = full.geometric_normal(hit.tri);
	if (!(length(face) > 1e-12)) {
		face = probe.view;
	} else if (dot(face, probe.view) < 0) {
		face = face * -1;
	}
	out.ao_rays += params.ao_rays;
	OcclusionPoint query;
	query.p = point;
	query.n = face;
	const OcclusionOutcome sampled = occlusion->sample(query);
	if (sampled.valid) {
		out.ao_sums[probe.texel] += sampled.value;
		out.ao_counts[probe.texel]++;
	} else if (out.ao_invalid < INT32_MAX) {
		out.ao_invalid++;
	}
}

void ProxyRun::add_surface(const Probe &probe, const Hit &shaded, const Layers &layers) {
	const Shade shade = full.shade(shaded, probe.view * -1);
	double *sums = out.sums + probe.texel * PROXY_CHANNELS;
	sums[0] += layers.over.x + layers.through * shade.albedo.x;
	sums[1] += layers.over.y + layers.through * shade.albedo.y;
	sums[2] += layers.over.z + layers.through * shade.albedo.z;
	sums[3] += dot(shade.normal, probe.tangent);
	sums[4] += dot(shade.normal, probe.binormal);
	sums[5] += dot(shade.normal, probe.normal);
	sums[6] += shade.smoothness;
	sums[7] += shade.specular;
	if (out.emission == nullptr) {
		return;
	}
	out.emission[probe.texel * 3] += layers.through * shade.emission.x;
	out.emission[probe.texel * 3 + 1] += layers.through * shade.emission.y;
	out.emission[probe.texel * 3 + 2] += layers.through * shade.emission.z;
}

} // namespace

void bake_proxy(const ProxySource &source, const ProxyMesh &mesh, const ProxyParams &params, ProxyOutput &out) {
	ProxyRun(source, mesh, params, out).run();
}

} // namespace GardenScenery
