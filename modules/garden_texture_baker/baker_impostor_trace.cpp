/**************************************************************************/
/*  baker_impostor_trace.cpp                                              */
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

#include "baker_impostor_trace.h"

#include "baker_impostor_push_pull.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <vector>

// Invariant: keep the C# baker's operation order and float/double widths.
namespace GardenBaker {

namespace {

using GardenScenery::Hit;
using GardenScenery::ProxyMaterial;
using GardenScenery::ProxySource;
using GardenScenery::ProxyTexture;
using GardenScenery::Ray;
using GardenScenery::Vec;

constexpr int CHANNELS = 8;
constexpr double SPECULAR_SCALE = 2;
constexpr int MAX_OVERLAYS = 4;
constexpr int MAX_LAYERS = 64;
constexpr double OVERLAY_SKIP = 1e-4;
constexpr double COPLANAR = 1e-3;
constexpr double DECAL_REACH = 0.015;
constexpr float SPECULAR_AA_SCALE = 40.0f;
constexpr float SPECULAR_AA_CAP = 0.35f;

enum class Pick {
	SOLID,
	LAYERS,
	DECAL,
};

struct Cast {
	Vec origin, direction;
	int owner{ -1 };
};

// The proxy surface has no card owner filter, so the three picks are traced here and only shading is shared.
class Tracer {
public:
	Tracer(const ProxySource &p_source, const ImpostorJob &p_job) :
			s(p_source), job(p_job), surface(p_source) {
		for (int i = 0; i < s.material_count; i++) {
			const ProxyMaterial &m = s.material_table[i];
			if (has(m, GardenScenery::MATERIAL_DECAL_BIT)) {
				(has(m, GardenScenery::MATERIAL_OVERLAY_BIT) ? has_decal_layers : has_decals) = true;
			}
		}
	}

	bool trace_texel(const Cast &ray, double span, double (&r_sample)[CHANNELS], const ImpostorView &view);

	int64_t decal_hits{ 0 };

private:
	const ProxyMaterial &material(int tri) const { return s.material_table[s.materials[tri]]; }

	void uv(int tri, double u, double v, double &tu, double &tv) const {
		const float *a = s.uvs + static_cast<std::size_t>(tri) * 6;
		const double w = 1 - u - v;
		tu = w * a[0] + u * a[2] + v * a[4];
		tv = w * a[1] + u * a[3] + v * a[5];
	}

	double vertex_alpha(int tri, double u, double v) const {
		const float *a = s.colours + static_cast<std::size_t>(tri) * 12 + 3;
		return (1 - u - v) * a[0] + u * a[4] + v * a[8];
	}

	int owner_of(Vec p) const {
		int best = -1;
		double best_distance = DBL_MAX;
		for (int k = 0; k < job.plane_count; k++) {
			const double *o = job.plane_points + static_cast<std::size_t>(k) * 3;
			const double *n = job.plane_normals + static_cast<std::size_t>(k) * 3;
			const double distance = std::abs(dot(p - Vec{ o[0], o[1], o[2] }, Vec{ n[0], n[1], n[2] }));
			if (distance < best_distance) {
				best_distance = distance;
				best = k;
			}
		}
		return best;
	}

	bool accepts(int tri, const Cast &ray, Pick pick) const {
		const ProxyMaterial &m = material(tri);
		if (pick == Pick::DECAL && !has(m, GardenScenery::MATERIAL_DECAL_BIT)) {
			return false;
		}
		if (has(m, GardenScenery::MATERIAL_OVERLAY_BIT) != (pick == Pick::LAYERS)) {
			return false;
		}
		double u = 0, v = 0;
		if (!GardenScenery::intersect_triangle(s.triangles + static_cast<std::size_t>(tri) * 9, ray.origin, ray.direction, u, v)) {
			return false;
		}
		if (has(m, GardenScenery::MATERIAL_ALPHA_TEST_BIT)) {
			double tu = 0, tv = 0;
			uv(tri, u, v, tu, tv);
			const double a = m.albedo.rgba != nullptr ? sample_wrapped(m.albedo, tu, tv, 3, nullptr) : 1.0;
			if (!(a * vertex_alpha(tri, u, v) >= m.alpha_threshold)) {
				return false;
			}
		}
		return ray.owner < 0 || job.plane_count == 0 || owner_of(surface.point(tri, u, v)) == ray.owner;
	}

