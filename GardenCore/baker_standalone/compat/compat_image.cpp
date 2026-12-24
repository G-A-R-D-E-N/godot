/**************************************************************************/
/*  compat_image.cpp                                                      */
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

#include "compat_image_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace GardenImageCompat {

uint64_t format_level_bytes(int p_w, int p_h, Image::Format p_fmt) {
	if (p_w <= 0 || p_h <= 0) {
		return 0;
	}
	const uint64_t bx = static_cast<uint64_t>(std::max(1, (p_w + 3) >> 2));
	const uint64_t by = static_cast<uint64_t>(std::max(1, (p_h + 3) >> 2));
	switch (p_fmt) {
		case Image::FORMAT_DXT1:
		case Image::FORMAT_RGTC_R:
			return bx * by * 8ULL;
		case Image::FORMAT_DXT3:
		case Image::FORMAT_DXT5:
		case Image::FORMAT_RGTC_RG:
		case Image::FORMAT_BPTC_RGBA:
		case Image::FORMAT_BPTC_RGBF:
		case Image::FORMAT_BPTC_RGBFU:
		case Image::FORMAT_DXT5_RA_AS_RG:
			return bx * by * 16ULL;
		default: {
			const int ps = Image::get_format_pixel_size(p_fmt);
			return static_cast<uint64_t>(p_w) * static_cast<uint64_t>(p_h) * static_cast<uint64_t>(ps);
		}
	}
}

uint64_t format_total_bytes(int p_w, int p_h, bool p_mipmaps, Image::Format p_fmt) {
	if (!p_mipmaps) {
		return format_level_bytes(p_w, p_h, p_fmt);
	}
	int w = p_w;
	int h = p_h;
	uint64_t total = 0;
	while (true) {
		total += format_level_bytes(w, h, p_fmt);
		if (w == 1 && h == 1) {
			break;
		}
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}
	return total;
}

int compute_mip_count(int p_w, int p_h) {
	int side = std::max(p_w, p_h);
	int count = 0;
	while (side > 0) {
		count++;
		side >>= 1;
	}
	return std::max(1, count);
}

int get_u8_channel_count(Image::Format p_fmt) {
	switch (p_fmt) {
		case Image::FORMAT_L8:
		case Image::FORMAT_R8:
			return 1;
		case Image::FORMAT_LA8:
		case Image::FORMAT_RG8:
			return 2;
		case Image::FORMAT_RGB8:
			return 3;
		case Image::FORMAT_RGBA8:
			return 4;
		default:
			return 0;
	}
}

uint8_t clamp_u8_round(float p_v) {
	const float c = std::max(0.0f, std::min(1.0f, p_v));
	return static_cast<uint8_t>(std::lround(c * 255.0f));
}

uint16_t clamp_u16_round(float p_v) {
	const float c = std::max(0.0f, std::min(1.0f, p_v));
	return static_cast<uint16_t>(std::lround(c * 65535.0f));
}

} // namespace GardenImageCompat

