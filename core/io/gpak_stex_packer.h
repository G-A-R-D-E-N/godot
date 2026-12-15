/**************************************************************************/
/*  gpak_stex_packer.h                                                    */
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

#include "core/error/error_list.h"
#include "core/templates/vector.h"

#include <cstdint>
#include <vector>

static constexpr uint32_t GPAK_GSTF_VERSION_V2 = 2u;
static constexpr uint32_t GPAK_GSTF_FLAG_ZSTD_MIPS = 1u;
static constexpr uint32_t GPAK_GSTF_MIP_COMPRESSED_BIT = 0x80000000u;
static constexpr uint32_t GPAK_GSTF_MAX_MIPMAPS = 16u;

bool gpak_try_stex_level_sizes(int p_godot_format, int p_width, int p_height, uint64_t p_data_size, Vector<uint32_t> &r_sizes);

Error gpak_pack_stex_v2(
		int p_godot_format,
		int p_width,
		int p_height,
		const uint8_t *p_raw_data,
		uint64_t p_raw_size,
		uint32_t p_streaming_min,
		uint32_t p_streaming_max,
		int p_zstd_level,
		std::vector<uint8_t> &r_out);
