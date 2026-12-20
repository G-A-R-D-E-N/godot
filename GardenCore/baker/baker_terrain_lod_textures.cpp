/**************************************************************************/
/*  baker_terrain_lod_textures.cpp                                        */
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

#include "baker_terrain_lod_pages_internal.h"

#include "baker_dds_codec.h"
#include "core/io/image.h"

#include <cstring>

namespace GardenBaker {
namespace terrain_lod_detail {

namespace {

constexpr int k_max_layer_mips = 16;

bool lod_format_id(int p_godot_format, int &r_id) {
	if (p_godot_format == Image::FORMAT_DXT1) {
		r_id = 1;
		return true;
	}
	if (p_godot_format == Image::FORMAT_DXT5) {
		r_id = 3;
		return true;
	}
	return false;
}

int lod_block_bytes(int p_format_id) {
	return p_format_id == 1 ? 8 : 16;
}

int lod_godot_format(int p_format_id) {
	return p_format_id == 1 ? Image::FORMAT_DXT1 : Image::FORMAT_DXT5;
}

int log2_floor(int p_v) {
	int n = 0;
	while ((p_v >> (n + 1)) > 0) {
		n++;
	}
	return n;
}

bool decode_blocks(const uint8_t *p_blocks, size_t p_size, int p_side, int p_format_id, std::vector<uint8_t> &r_rgba) {
	const BcDecodeRequest req{ lod_godot_format(p_format_id), p_blocks, p_size, p_side, p_side, false };
	return decode_bc_level_to_rgba8(req, r_rgba) && r_rgba.size() == size_t(p_side) * size_t(p_side) * 4u;
}

void mean_linear_rgba(const std::vector<uint8_t> &p_rgba, float r_mean[3]) {
	float sum[3] = { 0.0f, 0.0f, 0.0f };
	const size_t texels = p_rgba.size() / 4;
	for (size_t n = 0; n < texels; n++) {
		for (int c = 0; c < 3; c++) {
			sum[c] += srgb_byte_to_linear(p_rgba[n * 4 + c]);
		}
	}
	for (int c = 0; c < 3; c++) {
		r_mean[c] = texels > 0 ? sum[c] / float(texels) : 0.0f;
	}
}

bool mean_of_blocks(const uint8_t *p_blocks, size_t p_size, int p_side, int p_format_id, float r_mean[3]) {
	std::vector<uint8_t> rgba;
	if (!decode_blocks(p_blocks, p_size, p_side, p_format_id, rgba)) {
		return false;
	}
	mean_linear_rgba(rgba, r_mean);
	return true;
}

bool slice_layer_stage(const Dictionary &p_spec, Dictionary &r_out, String &r_error) {
	const PackedByteArray file = p_spec.get("lod_layer_dds_bytes", PackedByteArray());
	const int size = int(int64_t(p_spec.get("lod_layer_size", 0)));
	const int want_format = int(int64_t(p_spec.get("lod_layer_format", 0)));
	const int fit_mip = int(int64_t(p_spec.get("lod_layer_fit_mip", -1)));
	ParsedDdsHeader hdr;
	int format_id = 0;
	if (file.size() == 0 || uint64_t(file.size()) > k_max_dds_bytes || size < 4 || (size & (size - 1)) != 0 ||
			!parse_dds_header(file.ptr(), size_t(file.size()), hdr) || !lod_format_id(hdr.godot_format, format_id) ||
			(want_format != 0 && want_format != format_id) || hdr.stored_mips > k_max_layer_mips) {
		r_error = "LOD texture DDS is not a BC1/BC3 file of the requested layout";
		return false;
	}
	const int layer_mips = log2_floor(size) + 1;
	const int skip = hdr.orig_width >= size ? log2_floor(hdr.orig_width / size) : -1;
	if (skip < 0 || hdr.orig_height != hdr.orig_width || (size << skip) != hdr.orig_width || hdr.stored_mips < skip + layer_mips ||
			fit_mip >= layer_mips) {
		r_error = "LOD texture DDS does not hold the requested layer's mip chain";
		return false;
	}
	const int block_bytes = lod_block_bytes(format_id);
	const uint64_t file_chain = dds_block_chain_bytes(hdr.orig_width, hdr.orig_height, 0, hdr.stored_mips, block_bytes);
	const uint64_t layer_offset = uint64_t(hdr.data_offset) + dds_block_chain_bytes(hdr.orig_width, hdr.orig_height, 0, skip, block_bytes);
	const uint64_t layer_bytes = dds_block_chain_bytes(size, size, 0, layer_mips, block_bytes);
	if (uint64_t(file.size()) < uint64_t(hdr.data_offset) + file_chain) {
		r_error = "LOD texture DDS payload truncated";
		return false;
	}
	PackedByteArray layer;
	if (layer.resize(int64_t(layer_bytes)) != OK) {
		r_error = "failed to allocate LOD texture layer";
		return false;
	}
	std::memcpy(layer.ptrw(), file.ptr() + layer_offset, size_t(layer_bytes));
	if (fit_mip >= 0) {
		const int fit_side = std::max(1, size >> fit_mip);
		const uint64_t fit_offset = dds_block_chain_bytes(size, size, 0, fit_mip, block_bytes);
		float mean[3];
		if (!mean_of_blocks(layer.ptr() + fit_offset, size_t(dds_block_level_bytes(fit_side, fit_side, block_bytes)), fit_side, format_id, mean)) {
			r_error = "failed to decode LOD texture fit mip";
			return false;
		}
		PackedFloat32Array means;
		means.push_back(mean[0]);
		means.push_back(mean[1]);
		means.push_back(mean[2]);
		r_out["lod_layer_mean"] = means;
	}
	r_out["lod_layer_data"] = layer;
	r_out["lod_layer_format"] = format_id;
	r_out["lod_layer_width"] = hdr.orig_width;
	return true;
}

bool decode_blocks_stage(const Dictionary &p_spec, Dictionary &r_out, String &r_error) {
	const PackedByteArray blocks = p_spec.get("lod_blocks_data", PackedByteArray());
	const int side = int(int64_t(p_spec.get("lod_blocks_size", 0)));
	const int format_id = int(int64_t(p_spec.get("lod_blocks_format", 0)));
	std::vector<uint8_t> rgba;
	if (side < 1 || (format_id != 1 && format_id != 3) || !decode_blocks(blocks.ptr(), size_t(blocks.size()), side, format_id, rgba)) {
		r_error = "LOD texture blocks are not a decodable BC1/BC3 mip";
		return false;
	}
	PackedByteArray rgb;
	const int64_t texels = int64_t(side) * int64_t(side);
	if (rgb.resize(texels * 3) != OK) {
		r_error = "failed to allocate LOD texture rgb";
		return false;
	}
	uint8_t *dst = rgb.ptrw();
	for (int64_t n = 0; n < texels; n++) {
		dst[n * 3 + 0] = rgba[size_t(n) * 4 + 0];
		dst[n * 3 + 1] = rgba[size_t(n) * 4 + 1];
		dst[n * 3 + 2] = rgba[size_t(n) * 4 + 2];
	}
	float mean[3];
	mean_linear_rgba(rgba, mean);
	PackedFloat32Array means;
	means.push_back(mean[0]);
	means.push_back(mean[1]);
	means.push_back(mean[2]);
	r_out["lod_blocks_rgb"] = rgb;
	r_out["lod_blocks_mean"] = means;
	return true;
}

} // namespace

bool bake_lod_texture_stage(const Dictionary &p_spec, Dictionary &r_out, String &r_error) {
	if (p_spec.has("lod_layer_dds_bytes") && !slice_layer_stage(p_spec, r_out, r_error)) {
		return false;
	}
	return !p_spec.has("lod_blocks_data") || decode_blocks_stage(p_spec, r_out, r_error);
}

} // namespace terrain_lod_detail
} // namespace GardenBaker
