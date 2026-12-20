/**************************************************************************/
/*  baker_hlod_atlas_rebake_raster.cpp                                    */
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

#include "baker_hlod_atlas_rebake_internal.h"

namespace GardenBaker {
namespace hlod_rebake_detail {
namespace {

float fetch_float_texel(const FloatImageBuf &p_img, int p_x, int p_y, int p_c) {
	const int wx = wrap_index(p_x, p_img.width);
	const int wy = wrap_index(p_y, p_img.height);
	return p_img.data[(size_t(wy) * size_t(p_img.width) + size_t(wx)) * 4 + size_t(p_c)];
}

bool decode_normals_buf(const FloatImageView &p_src, FloatImageBuf &r_dst) {
	int64_t pixels = 0;
	int64_t floats = 0;
	if (!checked_mul_i64(p_src.width, p_src.height, pixels) || !checked_mul_i64(pixels, 4, floats)) {
		return false;
	}
	r_dst.width = p_src.width;
	r_dst.height = p_src.height;
	r_dst.data.assign(size_t(floats), 0.0f);
	for (int64_t i = 0; i < pixels; i++) {
		const size_t o = size_t(i) * 4;
		const float nx = p_src.data[o + 0] * 2.0f - 1.0f;
		const float ny = p_src.data[o + 1] * 2.0f - 1.0f;
		const float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
		const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
		const bool valid = len > k_normal_eps;
		r_dst.data[o + 0] = valid ? nx / len : 0.0f;
		r_dst.data[o + 1] = valid ? ny / len : 0.0f;
		r_dst.data[o + 2] = valid ? nz / len : 1.0f;
		r_dst.data[o + 3] = 1.0f;
	}
	return true;
}

Rgba4f avg_quad_texel(const FloatImageBuf &p_src, int p_x, int p_y) {
	const int x0 = std::min(p_x * 2, p_src.width - 1);
	const int x1 = std::min(p_x * 2 + 1, p_src.width - 1);
	const int y0 = std::min(p_y * 2, p_src.height - 1);
	const int y1 = std::min(p_y * 2 + 1, p_src.height - 1);
	const size_t i00 = (size_t(y0) * size_t(p_src.width) + size_t(x0)) * 4;
	const size_t i10 = (size_t(y0) * size_t(p_src.width) + size_t(x1)) * 4;
	const size_t i01 = (size_t(y1) * size_t(p_src.width) + size_t(x0)) * 4;
	const size_t i11 = (size_t(y1) * size_t(p_src.width) + size_t(x1)) * 4;
	const float *d = p_src.data.data();
	return {
		0.25f * (d[i00 + 0] + d[i10 + 0] + d[i01 + 0] + d[i11 + 0]),
		0.25f * (d[i00 + 1] + d[i10 + 1] + d[i01 + 1] + d[i11 + 1]),
		0.25f * (d[i00 + 2] + d[i10 + 2] + d[i01 + 2] + d[i11 + 2]),
		0.25f * (d[i00 + 3] + d[i10 + 3] + d[i01 + 3] + d[i11 + 3]),
	};
}

bool halve_float_image(const FloatImageBuf &p_src, FloatImageBuf &r_dst) {
	const int w = std::max(1, p_src.width >> 1);
	const int h = std::max(1, p_src.height >> 1);
	int64_t pixels = 0;
	int64_t floats = 0;
	if (!checked_mul_i64(w, h, pixels) || !checked_mul_i64(pixels, 4, floats)) {
		return false;
	}
	r_dst.width = w;
	r_dst.height = h;
	r_dst.data.assign(size_t(floats), 0.0f);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			write_rgba4f(r_dst.data.data(), int64_t(y) * w + x, avg_quad_texel(p_src, x, y));
		}
	}
	return true;
}

bool expand_pyramid(FloatImageBuf &&p_level0, std::vector<FloatImageBuf> &r_levels) {
	r_levels.clear();
	r_levels.push_back(std::move(p_level0));
	while (r_levels.back().width > 1 || r_levels.back().height > 1) {
		FloatImageBuf next;
		if (!halve_float_image(r_levels.back(), next)) {
			r_levels.clear();
			return false;
		}
		r_levels.push_back(std::move(next));
	}
	return true;
}

double compute_lod(const std::vector<FloatImageBuf> &p_levels, const RebakeTri &p_tri) {
	if (p_levels.empty() || std::abs(p_tri.area) < k_area_eps) {
		return 0.0;
	}
	const double du1 = p_tri.sb_u - p_tri.sa_u;
	const double dv1 = p_tri.sb_v - p_tri.sa_v;
	const double du2 = p_tri.sc_u - p_tri.sa_u;
	const double dv2 = p_tri.sc_v - p_tri.sa_v;
	const double w0 = double(p_levels[0].width);
	const double h0 = double(p_levels[0].height);
	const double src_area = std::abs(du1 * dv2 - du2 * dv1) * w0 * h0;
	if (!(src_area > 0.0)) {
		return 0.0;
	}
	const double max_lod = double(p_levels.size() - 1);
	return std::clamp(0.5 * std::log2(src_area / std::abs(p_tri.area)), 0.0, max_lod);
}

void write_normal_sample(RebakeBuffers &r_out, int64_t p_at, const Rgba4f &p_mean) {
	write_rgba4f(r_out.mean_normals, p_at, { p_mean.r, p_mean.g, p_mean.b, 1.0f });
	const float len = std::sqrt(p_mean.r * p_mean.r + p_mean.g * p_mean.g + p_mean.b * p_mean.b);
	if (len > k_normal_eps) {
		write_rgba4f(r_out.normal, p_at, { p_mean.r / len * 0.5f + 0.5f, p_mean.g / len * 0.5f + 0.5f, p_mean.b / len * 0.5f + 0.5f, 1.0f });
	} else {
		write_rgba4f(r_out.normal, p_at, { 0.5f, 0.5f, 1.0f, 1.0f });
	}
}

bool compute_barycentric(const RebakeTri &p_tri, double p_px, double p_py, double &r_wa, double &r_wb, double &r_wc) {
	if (std::abs(p_tri.area) < k_area_eps) {
		if (std::abs(p_px - p_tri.ax) > 1.0 || std::abs(p_py - p_tri.ay) > 1.0) {
			return false;
		}
		r_wa = 1.0;
		r_wb = 0.0;
		r_wc = 0.0;
		return true;
	}
	r_wb = ((p_px - p_tri.ax) * (p_tri.cy - p_tri.ay) - (p_tri.cx - p_tri.ax) * (p_py - p_tri.ay)) / p_tri.area;
	r_wc = ((p_tri.bx - p_tri.ax) * (p_py - p_tri.ay) - (p_px - p_tri.ax) * (p_tri.by - p_tri.ay)) / p_tri.area;
	r_wa = 1.0 - r_wb - r_wc;
	return r_wa >= k_edge_eps && r_wb >= k_edge_eps && r_wc >= k_edge_eps;
}

void shade_raster_pixel(RebakeScene &r_scene, const RebakeTri &p_tri, int64_t p_at, double p_u, double p_v) {
	if (!r_scene.normal_levels.empty()) {
		write_normal_sample(r_scene.out, p_at, trilinear_float(r_scene.normal_levels, p_u, p_v, p_tri.normal_lod));
	}
	if (!r_scene.smooth_spec_levels.empty()) {
		write_rgba4f(r_scene.out.smooth_spec, p_at, trilinear_float(r_scene.smooth_spec_levels, p_u, p_v, p_tri.smooth_spec_lod));
	}
	r_scene.out.written[p_at] = 1;
}

void raster_tri_in_rows(RebakeScene &r_scene, const RebakeTri &p_tri, int p_row_start, int p_row_end) {
	const int y0 = std::max(p_tri.y0, p_row_start);
	const int y1 = std::min(p_tri.y1, p_row_end - 1);
	for (int y = y0; y <= y1; y++) {
		const double py = double(y) + 0.5;
		for (int x = p_tri.x0; x <= p_tri.x1; x++) {
			double wa = 0.0;
			double wb = 0.0;
			double wc = 0.0;
			if (!compute_barycentric(p_tri, double(x) + 0.5, py, wa, wb, wc)) {
				continue;
			}
			const double u = wa * p_tri.sa_u + wb * p_tri.sb_u + wc * p_tri.sc_u;
			const double v = wa * p_tri.sa_v + wb * p_tri.sb_v + wc * p_tri.sc_v;
			shade_raster_pixel(r_scene, p_tri, int64_t(y) * r_scene.size + x, u, v);
		}
	}
}

void copy_rgba4f(float *p_buf, int64_t p_from, int64_t p_to) {
	const int64_t sf = p_from * 4;
	const int64_t dt = p_to * 4;
	p_buf[dt + 0] = p_buf[sf + 0];
	p_buf[dt + 1] = p_buf[sf + 1];
	p_buf[dt + 2] = p_buf[sf + 2];
	p_buf[dt + 3] = p_buf[sf + 3];
}

int64_t find_written_neighbour(const uint8_t *p_front, int p_size, int p_x, int p_y) {
	for (int dy = -1; dy <= 1; dy++) {
		const int ny = p_y + dy;
		if (ny < 0 || ny >= p_size) {
			continue;
		}
		for (int dx = -1; dx <= 1; dx++) {
			const int nx = p_x + dx;
			if ((dx | dy) == 0 || nx < 0 || nx >= p_size) {
				continue;
			}
			const int64_t idx = int64_t(ny) * p_size + nx;
			if (p_front[idx] != 0) {
				return idx;
			}
		}
	}
	return -1;
}

RebakeTri build_rebake_tri(const RebakeScene &p_scene, const float *p_atlas, const float *p_source, const int32_t *p_idx) {
	const int64_t a = p_idx[0];
	const int64_t b = p_idx[1];
	const int64_t c = p_idx[2];
	const double s = double(p_scene.size);
	RebakeTri t;
	t.ax = double(p_atlas[a * 2 + 0]) * s;
	t.ay = double(p_atlas[a * 2 + 1]) * s;
	t.bx = double(p_atlas[b * 2 + 0]) * s;
	t.by = double(p_atlas[b * 2 + 1]) * s;
	t.cx = double(p_atlas[c * 2 + 0]) * s;
	t.cy = double(p_atlas[c * 2 + 1]) * s;
	t.sa_u = double(p_source[a * 2 + 0]);
	t.sa_v = double(p_source[a * 2 + 1]);
	t.sb_u = double(p_source[b * 2 + 0]);
	t.sb_v = double(p_source[b * 2 + 1]);
	t.sc_u = double(p_source[c * 2 + 0]);
	t.sc_v = double(p_source[c * 2 + 1]);
	t.area = (t.bx - t.ax) * (t.cy - t.ay) - (t.cx - t.ax) * (t.by - t.ay);
	const double max_coord = double(p_scene.size - 1);
	t.x0 = int(std::clamp(std::floor(std::min({ t.ax, t.bx, t.cx })), 0.0, max_coord + 1.0));
	t.x1 = int(std::clamp(std::ceil(std::max({ t.ax, t.bx, t.cx })), -1.0, max_coord));
	t.y0 = int(std::clamp(std::floor(std::min({ t.ay, t.by, t.cy })), 0.0, max_coord + 1.0));
	t.y1 = int(std::clamp(std::ceil(std::max({ t.ay, t.by, t.cy })), -1.0, max_coord));
	t.normal_lod = compute_lod(p_scene.normal_levels, t);
	t.smooth_spec_lod = compute_lod(p_scene.smooth_spec_levels, t);
	return t;
}

} // namespace

