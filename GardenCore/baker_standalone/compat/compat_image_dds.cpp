/**************************************************************************/
/*  compat_image_dds.cpp                                                  */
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

#include "core/io/marshalls.h"

#define BCDEC_IMPLEMENTATION
#include <thirdparty/misc/bcdec.h>

#include <algorithm>
#include <cstring>

namespace {

constexpr uint32_t DDS_CAPS2_CUBEMAP = 0x200u;
constexpr uint32_t DDS_CAPS2_VOLUME = 0x200000u;
constexpr uint32_t DX10_DIM_TEXTURE2D = 3u;
constexpr uint32_t DX10_MISC_TEXTURECUBE = 0x4u;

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

void blit_tile_4x4(const uint8_t p_tile[64], const GardenImageCompat::ImageMutView &p_dst, int p_bx, int p_by) {
	const int y_end = std::min(4, p_dst.height - p_by * 4);
	const int x_end = std::min(4, p_dst.width - p_bx * 4);
	for (int py = 0; py < y_end; py++) {
		const size_t row = static_cast<size_t>(p_by * 4 + py) * static_cast<size_t>(p_dst.width);
		for (int px = 0; px < x_end; px++) {
			std::memcpy(p_dst.data + (row + static_cast<size_t>(p_bx * 4 + px)) * 4u, p_tile + (py * 4 + px) * 4u, 4u);
		}
	}
}

bool decode_bc_level(Image::Format p_fmt, const uint8_t *p_src, const GardenImageCompat::ImageMutView &p_dst) {
	const int bx_count = std::max(1, (p_dst.width + 3) >> 2);
	const int by_count = std::max(1, (p_dst.height + 3) >> 2);
	const int block_bytes = (p_fmt == Image::FORMAT_DXT1 || p_fmt == Image::FORMAT_RGTC_R) ? 8 : 16;
	uint8_t tile[64];
	for (int by = 0; by < by_count; by++) {
		for (int bx = 0; bx < bx_count; bx++) {
			const uint8_t *blk = p_src + (static_cast<size_t>(by) * static_cast<size_t>(bx_count) + static_cast<size_t>(bx)) * static_cast<size_t>(block_bytes);
			if (!GardenImageCompat::decode_bc_block(p_fmt, blk, tile)) {
				return false;
			}
			blit_tile_4x4(tile, p_dst, bx, by);
		}
	}
	return true;
}

} // namespace

namespace GardenImageCompat {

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
				r_tile[i * 4 + 2] = 0;
				r_tile[i * 4 + 3] = 255;
			}
			return true;
		}
		case Image::FORMAT_BPTC_RGBA:
			bcdec_bc7(p_src, r_tile, 16);
			return true;
		default:
			return false;
	}
}

} // namespace GardenImageCompat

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
	const int max_mips = GardenImageCompat::compute_mip_count(static_cast<int>(w), static_cast<int>(h));
	const int stored_mips = std::max(1, std::min(static_cast<int>(raw_mips == 0 ? 1u : raw_mips), max_mips));
	const uint64_t full_bytes = GardenImageCompat::format_total_bytes(static_cast<int>(w), static_cast<int>(h), true, fmt);
	const uint64_t mip0_bytes = GardenImageCompat::format_level_bytes(static_cast<int>(w), static_cast<int>(h), fmt);
	const uint64_t avail = static_cast<uint64_t>(size - data_off);
	const bool use_mips = (stored_mips >= max_mips);
	const uint64_t needed = use_mips ? full_bytes : mip0_bytes;
	if (avail < needed) {
		return ERR_FILE_CORRUPT;
	}
	if (!use_mips && stored_mips > 1) {
		uint64_t declared_bytes = 0;
		int mw = static_cast<int>(w);
		int mh = static_cast<int>(h);
		for (int i = 0; i < stored_mips; i++) {
			declared_bytes += GardenImageCompat::format_level_bytes(mw, mh, fmt);
			mw = std::max(1, mw >> 1);
			mh = std::max(1, mh >> 1);
		}
		if (avail < declared_bytes) {
			return ERR_FILE_CORRUPT;
		}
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
			format == FORMAT_RGTC_R || format == FORMAT_RGTC_RG || format == FORMAT_BPTC_RGBA);
	if (!supported) {
		return ERR_UNAVAILABLE;
	}
	const uint64_t out_total = GardenImageCompat::format_total_bytes(width, height, mipmaps, FORMAT_RGBA8);
	Vector<uint8_t> out;
	if (out.resize(static_cast<int64_t>(out_total)) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	const uint8_t *src = data.ptr();
	uint8_t *dst = out.ptrw();
	int w = width;
	int h = height;
	uint64_t src_off = 0;
	uint64_t dst_off = 0;
	while (true) {
		if (!decode_bc_level(format, src + src_off, { dst + dst_off, w, h, 4 })) {
			return ERR_UNAVAILABLE;
		}
		if (!mipmaps || (w == 1 && h == 1)) {
			break;
		}
		src_off += GardenImageCompat::format_level_bytes(w, h, format);
		dst_off += GardenImageCompat::format_level_bytes(w, h, FORMAT_RGBA8);
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}
	format = FORMAT_RGBA8;
	data = std::move(out);
	return OK;
}
