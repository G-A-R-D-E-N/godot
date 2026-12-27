/**************************************************************************/
/*  baker_dds_codec.cpp                                                   */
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

#include "baker_dds_codec.h"

#include "baker_cpu_bc.h"

#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/marshalls.h"

#include <algorithm>
#include <cstring>

namespace GardenBaker {

namespace {

static constexpr uint64_t DDS_MAX_FILE_BYTES = 1ULL << 29;
static constexpr uint32_t DDS_CAPS2_CUBEMAP = 0x200u;
static constexpr uint32_t DDS_CAPS2_VOLUME = 0x200000u;
static constexpr uint32_t DX10_DIM_TEXTURE2D = 3u;
static constexpr uint32_t DX10_MISC_TEXTURECUBE = 0x4u;
static constexpr uint32_t DDPF_ALPHAPIXELS = 0x1u;
static constexpr uint32_t DDPF_FOURCC = 0x4u;
static constexpr uint32_t DDPF_RGB = 0x40u;
static constexpr uint32_t DDPF_LUMINANCE = 0x20000u;
static constexpr int GI_THUMBNAIL_SIZE = 16;

bool map_dxgi_format(uint32_t p_dxgi, int &r_godot_format, int &r_block_bytes, bool &r_signed_rgtc, bool &r_swap_rb) {
	r_signed_rgtc = false;
	r_swap_rb = false;
	switch (p_dxgi) {
		case 28:
		case 29:
		case 87:
		case 91:
			r_godot_format = Image::FORMAT_RGBA8;
			r_block_bytes = 4;
			r_swap_rb = (p_dxgi == 87 || p_dxgi == 91);
			return true;
		case 61:
			r_godot_format = Image::FORMAT_R8;
			r_block_bytes = 1;
			return true;
		case 70:
		case 71:
		case 72:
			r_godot_format = Image::FORMAT_DXT1;
			r_block_bytes = 8;
			return true;
		case 73:
		case 74:
		case 75:
			r_godot_format = Image::FORMAT_DXT3;
			r_block_bytes = 16;
			return true;
		case 76:
		case 77:
		case 78:
			r_godot_format = Image::FORMAT_DXT5;
			r_block_bytes = 16;
			return true;
		case 79:
		case 80:
		case 81:
			r_godot_format = Image::FORMAT_RGTC_R;
			r_block_bytes = 8;
			r_signed_rgtc = (p_dxgi == 81);
			return true;
		case 82:
		case 83:
		case 84:
			r_godot_format = Image::FORMAT_RGTC_RG;
			r_block_bytes = 16;
			r_signed_rgtc = (p_dxgi == 84);
			return true;
		case 94:
		case 95:
			r_godot_format = Image::FORMAT_BPTC_RGBFU;
			r_block_bytes = 16;
			return true;
		case 96:
			r_godot_format = Image::FORMAT_BPTC_RGBF;
			r_block_bytes = 16;
			return true;
		case 97:
		case 98:
		case 99:
			r_godot_format = Image::FORMAT_BPTC_RGBA;
			r_block_bytes = 16;
			return true;
		default:
			return false;
	}
}

bool map_fourcc_to_dxgi(const uint8_t p_fourcc[4], uint32_t &r_dxgi) {
	if (std::memcmp(p_fourcc, "DXT1", 4) == 0) {
		r_dxgi = 71;
		return true;
	}
	if (std::memcmp(p_fourcc, "DXT3", 4) == 0) {
		r_dxgi = 74;
		return true;
	}
	if (std::memcmp(p_fourcc, "DXT5", 4) == 0) {
		r_dxgi = 77;
		return true;
	}
	if (std::memcmp(p_fourcc, "ATI1", 4) == 0 || std::memcmp(p_fourcc, "BC4U", 4) == 0) {
		r_dxgi = 80;
		return true;
	}
	if (std::memcmp(p_fourcc, "BC4S", 4) == 0) {
		r_dxgi = 81;
		return true;
	}
	if (std::memcmp(p_fourcc, "ATI2", 4) == 0 || std::memcmp(p_fourcc, "BC5U", 4) == 0) {
		r_dxgi = 83;
		return true;
	}
	if (std::memcmp(p_fourcc, "BC5S", 4) == 0) {
		r_dxgi = 84;
		return true;
	}
	return false;
}

bool map_legacy_to_dxgi(const uint8_t *p_header, uint32_t &r_dxgi) {
	const uint32_t flags = decode_uint32(p_header + 80);
	const uint32_t bits = decode_uint32(p_header + 88);
	const uint32_t r_mask = decode_uint32(p_header + 92);
	const uint32_t g_mask = decode_uint32(p_header + 96);
	const uint32_t b_mask = decode_uint32(p_header + 100);
	const uint32_t a_mask = decode_uint32(p_header + 104);
	if ((flags & (DDPF_LUMINANCE | DDPF_ALPHAPIXELS)) == DDPF_LUMINANCE && bits == 8u && r_mask == 0xFFu) {
		r_dxgi = 61;
		return true;
	}
	if ((flags & (DDPF_RGB | DDPF_ALPHAPIXELS)) != (DDPF_RGB | DDPF_ALPHAPIXELS) || bits != 32u || g_mask != 0x0000FF00u || a_mask != 0xFF000000u) {
		return false;
	}
	if (r_mask == 0x00FF0000u && b_mask == 0x000000FFu) {
		r_dxgi = 87;
		return true;
	}
	if (r_mask == 0x000000FFu && b_mask == 0x00FF0000u) {
		r_dxgi = 28;
		return true;
	}
	return false;
}

bool decode_uncompressed_level(const BcDecodeRequest &p_req, std::vector<uint8_t> &r_rgba8, bool *r_has_alpha) {
	const size_t texels = static_cast<size_t>(p_req.width) * static_cast<size_t>(p_req.height);
	const bool is_r8 = p_req.godot_format == Image::FORMAT_R8;
	if (p_req.block_size < texels * (is_r8 ? 1u : 4u)) {
		return false;
	}
	if (is_r8) {
		r_rgba8.resize(texels * 4u);
		const uint8_t *src = p_req.blocks;
		uint8_t *dst = r_rgba8.data();
		if (p_req.grey) {
			for (size_t i = 0; i < texels; i++) {
				const uint8_t v = src[i];
				dst[0] = v;
				dst[1] = v;
				dst[2] = v;
				dst[3] = 255;
				dst += 4;
			}
		} else {
			for (size_t i = 0; i < texels; i++) {
				dst[0] = src[i];
				dst[1] = 0;
				dst[2] = 0;
				dst[3] = 255;
				dst += 4;
			}
		}
		if (r_has_alpha != nullptr) {
			*r_has_alpha = false;
		}
		return true;
	}
	const size_t byte_count = texels * 4u;
	r_rgba8.resize(byte_count);
	const uint8_t *src = p_req.blocks;
	uint8_t *dst = r_rgba8.data();
	bool any_alpha = false;
	if (p_req.swap_rb) {
		if (r_has_alpha != nullptr) {
			for (size_t i = 0; i < byte_count; i += 4u) {
				dst[i + 0] = src[i + 2];
				dst[i + 1] = src[i + 1];
				dst[i + 2] = src[i + 0];
				const uint8_t a = src[i + 3];
				dst[i + 3] = a;
				if (a < 255) {
					any_alpha = true;
				}
			}
		} else {
			for (size_t i = 0; i < byte_count; i += 4u) {
				dst[i + 0] = src[i + 2];
				dst[i + 1] = src[i + 1];
				dst[i + 2] = src[i + 0];
				dst[i + 3] = src[i + 3];
			}
		}
	} else {
		std::memcpy(dst, src, byte_count);
		if (r_has_alpha != nullptr) {
			for (size_t i = 3; i < byte_count; i += 4u) {
				if (dst[i] < 255) {
					any_alpha = true;
					break;
				}
			}
		}
	}
	if (r_has_alpha != nullptr) {
		*r_has_alpha = any_alpha;
	}
	return true;
}

void unpack_rgb565(uint16_t p_c, uint8_t r_rgb[3]) {
	const uint8_t r5 = static_cast<uint8_t>((p_c >> 11) & 31u);
	const uint8_t g6 = static_cast<uint8_t>((p_c >> 5) & 63u);
	const uint8_t b5 = static_cast<uint8_t>(p_c & 31u);
	r_rgb[0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
	r_rgb[1] = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
	r_rgb[2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
}

void decode_bc_4color_block(const uint8_t p_block[8], uint8_t r_rgba[64]) {
	const uint16_t c0 = static_cast<uint16_t>(p_block[0] | (p_block[1] << 8));
	const uint16_t c1 = static_cast<uint16_t>(p_block[2] | (p_block[3] << 8));
	uint8_t pal[4][4];
	unpack_rgb565(c0, pal[0]);
	unpack_rgb565(c1, pal[1]);
	pal[0][3] = 255;
	pal[1][3] = 255;
	for (int c = 0; c < 3; c++) {
		pal[2][c] = static_cast<uint8_t>((2 * pal[0][c] + pal[1][c] + 1) / 3);
		pal[3][c] = static_cast<uint8_t>((pal[0][c] + 2 * pal[1][c] + 1) / 3);
	}
	pal[2][3] = 255;
	pal[3][3] = 255;
	uint32_t idx = decode_uint32(p_block + 4);
	for (int i = 0; i < 16; i++, idx >>= 2) {
		std::memcpy(r_rgba + i * 4, pal[idx & 3u], 4);
	}
}

void decode_bc2_block(const uint8_t p_block[16], uint8_t r_rgba[64]) {
	decode_bc_4color_block(p_block + 8, r_rgba);
	for (int i = 0; i < 16; i++) {
		const uint8_t byte_val = p_block[i >> 1];
		const uint8_t a4 = (i & 1) ? ((byte_val >> 4) & 0x0Fu) : (byte_val & 0x0Fu);
		r_rgba[i * 4 + 3] = static_cast<uint8_t>((a4 << 4) | a4);
	}
}

void decode_bc3_4color_block(const uint8_t p_block[16], uint8_t r_rgba[64]) {
	uint8_t alpha[16];
	decode_bc4_block(p_block, alpha);
	decode_bc_4color_block(p_block + 8, r_rgba);
	for (int i = 0; i < 16; i++) {
		r_rgba[i * 4 + 3] = alpha[i];
	}
}

bool decode_single_bc_block_fallback(int p_godot_format, const uint8_t *p_src, bool p_signed_rgtc, uint8_t r_tile[64]) {
	uint8_t tmp_blk[16];
	switch (static_cast<Image::Format>(p_godot_format)) {
		case Image::FORMAT_DXT1:
			decode_bc1_block(p_src, r_tile);
			return true;
		case Image::FORMAT_DXT3:
			decode_bc2_block(p_src, r_tile);
			return true;
		case Image::FORMAT_DXT5:
			decode_bc3_4color_block(p_src, r_tile);
			return true;
		case Image::FORMAT_RGTC_R: {
			const uint8_t *blk = p_src;
			if (p_signed_rgtc) {
				std::memcpy(tmp_blk, p_src, 8);
				tmp_blk[0] ^= 0x80u;
				tmp_blk[1] ^= 0x80u;
				blk = tmp_blk;
			}
			uint8_t ch[16];
			decode_bc4_block(blk, ch);
			uint8_t *dst = r_tile;
			for (int i = 0; i < 16; i++) {
				dst[0] = ch[i];
				dst[1] = 0;
				dst[2] = 0;
				dst[3] = 255;
				dst += 4;
			}
			return true;
		}
		case Image::FORMAT_RGTC_RG: {
			const uint8_t *blk = p_src;
			if (p_signed_rgtc) {
				std::memcpy(tmp_blk, p_src, 16);
				tmp_blk[0] ^= 0x80u;
				tmp_blk[1] ^= 0x80u;
				tmp_blk[8] ^= 0x80u;
				tmp_blk[9] ^= 0x80u;
				blk = tmp_blk;
			}
			uint8_t rch[16], gch[16];
			decode_bc4_block(blk, rch);
			decode_bc4_block(blk + 8, gch);
			uint8_t *dst = r_tile;
			for (int i = 0; i < 16; i++) {
				dst[0] = rch[i];
				dst[1] = gch[i];
				dst[2] = 255;
				dst[3] = 255;
				dst += 4;
			}
			return true;
		}
		default:
			return false;
	}
}

void blit_bc_tile_4x4(const uint8_t p_tile[64], int p_bx, int p_by, const BcDecodeRequest &p_req, uint8_t *r_rgba8, bool p_check_alpha, bool &r_any_alpha) {
	const int y_end = std::min(4, p_req.height - p_by * 4);
	const int x_end = std::min(4, p_req.width - p_bx * 4);
	const size_t row_bytes = static_cast<size_t>(x_end) * 4u;
	const size_t dst_stride = static_cast<size_t>(p_req.width) * 4u;
	uint8_t *dst_row = r_rgba8 + (static_cast<size_t>(p_by * 4) * p_req.width + p_bx * 4) * 4u;
	const uint8_t *src_row = p_tile;
	for (int py = 0; py < y_end; py++) {
		std::memcpy(dst_row, src_row, row_bytes);
		if (p_check_alpha && !r_any_alpha) {
			for (int px = 0; px < x_end; px++) {
				if (src_row[px * 4 + 3] < 255) {
					r_any_alpha = true;
					break;
				}
			}
		}
		dst_row += dst_stride;
		src_row += 16;
	}
}

bool try_decode_via_godot_image(const BcDecodeRequest &p_req, size_t p_needed_bytes, std::vector<uint8_t> &r_rgba8, bool *r_has_alpha) {
	const Image::Format fmt = static_cast<Image::Format>(p_req.godot_format);
	const bool is_bptc = (fmt == Image::FORMAT_BPTC_RGBA);
	const bool is_s3tc = (fmt >= Image::FORMAT_DXT1 && fmt <= Image::FORMAT_RGTC_RG);
	if ((is_bptc && !Image::can_decompress("bptc")) || (is_s3tc && !Image::can_decompress("s3tc")) || (!is_bptc && !is_s3tc)) {
		return false;
	}
	Vector<uint8_t> buf;
	if (buf.resize(static_cast<int64_t>(p_needed_bytes)) != OK) {
		return false;
	}
	std::memcpy(buf.ptrw(), p_req.blocks, p_needed_bytes);
	if (p_req.signed_rgtc && (fmt == Image::FORMAT_RGTC_R || fmt == Image::FORMAT_RGTC_RG)) {
		fix_signed_rgtc_inplace(buf.ptrw(), p_needed_bytes, p_req.godot_format);
	}
	Ref<Image> img = Image::create_from_data(p_req.width, p_req.height, false, fmt, buf);
	if (img.is_null() || img->is_empty() || img->decompress() != OK) {
		return false;
	}
	if (img->get_format() != Image::FORMAT_RGBA8) {
		img->convert(Image::FORMAT_RGBA8);
	}
	const Vector<uint8_t> data = img->get_data();
	const size_t expected = static_cast<size_t>(p_req.width) * static_cast<size_t>(p_req.height) * 4u;
	if (static_cast<size_t>(data.size()) < expected) {
		return false;
	}
	r_rgba8.assign(data.ptr(), data.ptr() + expected);
	if (r_has_alpha != nullptr) {
		bool any_alpha = false;
		for (size_t i = 3; i < expected; i += 4u) {
			if (r_rgba8[i] < 255) {
				any_alpha = true;
				break;
			}
		}
		*r_has_alpha = any_alpha;
	}
	return true;
}

void average_box_rgba8(const uint8_t *p_src, int p_w, int p_x0, int p_x1, int p_y0, int p_y1, uint8_t r_out[4]) {
	uint32_t sr = 0, sg = 0, sb = 0, sa = 0;
	const int rows = p_y1 - p_y0;
	const int cols = p_x1 - p_x0;
	const uint32_t cnt = (rows > 0 && cols > 0) ? static_cast<uint32_t>(rows) * static_cast<uint32_t>(cols) : 0u;
	const size_t stride = static_cast<size_t>(p_w) * 4u;
	const uint8_t *row_ptr = p_src + (static_cast<size_t>(p_y0) * p_w + p_x0) * 4u;
	for (int sy = 0; sy < rows; sy++) {
		const uint8_t *px = row_ptr;
		for (int sx = 0; sx < cols; sx++) {
			sr += px[0];
			sg += px[1];
			sb += px[2];
			sa += px[3];
			px += 4;
		}
		row_ptr += stride;
	}
	const uint32_t denom = std::max(1u, cnt);
	const uint32_t half = denom >> 1;
	r_out[0] = static_cast<uint8_t>((sr + half) / denom);
	r_out[1] = static_cast<uint8_t>((sg + half) / denom);
	r_out[2] = static_cast<uint8_t>((sb + half) / denom);
	r_out[3] = static_cast<uint8_t>((sa + half) / denom);
}

void downsample_rgba8_to_thumbnail(const uint8_t *p_src, int p_w, int p_h, GiThumbnailOut &r_out) {
	if (p_src == nullptr || p_w < 1 || p_h < 1 || r_out.width < 1 || r_out.height < 1) {
		r_out = GiThumbnailOut();
		return;
	}
	r_out.rgba8.resize(r_out.width * r_out.height * 4);
	uint8_t *dst = r_out.rgba8.ptrw();
	for (int y = 0; y < r_out.height; y++) {
		const int y0 = std::min(p_h - 1, (y * p_h) / r_out.height);
		const int y1 = std::min(p_h, std::max(y0 + 1, ((y + 1) * p_h) / r_out.height));
		for (int x = 0; x < r_out.width; x++) {
			const int x0 = std::min(p_w - 1, (x * p_w) / r_out.width);
			const int x1 = std::min(p_w, std::max(x0 + 1, ((x + 1) * p_w) / r_out.width));
			average_box_rgba8(p_src, p_w, x0, x1, y0, y1, dst + (y * r_out.width + x) * 4);
		}
	}
}

} // namespace

bool bake_format_for_godot(int p_godot_format, BakeFormat &r_bake_format) {
	switch (static_cast<Image::Format>(p_godot_format)) {
		case Image::FORMAT_DXT1:
			r_bake_format = FORMAT_BC1;
			return true;
		case Image::FORMAT_DXT3:
			r_bake_format = FORMAT_BC2;
			return true;
		case Image::FORMAT_DXT5:
			r_bake_format = FORMAT_BC3;
			return true;
		case Image::FORMAT_RGTC_R:
			r_bake_format = FORMAT_BC4;
			return true;
		case Image::FORMAT_RGTC_RG:
			r_bake_format = FORMAT_BC5;
			return true;
		case Image::FORMAT_BPTC_RGBA:
			r_bake_format = FORMAT_BC7;
			return true;
		case Image::FORMAT_RGBA8:
			r_bake_format = FORMAT_RGBA8;
			return true;
		case Image::FORMAT_R8:
			r_bake_format = FORMAT_BC4;
			return true;
		default:
			return false;
	}
}

void fix_signed_rgtc_inplace(uint8_t *p_data, size_t p_size, int p_godot_format) {
	if (p_godot_format == Image::FORMAT_RGTC_RG) {
		for (size_t off = 0; off + 16u <= p_size; off += 16u) {
			p_data[off + 0] ^= 0x80u;
			p_data[off + 1] ^= 0x80u;
			p_data[off + 8] ^= 0x80u;
			p_data[off + 9] ^= 0x80u;
		}
	} else {
		for (size_t off = 0; off + 8u <= p_size; off += 8u) {
			p_data[off + 0] ^= 0x80u;
			p_data[off + 1] ^= 0x80u;
		}
	}
}

uint64_t dds_block_level_bytes(int p_width, int p_height, int p_block_bytes) {
	if (p_block_bytes <= 4) {
		return static_cast<uint64_t>(std::max(1, p_width)) * static_cast<uint64_t>(std::max(1, p_height)) * static_cast<uint64_t>(p_block_bytes);
	}
	const uint64_t bx = static_cast<uint64_t>(std::max(1, (p_width + 3) >> 2));
	const uint64_t by = static_cast<uint64_t>(std::max(1, (p_height + 3) >> 2));
	return bx * by * static_cast<uint64_t>(p_block_bytes);
}

uint64_t dds_block_chain_bytes(int p_orig_w, int p_orig_h, int p_skip, int p_levels, int p_block_bytes) {
	uint64_t total = 0;
	for (int i = 0; i < p_levels; i++) {
		const int w = std::max(1, p_orig_w >> (p_skip + i));
		const int h = std::max(1, p_orig_h >> (p_skip + i));
		total += dds_block_level_bytes(w, h, p_block_bytes);
	}
	return total;
}

bool parse_dds_header(const uint8_t *p_bytes, size_t p_size, ParsedDdsHeader &r_out) {
	r_out = ParsedDdsHeader();
	if (p_bytes == nullptr || p_size < 128u || std::memcmp(p_bytes, "DDS ", 4) != 0 || decode_uint32(p_bytes + 4) != 124u) {
		return false;
	}
	const uint32_t height = decode_uint32(p_bytes + 12);
	const uint32_t width = decode_uint32(p_bytes + 16);
	const uint32_t caps2 = decode_uint32(p_bytes + 112);
	if (width < 4u || height < 4u || width > 16384u || height > 16384u) {
		return false;
	}
	if ((caps2 & (DDS_CAPS2_CUBEMAP | DDS_CAPS2_VOLUME)) != 0u) {
		return false;
	}

	uint32_t dxgi = 0;
	int data_offset = 128;
	if ((decode_uint32(p_bytes + 80) & DDPF_FOURCC) == 0) {
		if (!map_legacy_to_dxgi(p_bytes, dxgi)) {
			return false;
		}
		r_out.grey = dxgi == 61u;
	} else if (std::memcmp(p_bytes + 84, "DX10", 4) == 0) {
		if (p_size < 148u) {
			return false;
		}
		const uint32_t res_dim = decode_uint32(p_bytes + 132);
		const uint32_t misc_flag = decode_uint32(p_bytes + 136);
		const uint32_t array_size = decode_uint32(p_bytes + 140);
		if (res_dim != DX10_DIM_TEXTURE2D || array_size != 1u || (misc_flag & DX10_MISC_TEXTURECUBE) != 0u) {
			return false;
		}
		dxgi = decode_uint32(p_bytes + 128);
		data_offset = 148;
	} else if (!map_fourcc_to_dxgi(p_bytes + 84, dxgi)) {
		return false;
	}

	if (!map_dxgi_format(dxgi, r_out.godot_format, r_out.block_bytes, r_out.signed_rgtc, r_out.swap_rb)) {
		return false;
	}
	const uint32_t raw_mips = decode_uint32(p_bytes + 28);
	const int max_mips = compute_mip_count(static_cast<int>(width), static_cast<int>(height));
	const int clamped_mips = std::max(1, std::min(static_cast<int>(raw_mips == 0 ? 1u : raw_mips), max_mips));
	r_out.orig_width = static_cast<int>(width);
	r_out.orig_height = static_cast<int>(height);
	r_out.stored_mips = clamped_mips;
	r_out.data_offset = data_offset;
	r_out.full_chain = (clamped_mips >= max_mips);
	return true;
}

bool decode_bc_level_to_rgba8(const BcDecodeRequest &p_req, std::vector<uint8_t> &r_rgba8, bool *r_has_alpha) {
	if (p_req.blocks == nullptr || p_req.width < 1 || p_req.height < 1 || p_req.width > 16384 || p_req.height > 16384) {
		return false;
	}
	if (p_req.godot_format == Image::FORMAT_RGBA8 || p_req.godot_format == Image::FORMAT_R8) {
		return decode_uncompressed_level(p_req, r_rgba8, r_has_alpha);
	}
	const int bx_count = std::max(1, (p_req.width + 3) >> 2);
	const int by_count = std::max(1, (p_req.height + 3) >> 2);
	const int block_bytes = (p_req.godot_format == Image::FORMAT_DXT1 || p_req.godot_format == Image::FORMAT_RGTC_R) ? 8 : 16;
	const size_t needed = static_cast<size_t>(bx_count) * static_cast<size_t>(by_count) * static_cast<size_t>(block_bytes);
	if (p_req.block_size < needed) {
		return false;
	}
	if (try_decode_via_godot_image(p_req, needed, r_rgba8, r_has_alpha)) {
		return true;
	}

	r_rgba8.resize(static_cast<size_t>(p_req.width) * static_cast<size_t>(p_req.height) * 4u);
	bool any_alpha = false;
	const bool check_alpha = (r_has_alpha != nullptr) &&
			(p_req.godot_format != Image::FORMAT_RGTC_R && p_req.godot_format != Image::FORMAT_RGTC_RG);
	uint8_t *dst_data = r_rgba8.data();
	uint8_t tile[64];
	const uint8_t *src_blk = p_req.blocks;
	for (int by = 0; by < by_count; by++) {
		for (int bx = 0; bx < bx_count; bx++, src_blk += block_bytes) {
			if (!decode_single_bc_block_fallback(p_req.godot_format, src_blk, p_req.signed_rgtc, tile)) {
				return false;
			}
			blit_bc_tile_4x4(tile, bx, by, p_req, dst_data, check_alpha, any_alpha);
		}
	}
	if (r_has_alpha != nullptr) {
		*r_has_alpha = any_alpha;
	}
	return true;
}

void extract_gi_thumbnail(const GiThumbnailRequest &p_req, GiThumbnailOut &r_out) {
	r_out = GiThumbnailOut();
	if (p_req.chain == nullptr || p_req.width < 1 || p_req.height < 1 ||
			p_req.godot_format == Image::FORMAT_BPTC_RGBF || p_req.godot_format == Image::FORMAT_BPTC_RGBFU) {
		return;
	}

	int pick_level = 0;
	for (int lvl = 0; lvl + 1 < p_req.mip_count; lvl++) {
		const int nw = std::max(1, p_req.width >> (lvl + 1));
		const int nh = std::max(1, p_req.height >> (lvl + 1));
		if (std::min(nw, nh) >= GI_THUMBNAIL_SIZE) {
			pick_level = lvl + 1;
		} else {
			break;
		}
	}

	const uint64_t off = dds_block_chain_bytes(p_req.width, p_req.height, 0, pick_level, p_req.block_bytes);
	const int mw = std::max(1, p_req.width >> pick_level);
	const int mh = std::max(1, p_req.height >> pick_level);
	const uint64_t lvl_bytes = dds_block_level_bytes(mw, mh, p_req.block_bytes);
	if (off + lvl_bytes > p_req.chain_size) {
		return;
	}

	std::vector<uint8_t> decoded;
	const BcDecodeRequest dec_req{ p_req.godot_format, p_req.chain + off, static_cast<size_t>(lvl_bytes), mw, mh, p_req.signed_rgtc };
	if (!decode_bc_level_to_rgba8(dec_req, decoded)) {
		return;
	}

	r_out.width = std::min(mw, GI_THUMBNAIL_SIZE);
	r_out.height = std::min(mh, GI_THUMBNAIL_SIZE);
	downsample_rgba8_to_thumbnail(decoded.data(), mw, mh, r_out);
}

bool load_dds_mip_rgba8_from_bytes(
		const uint8_t *p_dds_bytes,
		size_t p_dds_size,
		int p_max_side,
		int &r_width,
		int &r_height,
		std::vector<uint8_t> &r_rgba8) {
	if (p_dds_bytes == nullptr || p_dds_size < 128 || p_dds_size > DDS_MAX_FILE_BYTES) {
		return false;
	}
	ParsedDdsHeader hdr;
	if (!parse_dds_header(p_dds_bytes, p_dds_size, hdr)) {
		return false;
	}
	const bool orig_pow2 = hdr.orig_width > 0 && (hdr.orig_width & (hdr.orig_width - 1)) == 0 &&
			hdr.orig_height > 0 && (hdr.orig_height & (hdr.orig_height - 1)) == 0;
	if (!orig_pow2) {
		return false;
	}

	int pick = 0;
	if (p_max_side > 0) {
		int w = hdr.orig_width;
		int h = hdr.orig_height;
		while (pick + 1 < hdr.stored_mips && std::max(w, h) > p_max_side) {
			w = std::max(1, w >> 1);
			h = std::max(1, h >> 1);
			pick++;
		}
	}

	r_width = std::max(1, hdr.orig_width >> pick);
	r_height = std::max(1, hdr.orig_height >> pick);
	const uint64_t off = static_cast<uint64_t>(hdr.data_offset) + dds_block_chain_bytes(hdr.orig_width, hdr.orig_height, 0, pick, hdr.block_bytes);
	const uint64_t lvl_bytes = dds_block_level_bytes(r_width, r_height, hdr.block_bytes);
	if (off > p_dds_size || lvl_bytes > p_dds_size - off) {
		return false;
	}
	const BcDecodeRequest dec_req{ hdr.godot_format, p_dds_bytes + off, static_cast<size_t>(lvl_bytes), r_width, r_height, hdr.signed_rgtc, hdr.swap_rb, hdr.grey };
	return decode_bc_level_to_rgba8(dec_req, r_rgba8);
}

namespace {

bool decode_dds_level_rgba8(const uint8_t *p_bytes, size_t p_size, const ParsedDdsHeader &p_hdr, int p_level, int &r_w, int &r_h, std::vector<uint8_t> &r_rgba8) {
	r_w = std::max(1, p_hdr.orig_width >> p_level);
	r_h = std::max(1, p_hdr.orig_height >> p_level);
	const uint64_t off = static_cast<uint64_t>(p_hdr.data_offset) + dds_block_chain_bytes(p_hdr.orig_width, p_hdr.orig_height, 0, p_level, p_hdr.block_bytes);
	const uint64_t lvl_bytes = dds_block_level_bytes(r_w, r_h, p_hdr.block_bytes);
	if (off > p_size || lvl_bytes > p_size - off) {
		return false;
	}
	const BcDecodeRequest req{ p_hdr.godot_format, p_bytes + off, static_cast<size_t>(lvl_bytes), r_w, r_h, p_hdr.signed_rgtc, p_hdr.swap_rb, p_hdr.grey };
	return decode_bc_level_to_rgba8(req, r_rgba8);
}

void halve_image_once(const Ref<Image> &p_img) {
	if (p_img->get_width() >= 2 && p_img->get_height() >= 2) {
		p_img->shrink_x2();
	} else {
		p_img->resize(std::max(1, p_img->get_width() / 2), std::max(1, p_img->get_height() / 2), Image::INTERPOLATE_BILINEAR);
	}
}

bool shrink_rgba8_halves(int p_count, int &r_w, int &r_h, std::vector<uint8_t> &r_rgba8) {
	if (p_count <= 0) {
		return true;
	}
	Vector<uint8_t> buf;
	buf.resize(static_cast<int64_t>(r_rgba8.size()));
	std::memcpy(buf.ptrw(), r_rgba8.data(), r_rgba8.size());
	Ref<Image> img = Image::create_from_data(r_w, r_h, false, Image::FORMAT_RGBA8, buf);
	if (img.is_null() || img->is_empty()) {
		return false;
	}
	for (int i = 0; i < p_count; i++) {
		halve_image_once(img);
	}
	const Vector<uint8_t> out = img->get_data();
	r_w = img->get_width();
	r_h = img->get_height();
	r_rgba8.assign(out.ptr(), out.ptr() + out.size());
	return true;
}

bool is_pow2_dim(int p_v) {
	return p_v > 0 && (p_v & (p_v - 1)) == 0;
}

} // namespace

DdsImageStatus decode_dds_halved_rgba8(const uint8_t *p_dds_bytes, size_t p_dds_size, int p_max_dim, bool p_halve_thin_axes, int &r_width, int &r_height, std::vector<uint8_t> &r_rgba8) {
	if (p_dds_bytes == nullptr || p_dds_size < 128u || std::memcmp(p_dds_bytes, "DDS ", 4) != 0 || (decode_uint32(p_dds_bytes + 112) & (DDS_CAPS2_CUBEMAP | DDS_CAPS2_VOLUME)) != 0u) {
		return DdsImageStatus::INVALID;
	}
	Vector<uint8_t> buf;
	if (buf.resize(static_cast<int64_t>(p_dds_size)) != OK) {
		return DdsImageStatus::OUT_OF_MEMORY;
	}
	std::memcpy(buf.ptrw(), p_dds_bytes, p_dds_size);
	Ref<Image> img;
	img.instantiate();
	if (img->load_dds_from_buffer(buf) != OK || img->is_empty()) {
		return DdsImageStatus::INVALID;
	}
	if (img->has_mipmaps()) {
		img->clear_mipmaps();
	}
	if (img->is_compressed() && img->decompress() != OK) {
		return DdsImageStatus::DECOMPRESS_FAILED;
	}
	if (img->get_format() != Image::FORMAT_RGBA8) {
		img->convert(Image::FORMAT_RGBA8);
	}
	while (p_max_dim > 0 && std::max(img->get_width(), img->get_height()) > p_max_dim && (p_halve_thin_axes || (img->get_width() >= 2 && img->get_height() >= 2))) {
		const int prev_w = img->get_width(), prev_h = img->get_height();
		halve_image_once(img);
		if (img->get_width() == prev_w && img->get_height() == prev_h) {
			return DdsImageStatus::SHRINK_STALLED;
		}
	}
	const Vector<uint8_t> out = img->get_data();
	r_width = img->get_width();
	r_height = img->get_height();
	r_rgba8.assign(out.ptr(), out.ptr() + out.size());
	return DdsImageStatus::OK;
}

bool decode_dds_capped_rgba8(const uint8_t *p_dds_bytes, size_t p_dds_size, int p_size_cap, int &r_width, int &r_height, std::vector<uint8_t> &r_rgba8) {
	if (p_dds_bytes == nullptr || p_dds_size < 128 || p_dds_size > DDS_MAX_FILE_BYTES) {
		return false;
	}
	ParsedDdsHeader hdr;
	if (!parse_dds_header(p_dds_bytes, p_dds_size, hdr)) {
		return decode_dds_halved_rgba8(p_dds_bytes, p_dds_size, p_size_cap, true, r_width, r_height, r_rgba8) == DdsImageStatus::OK;
	}
	int skip = 0;
	for (int w = hdr.orig_width, h = hdr.orig_height; p_size_cap > 0 && (w > p_size_cap || h > p_size_cap); skip++) {
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}
	int used = skip < hdr.stored_mips ? skip : 0;
	bool decoded = decode_dds_level_rgba8(p_dds_bytes, p_dds_size, hdr, used, r_width, r_height, r_rgba8);
	if (!decoded && used > 0) {
		used = 0;
		decoded = decode_dds_level_rgba8(p_dds_bytes, p_dds_size, hdr, 0, r_width, r_height, r_rgba8);
	}
	if (!decoded) {
		return false;
	}
	return shrink_rgba8_halves(skip - used, r_width, r_height, r_rgba8);
}

bool decode_dds_relief_rgba8(const uint8_t *p_dds_bytes, size_t p_dds_size, int p_size_cap, int p_target, int &r_width, int &r_height, std::vector<uint8_t> &r_rgba8) {
	if (!decode_dds_capped_rgba8(p_dds_bytes, p_dds_size, p_size_cap, r_width, r_height, r_rgba8)) {
		return false;
	}
	const bool pow2 = is_pow2_dim(r_width) && is_pow2_dim(r_height);
	if (pow2 && r_width >= p_target && r_height >= p_target) {
		return true;
	}
	const bool exact = pow2 && r_width <= p_target && r_height <= p_target;
	Vector<uint8_t> buf;
	buf.resize(static_cast<int64_t>(r_rgba8.size()));
	std::memcpy(buf.ptrw(), r_rgba8.data(), r_rgba8.size());
	Ref<Image> img = Image::create_from_data(r_width, r_height, false, Image::FORMAT_RGBA8, buf);
	if (img.is_null() || img->is_empty()) {
		return false;
	}
	img->resize(p_target, p_target, exact ? Image::INTERPOLATE_NEAREST : Image::INTERPOLATE_LANCZOS);
	const Vector<uint8_t> out = img->get_data();
	r_width = img->get_width();
	r_height = img->get_height();
	r_rgba8.assign(out.ptr(), out.ptr() + out.size());
	return true;
}

bool decode_dds_relief_pixels(const PackedByteArray &p_dds, int p_size_cap, int p_target, int &r_width, int &r_height, PackedByteArray &r_pixels) {
	std::vector<uint8_t> rgba;
	if (!decode_dds_relief_rgba8(p_dds.ptr(), static_cast<size_t>(p_dds.size()), p_size_cap, p_target, r_width, r_height, rgba)) {
		return false;
	}
	r_pixels.resize(static_cast<int64_t>(rgba.size()));
	std::memcpy(r_pixels.ptrw(), rgba.data(), rgba.size());
	return true;
}

bool dds_mean_rgb8(const PackedByteArray &p_dds, int p_size_cap, double r_mean[3]) {
	int width = 0, height = 0;
	std::vector<uint8_t> rgba;
	if (!decode_dds_capped_rgba8(p_dds.ptr(), static_cast<size_t>(p_dds.size()), p_size_cap, width, height, rgba) || rgba.size() < 4) {
		return false;
	}
	const size_t count = rgba.size() / 4;
	const uint8_t *px = rgba.data();
	int64_t sum0 = 0, sum1 = 0, sum2 = 0;
	for (size_t i = 0; i < count; i++, px += 4) {
		sum0 += px[0];
		sum1 += px[1];
		sum2 += px[2];
	}
	const double dcount = static_cast<double>(count);
	r_mean[0] = static_cast<double>(sum0) / dcount;
	r_mean[1] = static_cast<double>(sum1) / dcount;
	r_mean[2] = static_cast<double>(sum2) / dcount;
	return true;
}

} // namespace GardenBaker
