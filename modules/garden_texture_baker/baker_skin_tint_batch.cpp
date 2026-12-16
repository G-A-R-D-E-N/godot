/**************************************************************************/
/*  baker_skin_tint_batch.cpp                                             */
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

#include "baker_skin_tint_batch.h"

#include "baker_dds_codec.h"

#include "core/io/gpak_stex_packer.h"
#include "core/io/image.h"
#include "core/object/worker_thread_pool.h"
#include "core/templates/hash_map.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace GardenBaker {

namespace {

enum CharBakeMode {
	CHAR_MODE_SKIN = 0,
	CHAR_MODE_HAIR = 1,
	CHAR_MODE_PALETTE = 2,
};

struct DecodedRgbaImage {
	bool ok = false;
	String error;
	int width = 0;
	int height = 0;
	bool has_alpha = false;
	bool is_mono_white = false;
	std::vector<uint8_t> rgba8;
};

struct FaceLayerSpec {
	String mask_path;
	int mask_cache_idx = -1;
	PackedByteArray mask_dds_bytes;
	PackedByteArray mask_rgba8;
	int mask_width = 0;
	int mask_height = 0;
	String mask_name;
	float r = 1.0f;
	float g = 1.0f;
	float b = 1.0f;
	float opacity = 0.0f;
	uint32_t blend_op = 0;
	bool use_texture_color = false;
	bool alpha_mask = false;
};

struct SkinTintBatchItem {
	CharBakeMode mode = CHAR_MODE_SKIN;
	String source_path;
	int source_cache_idx = -1;
	PackedByteArray source_dds_bytes;
	PackedByteArray source_rgba8;
	int source_width = 0;
	int source_height = 0;

