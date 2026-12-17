/**************************************************************************/
/*  baker_proxy_surface.cpp                                               */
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

#include "baker_proxy_surface.h"

namespace GardenScenery {

namespace {

constexpr double SPECULAR_SCALE = 2;
constexpr int MAX_OVERLAYS = 4;
constexpr int MAX_LAYERS = 64;
constexpr double OVERLAY_SKIP = 1e-4;
constexpr double DECAL_REACH = 0.015;

Vec diffuse(const ProxyMaterial &m, Vec albedo, double specular) {
	const double w = m.base_weight;
	const Vec a{ std::clamp(albedo.x * w, 0.0, 1.0), std::clamp(albedo.y * w, 0.0, 1.0), std::clamp(albedo.z * w, 0.0, 1.0) };
	if (!has(m, MATERIAL_SPECULAR_FROM_DIFFUSE_BIT)) {
		return a;
	}
	const double k = has(m, MATERIAL_SPECULAR_COLOR_FROM_WEIGHT_BIT)
			? specular * std::clamp(specular / std::max(static_cast<double>(m.specular), 1e-6), 0.0, 1.0)
			: specular;
	const double *c = m.specular_from_diffuse;
	return { a.x * (1 - std::clamp(k * c[0], 0.0, 1.0)), a.y * (1 - std::clamp(k * c[1], 0.0, 1.0)),
		a.z * (1 - std::clamp(k * c[2], 0.0, 1.0)) };
}

double specular_mask(const ProxyMaterial &m, double u, double v) {
	if (m.smooth_spec.rgba == nullptr) {
		return 1;
	}
	const int c = has(m, MATERIAL_PACKED_SMOOTH_SPEC_BIT) ? 3 : has(m, MATERIAL_SMOOTHNESS_IN_G_BIT) ? 0
																									 : 1;
	return sample_wrapped(m.smooth_spec, u, v, c, nullptr);
}

} // namespace

Surface::Surface(const ProxySource &source) :
		s(source) {
	for (int i = 0; i < s.material_count; i++) {
		const ProxyMaterial &m = s.material_table[i];
		if (!has(m, MATERIAL_DECAL_BIT)) {
			continue;
		}
		if (has(m, MATERIAL_OVERLAY_BIT)) {
			has_decal_layers = true;
		} else {
			has_decals = true;
		}
	}
}

Vec Surface::point(int tri, double u, double v) const {
	const double *t = s.triangles + static_cast<std::size_t>(tri) * 9;
	const double w = 1 - u - v;
	return { w * t[0] + u * t[3] + v * t[6], w * t[1] + u * t[4] + v * t[7], w * t[2] + u * t[5] + v * t[8] };
}

Vec Surface::geometric_normal(int tri) const {
	const double *t = s.triangles + static_cast<std::size_t>(tri) * 9;
	const Vec a{ t[0], t[1], t[2] };
	return normalized(cross(Vec{ t[3], t[4], t[5] } - a, Vec{ t[6], t[7], t[8] } - a));
}

bool Surface::front(Vec o, Vec d, double span, Hit &hit) const {
	bool found = false;
	hit = Hit{};
	double from = 0;
	const auto accept = [&](int tri) { return accepts(tri, o, d, Pick::SOLID); };
	for (int layer = 0; layer < MAX_LAYERS && !found; layer++) {
		if (!trace(s.surface, Ray{ o, d, from, span, 0 }, accept, hit)) {
			break;
		}
		found = !(hit.back && has(material(hit.tri), MATERIAL_CULL_BACK_BIT));
		from = hit.t + OVERLAY_SKIP;
	}
	return found;
}

Hit Surface::shaded(Vec o, Vec d, const Hit &hit) {
	if (!has_decals || has(material(hit.tri), MATERIAL_DECAL_BIT)) {
		return hit;
	}
	Hit result = hit;
	double from = std::max(0.0, hit.t - DECAL_REACH);
	const double to = hit.t + DECAL_REACH;
	const auto accept = [&](int tri) { return accepts(tri, o, d, Pick::DECAL); };
	for (int layer = 0; layer < MAX_OVERLAYS; layer++) {
		Hit decal;
		if (!trace(s.surface, Ray{ o, d, from, to, 0 }, accept, decal)) {
			break;
		}
		if (!decal.back) {
			result = decal;
			decal_hit_count++;
			break;
		}
		from = decal.t + OVERLAY_SKIP;
	}
	return result;
}

void Surface::layers(Vec o, Vec d, double to, Layers &out) const {
	const double end = has_decal_layers ? to + DECAL_REACH : to;
	const auto accept = [&](int tri) { return accepts(tri, o, d, Pick::LAYERS); };
	double from = 0;
	for (int layer = 0, overlays = 0; layer < MAX_LAYERS && overlays < MAX_OVERLAYS; layer++) {
		Hit hit;
		if (!trace(s.surface, Ray{ o, d, from, end, 0 }, accept, hit)) {
			break;
		}
		from = hit.t + OVERLAY_SKIP;
		const ProxyMaterial &m = material(hit.tri);
		if (hit.t > to ? !has(m, MATERIAL_DECAL_BIT) || hit.back : hit.back && has(m, MATERIAL_CULL_BACK_BIT)) {
			continue;
		}
		overlays++;
		Vec layer_colour;
		double alpha = 0;
		overlay(hit, layer_colour, alpha);
		out.over = out.over + layer_colour * (out.through * alpha);
		out.through *= 1 - alpha;
	}
}

Shade Surface::shade(const Hit &hit, Vec ray_direction) const {
	const ProxyMaterial &m = material(hit.tri);
	double tu = 0, tv = 0;
	uv(hit.tri, hit.u, hit.v, tu, tv);
	const Vec albedo = albedo_at(hit.tri, hit.u, hit.v);
	const Vec normal = bent_normal(hit, ray_direction);
	double smooth = m.smoothness, spec = m.specular;
	gloss(hit, smooth, spec);
	return { diffuse(m, albedo, spec), normal, smooth, std::min(spec, SPECULAR_SCALE), emission(m, tu, tv) };
}

Vec Surface::albedo_at(int tri, double u, double v) const {
	const ProxyMaterial &m = material(tri);
	double tu = 0, tv = 0;
	uv(tri, u, v, tu, tv);
	double r = 1, g = 1, b = 1;
	if (m.albedo.rgba != nullptr) {
		r = sample_wrapped(m.albedo, tu, tv, 0, s.srgb_to_linear);
		g = sample_wrapped(m.albedo, tu, tv, 1, s.srgb_to_linear);
		b = sample_wrapped(m.albedo, tu, tv, 2, s.srgb_to_linear);
	}
	return { r * colour(tri, u, v, 0), g * colour(tri, u, v, 1), b * colour(tri, u, v, 2) };
}

Vec Surface::bent_normal(const Hit &hit, Vec ray_direction) const {
	const ProxyMaterial &m = material(hit.tri);
	double tu = 0, tv = 0;
	uv(hit.tri, hit.u, hit.v, tu, tv);
	const Vec n = normalized(attribute(s.normals, 3, hit.tri, hit.u, hit.v));
	Vec t = attribute(s.tangents, 4, hit.tri, hit.u, hit.v);
	t = normalized(t - n * dot(n, t));
	if (length(t) < 0.5) {
		t = perpendicular(n);
	}
	const double sign = s.tangents[static_cast<std::size_t>(hit.tri) * 12 + 3] < 0 ? -1 : 1;
	const Vec bn = cross(n, t) * sign;
	double nx = 0, ny = 0, nz = 1;
	if (m.normal.rgba != nullptr) {
		nx = sample_wrapped(m.normal, tu, tv, 0, nullptr) * 2.0f - 1.0f;
		ny = sample_wrapped(m.normal, tu, tv, 1, nullptr) * 2.0f - 1.0f;
		nz = std::sqrt(std::max(0.0, 1 - nx * nx - ny * ny));
	}
	if (dot(n, ray_direction) > 0) {
		nz = -nz;
	}
	return normalized(t * nx + bn * ny + n * nz);
}

void Surface::gloss(const Hit &hit, double &smooth, double &spec) const {
	const ProxyMaterial &m = material(hit.tri);
	if (m.smooth_spec.rgba == nullptr) {
		return;
	}
	double tu = 0, tv = 0;
	uv(hit.tri, hit.u, hit.v, tu, tv);
	const double sr = sample_wrapped(m.smooth_spec, tu, tv, 0, nullptr), sg = sample_wrapped(m.smooth_spec, tu, tv, 1, nullptr);
	if (has(m, MATERIAL_PACKED_SMOOTH_SPEC_BIT)) {
		smooth *= 1 - sr;
		spec *= sample_wrapped(m.smooth_spec, tu, tv, 3, nullptr);
	} else {
		smooth *= has(m, MATERIAL_SMOOTHNESS_IN_G_BIT) ? sg : sr;
		spec *= has(m, MATERIAL_SMOOTHNESS_IN_G_BIT) ? sr : sg;
	}
}

void Surface::uv(int tri, double u, double v, double &tu, double &tv) const {
	const float *a = s.uvs + static_cast<std::size_t>(tri) * 6;
	const double w = 1 - u - v;
	tu = w * a[0] + u * a[2] + v * a[4];
	tv = w * a[1] + u * a[3] + v * a[5];
}

double Surface::colour(int tri, double u, double v, int c) const {
	const float *a = s.colours + static_cast<std::size_t>(tri) * 12 + c;
	return (1 - u - v) * a[0] + u * a[4] + v * a[8];
}

Vec Surface::attribute(const float *base, int stride, int tri, double u, double v) const {
	const float *a = base + static_cast<std::size_t>(tri) * 3 * stride;
	const double w = 1 - u - v;
	return { w * a[0] + u * a[stride] + v * a[2 * stride], w * a[1] + u * a[stride + 1] + v * a[2 * stride + 1],
		w * a[2] + u * a[stride + 2] + v * a[2 * stride + 2] };
}

bool Surface::accepts(int tri, Vec o, Vec d, Pick pick) const {
	const ProxyMaterial &m = material(tri);
	if (pick == Pick::DECAL && !has(m, MATERIAL_DECAL_BIT)) {
		return false;
	}
	if (has(m, MATERIAL_OVERLAY_BIT) != (pick == Pick::LAYERS)) {
		return false;
	}
	double u = 0, v = 0;
	if (!intersect_triangle(s.triangles + static_cast<std::size_t>(tri) * 9, o, d, u, v)) {
		return false;
	}
	return passes(tri, u, v);
}

bool Surface::passes(int tri, double u, double v) const {
	const ProxyMaterial &m = material(tri);
	if (!has(m, MATERIAL_ALPHA_TEST_BIT)) {
		return true;
	}
	double tu = 0, tv = 0;
	uv(tri, u, v, tu, tv);
	const double a = m.albedo.rgba != nullptr ? sample_wrapped(m.albedo, tu, tv, 3, nullptr) : 1.0;
	return a * colour(tri, u, v, 3) >= m.alpha_threshold;
}

void Surface::overlay(const Hit &hit, Vec &out_colour, double &out_alpha) const {
	const ProxyMaterial &m = material(hit.tri);
	double tu = 0, tv = 0;
	uv(hit.tri, hit.u, hit.v, tu, tv);
	const double mask = m.albedo.rgba != nullptr ? sample_wrapped(m.albedo, tu, tv, 3, nullptr) : 1.0;
	const double vertex = colour(hit.tri, hit.u, hit.v, 3);
	const double alpha = m.overlay_palette.rgba != nullptr ? sample_clamped(m.overlay_palette, mask, m.overlay_row * vertex, 3)
														   : mask * vertex * m.overlay_row;
	const Vec base = m.albedo.rgba == nullptr ? Vec{ 1, 1, 1 }
											  : Vec{ sample_wrapped(m.albedo, tu, tv, 0, s.srgb_to_linear),
													sample_wrapped(m.albedo, tu, tv, 1, s.srgb_to_linear),
													sample_wrapped(m.albedo, tu, tv, 2, s.srgb_to_linear) };
	out_colour = diffuse(m, base, m.specular * specular_mask(m, tu, tv));
	out_alpha = std::clamp(alpha, 0.0, 1.0);
}

Vec Surface::emission(const ProxyMaterial &m, double u, double v) const {
	const Vec base{ m.emission[0], m.emission[1], m.emission[2] };
	const ProxyTexture &mask = m.emission_mask;
	if (!emits(m) || mask.rgba == nullptr) {
		return base;
	}
	const double weight = has(m, MATERIAL_EMISSION_SCALED_BIT) ? sample_wrapped(mask, u, v, 3, nullptr) : 1.0;
	return { base.x * sample_wrapped(mask, u, v, 0, s.srgb_to_linear) * weight,
		base.y * sample_wrapped(mask, u, v, 1, s.srgb_to_linear) * weight,
		base.z * sample_wrapped(mask, u, v, 2, s.srgb_to_linear) * weight };
}

} // namespace GardenScenery