	bool closest(const Cast &ray, Pick pick, double from, double to, Hit &hit) const {
		const auto accept = [&](int tri) { return accepts(tri, ray, pick); };
		return GardenScenery::trace(s.surface, Ray{ ray.origin, ray.direction, from, to, 0 }, accept, hit);
	}

	Vec diffuse(const ProxyMaterial &m, Vec albedo, double specular) const;
	void overlay(const Hit &hit, Vec &r_colour, double &r_alpha) const;
	void layers(const Cast &ray, double to, Vec &r_over, double &r_through) const;
	Hit shaded(const Cast &ray, const Hit &hit);

	const ProxySource &s;
	const ImpostorJob &job;
	const GardenScenery::Surface surface;
	bool has_decals{ false };
	bool has_decal_layers{ false };
};

Vec Tracer::diffuse(const ProxyMaterial &m, Vec albedo, double specular) const {
	const double w = m.base_weight;
	const Vec a{ std::clamp(albedo.x * w, 0.0, 1.0), std::clamp(albedo.y * w, 0.0, 1.0), std::clamp(albedo.z * w, 0.0, 1.0) };
	if (!has(m, GardenScenery::MATERIAL_SPECULAR_FROM_DIFFUSE_BIT)) {
		return a;
	}
	const double k = has(m, GardenScenery::MATERIAL_SPECULAR_COLOR_FROM_WEIGHT_BIT)
			? specular * std::clamp(specular / std::max(static_cast<double>(m.specular), 1e-6), 0.0, 1.0)
			: specular;
	const double *c = m.specular_from_diffuse;
	return { a.x * (1 - std::clamp(k * c[0], 0.0, 1.0)), a.y * (1 - std::clamp(k * c[1], 0.0, 1.0)),
		a.z * (1 - std::clamp(k * c[2], 0.0, 1.0)) };
}

void Tracer::overlay(const Hit &hit, Vec &r_colour, double &r_alpha) const {
	const ProxyMaterial &m = material(hit.tri);
	double tu = 0, tv = 0;
	uv(hit.tri, hit.u, hit.v, tu, tv);
	const double mask = m.albedo.rgba != nullptr ? sample_wrapped(m.albedo, tu, tv, 3, nullptr) : 1.0;
	const double vertex = vertex_alpha(hit.tri, hit.u, hit.v);
	const double alpha = m.overlay_palette.rgba != nullptr ? sample_clamped(m.overlay_palette, mask, m.overlay_row * vertex, 3)
														   : mask * vertex * m.overlay_row;
	const Vec base = m.albedo.rgba == nullptr ? Vec{ 1, 1, 1 }
											  : Vec{ sample_wrapped(m.albedo, tu, tv, 0, s.srgb_to_linear),
													sample_wrapped(m.albedo, tu, tv, 1, s.srgb_to_linear),
													sample_wrapped(m.albedo, tu, tv, 2, s.srgb_to_linear) };
	double mask_specular = 1;
	if (m.smooth_spec.rgba != nullptr) {
		const int c = has(m, GardenScenery::MATERIAL_PACKED_SMOOTH_SPEC_BIT) ? 3 : has(m, GardenScenery::MATERIAL_SMOOTHNESS_IN_G_BIT) ? 0
																																	   : 1;
		mask_specular = sample_wrapped(m.smooth_spec, tu, tv, c, nullptr);
	}
	r_colour = diffuse(m, base, m.specular * mask_specular);
	r_alpha = std::clamp(alpha, 0.0, 1.0);
}

void Tracer::layers(const Cast &ray, double to, Vec &r_over, double &r_through) const {
	const double end = has_decal_layers ? to + DECAL_REACH : to;
	double from = 0;
	for (int layer = 0, overlays = 0; layer < MAX_LAYERS && overlays < MAX_OVERLAYS; layer++) {
		Hit hit;
		if (!closest(ray, Pick::LAYERS, from, end, hit)) {
			break;
		}
		from = hit.t + OVERLAY_SKIP;
		const ProxyMaterial &m = material(hit.tri);
		if (hit.t > to ? !has(m, GardenScenery::MATERIAL_DECAL_BIT) || hit.back : hit.back && has(m, GardenScenery::MATERIAL_CULL_BACK_BIT)) {
			continue;
		}
		overlays++;
		Vec colour;
		double alpha = 0;
		overlay(hit, colour, alpha);
		r_over = r_over + colour * (r_through * alpha);
		r_through *= 1 - alpha;
	}
}

Hit Tracer::shaded(const Cast &ray, const Hit &hit) {
	if (!has_decals || has(material(hit.tri), GardenScenery::MATERIAL_DECAL_BIT)) {
		return hit;
	}
	double from = std::max(0.0, hit.t - DECAL_REACH);
	const double to = hit.t + DECAL_REACH;
	for (int layer = 0; layer < MAX_OVERLAYS; layer++) {
		Hit decal;
		if (!closest(ray, Pick::DECAL, from, to, decal)) {
			break;
		}
		if (!decal.back) {
			decal_hits++;
			return decal;
		}
		from = decal.t + OVERLAY_SKIP;
	}
	return hit;
}

bool Tracer::trace_texel(const Cast &ray, double span, double (&r_sample)[CHANNELS], const ImpostorView &view) {
	Hit hit;
	if (!closest(ray, Pick::SOLID, 0, span, hit)) {
		return false;
	}
	Vec over{ 0, 0, 0 };
	double through = 1;
	layers(ray, hit.t + COPLANAR, over, through);
	const GardenScenery::Shade shade = surface.shade(shaded(ray, hit), ray.direction);
	const Vec albedo = over + shade.albedo * through;
	r_sample[0] = albedo.x;
	r_sample[1] = albedo.y;
	r_sample[2] = albedo.z;
	r_sample[3] = dot(shade.normal, view.right);
	r_sample[4] = dot(shade.normal, view.up);
	r_sample[5] = dot(shade.normal, view.toward);
	r_sample[6] = shade.smoothness;
	r_sample[7] = shade.specular;
	return true;
}

struct Sums {
	std::vector<double> values;
	std::vector<int> hits;
};

void trace_view(Tracer &tracer, const ImpostorJob &job, const ImpostorView &view, Sums &sums, ImpostorPixels &out) {
	const int n = job.rays_per_axis;
	const Vec d = view.toward * -1;
	const double du = 2 * view.half_u / view.width, dv = 2 * view.half_v / view.height;
	const double *jitter = view.jitter;
	for (int j = 0; j < view.height; j++) {
		for (int i = 0; i < view.width; i++) {
			const std::size_t texel = static_cast<std::size_t>(view.y + j) * job.size + view.x + i;
			for (int sy = 0; sy < n; sy++) {
				for (int sx = 0; sx < n; sx++) {
					const double a = i + (sx + *jitter++) / n;
					const double b = j + (sy + *jitter++) / n;
					Cast ray;
					ray.direction = d;
					ray.owner = view.owner;
					if (job.framed) {
						const double s = -1 + a * 2.0 / view.width, t = 1 - b * 2.0 / view.height;
						ray.origin = view.centre + (view.right * s + view.up * t) * view.radius + view.toward * view.reach;
					} else {
						const double s = -view.half_u + a * du, t = view.half_v - b * dv;
						ray.origin = view.centre + view.right * s + view.up * t + view.toward * view.reach;
					}
					out.rays++;
					double sample[CHANNELS];
					if (!tracer.trace_texel(ray, 2 * view.reach, sample, view)) {
						continue;
					}
					out.hits++;
					sums.hits[texel]++;
					for (int c = 0; c < CHANNELS; c++) {
						sums.values[texel * CHANNELS + c] += sample[c];
					}
				}
			}
		}
	}
}

// Invariant: the box sums go through a summed area table because its rounding is part of the C# result.
void anti_alias_smoothness(std::vector<double> &values, const std::vector<double> &weights, int size) {
	const std::size_t count = static_cast<std::size_t>(size) * size;
	const std::size_t stride = static_cast<std::size_t>(size + 1) * 3;
	std::vector<double> sat(stride * (size + 1), 0.0);
	for (int y = 0; y < size; y++) {
		const std::size_t row = static_cast<std::size_t>(y + 1) * stride;
		for (int x = 0; x < size; x++) {
			const std::size_t p = static_cast<std::size_t>(y) * size + x;
			for (int c = 0; c < 3; c++) {
				const float n = weights[p] > 0 ? static_cast<float>(values[p * CHANNELS + 3 + c]) : (c == 2 ? 1.0f : 0.0f);
				const std::size_t i = row + static_cast<std::size_t>(x + 1) * 3 + c;
				sat[i] = n + sat[i - 3] + sat[i - stride] - sat[i - stride - 3];
			}
		}
	}
	for (std::size_t p = 0; p < count; p++) {
		if (!(weights[p] > 0)) {
			continue;
		}
		const std::size_t x = p % size, y = p / size;
		double len2 = 0;
		for (int c = 0; c < 3; c++) {
			const double sum = sat[(y + 1) * stride + (x + 1) * 3 + c] - sat[y * stride + (x + 1) * 3 + c] -
					sat[(y + 1) * stride + x * 3 + c] + sat[y * stride + x * 3 + c];
			len2 += sum * sum;
		}
		const float smooth = static_cast<float>(values[p * CHANNELS + 6]);
		const float rough = std::clamp(1.0f - smooth, 0.0f, 1.0f);
		const float r = std::clamp(static_cast<float>(std::sqrt(len2)), 0.0f, 1.0f);
		const float variance = r >= 0.9999f ? 0.0f : 0.25f * (1.0f - r * r) / std::max(3.0f * r - r * r * r, 1e-6f);
		const float widened = std::min(1.0f, std::sqrt(rough * rough + std::min(SPECULAR_AA_SCALE * variance, SPECULAR_AA_CAP)));
		const float limit = std::clamp(std::min(smooth, 1.0f - widened), 0.0f, 1.0f);
		values[p * CHANNELS + 6] = std::min(values[p * CHANNELS + 6], static_cast<double>(limit));
	}
}

float linear_to_srgb(double v) {
	const float linear = static_cast<float>(std::clamp(v, 0.0, 1.0));
	return linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
}

void resolve(Sums &sums, int size, int rays_per_texel, ImpostorPixels &out) {
	const std::size_t count = static_cast<std::size_t>(size) * size;
	std::vector<double> weights(count, 0.0);
	for (std::size_t p = 0; p < count; p++) {
		if (sums.hits[p] == 0) {
			continue;
		}
		weights[p] = 1;
		for (int c = 0; c < CHANNELS; c++) {
			sums.values[p * CHANNELS + c] /= sums.hits[p];
		}
	}
	anti_alias_smoothness(sums.values, weights, size);
	impostor_push_pull(sums.values.data(), weights.data(), size, CHANNELS);
	for (std::size_t p = 0; p < count; p++) {
		const double *v = sums.values.data() + p * CHANNELS;
		float *albedo = out.albedo + p * 4, *normal = out.normal + p * 4, *smooth_spec = out.smooth_spec + p * 4;
		albedo[0] = linear_to_srgb(v[0]);
		albedo[1] = linear_to_srgb(v[1]);
		albedo[2] = linear_to_srgb(v[2]);
		albedo[3] = static_cast<float>(sums.hits[p]) / rays_per_texel;
		Vec n{ v[3], v[4], std::abs(v[5]) };
		n = length(n) > 1e-6 ? normalized(n) : Vec{ 0, 0, 1 };
		normal[0] = static_cast<float>(n.x * 0.5 + 0.5);
		normal[1] = static_cast<float>(n.y * 0.5 + 0.5);
		normal[2] = static_cast<float>(n.z * 0.5 + 0.5);
		normal[3] = 1;
		smooth_spec[0] = static_cast<float>(std::clamp(v[7] / SPECULAR_SCALE, 0.0, 1.0));
		smooth_spec[1] = static_cast<float>(std::clamp(v[6], 0.0, 1.0));
		smooth_spec[2] = 0;
		smooth_spec[3] = 1;
	}
}

} // namespace

void bake_impostor(const ProxySource &source, const ImpostorJob &job, ImpostorPixels &out) {
	const std::size_t count = static_cast<std::size_t>(job.size) * job.size;
	Sums sums;
	sums.values.assign(count * CHANNELS, 0.0);
	sums.hits.assign(count, 0);
	out.rays = out.hits = 0;
	Tracer tracer(source, job);
	for (int i = 0; i < job.view_count; i++) {
		trace_view(tracer, job, job.views[i], sums, out);
	}
	out.decal_hits = tracer.decal_hits;
	resolve(sums, job.size, job.rays_per_axis * job.rays_per_axis, out);
}

} // namespace GardenBaker
