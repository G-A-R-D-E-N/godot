/**************************************************************************/
/*  baker_terrain_lod_noise.cpp                                           */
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

int full_mip_count(int p_w, int p_h) {
	int side = std::max(p_w, p_h);
	int count = 0;
	while (side > 0) {
		count++;
		side >>= 1;
	}
	return count;
}

bool is_lod_noise_header_valid(const ParsedDdsHeader &p_hdr, int &r_format_id) {
	if (p_hdr.orig_width <= 0 || p_hdr.orig_width != p_hdr.orig_height ||
			p_hdr.stored_mips != full_mip_count(p_hdr.orig_width, p_hdr.orig_height)) {
		return false;
	}
	if (p_hdr.godot_format == Image::FORMAT_DXT1) {
		r_format_id = 1;
		return true;
	}
	if (p_hdr.godot_format == Image::FORMAT_DXT5) {
		r_format_id = 3;
		return true;
	}
	return false;
}

bool headers_match_layout(const ParsedDdsHeader &p_a, const ParsedDdsHeader &p_b) {
	return p_a.orig_width == p_b.orig_width &&
			p_a.orig_height == p_b.orig_height &&
			p_a.stored_mips == p_b.stored_mips &&
			p_a.godot_format == p_b.godot_format &&
			p_a.block_bytes == p_b.block_bytes;
}

bool has_range(int64_t p_buf_size, int p_offset, uint64_t p_len) {
	return p_offset >= 0 && uint64_t(p_offset) <= uint64_t(p_buf_size) &&
			p_len <= uint64_t(p_buf_size) - uint64_t(p_offset);
}

struct NoiseMipCtx {
	const uint8_t *chain = nullptr;
	const uint64_t *offsets = nullptr;
	const uint64_t *sizes = nullptr;
	const ParsedDdsHeader *hdr = nullptr;
	float *out_means = nullptr;
	uint8_t *out_ok = nullptr;
};

void noise_mip_worker(void *p_userdata, uint32_t p_mip) {
	const auto *ctx = static_cast<const NoiseMipCtx *>(p_userdata);
	const int mw = std::max(1, ctx->hdr->orig_width >> int(p_mip));
	const int mh = std::max(1, ctx->hdr->orig_height >> int(p_mip));
	std::vector<uint8_t> rgba;
	const BcDecodeRequest req{ ctx->hdr->godot_format, ctx->chain + ctx->offsets[p_mip], size_t(ctx->sizes[p_mip]), mw, mh, false };
	if (!decode_bc_level_to_rgba8(req, rgba)) {
		ctx->out_ok[p_mip] = 0;
		return;
	}
	float sum_r = 0.0f;
	float sum_g = 0.0f;
	float sum_b = 0.0f;
	const int64_t texels = int64_t(mw) * int64_t(mh);
	for (int64_t n = 0; n < texels; n++) {
		const size_t base = size_t(n) * 4u;
		sum_r += std::max(float(rgba[base + 0]) / 255.0f * k_lod_noise_scale - k_lod_noise_bias, 0.0f);
		sum_g += std::max(float(rgba[base + 1]) / 255.0f * k_lod_noise_scale - k_lod_noise_bias, 0.0f);
		sum_b += std::max(float(rgba[base + 2]) / 255.0f * k_lod_noise_scale - k_lod_noise_bias, 0.0f);
	}
	const float inv = (texels > 0) ? (1.0f / float(texels)) : 0.0f;
	ctx->out_means[p_mip * 3 + 0] = sum_r * inv;
	ctx->out_means[p_mip * 3 + 1] = sum_g * inv;
	ctx->out_means[p_mip * 3 + 2] = sum_b * inv;
	ctx->out_ok[p_mip] = 1;
}

struct NoiseInputs {
	PackedByteArray noise_dds;
	PackedByteArray normals_dds;
	ParsedDdsHeader hdr_a;
	ParsedDdsHeader hdr_b;
	int fmt_id = 0;
	std::vector<uint64_t> offsets;
	std::vector<uint64_t> sizes;
	uint64_t chain_bytes = 0;
};

void compute_noise_offsets(NoiseInputs &r_in) {
	r_in.offsets.resize(size_t(r_in.hdr_a.stored_mips));
	r_in.sizes.resize(size_t(r_in.hdr_a.stored_mips));
	uint64_t cursor = 0;
	for (int m = 0; m < r_in.hdr_a.stored_mips; m++) {
		const int mw = std::max(1, r_in.hdr_a.orig_width >> m);
		const int mh = std::max(1, r_in.hdr_a.orig_height >> m);
		const uint64_t bytes = dds_block_level_bytes(mw, mh, r_in.hdr_a.block_bytes);
		r_in.offsets[size_t(m)] = cursor;
		r_in.sizes[size_t(m)] = bytes;
		cursor += bytes;
	}
	r_in.chain_bytes = cursor;
}

