/**************************************************************************/
/*  gnmp2_ntc_loader.h                                                    */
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

#include "servers/rendering/renderer_rd/gnmp2/gnmp2_loader.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace RendererRD::Gnmp2 {

static constexpr uint32_t NTC1_MAGIC = 0x3143544Eu;
static constexpr uint16_t NTC1_VERSION = 1u;

struct NtcContainerHeader {
	uint16_t version = 0;
	uint16_t tier_id = 0;
	uint32_t width = 0;
	uint32_t height = 0;
	uint8_t c_micro = 0;
	uint8_t c_fine = 0;
	uint8_t c_coarse = 0;
	uint8_t hidden = 0;
	uint8_t compression = 0;
	float scale_micro = 0.0f;
	float scale_fine = 0.0f;
	float scale_coarse = 0.0f;
	uint32_t mlp_payload_bytes = 0;
	uint32_t grid_payload_bytes = 0;
	uint32_t expected_crc32 = 0;
	size_t payload_offset = 0;
};

inline bool parse_ntc1_header(const uint8_t *data, size_t size, NtcContainerHeader &out, std::string &err) {
	constexpr size_t HEADER_BYTES = 48u;
	if (size < HEADER_BYTES) {
		err = "NTC1 buffer smaller than header";
		return false;
	}
	if (read_u32_le(data) != NTC1_MAGIC) {
		err = "Invalid NTC1 magic";
		return false;
	}
	out.version = read_u16_le(data + 4u);
	if (out.version != NTC1_VERSION) {
		err = "Unsupported NTC1 version";
		return false;
	}
	out.tier_id = read_u16_le(data + 6u);
	out.width = read_u32_le(data + 8u);
	out.height = read_u32_le(data + 12u);
	out.c_micro = data[16u];
	out.c_fine = data[17u];
	out.c_coarse = data[18u];
	out.hidden = data[19u];
	out.compression = data[20u];
	out.scale_micro = read_f32_le(data + 24u);
	out.scale_fine = read_f32_le(data + 28u);
	out.scale_coarse = read_f32_le(data + 32u);
	out.mlp_payload_bytes = read_u32_le(data + 36u);
	out.grid_payload_bytes = read_u32_le(data + 40u);
	out.expected_crc32 = read_u32_le(data + 44u);

	if (out.width == 0u || out.height == 0u || (out.width % 4u) != 0u || (out.height % 4u) != 0u) {
		err = "Invalid NTC1 dimensions";
		return false;
	}
	if (HEADER_BYTES + out.mlp_payload_bytes + out.grid_payload_bytes != size) {
		err = "NTC1 payload length mismatch";
		return false;
	}
	const uint32_t actual_crc = compute_crc32(data + HEADER_BYTES, size - HEADER_BYTES);
	if (actual_crc != out.expected_crc32) {
		err = "NTC1 CRC32 mismatch";
		return false;
	}
	out.payload_offset = HEADER_BYTES;
	return true;
}

inline bool unpack_trits_base3(const uint8_t *packed, size_t packed_size, size_t count, std::vector<int8_t> &dst) {
	const size_t needed = (count + 4u) / 5u;
	if (packed_size < needed) {
		return false;
	}
	dst.resize(count);
	size_t o = 0u;
	for (size_t i = 0u; i < needed; ++i) {
		uint32_t b = packed[i];
		if (b >= 243u) {
			return false;
		}
		for (int k = 0; k < 5 && o < count; ++k) {
			dst[o++] = static_cast<int8_t>(static_cast<int>(b % 3u) - 1);
			b /= 3u;
		}
	}
	return true;
}

inline bool unpack_3bit_signed(const uint8_t *packed, size_t packed_size, size_t count, std::vector<int8_t> &dst) {
	const size_t groups = (count + 7u) / 8u;
	if (packed_size < groups * 3u) {
		return false;
	}
	dst.resize(count);
	size_t o = 0u;
	for (size_t g = 0u; g < groups; ++g) {
		const size_t bi = g * 3u;
		const uint32_t v = static_cast<uint32_t>(packed[bi]) |
				(static_cast<uint32_t>(packed[bi + 1u]) << 8u) |
				(static_cast<uint32_t>(packed[bi + 2u]) << 16u);
		for (uint32_t k = 0u; k < 8u && o < count; ++k) {
			dst[o++] = static_cast<int8_t>(static_cast<int>((v >> (k * 3u)) & 7u) - 4);
		}
	}
	return true;
}

inline bool unpack_4bit_signed(const uint8_t *packed, size_t packed_size, size_t count, std::vector<int8_t> &dst) {
	const size_t needed = (count + 1u) / 2u;
	if (packed_size < needed) {
		return false;
	}
	dst.resize(count);
	for (size_t i = 0u; i < count; ++i) {
		const uint8_t b = packed[i >> 1u];
		const int nib = (i & 1u) == 0u ? (b & 0x0Fu) : ((b >> 4u) & 0x0Fu);
		dst[i] = static_cast<int8_t>(nib - 8);
	}
	return true;
}

} // namespace RendererRD::Gnmp2
