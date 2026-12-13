/**************************************************************************/
/*  gnmp2_loader.h                                                        */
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

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace RendererRD::Gnmp2 {

static constexpr uint32_t GMW2_MAGIC = 0x32574D47u;
static constexpr uint32_t GNM2_MAGIC = 0x324D4E47u;
static constexpr uint16_t GNM2_VERSION_V22 = 3u;
static constexpr uint32_t GNM2_CHANNELS = 10u;

struct Gmw2LayerDesc {
	uint32_t out_ch = 0;
	uint32_t in_ch = 0;
	uint32_t kh = 0;
	uint32_t kw = 0;
	uint32_t weight_offset_f16 = 0;
	uint32_t bias_offset_f16 = 0;
};

struct Gmw2Weights {
	uint32_t version = 0;
	uint32_t hidden = 0;
	Gmw2LayerDesc layers[6];
	std::vector<uint16_t> packed_fp16;
};

struct Gnm2ContainerHeader {
	uint16_t version = 0;
	uint16_t tier_id = 0;
	uint32_t width = 0;
	uint32_t height = 0;
	uint8_t channels = 0;
	uint8_t flags = 0;
	uint16_t coarse_w = 0;
	uint16_t coarse_h = 0;
	uint8_t coarse_ch = 0;
	uint8_t mid_ch = 0;
	uint8_t detail_ch = 0;
	uint8_t reserved = 0;
	uint16_t const_mask = 0;
	float step_coarse = 0.0f;
	float step_mid = 0.0f;
	float step_detail = 0.0f;
	uint32_t latent_zst_len = 0;
	uint32_t bitplane_zst_len = 0;
	uint32_t values_zst_len = 0;
	uint32_t expected_crc32 = 0;
	float tau[GNM2_CHANNELS] = {};
	float res_step[GNM2_CHANNELS] = {};
	float const_vals[GNM2_CHANNELS] = {};
	size_t payload_offset = 0;
};

inline uint32_t read_u32_le(const uint8_t *p) {
	uint32_t v = 0;
	std::memcpy(&v, p, sizeof(v));
	return v;
}

inline uint16_t read_u16_le(const uint8_t *p) {
	uint16_t v = 0;
	std::memcpy(&v, p, sizeof(v));
	return v;
}

inline float read_f32_le(const uint8_t *p) {
	float v = 0.0f;
	std::memcpy(&v, p, sizeof(v));
	return v;
}

inline uint32_t compute_crc32(const uint8_t *data, size_t size) {
	uint32_t crc = 0xFFFFFFFFu;
	for (size_t i = 0; i < size; ++i) {
		crc ^= static_cast<uint32_t>(data[i]);
		for (int k = 0; k < 8; ++k) {
			crc = (crc & 1u) ? (0xEDB88320u ^ (crc >> 1u)) : (crc >> 1u);
		}
	}
	return ~crc;
}

inline bool validate_gmw2_kernels(const Gmw2Weights &w) {
	for (uint32_t i = 0; i < 5u; ++i) {
		if (w.layers[i].kh != 3u || w.layers[i].kw != 3u) {
			return false;
		}
	}
	return w.layers[5].kh == 1u && w.layers[5].kw == 1u;
}

inline bool validate_gmw2_channels(const Gmw2Weights &w, uint32_t hidden) {
	const uint32_t mid_out = hidden / 2u;
	if (w.layers[0].in_ch == 0u || w.layers[2].in_ch <= hidden) {
		return false;
	}
	if (w.layers[1].in_ch != hidden || w.layers[1].out_ch != hidden) {
		return false;
	}
	if (w.layers[2].out_ch != hidden || w.layers[3].in_ch != hidden || w.layers[3].out_ch != hidden) {
		return false;
	}
	if (w.layers[4].in_ch != hidden || w.layers[4].out_ch != mid_out) {
		return false;
	}
	return w.layers[5].in_ch == mid_out && w.layers[5].out_ch == GNM2_CHANNELS;
}

inline bool validate_gmw2_layer_shapes(const Gmw2Weights &w, std::string &err) {
	const uint32_t hidden = w.layers[0].out_ch;
	if (hidden == 0u || hidden > 64u || (hidden & 3u) != 0u) {
		err = "Invalid GMW2 hidden channel count";
		return false;
	}
	if (!validate_gmw2_kernels(w)) {
		err = "Unsupported GMW2 kernel dimensions";
		return false;
	}
	if (!validate_gmw2_channels(w, hidden)) {
		err = "Mismatched GMW2 layer channel dimensions";
		return false;
	}
	return true;
}

inline bool parse_gmw2_weights(const uint8_t *data, size_t size, Gmw2Weights &out, std::string &err) {
	if (size < 12u) {
		err = "GMW2 buffer too small";
		return false;
	}
	const uint32_t magic = read_u32_le(data);
	const uint32_t ver = read_u32_le(data + 4u);
	const uint32_t num_layers = read_u32_le(data + 8u);
	if (magic != GMW2_MAGIC || ver != 2u || num_layers != 6u) {
		err = "Unsupported GMW2 header";
		return false;
	}
	out.version = ver;
	out.packed_fp16.clear();
	size_t off = 12u;
	for (uint32_t i = 0; i < 6u; ++i) {
		if (off + 16u > size) {
			err = "Truncated GMW2 layer header";
			return false;
		}
		Gmw2LayerDesc &d = out.layers[i];
		d.out_ch = read_u32_le(data + off);
		d.in_ch = read_u32_le(data + off + 4u);
		d.kh = read_u32_le(data + off + 8u);
		d.kw = read_u32_le(data + off + 12u);
		off += 16u;

		if (d.out_ch == 0u || d.in_ch == 0u || d.kh == 0u || d.kw == 0u || d.out_ch > 256u || d.in_ch > 256u || d.kh > 3u || d.kw > 3u) {
			err = "Invalid GMW2 layer dimensions";
			return false;
		}
		const size_t w_elems = static_cast<size_t>(d.out_ch) * d.in_ch * d.kh * d.kw;
		const size_t b_elems = static_cast<size_t>(d.out_ch);
		const size_t bytes_needed = (w_elems + b_elems) * sizeof(uint16_t);
		if (bytes_needed > size - off) {
			err = "Truncated GMW2 FP16 tensor payload";
			return false;
		}
		d.weight_offset_f16 = static_cast<uint32_t>(out.packed_fp16.size());
		out.packed_fp16.resize(out.packed_fp16.size() + w_elems);
		std::memcpy(out.packed_fp16.data() + d.weight_offset_f16, data + off, w_elems * sizeof(uint16_t));
		off += w_elems * sizeof(uint16_t);

		d.bias_offset_f16 = static_cast<uint32_t>(out.packed_fp16.size());
		out.packed_fp16.resize(out.packed_fp16.size() + b_elems);
		std::memcpy(out.packed_fp16.data() + d.bias_offset_f16, data + off, b_elems * sizeof(uint16_t));
		off += b_elems * sizeof(uint16_t);
	}
	if (!validate_gmw2_layer_shapes(out, err)) {
		out.packed_fp16.clear();
		return false;
	}
	out.hidden = out.layers[0].out_ch;
	return true;
}

inline bool parse_gnm2_v22_header(const uint8_t *data, size_t size, Gnm2ContainerHeader &out, std::string &err) {
	constexpr size_t PREFIX_BYTES = 56u;
	constexpr size_t TABLE_BYTES = GNM2_CHANNELS * 3u * sizeof(float);
	if (size < PREFIX_BYTES + TABLE_BYTES) {
		err = "GNM2 buffer smaller than v3 header";
		return false;
	}
	if (read_u32_le(data) != GNM2_MAGIC) {
		err = "Invalid GNM2 magic";
		return false;
	}
	out.version = read_u16_le(data + 4u);
	if (out.version != GNM2_VERSION_V22) {
		err = "Unsupported GNM2 version";
		return false;
	}
	out.tier_id = read_u16_le(data + 6u);
	out.width = read_u32_le(data + 8u);
	out.height = read_u32_le(data + 12u);
	out.channels = data[16u];
	out.flags = data[17u];
	out.coarse_w = read_u16_le(data + 18u);
	out.coarse_h = read_u16_le(data + 20u);
	out.coarse_ch = data[22u];
	out.mid_ch = data[23u];
	out.detail_ch = data[24u];
	out.reserved = data[25u];
	out.const_mask = read_u16_le(data + 26u);
	out.step_coarse = read_f32_le(data + 28u);
	out.step_mid = read_f32_le(data + 32u);
	out.step_detail = read_f32_le(data + 36u);
	out.latent_zst_len = read_u32_le(data + 40u);
	out.bitplane_zst_len = read_u32_le(data + 44u);
	out.values_zst_len = read_u32_le(data + 48u);
	out.expected_crc32 = read_u32_le(data + 52u);

	if (out.channels != GNM2_CHANNELS || out.width == 0u || out.height == 0u) {
		err = "Invalid GNM2 dimensions or channel count";
		return false;
	}
	const size_t expected_total = PREFIX_BYTES + TABLE_BYTES + out.latent_zst_len + out.bitplane_zst_len + out.values_zst_len;
	if (expected_total != size) {
		err = "GNM2 payload length mismatch";
		return false;
	}
	const uint32_t actual_crc = compute_crc32(data + PREFIX_BYTES, size - PREFIX_BYTES);
	if (actual_crc != out.expected_crc32) {
		err = "GNM2 CRC32 mismatch";
		return false;
	}
	for (uint32_t c = 0; c < GNM2_CHANNELS; ++c) {
		out.tau[c] = read_f32_le(data + PREFIX_BYTES + c * 4u);
		out.res_step[c] = read_f32_le(data + PREFIX_BYTES + (GNM2_CHANNELS + c) * 4u);
		out.const_vals[c] = read_f32_le(data + PREFIX_BYTES + (2u * GNM2_CHANNELS + c) * 4u);
	}
	out.payload_offset = PREFIX_BYTES + TABLE_BYTES;
	return true;
}

} // namespace RendererRD::Gnmp2