bool build_normal_pyramid(const FloatImageView &p_src, std::vector<FloatImageBuf> &r_levels) {
	FloatImageBuf decoded;
	if (!decode_normals_buf(p_src, decoded)) {
		return false;
	}
	return expand_pyramid(std::move(decoded), r_levels);
}

bool build_box_pyramid(const FloatImageView &p_src, std::vector<FloatImageBuf> &r_levels) {
	int64_t pixels = 0;
	int64_t floats = 0;
	if (!checked_mul_i64(p_src.width, p_src.height, pixels) || !checked_mul_i64(pixels, 4, floats)) {
		return false;
	}
	FloatImageBuf level0;
	level0.width = p_src.width;
	level0.height = p_src.height;
	level0.data.assign(p_src.data, p_src.data + size_t(floats));
	return expand_pyramid(std::move(level0), r_levels);
}

Rgba4f bilinear_float(const FloatImageBuf &p_img, double p_u, double p_v) {
	const double wu = p_u - std::floor(p_u);
	const double wv = p_v - std::floor(p_v);
	const double fx = wu * double(p_img.width) - 0.5;
	const double fy = wv * double(p_img.height) - 0.5;
	const int x0 = int(std::floor(fx));
	const int y0 = int(std::floor(fy));
	const float tx = float(fx - double(x0));
	const float ty = float(fy - double(y0));
	float r[4] = {};
	for (int c = 0; c < 4; c++) {
		const float top = lerpf(fetch_float_texel(p_img, x0, y0, c), fetch_float_texel(p_img, x0 + 1, y0, c), tx);
		const float bot = lerpf(fetch_float_texel(p_img, x0, y0 + 1, c), fetch_float_texel(p_img, x0 + 1, y0 + 1, c), tx);
		r[c] = lerpf(top, bot, ty);
	}
	return { r[0], r[1], r[2], r[3] };
}

