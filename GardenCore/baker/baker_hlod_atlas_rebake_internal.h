/**************************************************************************/
/*  baker_hlod_atlas_rebake_internal.h                                    */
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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace GardenBaker {
namespace hlod_rebake_detail {

constexpr int k_default_atlas_size = 256;
constexpr int k_max_atlas_size = 4096;
constexpr int k_max_source_dim = 16384;
constexpr int k_default_gutter_passes = 4;
constexpr int k_max_gutter_passes = 64;
constexpr int k_default_samples_per_axis = 4;
constexpr int k_max_samples_per_axis = 16;
constexpr int k_raster_band_rows = 16;
constexpr double k_default_min_coverage = 1.0 / 512.0;
constexpr double k_palette_gamma = 1.0 / 2.2;
constexpr double k_edge_eps = -1e-6;
constexpr double k_area_eps = 1e-12;
constexpr float k_normal_eps = 1e-6f;

struct Rgba4f {
	float r = 0.0f;
	float g = 0.0f;
	float b = 0.0f;
	float a = 0.0f;
};

struct Rgba4d {
	double r = 0.0;
	double g = 0.0;
	double b = 0.0;
	double a = 0.0;
};

struct FloatImageView {
	int width = 0;
	int height = 0;
	const float *data = nullptr;
};

struct FloatImageBuf {
	int width = 0;
	int height = 0;
	std::vector<float> data;
};

struct Rgba8ImageView {
	int width = 0;
	int height = 0;
	const uint8_t *data = nullptr;
};

struct RebakeTri {
	double ax = 0.0;
	double ay = 0.0;
	double bx = 0.0;
	double by = 0.0;
	double cx = 0.0;
	double cy = 0.0;
	double sa_u = 0.0;
	double sa_v = 0.0;
	double sb_u = 0.0;
	double sb_v = 0.0;
	double sc_u = 0.0;
	double sc_v = 0.0;
	double area = 0.0;
	double normal_lod = 0.0;
	double smooth_spec_lod = 0.0;
	int x0 = 0;
	int x1 = 0;
	int y0 = 0;
	int y1 = 0;
};

struct RebakeBuffers {
	int size = 0;
	float *normal = nullptr;
	float *mean_normals = nullptr;
	float *smooth_spec = nullptr;
	uint8_t *written = nullptr;
};

struct RebakeScene {
	int size = 0;
	int band_rows = k_raster_band_rows;
	std::vector<FloatImageBuf> normal_levels;
	std::vector<FloatImageBuf> smooth_spec_levels;
	std::vector<RebakeTri> tris;
	std::vector<std::vector<uint32_t>> band_tris;
	RebakeBuffers out;
};

struct GutterContext {
	int size = 0;
	const uint8_t *front = nullptr;
	uint8_t *next = nullptr;
	RebakeBuffers out;
};

struct OverlayLook {
	Rgba8ImageView source;
	Rgba8ImageView palette;
	bool palette_color = false;
	bool palette_alpha = false;
	double palette_color_row = 1.0;
	double base_r = 1.0;
	double base_g = 1.0;
	double base_b = 1.0;
	double base_a = 1.0;
	double scale = 1.0;
	bool use_vertex_color = false;
	bool use_vertex_alpha = false;
	double vertex_r = 1.0;
	double vertex_g = 1.0;
	double vertex_b = 1.0;
	double vertex_a = 1.0;
	int samples_per_axis = k_default_samples_per_axis;
	double min_coverage = k_default_min_coverage;
	bool raw_alpha = false;
};

struct OverlayAccum {
	double r = 0.0;
	double g = 0.0;
	double b = 0.0;
	double weight = 0.0;
};

struct OverlayAtlasBuffers {
	int size = 0;
	float *albedo = nullptr;
	float *normal = nullptr;
	float *smooth_spec = nullptr;
};

struct OverlayContext {
	const OverlayLook *look = nullptr;
	const std::array<float, 256> *srgb_lut = nullptr;
	double *sums = nullptr;
	OverlayAccum *row_accum = nullptr;
	OverlayAccum global_mean;
	OverlayAtlasBuffers out;
};

using GroupDispatchFn = void (*)(void *p_ctx, int p_count, int p_max_threads, void (*p_worker)(void *, uint32_t), const char *p_label);

inline bool checked_mul_i64(int64_t p_a, int64_t p_b, int64_t &r_out) {
	if (p_a < 0 || p_b < 0) {
		return false;
	}
	if (p_a > 0 && p_b > (INT64_MAX / p_a)) {
		return false;
	}
	r_out = p_a * p_b;
	return true;
}

inline int wrap_index(int64_t p_i, int p_n) {
	const int64_t m = p_i % int64_t(p_n);
	return int(m < 0 ? m + int64_t(p_n) : m);
}

inline float lerpf(float p_a, float p_b, float p_t) {
	return p_a + (p_b - p_a) * p_t;
}

inline float srgb_to_linear(float p_c) {
	if (!(p_c > 0.0f)) {
		return 0.0f;
	}
	return p_c <= 0.04045f ? p_c / 12.92f : std::pow((p_c + 0.055f) / 1.055f, 2.4f);
}

inline float linear_to_srgb(float p_c) {
	if (!(p_c > 0.0f)) {
		return 0.0f;
	}
	return p_c <= 0.0031308f ? p_c * 12.92f : 1.055f * std::pow(p_c, 1.0f / 2.4f) - 0.055f;
}

inline std::array<float, 256> build_srgb_byte_lut() {
	std::array<float, 256> lut{};
	for (int i = 0; i < 256; i++) {
		lut[size_t(i)] = srgb_to_linear(float(i) / 255.0f);
	}
	return lut;
}

inline void write_rgba4f(float *p_dst, int64_t p_pixel, const Rgba4f &p_val) {
	const int64_t o = p_pixel * 4;
	p_dst[o + 0] = p_val.r;
	p_dst[o + 1] = p_val.g;
	p_dst[o + 2] = p_val.b;
	p_dst[o + 3] = p_val.a;
}

// Raster & mip pyramid (baker_hlod_atlas_rebake_raster.cpp)
bool build_normal_pyramid(const FloatImageView &p_src, std::vector<FloatImageBuf> &r_levels);
bool build_box_pyramid(const FloatImageView &p_src, std::vector<FloatImageBuf> &r_levels);
Rgba4f bilinear_float(const FloatImageBuf &p_img, double p_u, double p_v);
Rgba4f trilinear_float(const std::vector<FloatImageBuf> &p_levels, double p_u, double p_v, double p_lod);
void init_rebake_buffers(RebakeBuffers &r_out);
bool prepare_rebake_tris(RebakeScene &r_scene, const float *p_atlas_uvs, const float *p_source_uvs, const int32_t *p_indices, int64_t p_tri_count);
void bin_tris_to_bands(RebakeScene &r_scene);
void raster_band_worker(void *p_userdata, uint32_t p_band);
void gutter_band_worker(void *p_userdata, uint32_t p_band);

// Overlay & palette baking (baker_hlod_atlas_rebake_overlay.cpp)
double sample_rgba8_clamped(const Rgba8ImageView &p_tex, double p_u, double p_v, int p_channel, bool p_decode, const std::array<float, 256> &p_lut);
Rgba4d shade_overlay_texel(const OverlayLook &p_look, double p_u, double p_v, const std::array<float, 256> &p_lut);
void overlay_sample_row_worker(void *p_userdata, uint32_t p_row);
void overlay_resolve_row_worker(void *p_userdata, uint32_t p_row);
void palette_row_worker(void *p_userdata, uint32_t p_row);
OverlayAccum reduce_overlay_rows(const OverlayAccum *p_rows, int p_size);
double compute_overlay_coverage(const float *p_albedo, int p_size);

} // namespace hlod_rebake_detail
} // namespace GardenBaker
