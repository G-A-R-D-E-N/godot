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

#include <cstdint>
#include <vector>

namespace GardenBaker {

struct ParsedDdsHeader {
	int orig_width = 0;
	int orig_height = 0;
	int stored_mips = 1;
	int godot_format = -1;
	int block_bytes = 0;
	int data_offset = 0;
	bool signed_rgtc = false;
	bool full_chain = false;
};

bool read_dds_file_bytes(const String &p_path, std::vector<uint8_t> &r_bytes, String &r_err);
bool parse_dds_header(const uint8_t *p_bytes, size_t p_size, ParsedDdsHeader &r_out);
bool bake_format_for_godot(int p_godot_format, BakeFormat &r_bake_format);
void fix_signed_rgtc_inplace(uint8_t *p_data, size_t p_size, int p_godot_format);

uint64_t dds_block_level_bytes(int p_width, int p_height, int p_block_bytes);
uint64_t dds_block_chain_bytes(int p_orig_w, int p_orig_h, int p_skip, int p_levels, int p_block_bytes);

bool decode_bc_level_to_rgba8(
		int p_godot_format,
		const uint8_t *p_blocks,
		size_t p_block_size,
		int p_width,
		int p_height,
		bool p_signed_rgtc,
		std::vector<uint8_t> &r_rgba8,
		bool *r_has_alpha = nullptr);

void extract_gi_thumbnail(
		int p_godot_format,
		const uint8_t *p_chain,
		size_t p_chain_size,
		int p_width,
		int p_height,
		int p_mip_count,
		int p_block_bytes,
		int &r_thumb_w,
		int &r_thumb_h,
		PackedByteArray &r_thumb_rgba8);

bool load_dds_mip_rgba8_from_file(
		const String &p_dds_path,
		int p_max_side,
		int &r_width,
		int &r_height,
		std::vector<uint8_t> &r_rgba8);

} // namespace GardenBaker