namespace {

bool is_pixel_rw_supported(Image::Format p_fmt) {
	switch (p_fmt) {
		case Image::FORMAT_L8:
		case Image::FORMAT_LA8:
		case Image::FORMAT_R8:
		case Image::FORMAT_RG8:
		case Image::FORMAT_RGB8:
		case Image::FORMAT_RGBA8:
		case Image::FORMAT_R16:
		case Image::FORMAT_RF:
		case Image::FORMAT_RGBAF:
			return true;
		default:
			return false;
	}
}

Color read_pixel_at(const uint8_t *p_base, int p_w, int p_x, int p_y, Image::Format p_fmt) {
	const size_t idx = static_cast<size_t>(p_y) * static_cast<size_t>(p_w) + static_cast<size_t>(p_x);
	switch (p_fmt) {
		case Image::FORMAT_L8: {
			const float l = static_cast<float>(p_base[idx]) / 255.0f;
			return Color(l, l, l, 1.0f);
		}
		case Image::FORMAT_LA8: {
			const float l = static_cast<float>(p_base[idx * 2u + 0u]) / 255.0f;
			const float a = static_cast<float>(p_base[idx * 2u + 1u]) / 255.0f;
			return Color(l, l, l, a);
		}
		case Image::FORMAT_R8:
			return Color(static_cast<float>(p_base[idx]) / 255.0f, 0.0f, 0.0f, 1.0f);
		case Image::FORMAT_RG8:
			return Color(static_cast<float>(p_base[idx * 2u + 0u]) / 255.0f,
					static_cast<float>(p_base[idx * 2u + 1u]) / 255.0f, 0.0f, 1.0f);
		case Image::FORMAT_RGB8:
			return Color(static_cast<float>(p_base[idx * 3u + 0u]) / 255.0f,
					static_cast<float>(p_base[idx * 3u + 1u]) / 255.0f,
					static_cast<float>(p_base[idx * 3u + 2u]) / 255.0f, 1.0f);
		case Image::FORMAT_RGBA8:
			return Color(static_cast<float>(p_base[idx * 4u + 0u]) / 255.0f,
					static_cast<float>(p_base[idx * 4u + 1u]) / 255.0f,
					static_cast<float>(p_base[idx * 4u + 2u]) / 255.0f,
					static_cast<float>(p_base[idx * 4u + 3u]) / 255.0f);
		case Image::FORMAT_R16: {
			uint16_t v = 0;
			std::memcpy(&v, p_base + idx * 2u, 2u);
			return Color(static_cast<float>(v) / 65535.0f, 0.0f, 0.0f, 1.0f);
		}
		case Image::FORMAT_RF: {
			float v = 0.0f;
			std::memcpy(&v, p_base + idx * 4u, 4u);
			return Color(v, 0.0f, 0.0f, 1.0f);
		}
		case Image::FORMAT_RGBAF: {
			float v[4] = {};
			std::memcpy(v, p_base + idx * 16u, 16u);
			return Color(v[0], v[1], v[2], v[3]);
		}
		default:
			return Color();
	}
}

void write_pixel_at(uint8_t *p_base, int p_w, int p_x, int p_y, Image::Format p_fmt, const Color &p_c) {
	using GardenImageCompat::clamp_u16_round;
	using GardenImageCompat::clamp_u8_round;
	const size_t idx = static_cast<size_t>(p_y) * static_cast<size_t>(p_w) + static_cast<size_t>(p_x);
	const float val = std::max(p_c.r, std::max(p_c.g, p_c.b));
	switch (p_fmt) {
		case Image::FORMAT_L8:
			p_base[idx] = clamp_u8_round(val);
			break;
		case Image::FORMAT_LA8:
			p_base[idx * 2u + 0u] = clamp_u8_round(val);
			p_base[idx * 2u + 1u] = clamp_u8_round(p_c.a);
			break;
		case Image::FORMAT_R8:
			p_base[idx] = clamp_u8_round(p_c.r);
			break;
		case Image::FORMAT_RG8:
			p_base[idx * 2u + 0u] = clamp_u8_round(p_c.r);
			p_base[idx * 2u + 1u] = clamp_u8_round(p_c.g);
			break;
		case Image::FORMAT_RGB8:
			p_base[idx * 3u + 0u] = clamp_u8_round(p_c.r);
			p_base[idx * 3u + 1u] = clamp_u8_round(p_c.g);
			p_base[idx * 3u + 2u] = clamp_u8_round(p_c.b);
			break;
		case Image::FORMAT_RGBA8:
			p_base[idx * 4u + 0u] = clamp_u8_round(p_c.r);
			p_base[idx * 4u + 1u] = clamp_u8_round(p_c.g);
			p_base[idx * 4u + 2u] = clamp_u8_round(p_c.b);
			p_base[idx * 4u + 3u] = clamp_u8_round(p_c.a);
			break;
		case Image::FORMAT_R16: {
			const uint16_t v = clamp_u16_round(p_c.r);
			std::memcpy(p_base + idx * 2u, &v, 2u);
			break;
		}
		case Image::FORMAT_RF:
			std::memcpy(p_base + idx * 4u, &p_c.r, 4u);
			break;
		case Image::FORMAT_RGBAF: {
			const float v[4] = { p_c.r, p_c.g, p_c.b, p_c.a };
			std::memcpy(p_base + idx * 16u, v, 16u);
			break;
		}
		default:
			break;
	}
}

} // namespace

int Image::get_format_pixel_size(Format p_format) {
	switch (p_format) {
		case FORMAT_L8:
		case FORMAT_R8:
			return 1;
		case FORMAT_LA8:
		case FORMAT_RG8:
		case FORMAT_RGBA4444:
		case FORMAT_RGB565:
		case FORMAT_RH:
		case FORMAT_R16:
		case FORMAT_R16I:
			return 2;
		case FORMAT_RGB8:
			return 3;
		case FORMAT_RGBA8:
		case FORMAT_RF:
		case FORMAT_RGH:
		case FORMAT_RGBE9995:
		case FORMAT_RG16:
		case FORMAT_RG16I:
			return 4;
		case FORMAT_RGBH:
		case FORMAT_RGB16:
		case FORMAT_RGB16I:
			return 6;
		case FORMAT_RGF:
		case FORMAT_RGBAH:
		case FORMAT_RGBA16:
		case FORMAT_RGBA16I:
			return 8;
		case FORMAT_RGBF:
			return 12;
		case FORMAT_RGBAF:
			return 16;
		default:
			return 0;
	}
}

bool Image::is_format_compressed(Format p_format) {
	return (p_format >= FORMAT_DXT1 && p_format <= FORMAT_ASTC_8x8_HDR) ||
			p_format == FORMAT_ASTC_6x6 ||
			p_format == FORMAT_ASTC_6x6_HDR;
}