Rgba4f trilinear_float(const std::vector<FloatImageBuf> &p_levels, double p_u, double p_v, double p_lod) {
	const int last = int(p_levels.size()) - 1;
	const int l = std::clamp(int(std::floor(p_lod)), 0, last);
	const Rgba4f near = bilinear_float(p_levels[size_t(l)], p_u, p_v);
	const float t = float(p_lod - double(l));
	if (t <= 0.0f || l + 1 >= int(p_levels.size())) {
		return near;
	}
	const Rgba4f far = bilinear_float(p_levels[size_t(l + 1)], p_u, p_v);
	return {
		lerpf(near.r, far.r, t),
		lerpf(near.g, far.g, t),
		lerpf(near.b, far.b, t),
		lerpf(near.a, far.a, t),
	};
}

void init_rebake_buffers(RebakeBuffers &r_out) {
	const int64_t total = int64_t(r_out.size) * int64_t(r_out.size);
	const Rgba4f norm_def{ 0.5f, 0.5f, 1.0f, 1.0f };
	const Rgba4f mean_def{ 0.0f, 0.0f, 1.0f, 1.0f };
	const Rgba4f spec_def{ 1.0f, 1.0f, 1.0f, 1.0f };
	for (int64_t i = 0; i < total; i++) {
		write_rgba4f(r_out.normal, i, norm_def);
		write_rgba4f(r_out.mean_normals, i, mean_def);
		write_rgba4f(r_out.smooth_spec, i, spec_def);
		r_out.written[i] = 0;
	}
}

