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

#include "core/io/image.h"

#include "core/io/marshalls.h"
#include "core/math/math_defs.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace {

constexpr uint32_t DDS_CAPS2_CUBEMAP = 0x200u;
constexpr uint32_t DDS_CAPS2_VOLUME = 0x200000u;
constexpr uint32_t DX10_DIM_TEXTURE2D = 3u;
constexpr uint32_t DX10_MISC_TEXTURECUBE = 0x4u;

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

void unpack_rgb565(uint16_t p_c, uint8_t r_rgb[3]) {
	const uint8_t r5 = static_cast<uint8_t>((p_c >> 11) & 31u);
	const uint8_t g6 = static_cast<uint8_t>((p_c >> 5) & 63u);
	const uint8_t b5 = static_cast<uint8_t>(p_c & 31u);
	r_rgb[0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
	r_rgb[1] = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
	r_rgb[2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
}

void decode_bc1_block_rgba(const uint8_t p_block[8], uint8_t r_rgba[64]) {
	const uint16_t c0 = decode_uint16(p_block + 0);
	const uint16_t c1 = decode_uint16(p_block + 2);
	uint8_t pal[4][4] = {};
	unpack_rgb565(c0, pal[0]);
	unpack_rgb565(c1, pal[1]);
	pal[0][3] = 255;
	pal[1][3] = 255;
	if (c0 > c1) {
		for (int c = 0; c < 3; c++) {
			pal[2][c] = static_cast<uint8_t>((2 * pal[0][c] + pal[1][c] + 1) / 3);
			pal[3][c] = static_cast<uint8_t>((pal[0][c] + 2 * pal[1][c] + 1) / 3);
		}
		pal[2][3] = 255;
		pal[3][3] = 255;
	} else {
		for (int c = 0; c < 3; c++) {
			pal[2][c] = static_cast<uint8_t>((pal[0][c] + pal[1][c]) / 2);
			pal[3][c] = 0;
		}
		pal[2][3] = 255;
		pal[3][3] = 0;
	}
	const uint32_t idx = decode_uint32(p_block + 4);
	for (int i = 0; i < 16; i++) {
		const uint32_t sel = (idx >> (i * 2)) & 3u;
		std::memcpy(r_rgba + i * 4, pal[sel], 4);
	}
}

void decode_bc4_block_chan(const uint8_t p_block[8], uint8_t r_out[16]) {
	const uint8_t r0 = p_block[0];
	const uint8_t r1 = p_block[1];
	uint8_t pal[8];
	pal[0] = r0;
	pal[1] = r1;
	if (r0 > r1) {
		for (int i = 1; i <= 6; i++) {
			pal[i + 1] = static_cast<uint8_t>(((7 - i) * r0 + i * r1 + 3) / 7);
		}
	} else {
		for (int i = 1; i <= 4; i++) {
			pal[i + 1] = static_cast<uint8_t>(((5 - i) * r0 + i * r1 + 2) / 5);
		}
		pal[6] = 0;
		pal[7] = 255;
	}
	uint64_t bits = 0;
	for (int i = 0; i < 6; i++) {
		bits |= static_cast<uint64_t>(p_block[2 + i]) << (i * 8);
	}
	for (int i = 0; i < 16; i++) {
		r_out[i] = pal[(bits >> (i * 3)) & 7ULL];
	}
}

void decode_bc_4color_block_opaque(const uint8_t p_block[8], uint8_t r_rgba[64]) {
	const uint16_t c0 = decode_uint16(p_block + 0);
	const uint16_t c1 = decode_uint16(p_block + 2);
	uint8_t pal[4][3] = {};
	unpack_rgb565(c0, pal[0]);
	unpack_rgb565(c1, pal[1]);
	for (int c = 0; c < 3; c++) {
		pal[2][c] = static_cast<uint8_t>((2 * pal[0][c] + pal[1][c] + 1) / 3);
		pal[3][c] = static_cast<uint8_t>((pal[0][c] + 2 * pal[1][c] + 1) / 3);
	}
	const uint32_t idx = decode_uint32(p_block + 4);
	for (int i = 0; i < 16; i++) {
		const uint32_t sel = (idx >> (i * 2)) & 3u;
		r_rgba[i * 4 + 0] = pal[sel][0];
		r_rgba[i * 4 + 1] = pal[sel][1];
		r_rgba[i * 4 + 2] = pal[sel][2];
		r_rgba[i * 4 + 3] = 255;
	}
}

bool decode_bc_block(Image::Format p_fmt, const uint8_t *p_src, uint8_t r_tile[64]) {
	switch (p_fmt) {
		case Image::FORMAT_DXT1:
			decode_bc1_block_rgba(p_src, r_tile);
			return true;
		case Image::FORMAT_DXT3:
			decode_bc_4color_block_opaque(p_src + 8, r_tile);
			for (int i = 0; i < 16; i++) {
				const uint8_t byte_val = p_src[i >> 1];
				const uint8_t a4 = (i & 1) ? ((byte_val >> 4) & 0x0Fu) : (byte_val & 0x0Fu);
				r_tile[i * 4 + 3] = static_cast<uint8_t>((a4 << 4) | a4);
			}
			return true;
		case Image::FORMAT_DXT5: {
			uint8_t alpha[16];
			decode_bc4_block_chan(p_src, alpha);
			decode_bc_4color_block_opaque(p_src + 8, r_tile);
			for (int i = 0; i < 16; i++) {
				r_tile[i * 4 + 3] = alpha[i];
			}
			return true;
		}
		case Image::FORMAT_RGTC_R: {
			uint8_t ch[16];
			decode_bc4_block_chan(p_src, ch);
			for (int i = 0; i < 16; i++) {
				r_tile[i * 4 + 0] = ch[i];
				r_tile[i * 4 + 1] = 0;
				r_tile[i * 4 + 2] = 0;
				r_tile[i * 4 + 3] = 255;
			}
			return true;
		}
		case Image::FORMAT_RGTC_RG: {
			uint8_t rch[16];
			uint8_t gch[16];
			decode_bc4_block_chan(p_src, rch);
			decode_bc4_block_chan(p_src + 8, gch);
			for (int i = 0; i < 16; i++) {
				r_tile[i * 4 + 0] = rch[i];
				r_tile[i * 4 + 1] = gch[i];
				r_tile[i * 4 + 2] = 255;
				r_tile[i * 4 + 3] = 255;
			}
			return true;
		}
		default:
			return false;
	}
}

void fix_signed_rgtc_buf(uint8_t *p_data, size_t p_size, Image::Format p_fmt) {
	const size_t step = (p_fmt == Image::FORMAT_RGTC_RG) ? 16u : 8u;
	for (size_t off = 0; off + step <= p_size; off += step) {
		p_data[off + 0] = static_cast<uint8_t>(static_cast<int>(static_cast<int8_t>(p_data[off + 0])) + 128);
		p_data[off + 1] = static_cast<uint8_t>(static_cast<int>(static_cast<int8_t>(p_data[off + 1])) + 128);
		if (step == 16u) {
			p_data[off + 8] = static_cast<uint8_t>(static_cast<int>(static_cast<int8_t>(p_data[off + 8])) + 128);
			p_data[off + 9] = static_cast<uint8_t>(static_cast<int>(static_cast<int8_t>(p_data[off + 9])) + 128);
		}
	}
}

bool map_dds_dxgi(uint32_t p_dxgi, Image::Format &r_fmt, bool &r_signed_rgtc) {
	r_signed_rgtc = false;
	switch (p_dxgi) {
		case 70:
		case 71:
		case 72:
			r_fmt = Image::FORMAT_DXT1;
			return true;
		case 73:
		case 74:
		case 75:
			r_fmt = Image::FORMAT_DXT3;
			return true;
		case 76:
		case 77:
		case 78:
			r_fmt = Image::FORMAT_DXT5;
			return true;
		case 79:
		case 80:
		case 81:
			r_fmt = Image::FORMAT_RGTC_R;
			r_signed_rgtc = (p_dxgi == 81);
			return true;
		case 82:
		case 83:
		case 84:
			r_fmt = Image::FORMAT_RGTC_RG;
			r_signed_rgtc = (p_dxgi == 84);
			return true;
		case 94:
		case 95:
			r_fmt = Image::FORMAT_BPTC_RGBFU;
			return true;
		case 96:
			r_fmt = Image::FORMAT_BPTC_RGBF;
			return true;
		case 97:
		case 98:
		case 99:
			r_fmt = Image::FORMAT_BPTC_RGBA;
			return true;
		default:
			return false;
	}
}

bool map_dds_fourcc(const uint8_t p_cc[4], uint32_t &r_dxgi) {
	if (std::memcmp(p_cc, "DXT1", 4) == 0) {
		r_dxgi = 71;
		return true;
	}
	if (std::memcmp(p_cc, "DXT3", 4) == 0) {
		r_dxgi = 74;
		return true;
	}
	if (std::memcmp(p_cc, "DXT5", 4) == 0) {
		r_dxgi = 77;
		return true;
	}
	if (std::memcmp(p_cc, "ATI1", 4) == 0 || std::memcmp(p_cc, "BC4U", 4) == 0) {
		r_dxgi = 80;
		return true;
	}
	if (std::memcmp(p_cc, "BC4S", 4) == 0) {
		r_dxgi = 81;
		return true;
	}
	if (std::memcmp(p_cc, "ATI2", 4) == 0 || std::memcmp(p_cc, "BC5U", 4) == 0) {
		r_dxgi = 83;
		return true;
	}
	if (std::memcmp(p_cc, "BC5S", 4) == 0) {
		r_dxgi = 84;
		return true;
	}
	return false;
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
	const size_t idx = static_cast<size_t>(p_y) * static_cast<size_t>(p_w) + static_cast<size_t>(p_x);
	switch (p_fmt) {
		case Image::FORMAT_L8:
			p_base[idx] = clamp_u8_round(0.2126f * p_c.r + 0.7152f * p_c.g + 0.0722f * p_c.b);
			break;
		case Image::FORMAT_LA8:
			p_base[idx * 2u + 0u] = clamp_u8_round(0.2126f * p_c.r + 0.7152f * p_c.g + 0.0722f * p_c.b);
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

double lanczos_kernel(double p_x, double p_a) {
	if (p_x == 0.0) {
		return 1.0;
	}
	if (std::fabs(p_x) >= p_a) {
		return 0.0;
	}
	const double px = Math::PI * p_x;
	return (std::sin(px) / px) * (std::sin(px / p_a) / (px / p_a));
}

void resample_u8_level(
		const uint8_t *p_src,
		int p_sw,
		int p_sh,
		uint8_t *p_dst,
		int p_dw,
		int p_dh,
		int p_ch,
		Image::Interpolation p_interp) {
	if (p_interp == Image::INTERPOLATE_NEAREST) {
		for (int y = 0; y < p_dh; y++) {
			const int sy = std::min(p_sh - 1, (y * p_sh) / p_dh);
			for (int x = 0; x < p_dw; x++) {
				const int sx = std::min(p_sw - 1, (x * p_sw) / p_dw);
				std::memcpy(
						p_dst + (static_cast<size_t>(y) * p_dw + x) * p_ch,
						p_src + (static_cast<size_t>(sy) * p_sw + sx) * p_ch,
						static_cast<size_t>(p_ch));
			}
		}
		return;
	}

	if (p_interp == Image::INTERPOLATE_LANCZOS) {
		constexpr double kA = 3.0;
		const double sx_scale = static_cast<double>(p_sw) / static_cast<double>(p_dw);
		const double sy_scale = static_cast<double>(p_sh) / static_cast<double>(p_dh);
		const double fx = std::max(1.0, sx_scale);
		const double fy = std::max(1.0, sy_scale);
		const int rx = static_cast<int>(std::ceil(kA * fx));
		const int ry = static_cast<int>(std::ceil(kA * fy));
		for (int y = 0; y < p_dh; y++) {
			const double cy = (static_cast<double>(y) + 0.5) * sy_scale - 0.5;
			const int y0 = std::max(0, static_cast<int>(std::floor(cy)) - ry);
			const int y1 = std::min(p_sh - 1, static_cast<int>(std::floor(cy)) + ry);
			for (int x = 0; x < p_dw; x++) {
				const double cx = (static_cast<double>(x) + 0.5) * sx_scale - 0.5;
				const int x0 = std::max(0, static_cast<int>(std::floor(cx)) - rx);
				const int x1 = std::min(p_sw - 1, static_cast<int>(std::floor(cx)) + rx);
				double acc[4] = {};
				double wsum = 0.0;
				for (int sy = y0; sy <= y1; sy++) {
					const double wy = lanczos_kernel((static_cast<double>(sy) - cy) / fy, kA);
					if (wy == 0.0) {
						continue;
					}
					for (int sx = x0; sx <= x1; sx++) {
						const double wx = lanczos_kernel((static_cast<double>(sx) - cx) / fx, kA);
						const double w = wx * wy;
						if (w == 0.0) {
							continue;
						}
						const uint8_t *sp = p_src + (static_cast<size_t>(sy) * p_sw + sx) * p_ch;
						for (int c = 0; c < p_ch; c++) {
							acc[c] += static_cast<double>(sp[c]) * w;
						}
						wsum += w;
					}
				}
				uint8_t *dp = p_dst + (static_cast<size_t>(y) * p_dw + x) * p_ch;
				const double inv = (wsum != 0.0) ? (1.0 / wsum) : 0.0;
				for (int c = 0; c < p_ch; c++) {
					const double v = std::max(0.0, std::min(255.0, acc[c] * inv));
					dp[c] = static_cast<uint8_t>(std::lround(v));
				}
			}
		}
		return;
	}

	// Bilinear (also fallback for cubic/trilinear).
	for (int y = 0; y < p_dh; y++) {
		const double fy = ((static_cast<double>(y) + 0.5) * static_cast<double>(p_sh) / static_cast<double>(p_dh)) - 0.5;
		const int y0 = std::max(0, std::min(p_sh - 1, static_cast<int>(std::floor(fy))));
		const int y1 = std::min(p_sh - 1, y0 + 1);
		const double ty = std::max(0.0, std::min(1.0, fy - static_cast<double>(y0)));
		for (int x = 0; x < p_dw; x++) {
			const double fx = ((static_cast<double>(x) + 0.5) * static_cast<double>(p_sw) / static_cast<double>(p_dw)) - 0.5;
			const int x0 = std::max(0, std::min(p_sw - 1, static_cast<int>(std::floor(fx))));
			const int x1 = std::min(p_sw - 1, x0 + 1);
			const double tx = std::max(0.0, std::min(1.0, fx - static_cast<double>(x0)));
			const uint8_t *p00 = p_src + (static_cast<size_t>(y0) * p_sw + x0) * p_ch;
			const uint8_t *p10 = p_src + (static_cast<size_t>(y0) * p_sw + x1) * p_ch;
			const uint8_t *p01 = p_src + (static_cast<size_t>(y1) * p_sw + x0) * p_ch;
			const uint8_t *p11 = p_src + (static_cast<size_t>(y1) * p_sw + x1) * p_ch;
			uint8_t *dp = p_dst + (static_cast<size_t>(y) * p_dw + x) * p_ch;
			for (int c = 0; c < p_ch; c++) {
				const double top = static_cast<double>(p00[c]) * (1.0 - tx) + static_cast<double>(p10[c]) * tx;
				const double bot = static_cast<double>(p01[c]) * (1.0 - tx) + static_cast<double>(p11[c]) * tx;
				const double val = top * (1.0 - ty) + bot * ty;
				dp[c] = static_cast<uint8_t>(std::lround(std::max(0.0, std::min(255.0, val))));
			}
		}
	}
}

void box_downsample_u8(const uint8_t *p_src, int p_sw, int p_sh, uint8_t *p_dst, int p_dw, int p_dh, int p_ch, bool p_renormalize) {
	for (int y = 0; y < p_dh; y++) {
		const int sy0 = std::min(p_sh - 1, y * 2);
		const int sy1 = std::min(p_sh - 1, sy0 + 1);
		for (int x = 0; x < p_dw; x++) {
			const int sx0 = std::min(p_sw - 1, x * 2);
			const int sx1 = std::min(p_sw - 1, sx0 + 1);
			const uint8_t *samples[4] = {
				p_src + (static_cast<size_t>(sy0) * p_sw + sx0) * p_ch,
				p_src + (static_cast<size_t>(sy0) * p_sw + sx1) * p_ch,
				p_src + (static_cast<size_t>(sy1) * p_sw + sx0) * p_ch,
				p_src + (static_cast<size_t>(sy1) * p_sw + sx1) * p_ch,
			};
			uint8_t *dp = p_dst + (static_cast<size_t>(y) * p_dw + x) * p_ch;
			if (p_renormalize && p_ch >= 3) {
				float nx = 0.0f;
				float ny = 0.0f;
				float nz = 0.0f;
				for (int s = 0; s < 4; s++) {
					nx += (static_cast<float>(samples[s][0]) / 255.0f) * 2.0f - 1.0f;
					ny += (static_cast<float>(samples[s][1]) / 255.0f) * 2.0f - 1.0f;
					nz += (static_cast<float>(samples[s][2]) / 255.0f) * 2.0f - 1.0f;
				}
				const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
				if (len > 1e-6f) {
					nx /= len;
					ny /= len;
					nz /= len;
				} else {
					nx = 0.0f;
					ny = 0.0f;
					nz = 1.0f;
				}
				dp[0] = clamp_u8_round(nx * 0.5f + 0.5f);
				dp[1] = clamp_u8_round(ny * 0.5f + 0.5f);
				dp[2] = clamp_u8_round(nz * 0.5f + 0.5f);
				if (p_ch == 4) {
					const uint32_t a = samples[0][3] + samples[1][3] + samples[2][3] + samples[3][3];
					dp[3] = static_cast<uint8_t>((a + 2u) >> 2);
				}
			} else {
				for (int c = 0; c < p_ch; c++) {
					const uint32_t sum = samples[0][c] + samples[1][c] + samples[2][c] + samples[3][c];
					dp[c] = static_cast<uint8_t>((sum + 2u) >> 2);
				}
			}
		}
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
	return p_format_tag == "s3tc";
}

Ref<Image> Image::create_empty(int p_width, int p_height, bool p_use_mipmaps, Format p_format) {
	if (p_width < 1 || p_height < 1 || p_width > MAX_WIDTH || p_height > MAX_HEIGHT) {
		return Ref<Image>();
	}
	const uint64_t total = format_total_bytes(p_width, p_height, p_use_mipmaps, p_format);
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
	const uint64_t total = format_total_bytes(p_width, p_height, p_use_mipmaps, p_format);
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
	if (p_mipmap <= 0 || !mipmaps || is_empty()) {
		return 0;
	}
	int w = width;
	int h = height;
	uint64_t offset = 0;
	for (int i = 0; i < p_mipmap; i++) {
		offset += format_level_bytes(w, h, format);
		if (w == 1 && h == 1) {
			break;
		}
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}
	return static_cast<int64_t>(offset);
}

Error Image::load_dds_from_buffer(const Vector<uint8_t> &p_buffer) {
	const size_t size = static_cast<size_t>(p_buffer.size());
	const uint8_t *bytes = p_buffer.ptr();
	if (bytes == nullptr || size < 128u || std::memcmp(bytes, "DDS ", 4) != 0 || decode_uint32(bytes + 4) != 124u) {
		return ERR_FILE_CORRUPT;
	}
	const uint32_t h = decode_uint32(bytes + 12);
	const uint32_t w = decode_uint32(bytes + 16);
	const uint32_t caps2 = decode_uint32(bytes + 112);
	if (w < 1u || h < 1u || w > static_cast<uint32_t>(MAX_WIDTH) || h > static_cast<uint32_t>(MAX_HEIGHT)) {
		return ERR_FILE_CORRUPT;
	}
	if ((caps2 & (DDS_CAPS2_CUBEMAP | DDS_CAPS2_VOLUME)) != 0u || (decode_uint32(bytes + 80) & 0x4u) == 0u) {
		return ERR_UNAVAILABLE;
	}
	uint32_t dxgi = 0;
	size_t data_off = 128u;
	if (std::memcmp(bytes + 84, "DX10", 4) == 0) {
		if (size < 148u) {
			return ERR_FILE_CORRUPT;
		}
		const uint32_t res_dim = decode_uint32(bytes + 132);
		const uint32_t misc_flag = decode_uint32(bytes + 136);
		const uint32_t array_size = decode_uint32(bytes + 140);
		if (res_dim != DX10_DIM_TEXTURE2D || array_size != 1u || (misc_flag & DX10_MISC_TEXTURECUBE) != 0u) {
			return ERR_UNAVAILABLE;
		}
		dxgi = decode_uint32(bytes + 128);
		data_off = 148u;
	} else if (!map_dds_fourcc(bytes + 84, dxgi)) {
		return ERR_UNAVAILABLE;
	}

	Format fmt = FORMAT_DXT1;
	bool signed_rgtc = false;
	if (!map_dds_dxgi(dxgi, fmt, signed_rgtc)) {
		return ERR_UNAVAILABLE;
	}

	const uint32_t raw_mips = decode_uint32(bytes + 28);
	const int max_mips = compute_mip_count(static_cast<int>(w), static_cast<int>(h));
	const int stored_mips = std::max(1, std::min(static_cast<int>(raw_mips == 0 ? 1u : raw_mips), max_mips));
	const uint64_t full_bytes = format_total_bytes(static_cast<int>(w), static_cast<int>(h), true, fmt);
	const uint64_t mip0_bytes = format_level_bytes(static_cast<int>(w), static_cast<int>(h), fmt);
	const uint64_t avail = static_cast<uint64_t>(size - data_off);
	const bool use_mips = (stored_mips >= max_mips && avail >= full_bytes);
	const uint64_t needed = use_mips ? full_bytes : mip0_bytes;
	if (avail < needed) {
		return ERR_FILE_CORRUPT;
	}

	Vector<uint8_t> loaded;
	if (loaded.resize(static_cast<int64_t>(needed)) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	std::memcpy(loaded.ptrw(), bytes + data_off, static_cast<size_t>(needed));
	if (signed_rgtc && (fmt == FORMAT_RGTC_R || fmt == FORMAT_RGTC_RG)) {
		fix_signed_rgtc_buf(loaded.ptrw(), static_cast<size_t>(needed), fmt);
	}
	width = static_cast<int>(w);
	height = static_cast<int>(h);
	format = fmt;
	mipmaps = use_mips;
	data = std::move(loaded);
	return OK;
}

Error Image::decompress() {
	if (!is_compressed()) {
		return OK;
	}
	if (is_empty()) {
		return ERR_INVALID_DATA;
	}
	const bool supported = (format == FORMAT_DXT1 || format == FORMAT_DXT3 || format == FORMAT_DXT5 ||
			format == FORMAT_RGTC_R || format == FORMAT_RGTC_RG);
	if (!supported) {
		return ERR_UNAVAILABLE;
	}
	const uint64_t out_total = format_total_bytes(width, height, mipmaps, FORMAT_RGBA8);
	Vector<uint8_t> out;
	if (out.resize(static_cast<int64_t>(out_total)) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	const int block_bytes = (format == FORMAT_DXT1 || format == FORMAT_RGTC_R) ? 8 : 16;
	const uint8_t *src = data.ptr();
	uint8_t *dst = out.ptrw();
	int w = width;
	int h = height;
	uint64_t src_off = 0;
	uint64_t dst_off = 0;
	while (true) {
		const int bx_count = std::max(1, (w + 3) >> 2);
		const int by_count = std::max(1, (h + 3) >> 2);
		uint8_t tile[64];
		for (int by = 0; by < by_count; by++) {
			for (int bx = 0; bx < bx_count; bx++) {
				const uint8_t *blk = src + src_off + (static_cast<size_t>(by) * bx_count + bx) * block_bytes;
				if (!decode_bc_block(format, blk, tile)) {
					return ERR_UNAVAILABLE;
				}
				const int y_end = std::min(4, h - by * 4);
				const int x_end = std::min(4, w - bx * 4);
				for (int py = 0; py < y_end; py++) {
					for (int px = 0; px < x_end; px++) {
						std::memcpy(
								dst + dst_off + (static_cast<size_t>(by * 4 + py) * w + (bx * 4 + px)) * 4u,
								tile + (py * 4 + px) * 4u,
								4u);
					}
				}
			}
		}
		if (!mipmaps || (w == 1 && h == 1)) {
			break;
		}
		src_off += static_cast<uint64_t>(bx_count) * static_cast<uint64_t>(by_count) * static_cast<uint64_t>(block_bytes);
		dst_off += static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * 4ULL;
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}
	format = FORMAT_RGBA8;
	data = std::move(out);
	return OK;
}

void Image::convert(Format p_new_format) {
	if (p_new_format == format || is_empty() || is_compressed() || is_format_compressed(p_new_format)) {
		return;
	}
	const int src_ps = get_format_pixel_size(format);
	const int dst_ps = get_format_pixel_size(p_new_format);
	if (src_ps == 0 || dst_ps == 0) {
		return;
	}
	const uint64_t out_total = format_total_bytes(width, height, mipmaps, p_new_format);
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
				const Color c = read_pixel_at(src + src_off, w, x, y, format);
				write_pixel_at(dst + dst_off, w, x, y, p_new_format, c);
			}
		}
		if (!mipmaps || (w == 1 && h == 1)) {
			break;
		}
		src_off += format_level_bytes(w, h, format);
		dst_off += format_level_bytes(w, h, p_new_format);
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
	const uint64_t mip0 = format_level_bytes(width, height, format);
	if (mip0 < static_cast<uint64_t>(data.size())) {
		data.resize(static_cast<int64_t>(mip0));
	}
	mipmaps = false;
}

Error Image::generate_mipmaps(bool p_renormalize) {
	if (is_empty() || is_compressed()) {
		return ERR_UNAVAILABLE;
	}
	const int ch = get_u8_channel_count(format);
	if (ch == 0) {
		return ERR_UNAVAILABLE;
	}
	const uint64_t total = format_total_bytes(width, height, true, format);
	Vector<uint8_t> out;
	if (out.resize(static_cast<int64_t>(total)) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	const uint64_t mip0 = format_level_bytes(width, height, format);
	std::memcpy(out.ptrw(), data.ptr(), static_cast<size_t>(mip0));
	int pw = width;
	int ph = height;
	uint64_t prev_off = 0;
	uint64_t curr_off = mip0;
	while (!(pw == 1 && ph == 1)) {
		const int nw = std::max(1, pw >> 1);
		const int nh = std::max(1, ph >> 1);
		box_downsample_u8(out.ptr() + prev_off, pw, ph, out.ptrw() + curr_off, nw, nh, ch, p_renormalize);
		prev_off = curr_off;
		curr_off += format_level_bytes(nw, nh, format);
		pw = nw;
		ph = nh;
	}
	data = std::move(out);
	mipmaps = true;
	return OK;
}

void Image::shrink_x2() {
	if (is_empty() || is_compressed() || (width <= 1 && height <= 1)) {
		return;
	}
	const int nw = std::max(1, width >> 1);
	const int nh = std::max(1, height >> 1);
	if (mipmaps) {
		const uint64_t mip0 = format_level_bytes(width, height, format);
		const uint64_t rem = static_cast<uint64_t>(data.size()) - mip0;
		Vector<uint8_t> out;
		if (out.resize(static_cast<int64_t>(rem)) != OK) {
			return;
		}
		std::memcpy(out.ptrw(), data.ptr() + mip0, static_cast<size_t>(rem));
		width = nw;
		height = nh;
		data = std::move(out);
		return;
	}
	const int ch = get_u8_channel_count(format);
	if (ch == 0) {
		return;
	}
	const uint64_t out_bytes = format_level_bytes(nw, nh, format);
	Vector<uint8_t> out;
	if (out.resize(static_cast<int64_t>(out_bytes)) != OK) {
		return;
	}
	box_downsample_u8(data.ptr(), width, height, out.ptrw(), nw, nh, ch, false);
	width = nw;
	height = nh;
	data = std::move(out);
}

void Image::resize(int p_width, int p_height, Interpolation p_interpolation) {
	if (is_empty() || is_compressed() || p_width < 1 || p_height < 1 || p_width > MAX_WIDTH || p_height > MAX_HEIGHT) {
		return;
	}
	if (p_width == width && p_height == height) {
		return;
	}
	const int ch = get_u8_channel_count(format);
	if (ch == 0) {
		return;
	}
	const bool had_mipmaps = mipmaps;
	const uint64_t new_mip0 = format_level_bytes(p_width, p_height, format);
	Vector<uint8_t> out;
	if (out.resize(static_cast<int64_t>(new_mip0)) != OK) {
		return;
	}
	resample_u8_level(data.ptr(), width, height, out.ptrw(), p_width, p_height, ch, p_interpolation);
	width = p_width;
	height = p_height;
	mipmaps = false;
	data = std::move(out);
	if (had_mipmaps) {
		generate_mipmaps(false);
	}
}

Color Image::get_pixel(int p_x, int p_y) const {
	if (is_empty() || is_compressed() || p_x < 0 || p_y < 0 || p_x >= width || p_y >= height) {
		return Color();
	}
	return read_pixel_at(data.ptr(), width, p_x, p_y, format);
}

void Image::set_pixel(int p_x, int p_y, const Color &p_color) {
	if (is_empty() || is_compressed() || p_x < 0 || p_y < 0 || p_x >= width || p_y >= height) {
		return;
	}
	write_pixel_at(data.ptrw(), width, p_x, p_y, format, p_color);
}