bool Image::can_decompress(const String &p_format_tag) {
	return p_format_tag == "s3tc" || p_format_tag == "bptc";
}

Ref<Image> Image::create_empty(int p_width, int p_height, bool p_use_mipmaps, Format p_format) {
	if (p_width < 1 || p_height < 1 || p_width > MAX_WIDTH || p_height > MAX_HEIGHT) {
		return Ref<Image>();
	}
	const uint64_t total = GardenImageCompat::format_total_bytes(p_width, p_height, p_use_mipmaps, p_format);
	if (total == 0) {
		return Ref<Image>();
	}
	Ref<Image> img;
	img.instantiate();
	img->width = p_width;
	img->height = p_height;
	img->mipmaps = p_use_mipmaps;
	img->format = p_format;
	if (img->data.resize(static_cast<int64_t>(total)) != OK) {
		return Ref<Image>();
	}
	std::memset(img->data.ptrw(), 0, static_cast<size_t>(total));
	return img;
}

Ref<Image> Image::create_from_data(int p_width, int p_height, bool p_use_mipmaps, Format p_format, const Vector<uint8_t> &p_data) {
	if (p_width < 1 || p_height < 1 || p_width > MAX_WIDTH || p_height > MAX_HEIGHT) {
		return Ref<Image>();
	}
	const uint64_t total = GardenImageCompat::format_total_bytes(p_width, p_height, p_use_mipmaps, p_format);
	if (total == 0 || static_cast<uint64_t>(p_data.size()) != total) {
		return Ref<Image>();
	}
	Ref<Image> img;
	img.instantiate();
	img->width = p_width;
	img->height = p_height;
	img->mipmaps = p_use_mipmaps;
	img->format = p_format;
	img->data = p_data;
	return img;
}

int64_t Image::get_mipmap_offset(int p_mipmap) const {
	if (is_empty()) {
		return -1;
	}
	const int level_count = mipmaps ? GardenImageCompat::compute_mip_count(width, height) : 1;
	if (p_mipmap < 0 || p_mipmap >= level_count) {
		return -1;
	}
	if (p_mipmap == 0) {
		return 0;
	}
	int w = width;
	int h = height;
	uint64_t offset = 0;
	for (int i = 0; i < p_mipmap; i++) {
		offset += GardenImageCompat::format_level_bytes(w, h, format);
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}
	return static_cast<int64_t>(offset);
}

void Image::convert(Format p_new_format) {
	if (p_new_format == format || is_empty()) {
		return;
	}
	if (!is_pixel_rw_supported(format) || !is_pixel_rw_supported(p_new_format)) {
		std::fprintf(stderr, "Image::convert: unsupported format conversion (%d -> %d); leaving image unchanged\n",
				static_cast<int>(format), static_cast<int>(p_new_format));
		return;
	}
	const uint64_t out_total = GardenImageCompat::format_total_bytes(width, height, mipmaps, p_new_format);
	Vector<uint8_t> out;
	if (out.resize(static_cast<int64_t>(out_total)) != OK) {
		return;
	}
	const uint8_t *src = data.ptr();
	uint8_t *dst = out.ptrw();
	int w = width;
	int h = height;
	uint64_t src_off = 0;
	uint64_t dst_off = 0;
	while (true) {
		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				Color c = read_pixel_at(src + src_off, w, x, y, format);
				if (p_new_format == FORMAT_L8 || p_new_format == FORMAT_LA8) {
					const float luma = 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
					c = Color(luma, luma, luma, c.a);
				}
				write_pixel_at(dst + dst_off, w, x, y, p_new_format, c);
			}
		}
		if (!mipmaps || (w == 1 && h == 1)) {
			break;
		}
		src_off += GardenImageCompat::format_level_bytes(w, h, format);
		dst_off += GardenImageCompat::format_level_bytes(w, h, p_new_format);
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}
	format = p_new_format;
	data = std::move(out);
}

void Image::clear_mipmaps() {
	if (!mipmaps || is_empty()) {
		mipmaps = false;
		return;
	}
	const uint64_t mip0 = GardenImageCompat::format_level_bytes(width, height, format);
	if (mip0 < static_cast<uint64_t>(data.size())) {
		data.resize(static_cast<int64_t>(mip0));
	}
	mipmaps = false;
}

Color Image::get_pixel(int p_x, int p_y) const {
	if (is_empty() || !is_pixel_rw_supported(format) || p_x < 0 || p_y < 0 || p_x >= width || p_y >= height) {
		return Color();
	}
	return read_pixel_at(data.ptr(), width, p_x, p_y, format);
}

void Image::set_pixel(int p_x, int p_y, const Color &p_color) {
	if (is_empty() || !is_pixel_rw_supported(format) || p_x < 0 || p_y < 0 || p_x >= width || p_y >= height) {
		return;
	}
	write_pixel_at(data.ptrw(), width, p_x, p_y, format, p_color);
}