bool prepare_rebake_tris(RebakeScene &r_scene, const float *p_atlas_uvs, const float *p_source_uvs, const int32_t *p_indices, int64_t p_tri_count) {
	r_scene.tris.clear();
	r_scene.tris.reserve(size_t(std::max<int64_t>(0, p_tri_count)));
	for (int64_t t = 0; t < p_tri_count; t++) {
		r_scene.tris.push_back(build_rebake_tri(r_scene, p_atlas_uvs, p_source_uvs, p_indices + t * 3));
	}
	return true;
}

void bin_tris_to_bands(RebakeScene &r_scene) {
	const int bands = (r_scene.size + r_scene.band_rows - 1) / r_scene.band_rows;
	r_scene.band_tris.assign(size_t(bands), {});
	for (size_t i = 0; i < r_scene.tris.size(); i++) {
		const RebakeTri &tri = r_scene.tris[i];
		if (tri.x0 > tri.x1 || tri.y0 > tri.y1) {
			continue;
		}
		const int b0 = std::max(0, tri.y0 / r_scene.band_rows);
		const int b1 = std::min(bands - 1, tri.y1 / r_scene.band_rows);
		for (int b = b0; b <= b1; b++) {
			r_scene.band_tris[size_t(b)].push_back(uint32_t(i));
		}
	}
}

void raster_band_worker(void *p_userdata, uint32_t p_band) {
	auto *scene = static_cast<RebakeScene *>(p_userdata);
	const int row_start = int(p_band) * scene->band_rows;
	const int row_end = std::min(row_start + scene->band_rows, scene->size);
	const std::vector<uint32_t> &list = scene->band_tris[size_t(p_band)];
	for (uint32_t ti : list) {
		raster_tri_in_rows(*scene, scene->tris[size_t(ti)], row_start, row_end);
	}
}

void gutter_band_worker(void *p_userdata, uint32_t p_band) {
	auto *ctx = static_cast<GutterContext *>(p_userdata);
	const int y0 = int(p_band) * k_raster_band_rows;
	const int y1 = std::min(y0 + k_raster_band_rows, ctx->size);
	for (int y = y0; y < y1; y++) {
		for (int x = 0; x < ctx->size; x++) {
			const int64_t dst = int64_t(y) * ctx->size + x;
			if (ctx->front[dst] != 0) {
				ctx->next[dst] = 1;
				continue;
			}
			const int64_t from = find_written_neighbour(ctx->front, ctx->size, x, y);
			ctx->next[dst] = from >= 0 ? 1 : 0;
			if (from < 0) {
				continue;
			}
			copy_rgba4f(ctx->out.normal, from, dst);
			copy_rgba4f(ctx->out.mean_normals, from, dst);
			copy_rgba4f(ctx->out.smooth_spec, from, dst);
		}
	}
}

} // namespace hlod_rebake_detail
} // namespace GardenBaker