bool validate_noise_headers(NoiseInputs &r_in, String &r_error) {
	if (!parse_dds_header(r_in.noise_dds.ptr(), size_t(r_in.noise_dds.size()), r_in.hdr_a) ||
			!parse_dds_header(r_in.normals_dds.ptr(), size_t(r_in.normals_dds.size()), r_in.hdr_b) ||
			!is_lod_noise_header_valid(r_in.hdr_a, r_in.fmt_id) || !headers_match_layout(r_in.hdr_a, r_in.hdr_b)) {
		r_error = "noise and detail normals DDS must be matching square BC1/BC3 with full mip chains";
		return false;
	}
	compute_noise_offsets(r_in);
	if (!has_range(r_in.noise_dds.size(), r_in.hdr_a.data_offset, r_in.chain_bytes) ||
			!has_range(r_in.normals_dds.size(), r_in.hdr_b.data_offset, r_in.chain_bytes)) {
		r_error = "noise or detail normals DDS payload truncated";
		return false;
	}
	return true;
}

bool parse_noise_inputs(const Dictionary &p_spec, NoiseInputs &r_in, String &r_error) {
	r_in.noise_dds = p_spec.get("noise_dds_bytes", PackedByteArray());
	r_in.normals_dds = p_spec.get("detail_normals_dds_bytes", PackedByteArray());
	if (r_in.noise_dds.size() == 0 || r_in.normals_dds.size() == 0 ||
			uint64_t(r_in.noise_dds.size()) > k_max_dds_bytes || uint64_t(r_in.normals_dds.size()) > k_max_dds_bytes) {
		r_error = "noise_dds_bytes and detail_normals_dds_bytes must be non-empty and within cap";
		return false;
	}
	return validate_noise_headers(r_in, r_error);
}

bool dispatch_noise_mips(const NoiseInputs &p_in, int p_max_threads, PackedFloat32Array &r_means, String &r_error) {
	if (r_means.resize(int64_t(p_in.hdr_a.stored_mips) * 3) != OK) {
		r_error = "failed to allocate noise_means buffer";
		return false;
	}
	std::vector<uint8_t> mip_ok(size_t(p_in.hdr_a.stored_mips), 0);
	NoiseMipCtx ctx{ p_in.noise_dds.ptr() + p_in.hdr_a.data_offset, p_in.offsets.data(), p_in.sizes.data(),
		&p_in.hdr_a, r_means.ptrw(), mip_ok.data() };
	dispatch_group_task(&noise_mip_worker, &ctx, p_in.hdr_a.stored_mips, p_max_threads, "GardenTerrainNoiseMips");
	for (uint8_t ok : mip_ok) {
		if (!ok) {
			r_error = "failed to decode noise mip block";
			return false;
		}
	}
	return true;
}

bool slice_chain_bytes(const PackedByteArray &p_src, int p_offset, uint64_t p_len, PackedByteArray &r_dst) {
	if (!has_range(p_src.size(), p_offset, p_len) || r_dst.resize(int64_t(p_len)) != OK) {
		return false;
	}
	if (p_len > 0) {
		std::memcpy(r_dst.ptrw(), p_src.ptr() + p_offset, size_t(p_len));
	}
	return true;
}

} // namespace

bool bake_noise_stage(const Dictionary &p_spec, int p_max_threads, Dictionary &r_out, String &r_error) {
	NoiseInputs in;
	PackedFloat32Array means;
	PackedByteArray noise_data, normals_data;
	if (!parse_noise_inputs(p_spec, in, r_error) || !dispatch_noise_mips(in, p_max_threads, means, r_error)) {
		return false;
	}
	if (!slice_chain_bytes(in.noise_dds, in.hdr_a.data_offset, in.chain_bytes, noise_data) ||
			!slice_chain_bytes(in.normals_dds, in.hdr_b.data_offset, in.chain_bytes, normals_data)) {
		r_error = "failed to slice noise DDS mip chain";
		return false;
	}
	r_out["noise_ok"] = true;
	r_out["noise_size"] = in.hdr_a.orig_width;
	r_out["noise_mips"] = in.hdr_a.stored_mips;
	r_out["noise_format"] = in.fmt_id;
	r_out["noise_means"] = means;
	r_out["noise_data"] = noise_data;
	r_out["detail_normals_data"] = normals_data;
	return true;
}

} // namespace terrain_lod_detail
} // namespace GardenBaker