	bool has_tint = false;
	bool multiply_tint = false;
	float tint[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

	String palette_path;
	int palette_cache_idx = -1;
	PackedByteArray palette_dds_bytes;
	PackedByteArray palette_rgba8;
	int palette_width = 0;
	int palette_height = 0;
	double palette_row = 0.0;

	std::vector<FaceLayerSpec> layers;

	String virtual_path;
	bool srgb = true;
	bool return_rgba8 = false;
	int requested_format = -1;
	uint32_t streaming_min = 0;
	uint32_t streaming_max = 0;
	int zstd_level = 3;
	float rdo_lambda = 0.0f;

	bool ok = false;
	String error;
	int width = 0;
	int height = 0;
	int godot_format = -1;
	int mip_count = 1;
	BakeFormat bake_format = FORMAT_BC1;
	int baker_job_index = -1;
	BakeJob baker_job;
	PackedByteArray out_rgba8;
	PackedByteArray stex_bytes;
};

struct PaletteTap {
	int i0 = 0;
	int i1 = 0;
	double f = 0.0;
};

uint8_t to_byte(float p_value) {
	const float scaled = std::round(p_value * 255.0f);
	return static_cast<uint8_t>(std::clamp(scaled, 0.0f, 255.0f));
}

float soft_light_ch(float p_diffuse, float p_tint, float p_alpha) {
	const double b = static_cast<double>(p_diffuse);
	const double s = static_cast<double>(p_tint);
	const double r = (s < 0.5)
			? (2.0 * b * s + b * b * (1.0 - 2.0 * s))
			: (2.0 * b * (1.0 - s) + std::sqrt(b) * (2.0 * s - 1.0));
	return static_cast<float>(b + (r - b) * static_cast<double>(p_alpha));
}

float overlay_ch(float p_diffuse, float p_tint, float p_alpha) {
	const double b = static_cast<double>(p_diffuse);
	const double s = static_cast<double>(p_tint);
	const double r = (b < 0.5) ? (2.0 * b * s) : (1.0 - 2.0 * (1.0 - b) * (1.0 - s));
	return static_cast<float>(b + (r - b) * static_cast<double>(p_alpha));
}

float hard_light_ch(float p_diffuse, float p_tint, float p_alpha) {
	const double b = static_cast<double>(p_diffuse);
	const double s = static_cast<double>(p_tint);
	const double r = (s < 0.5) ? (2.0 * b * s) : (1.0 - 2.0 * (1.0 - b) * (1.0 - s));
	return static_cast<float>(b + (r - b) * static_cast<double>(p_alpha));
}

float multiply_ch(float p_diffuse, float p_tint, float p_alpha) {
	return p_diffuse + (p_diffuse * p_tint - p_diffuse) * p_alpha;
}

float alpha_blend_ch(float p_diffuse, float p_tint, float p_alpha) {
	return p_diffuse + (p_tint - p_diffuse) * p_alpha;
}

float hair_tint_ch(float p_diffuse, float p_tint, float p_alpha) {
	const float d = std::clamp(p_diffuse, 0.0f, 1.0f);
	const float t = std::clamp(p_tint, 0.0f, 1.0f);
	const float tinted = std::clamp(2.0f * d * t, 0.0f, 1.0f);
	return d + (tinted - d) * p_alpha;
}

float blend_channel(float p_diffuse, float p_tint, float p_alpha, uint32_t p_op) {
	switch (p_op) {
		case 1:
			return multiply_ch(p_diffuse, p_tint, p_alpha);
		case 2:
			return overlay_ch(p_diffuse, p_tint, p_alpha);
		case 3:
			return soft_light_ch(p_diffuse, p_tint, p_alpha);
		case 4:
			return hard_light_ch(p_diffuse, p_tint, p_alpha);
		default:
			return alpha_blend_ch(p_diffuse, p_tint, p_alpha);
	}
}

bool scan_has_transparent_pixels(const uint8_t *p_rgba, size_t p_bytes) {
	for (size_t i = 3; i < p_bytes; i += 4u) {
		if (p_rgba[i] < 255) {
			return true;
		}
	}
	return false;
}

bool scan_is_monochrome_white_mask(const uint8_t *p_rgba, size_t p_bytes) {
	int visible = 0;
	for (size_t i = 0; i + 3 < p_bytes; i += 4u) {
		if (p_rgba[i + 3] < 16) {
			continue;
		}
		visible++;
		const uint8_t r = p_rgba[i + 0];
		const uint8_t g = p_rgba[i + 1];
		const uint8_t b = p_rgba[i + 2];
		const int mn = std::min(r, std::min(g, b));
		const int mx = std::max(r, std::max(g, b));
		if (mn < 235 || (mx - mn) > 12) {
			return false;
		}
	}
	return visible > 0;
}

bool is_near_white(float p_r, float p_g, float p_b) {
	return p_r >= 0.94f && p_g >= 0.94f && p_b >= 0.94f;
}

bool is_lip_mask_name(const String &p_text) {
	return !p_text.is_empty() && p_text.findn("lip") >= 0;
}

bool decode_dds_bytes_to_rgba8(const uint8_t *p_bytes, size_t p_size, DecodedRgbaImage &r_out) {
	if (p_bytes == nullptr || p_size < 128) {
		r_out.error = "empty or truncated DDS buffer";
		return false;
	}
	ParsedDdsHeader hdr;
	if (parse_dds_header(p_bytes, p_size, hdr) && hdr.orig_width > 0 && hdr.orig_height > 0) {
		const uint64_t off = static_cast<uint64_t>(hdr.data_offset);
		const uint64_t lvl_bytes = dds_block_level_bytes(hdr.orig_width, hdr.orig_height, hdr.block_bytes);
		if (off + lvl_bytes <= p_size) {
			const BcDecodeRequest req{ hdr.godot_format, p_bytes + off, static_cast<size_t>(lvl_bytes), hdr.orig_width, hdr.orig_height, hdr.signed_rgtc };
			bool has_alpha = false;
			if (decode_bc_level_to_rgba8(req, r_out.rgba8, &has_alpha)) {
				r_out.width = hdr.orig_width;
				r_out.height = hdr.orig_height;
				r_out.has_alpha = has_alpha;
				r_out.is_mono_white = scan_is_monochrome_white_mask(r_out.rgba8.data(), r_out.rgba8.size());
				r_out.ok = true;
				return true;
			}
		}
	}

	Vector<uint8_t> buf;
	if (buf.resize(static_cast<int64_t>(p_size)) != OK) {
		r_out.error = "out of memory loading DDS";
		return false;
	}
	std::memcpy(buf.ptrw(), p_bytes, p_size);
	Ref<Image> img;
	img.instantiate();
	if (img->load_dds_from_buffer(buf) != OK || img->is_empty()) {
		r_out.error = "failed to decode DDS image";
		return false;
	}
	if (img->is_compressed() && img->decompress() != OK) {
		r_out.error = "failed to decompress DDS image";
		return false;
	}
	img->clear_mipmaps();
	if (img->get_format() != Image::FORMAT_RGBA8) {
		img->convert(Image::FORMAT_RGBA8);
	}
	const Vector<uint8_t> data = img->get_data();
	const int w = img->get_width();
	const int h = img->get_height();
	const size_t expected = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
	if (w <= 0 || h <= 0 || static_cast<size_t>(data.size()) < expected) {
		r_out.error = "decoded DDS RGBA8 size mismatch";
		return false;
	}
	r_out.width = w;
	r_out.height = h;
	r_out.rgba8.assign(data.ptr(), data.ptr() + expected);
	r_out.has_alpha = scan_has_transparent_pixels(r_out.rgba8.data(), r_out.rgba8.size());
	r_out.is_mono_white = scan_is_monochrome_white_mask(r_out.rgba8.data(), r_out.rgba8.size());
	r_out.ok = true;
	return true;
}

void decode_dds_file_to_cache(const String &p_path, DecodedRgbaImage &r_out) {
	std::vector<uint8_t> raw;
	if (!read_dds_file_bytes(p_path, raw, r_out.error)) {
		return;
	}
	decode_dds_bytes_to_rgba8(raw.data(), raw.size(), r_out);
}

void build_rgb_luts(const float p_tint[4], bool p_hair, bool p_multiply, uint8_t r_luts[3][256]) {
	const float alpha = std::clamp(p_tint[3], 0.0f, 1.0f);
	for (int c = 0; c < 3; c++) {
		const float tc = p_tint[c];
		for (int v = 0; v < 256; v++) {
			const float d = static_cast<float>(v) / 255.0f;
			float out_v = 0.0f;
			if (p_hair) {
				out_v = hair_tint_ch(d, tc, alpha);
			} else if (p_multiply) {
				out_v = multiply_ch(d, tc, alpha);
			} else {
				out_v = soft_light_ch(d, tc, alpha);
			}
			r_luts[c][v] = to_byte(out_v);
		}
	}
}

void apply_rgb_luts_inplace(uint8_t *p_rgba, size_t p_bytes, const uint8_t p_luts[3][256]) {
	for (size_t i = 0; i + 3 < p_bytes; i += 4u) {
		p_rgba[i + 0] = p_luts[0][p_rgba[i + 0]];
		p_rgba[i + 1] = p_luts[1][p_rgba[i + 1]];
		p_rgba[i + 2] = p_luts[2][p_rgba[i + 2]];
	}
}

PaletteTap palette_taps(double p_t, int p_n) {
	const double s = p_t * static_cast<double>(p_n) - 0.5;
	const int i = static_cast<int>(std::floor(s));
	return PaletteTap{
		std::clamp(i, 0, p_n - 1),
		std::clamp(i + 1, 0, p_n - 1),
		s - static_cast<double>(i),
	};
}

uint8_t palette_sample(const uint8_t *p_pal, int p_pw, const PaletteTap &p_col, const PaletteTap &p_row, int p_c) {
	const auto sample_px = [p_pal, p_pw, p_c](int p_x, int p_y) -> double {
		return static_cast<double>(p_pal[(static_cast<size_t>(p_y) * p_pw + p_x) * 4u + p_c]) / 255.0;
	};
	const double r0 = sample_px(p_col.i0, p_row.i0) * (1.0 - p_col.f) + sample_px(p_col.i1, p_row.i0) * p_col.f;
	const double r1 = sample_px(p_col.i0, p_row.i1) * (1.0 - p_col.f) + sample_px(p_col.i1, p_row.i1) * p_col.f;
	const double v = (r0 * (1.0 - p_row.f) + r1 * p_row.f) * 255.0;
	return static_cast<uint8_t>(std::clamp(std::round(v), 0.0, 255.0));
}

void apply_palette_row_inplace(uint8_t *p_rgba, size_t p_bytes, const DecodedRgbaImage &p_pal, double p_row) {
	if (!p_pal.ok || p_pal.width <= 0 || p_pal.height <= 0) {
		return;
	}
	const PaletteTap row_tap = palette_taps(std::clamp(p_row, 0.0, 1.0), p_pal.height);
	uint8_t lut[256 * 3];
	for (int g = 0; g < 256; g++) {
		const PaletteTap col_tap = palette_taps(static_cast<double>(g) / 255.0, p_pal.width);
		for (int c = 0; c < 3; c++) {
			lut[g * 3 + c] = palette_sample(p_pal.rgba8.data(), p_pal.width, col_tap, row_tap, c);
		}
	}
	for (size_t i = 0; i + 3 < p_bytes; i += 4u) {
		const size_t idx = static_cast<size_t>(p_rgba[i + 1]) * 3u;
		p_rgba[i + 0] = lut[idx + 0];
		p_rgba[i + 1] = lut[idx + 1];
		p_rgba[i + 2] = lut[idx + 2];
	}
}

void composite_face_layer_inplace(
		uint8_t *p_rgba,
		int p_w,
		int p_h,
		const DecodedRgbaImage &p_mask,
		const FaceLayerSpec &p_layer) {
	if (p_w <= 0 || p_h <= 0 || !p_mask.ok || p_mask.width <= 0 || p_mask.height <= 0) {
		return;
	}
	const float opacity = std::isfinite(p_layer.opacity) ? std::clamp(p_layer.opacity, 0.0f, 1.0f) : 0.0f;
	if (opacity <= 0.0f) {
		return;
	}
	const float r = std::clamp(p_layer.r, 0.0f, 1.0f);
	const float g = std::clamp(p_layer.g, 0.0f, 1.0f);
	const float b = std::clamp(p_layer.b, 0.0f, 1.0f);
	if (p_layer.use_texture_color) {
		if (!p_mask.has_alpha || p_mask.is_mono_white) {
			return;
		}
	} else {
		const String &label = p_layer.mask_name.is_empty() ? p_layer.mask_path : p_layer.mask_name;
		if (is_lip_mask_name(label) && is_near_white(r, g, b)) {
			return;
		}
	}

	const bool same_size = (p_w == p_mask.width && p_h == p_mask.height);
	const bool alpha_only = p_layer.use_texture_color || (p_layer.alpha_mask && p_mask.has_alpha);
	const uint8_t *mask_ptr = p_mask.rgba8.data();
	const int mw = p_mask.width;
	const int mh = p_mask.height;

	for (int y = 0; y < p_h; y++) {
		const int my = same_size ? y : std::clamp(static_cast<int>((int64_t(y) * mh) / p_h), 0, mh - 1);
		const size_t dst_row = static_cast<size_t>(y) * p_w * 4u;
		const size_t mask_row = static_cast<size_t>(my) * mw * 4u;
		for (int x = 0; x < p_w; x++) {
			const int mx = same_size ? x : std::clamp(static_cast<int>((int64_t(x) * mw) / p_w), 0, mw - 1);
			const size_t mi = mask_row + static_cast<size_t>(mx) * 4u;
			const float mask_alpha = static_cast<float>(mask_ptr[mi + 3]) / 255.0f;
			const float mask_weight = alpha_only
					? mask_alpha
					: (static_cast<float>(mask_ptr[mi + 0]) / 255.0f) * mask_alpha;
			const float weight = mask_weight * opacity;
			if (weight <= 0.0f) {
				continue;
			}
			const float sr = p_layer.use_texture_color ? static_cast<float>(mask_ptr[mi + 0]) / 255.0f : r;
			const float sg = p_layer.use_texture_color ? static_cast<float>(mask_ptr[mi + 1]) / 255.0f : g;
			const float sb = p_layer.use_texture_color ? static_cast<float>(mask_ptr[mi + 2]) / 255.0f : b;

			const size_t pi = dst_row + static_cast<size_t>(x) * 4u;
			p_rgba[pi + 0] = to_byte(blend_channel(static_cast<float>(p_rgba[pi + 0]) / 255.0f, sr, weight, p_layer.blend_op));
			p_rgba[pi + 1] = to_byte(blend_channel(static_cast<float>(p_rgba[pi + 1]) / 255.0f, sg, weight, p_layer.blend_op));
			p_rgba[pi + 2] = to_byte(blend_channel(static_cast<float>(p_rgba[pi + 2]) / 255.0f, sb, weight, p_layer.blend_op));
		}
	}
}

int godot_format_for_bake(BakeFormat p_fmt) {
	switch (p_fmt) {
		case FORMAT_BC1:
			return Image::FORMAT_DXT1;
		case FORMAT_BC2:
			return Image::FORMAT_DXT3;
		case FORMAT_BC3:
			return Image::FORMAT_DXT5;
		case FORMAT_BC4:
			return Image::FORMAT_RGTC_R;
		case FORMAT_BC5:
			return Image::FORMAT_RGTC_RG;
		case FORMAT_BC7:
			return Image::FORMAT_BPTC_RGBA;
		case FORMAT_RGBA8:
			return Image::FORMAT_RGBA8;
		default:
			return Image::FORMAT_DXT5;
	}
}

bool resolve_inline_rgba(
		const PackedByteArray &p_rgba,
		int p_w,
		int p_h,
		DecodedRgbaImage &r_out) {
	const size_t expected = static_cast<size_t>(p_w) * static_cast<size_t>(p_h) * 4u;
	if (p_w <= 0 || p_h <= 0 || static_cast<size_t>(p_rgba.size()) < expected) {
		r_out.error = "invalid inline RGBA8 dimensions";
		return false;
	}
	r_out.width = p_w;
	r_out.height = p_h;
	r_out.rgba8.assign(p_rgba.ptr(), p_rgba.ptr() + expected);
	r_out.has_alpha = scan_has_transparent_pixels(r_out.rgba8.data(), r_out.rgba8.size());
	r_out.is_mono_white = scan_is_monochrome_white_mask(r_out.rgba8.data(), r_out.rgba8.size());
	r_out.ok = true;
	return true;
}

const DecodedRgbaImage *resolve_image_source(
		int p_cache_idx,
		const PackedByteArray &p_dds_bytes,
		const PackedByteArray &p_rgba8,
		int p_w,
		int p_h,
		const std::vector<DecodedRgbaImage> &p_cache,
		DecodedRgbaImage &r_local) {
	if (p_cache_idx >= 0 && static_cast<size_t>(p_cache_idx) < p_cache.size()) {
		return &p_cache[static_cast<size_t>(p_cache_idx)];
	}
	if (!p_rgba8.is_empty()) {
		resolve_inline_rgba(p_rgba8, p_w, p_h, r_local);
		return &r_local;
	}
	if (!p_dds_bytes.is_empty()) {
		decode_dds_bytes_to_rgba8(p_dds_bytes.ptr(), static_cast<size_t>(p_dds_bytes.size()), r_local);
		return &r_local;
	}
	r_local.error = "missing source image";
	return &r_local;
}

void prepare_single_item(SkinTintBatchItem &r_item, const std::vector<DecodedRgbaImage> &p_cache) {
	DecodedRgbaImage local_src;
	const DecodedRgbaImage *src = resolve_image_source(
			r_item.source_cache_idx,
			r_item.source_dds_bytes,
			r_item.source_rgba8,
			r_item.source_width,
			r_item.source_height,
			p_cache,
			local_src);
	if (src == nullptr || !src->ok) {
		r_item.error = (src != nullptr && !src->error.is_empty()) ? src->error : "failed to load source texture";
		return;
	}

	r_item.width = src->width;
	r_item.height = src->height;
	std::vector<uint8_t> pixels = src->rgba8;

	if (r_item.mode == CHAR_MODE_PALETTE) {
		DecodedRgbaImage local_pal;
		const DecodedRgbaImage *pal = resolve_image_source(
				r_item.palette_cache_idx,
				r_item.palette_dds_bytes,
				r_item.palette_rgba8,
				r_item.palette_width,
				r_item.palette_height,
				p_cache,
				local_pal);
		if (pal == nullptr || !pal->ok) {
			r_item.error = (pal != nullptr && !pal->error.is_empty()) ? pal->error : "failed to load palette texture";
			return;
		}
		apply_palette_row_inplace(pixels.data(), pixels.size(), *pal, r_item.palette_row);
	} else if (r_item.has_tint) {
		uint8_t luts[3][256];
		build_rgb_luts(r_item.tint, r_item.mode == CHAR_MODE_HAIR, r_item.multiply_tint, luts);
		apply_rgb_luts_inplace(pixels.data(), pixels.size(), luts);
	}

	for (const FaceLayerSpec &layer : r_item.layers) {
		if (layer.opacity <= 0.0f) {
			continue;
		}
		DecodedRgbaImage local_mask;
		const DecodedRgbaImage *mask = resolve_image_source(
				layer.mask_cache_idx,
				layer.mask_dds_bytes,
				layer.mask_rgba8,
				layer.mask_width,
				layer.mask_height,
				p_cache,
				local_mask);
		if (mask != nullptr && mask->ok) {
			composite_face_layer_inplace(pixels.data(), r_item.width, r_item.height, *mask, layer);
		}
	}

	if (r_item.return_rgba8) {
		if (r_item.out_rgba8.resize(static_cast<int64_t>(pixels.size())) != OK) {
			r_item.error = "out of memory allocating RGBA8 output";
			return;
		}
		std::memcpy(r_item.out_rgba8.ptrw(), pixels.data(), pixels.size());
		r_item.godot_format = Image::FORMAT_RGBA8;
		r_item.mip_count = 1;
		r_item.ok = true;
		return;
	}

	BakeFormat fmt = FORMAT_BC1;
	if (r_item.requested_format >= 0 && is_valid_bake_format(r_item.requested_format)) {
		fmt = static_cast<BakeFormat>(r_item.requested_format);
	} else {
		const bool has_alpha = scan_has_transparent_pixels(pixels.data(), pixels.size());
		fmt = has_alpha ? FORMAT_BC3 : FORMAT_BC1;
	}
	if ((r_item.width & 3) != 0 || (r_item.height & 3) != 0) {
		fmt = FORMAT_RGBA8;
	}

	Vector<uint8_t> src_buf;
	if (src_buf.resize(static_cast<int64_t>(pixels.size())) != OK) {
		r_item.error = "out of memory preparing bake job";
		return;
	}
	std::memcpy(src_buf.ptrw(), pixels.data(), pixels.size());

	r_item.bake_format = fmt;
	r_item.godot_format = godot_format_for_bake(fmt);
	r_item.baker_job.kind = JOB_PACK_TEXTURE;
	r_item.baker_job.pack.out_width = r_item.width;
	r_item.baker_job.pack.out_height = r_item.height;
	r_item.baker_job.pack.format = fmt;
	r_item.baker_job.pack.mip_flags = r_item.srgb ? MIP_FLAG_SRGB : MIP_FLAG_NONE;
	r_item.baker_job.pack.rdo_lambda = r_item.rdo_lambda;
	r_item.baker_job.pack.channel_sources.push_back(src_buf);
	for (int c = 0; c < 4; c++) {
		r_item.baker_job.pack.channels[c] = { 0, r_item.width, r_item.height, SRC_FMT_RGBA8, c, 0 };
	}
	r_item.ok = true;
}

void pack_single_item(SkinTintBatchItem &r_item, const Vector<BakeJobResult> &p_results) {
	if (!r_item.ok || r_item.return_rgba8) {
		return;
	}
	if (r_item.baker_job_index < 0 || r_item.baker_job_index >= p_results.size()) {
		r_item.ok = false;
		r_item.error = "missing texture baker result";
		return;
	}
	const BakeJobResult &res = p_results[r_item.baker_job_index];
	if (res.status != OK || res.data.is_empty()) {
		r_item.ok = false;
		r_item.error = "texture baker compression failed";
		return;
	}
	r_item.mip_count = res.mip_count;

	const GpakStexPackRequest preq{
		r_item.godot_format,
		r_item.width,
		r_item.height,
		res.data.ptr(),
		static_cast<uint64_t>(res.data.size()),
		r_item.streaming_min,
		r_item.streaming_max,
		r_item.zstd_level,
	};
	std::vector<uint8_t> stex_buf;
	if (gpak_pack_stex_v2(preq, stex_buf) != OK) {
		r_item.ok = false;
		r_item.error = "GSTF v2 packing failed";
		return;
	}
	if (r_item.stex_bytes.resize(static_cast<int64_t>(stex_buf.size())) != OK) {
		r_item.ok = false;
		r_item.error = "out of memory allocating STEX buffer";
		return;
	}
	std::memcpy(r_item.stex_bytes.ptrw(), stex_buf.data(), stex_buf.size());
}

bool can_use_worker_pool(int p_count) {
	if (p_count <= 1) {
		return false;
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (wtp == nullptr || wtp->get_thread_count() <= 1) {
		return false;
	}
	return wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

int register_cache_path(const String &p_path, HashMap<String, int> &r_map, std::vector<String> &r_paths) {
	if (p_path.is_empty()) {
		return -1;
	}
	const String key = p_path.to_lower();
	if (const int *existing = r_map.getptr(key)) {
		return *existing;
	}
	const int idx = static_cast<int>(r_paths.size());
	r_paths.push_back(p_path);
	r_map.insert(key, idx);
	return idx;
}

CharBakeMode parse_char_mode(const Variant &p_val) {
	if (p_val.get_type() == Variant::INT) {
		const int m = int(p_val);
		if (m == CHAR_MODE_HAIR) {
			return CHAR_MODE_HAIR;
		}
		if (m == CHAR_MODE_PALETTE) {
			return CHAR_MODE_PALETTE;
		}
		return CHAR_MODE_SKIN;
	}
	const String s = String(p_val).to_lower();
	if (s == "hair") {
		return CHAR_MODE_HAIR;
	}
	if (s == "palette") {
		return CHAR_MODE_PALETTE;
	}
	return CHAR_MODE_SKIN;
}

void parse_tint_array(const Variant &p_val, bool &r_has_tint, float r_tint[4]) {
	const PackedFloat32Array arr = PackedFloat32Array(p_val);
	if (arr.size() < 3) {
		return;
	}
	r_has_tint = true;
	r_tint[0] = arr[0];
	r_tint[1] = arr[1];
	r_tint[2] = arr[2];
	r_tint[3] = (arr.size() >= 4) ? arr[3] : 1.0f;
}

void parse_face_layers(
		const Array &p_layers,
		std::vector<FaceLayerSpec> &r_out,
		HashMap<String, int> &r_path_map,
		std::vector<String> &r_paths) {
	r_out.reserve(static_cast<size_t>(p_layers.size()));
	for (int i = 0; i < p_layers.size(); i++) {
		const Dictionary ld = p_layers[i];
		FaceLayerSpec layer;
		layer.mask_path = String(ld.get("mask_path", String()));
		layer.mask_cache_idx = register_cache_path(layer.mask_path, r_path_map, r_paths);
		layer.mask_dds_bytes = PackedByteArray(ld.get("mask_dds_bytes", PackedByteArray()));
		layer.mask_rgba8 = PackedByteArray(ld.get("mask_rgba8", PackedByteArray()));
		layer.mask_width = int(ld.get("mask_width", 0));
		layer.mask_height = int(ld.get("mask_height", 0));
		layer.mask_name = String(ld.get("mask_name", String()));
		layer.r = float(ld.get("r", 1.0f));
		layer.g = float(ld.get("g", 1.0f));
		layer.b = float(ld.get("b", 1.0f));
		layer.opacity = float(ld.get("opacity", 0.0f));
		layer.blend_op = static_cast<uint32_t>(std::max<int64_t>(0, int64_t(ld.get("blend_op", 0))));
		layer.use_texture_color = bool(ld.get("use_texture_color", false));
		layer.alpha_mask = bool(ld.get("alpha_mask", false));
		r_out.push_back(layer);
	}
}

void parse_batch_specs(
		const Array &p_specs,
		std::vector<SkinTintBatchItem> &r_items,
		std::vector<String> &r_cache_paths) {
	HashMap<String, int> path_map;
	const int count = p_specs.size();
	r_items.resize(static_cast<size_t>(count));
	for (int i = 0; i < count; i++) {
		const Dictionary spec = p_specs[i];
		SkinTintBatchItem &it = r_items[static_cast<size_t>(i)];
		it.mode = parse_char_mode(spec.get("mode", "skin"));
		it.source_path = String(spec.get("source_path", String()));
		it.source_cache_idx = register_cache_path(it.source_path, path_map, r_cache_paths);
		it.source_dds_bytes = PackedByteArray(spec.get("source_dds_bytes", PackedByteArray()));
		it.source_rgba8 = PackedByteArray(spec.get("source_rgba8", PackedByteArray()));
		it.source_width = int(spec.get("source_width", 0));
		it.source_height = int(spec.get("source_height", 0));
		it.multiply_tint = bool(spec.get("multiply", false));
		if (spec.has("tint")) {
			parse_tint_array(spec["tint"], it.has_tint, it.tint);
		}
		it.palette_path = String(spec.get("palette_path", String()));
		it.palette_cache_idx = register_cache_path(it.palette_path, path_map, r_cache_paths);
		it.palette_dds_bytes = PackedByteArray(spec.get("palette_dds_bytes", PackedByteArray()));
		it.palette_rgba8 = PackedByteArray(spec.get("palette_rgba8", PackedByteArray()));
		it.palette_width = int(spec.get("palette_width", 0));
		it.palette_height = int(spec.get("palette_height", 0));
		it.palette_row = double(spec.get("palette_row", 0.0));
		if (spec.has("layers")) {
			parse_face_layers(Array(spec["layers"]), it.layers, path_map, r_cache_paths);
		}
		it.virtual_path = String(spec.get("virtual_path", String()));
		it.srgb = bool(spec.get("srgb", true));
		it.return_rgba8 = bool(spec.get("return_rgba8", false));
		it.requested_format = int(spec.get("format", -1));
		it.streaming_min = static_cast<uint32_t>(std::max<int64_t>(0, int64_t(spec.get("streaming_min", 0))));
		it.streaming_max = static_cast<uint32_t>(std::max<int64_t>(0, int64_t(spec.get("streaming_max", 0))));
		it.zstd_level = int(spec.get("zstd_level", 3));
		it.rdo_lambda = float(spec.get("rdo_lambda", 0.0f));
	}
}

struct DecodeCacheCtx {
	const String *paths = nullptr;
	DecodedRgbaImage *cache = nullptr;
};

void decode_cache_cb(void *p_ud, uint32_t p_idx) {
	DecodeCacheCtx *ctx = static_cast<DecodeCacheCtx *>(p_ud);
	decode_dds_file_to_cache(ctx->paths[p_idx], ctx->cache[p_idx]);
}

void run_decode_cache_phase(const std::vector<String> &p_paths, std::vector<DecodedRgbaImage> &r_cache) {
	const int count = static_cast<int>(p_paths.size());
	r_cache.resize(static_cast<size_t>(count));
	if (count == 0) {
		return;
	}
	if (can_use_worker_pool(count)) {
		DecodeCacheCtx ctx{ p_paths.data(), r_cache.data() };
		WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&decode_cache_cb, &ctx, count, -1, true, "GardenSkinDdsCache");
		wtp->wait_for_group_task_completion(gid);
		return;
	}
	for (int i = 0; i < count; i++) {
		decode_dds_file_to_cache(p_paths[static_cast<size_t>(i)], r_cache[static_cast<size_t>(i)]);
	}
}

struct PrepItemCtx {
	SkinTintBatchItem *items = nullptr;
	const std::vector<DecodedRgbaImage> *cache = nullptr;
};

void prep_skin_cb(void *p_ud, uint32_t p_idx) {
	PrepItemCtx *ctx = static_cast<PrepItemCtx *>(p_ud);
	prepare_single_item(ctx->items[p_idx], *ctx->cache);
}

void run_composite_phase(std::vector<SkinTintBatchItem> &r_items, const std::vector<DecodedRgbaImage> &p_cache) {
	const int count = static_cast<int>(r_items.size());
	if (can_use_worker_pool(count)) {
		PrepItemCtx ctx{ r_items.data(), &p_cache };
		WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&prep_skin_cb, &ctx, count, -1, true, "GardenSkinComposite");
		wtp->wait_for_group_task_completion(gid);
		return;
	}
	for (int i = 0; i < count; i++) {
		prepare_single_item(r_items[static_cast<size_t>(i)], p_cache);
	}
}

void run_bake_wave(IBakerBackend *p_backend, std::vector<SkinTintBatchItem> &r_items, Vector<BakeJobResult> &r_results) {
	Vector<BakeJob> bake_jobs;
	for (SkinTintBatchItem &it : r_items) {
		if (!it.ok || it.return_rgba8 || it.baker_job.pack.channel_sources.is_empty()) {
			continue;
		}
		it.baker_job.job_id = static_cast<int32_t>(bake_jobs.size());
		it.baker_job_index = static_cast<int>(bake_jobs.size());
		bake_jobs.push_back(it.baker_job);
	}
	if (!bake_jobs.is_empty() && p_backend != nullptr) {
		p_backend->execute_batch(bake_jobs, r_results);
	}
}

struct PackItemCtx {
	SkinTintBatchItem *items = nullptr;
	const Vector<BakeJobResult> *results = nullptr;
};

void pack_skin_cb(void *p_ud, uint32_t p_idx) {
	PackItemCtx *ctx = static_cast<PackItemCtx *>(p_ud);
	pack_single_item(ctx->items[p_idx], *ctx->results);
}

void run_pack_phase(std::vector<SkinTintBatchItem> &r_items, const Vector<BakeJobResult> &p_results) {
	const int count = static_cast<int>(r_items.size());
	if (can_use_worker_pool(count)) {
		PackItemCtx ctx{ r_items.data(), &p_results };
		WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&pack_skin_cb, &ctx, count, -1, true, "GardenSkinStexPack");
		wtp->wait_for_group_task_completion(gid);
		return;
	}
	for (int i = 0; i < count; i++) {
		pack_single_item(r_items[static_cast<size_t>(i)], p_results);
	}
}

Dictionary build_item_result(SkinTintBatchItem &r_item, GpakWriter *p_writer) {
	if (r_item.ok && !r_item.return_rgba8 && p_writer != nullptr) {
		if (r_item.virtual_path.is_empty()) {
			r_item.ok = false;
			r_item.error = "empty virtual_path with GpakWriter";
		} else {
			const Error add_err = p_writer->add_bytes(r_item.virtual_path, r_item.stex_bytes, GpakWriter::COMPRESSION_RAW);
			if (add_err != OK) {
				r_item.ok = false;
				r_item.error = vformat("gpak add_bytes failed (%d)", static_cast<int>(add_err));
			}
		}
		r_item.stex_bytes.clear();
	}
	Dictionary d;
	d["ok"] = r_item.ok;
	d["error"] = r_item.error;
	d["width"] = r_item.width;
	d["height"] = r_item.height;
	d["godot_format"] = r_item.godot_format;
	d["mip_count"] = r_item.mip_count;
	if (r_item.return_rgba8) {
		d["rgba8"] = r_item.out_rgba8;
	} else if (p_writer == nullptr) {
		d["stex_bytes"] = r_item.stex_bytes;
	}
	return d;
}

} // namespace

Array execute_skin_tint_batch(
		IBakerBackend *p_backend,
		const Array &p_specs,
		const Ref<GpakWriter> &p_writer) {
	const int count = p_specs.size();
	Array out;
	if (count == 0) {
		return out;
	}

	std::vector<SkinTintBatchItem> items;
	std::vector<String> cache_paths;
	parse_batch_specs(p_specs, items, cache_paths);

	std::vector<DecodedRgbaImage> decoded_cache;
	run_decode_cache_phase(cache_paths, decoded_cache);
	run_composite_phase(items, decoded_cache);

	Vector<BakeJobResult> bake_results;
	run_bake_wave(p_backend, items, bake_results);
	run_pack_phase(items, bake_results);

	GpakWriter *writer_ptr = p_writer.is_valid() ? p_writer.ptr() : nullptr;
	out.resize(count);
	for (int i = 0; i < count; i++) {
		out[i] = build_item_result(items[static_cast<size_t>(i)], writer_ptr);
	}
	return out;
}

} // namespace GardenBaker
