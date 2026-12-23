/**************************************************************************/
/*  baker_dds_codec.h                                                     */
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

#include "baker_types.h"

#include "core/string/ustring.h"
#include "core/variant/variant.h"

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace GardenBaker {

struct ParsedDdsHeader {
	int orig_width = 0;
	int orig_height = 0;
	int stored_mips = 1;
	int data_offset = 128;
	int godot_format = -1;
	int block_bytes = 0;
	bool signed_rgtc = false;
	bool full_chain = false;
	bool swap_rb = false;
	bool grey = false;
};

struct BcDecodeRequest {
	int godot_format = -1;
	const uint8_t *blocks = nullptr;
	size_t block_size = 0;
	int width = 0;
	int height = 0;
	bool signed_rgtc = false;
	bool swap_rb = false;
	bool grey = false;
};

struct GiThumbnailRequest {
	int godot_format = -1;
	const uint8_t *chain = nullptr;
	size_t chain_size = 0;
	int width = 0;
	int height = 0;
	int mip_count = 1;
	int block_bytes = 0;
	bool signed_rgtc = false;
	bool grey = false;
};

struct GiThumbnailOut {
	int width = 0;
	int height = 0;
	PackedByteArray rgba8;
};

bool bake_format_for_godot(int p_godot_format, BakeFormat &r_bake_format);
void fix_signed_rgtc_inplace(uint8_t *p_data, size_t p_size, int p_godot_format);
inline void swap_rb_inplace(uint8_t *p_data, size_t p_size) {
	for (size_t off = 0; off + 4 <= p_size; off += 4) {
		std::swap(p_data[off], p_data[off + 2]);
	}
}

uint64_t dds_block_level_bytes(int p_width, int p_height, int p_block_bytes);
uint64_t dds_block_chain_bytes(int p_orig_w, int p_orig_h, int p_skip, int p_levels, int p_block_bytes);

bool parse_dds_header(const uint8_t *p_bytes, size_t p_size, ParsedDdsHeader &r_out);

bool decode_bc_level_to_rgba8(
		const BcDecodeRequest &p_req,
		std::vector<uint8_t> &r_rgba8,
		bool *r_has_alpha = nullptr);

void extract_gi_thumbnail(const GiThumbnailRequest &p_req, GiThumbnailOut &r_out);

bool load_dds_mip_rgba8_from_bytes(
		const uint8_t *p_dds_bytes,
		size_t p_dds_size,
		int p_max_side,
		int &r_width,
		int &r_height,
		std::vector<uint8_t> &r_rgba8);

enum class DdsImageStatus {
	OK,
	INVALID,
	OUT_OF_MEMORY,
	DECOMPRESS_FAILED,
	SHRINK_STALLED,
};

DdsImageStatus decode_dds_halved_rgba8(
		const uint8_t *p_dds_bytes,
		size_t p_dds_size,
		int p_max_dim,
		bool p_halve_thin_axes,
		int &r_width,
		int &r_height,
		std::vector<uint8_t> &r_rgba8);

bool decode_dds_capped_rgba8(
		const uint8_t *p_dds_bytes,
		size_t p_dds_size,
		int p_size_cap,
		int &r_width,
		int &r_height,
		std::vector<uint8_t> &r_rgba8);

bool decode_dds_relief_rgba8(
		const uint8_t *p_dds_bytes,
		size_t p_dds_size,
		int p_size_cap,
		int p_target,
		int &r_width,
		int &r_height,
		std::vector<uint8_t> &r_rgba8);

bool decode_dds_relief_pixels(
		const PackedByteArray &p_dds,
		int p_size_cap,
		int p_target,
		int &r_width,
		int &r_height,
		PackedByteArray &r_pixels);

bool dds_mean_rgb8(
		const PackedByteArray &p_dds,
		int p_size_cap,
		double r_mean[3]);

} // namespace GardenBaker
