/**************************************************************************/
/*  gnmp2_ntc_decoder_rd.cpp                                              */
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

#include "gnmp2_ntc_decoder_rd.h"

#include "GardenCore/rendering/gnmp2/gnmp2_tiled_decoder.h"

#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

#include <cmath>
#include <algorithm>
#include <array>

namespace RendererRD::Gnmp2 {

Gnmp2NtcDecoderRD::~Gnmp2NtcDecoderRD() {
	shutdown();
}

bool Gnmp2NtcDecoderRD::initialize() {
	if (initialized) {
		return true;
	}
	RD *rd = RD::get_singleton();
	if (rd == nullptr || !rd->has_feature(RD::SUPPORTS_HALF_FLOAT)) {
		return false;
	}
	if (!shaders_initialized) {
		Vector<String> modes;
		modes.push_back("\n");
		ntc_shader.initialize(modes);
		shaders_initialized = true;
	}
	ntc_version = ntc_shader.version_create();
	RID ntc_rid = ntc_version.is_valid() ? ntc_shader.version_get_shader(ntc_version, 0) : RID();
	if (ntc_rid.is_valid()) {
		ntc_pipeline = rd->compute_pipeline_create(ntc_rid);
	}
	if (!ntc_pipeline.is_valid()) {
		shutdown();
		return false;
	}
	initialized = true;
	return true;
}

void Gnmp2NtcDecoderRD::shutdown() {
	RD *rd = RD::get_singleton();
	if (rd != nullptr) {
		if (ntc_pipeline.is_valid()) {
			rd->free_rid(ntc_pipeline);
			ntc_pipeline = RID();
		}
		if (ntc_version.is_valid()) {
			ntc_shader.version_free(ntc_version);
			ntc_version = RID();
		}
	}
	initialized = false;
}

bool Gnmp2NtcDecoderRD::decode_to_buffer(
		uint32_t base_width,
		uint32_t base_height,
		uint32_t mip_level,
		uint32_t c_micro,
		uint32_t c_fine,
		uint32_t c_coarse,
		uint32_t hidden,
		uint32_t total_weight_f16,
		RID mlp_weights_buf,
		RID micro_buf,
		RID fine_buf,
		RID coarse_buf,
		RID pbr_out_buf) {
	if (!initialized || base_width < 4u || base_height < 4u) {
		return false;
	}
	const uint32_t in_ch = c_micro + c_fine + c_coarse;
	const uint32_t required_weights = 48u * in_ch + 48u + 48u * 48u + 48u + 10u * 48u + 10u;
	if (hidden != 48u || in_ch == 0u || in_ch > 16u || total_weight_f16 < required_weights || total_weight_f16 > 4096u) {
		return false;
	}
	if (!mlp_weights_buf.is_valid() || !micro_buf.is_valid() || !fine_buf.is_valid() || !coarse_buf.is_valid() || !pbr_out_buf.is_valid()) {
		return false;
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	if (rd == nullptr || usc == nullptr) {
		return false;
	}

	const uint32_t clamped_mip = std::min(mip_level, 2u);
	const uint32_t out_w = std::max(1u, base_width >> clamped_mip);
	const uint32_t out_h = std::max(1u, base_height >> clamped_mip);

	const RID shader_rid = ntc_shader.version_get_shader(ntc_version, 0);
	if (!shader_rid.is_valid()) {
		return false;
	}
	RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, mlp_weights_buf);
	RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, micro_buf);
	RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, fine_buf);
	RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, coarse_buf);
	RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, pbr_out_buf);
	RID us = usc->get_cache(shader_rid, 0, u0, u1, u2, u3, u4);
	if (!us.is_valid()) {
		return false;
	}

	NtcPushConstant pc{
		out_w, out_h, base_width / 2u, base_height / 2u, base_width / 4u, base_height / 4u,
		c_micro, c_fine, c_coarse, hidden, total_weight_f16, clamped_mip
	};

	RD::ComputeListID cl = rd->compute_list_begin();
	if (cl == RD::INVALID_ID) {
		return false;
	}
	rd->compute_list_bind_compute_pipeline(cl, ntc_pipeline);
	rd->compute_list_bind_uniform_set(cl, us, 0);
	rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
	rd->compute_list_dispatch_threads(cl, out_w, out_h, 1u);
	rd->compute_list_end();
	return true;
}

static inline uint8_t to_u8(float v) {
	if (std::isnan(v)) {
		return 0;
	}
	const float c = std::clamp(v, 0.0f, 1.0f);
	return static_cast<uint8_t>(c * 255.0f + 0.5f);
}

static const std::array<uint8_t, 65536> &get_fp16_to_u8_lut() {
	static const std::array<uint8_t, 65536> lut = []() {
		std::array<uint8_t, 65536> t{};
		for (uint32_t i = 0u; i < 65536u; ++i) {
			t[i] = to_u8(fp16_to_f32(static_cast<uint16_t>(i)));
		}
		return t;
	}();
	return lut;
}

Gnmp2DecodedTextureSet Gnmp2NtcDecoderRD::transcode_pbr_to_bcn_images(
		const uint16_t *pbr_fp16_chw,
		uint32_t width,
		uint32_t height,
		uint32_t mip_level,
		bool compress_bcn) {
	Gnmp2DecodedTextureSet out{};
	out.decoded_width = width;
	out.decoded_height = height;
	out.mip_level = mip_level;
	if (pbr_fp16_chw == nullptr || width == 0u || height == 0u) {
		out.compression_error = ERR_INVALID_PARAMETER;
		return out;
	}

	const size_t pixels = static_cast<size_t>(width) * height;
	PackedByteArray alb_bytes;
	PackedByteArray nrm_bytes;
	PackedByteArray rmos_bytes;
	PackedByteArray h_bytes;
	alb_bytes.resize(static_cast<int64_t>(pixels * 4u));
	nrm_bytes.resize(static_cast<int64_t>(pixels * 2u));
	rmos_bytes.resize(static_cast<int64_t>(pixels * 4u));
	h_bytes.resize(static_cast<int64_t>(pixels));

	uint8_t *ap = alb_bytes.ptrw();
	uint8_t *np = nrm_bytes.ptrw();
	uint8_t *rp = rmos_bytes.ptrw();
	uint8_t *hp = h_bytes.ptrw();

	const uint8_t *lut = get_fp16_to_u8_lut().data();
	const uint16_t *ch0 = pbr_fp16_chw;
	const uint16_t *ch1 = ch0 + pixels;
	const uint16_t *ch2 = ch1 + pixels;
	const uint16_t *ch3 = ch2 + pixels;
	const uint16_t *ch4 = ch3 + pixels;
	const uint16_t *ch5 = ch4 + pixels;
	const uint16_t *ch6 = ch5 + pixels;
	const uint16_t *ch7 = ch6 + pixels;
	const uint16_t *ch8 = ch7 + pixels;
	const uint16_t *ch9 = ch8 + pixels;

	for (size_t p = 0u; p < pixels; ++p) {
		ap[p * 4u + 0u] = lut[ch0[p]];
		ap[p * 4u + 1u] = lut[ch1[p]];
		ap[p * 4u + 2u] = lut[ch2[p]];
		ap[p * 4u + 3u] = lut[ch9[p]];

		np[p * 2u + 0u] = lut[ch3[p]];
		np[p * 2u + 1u] = lut[ch4[p]];

		rp[p * 4u + 0u] = lut[ch5[p]];
		rp[p * 4u + 1u] = lut[ch6[p]];
		rp[p * 4u + 2u] = lut[ch7[p]];
		rp[p * 4u + 3u] = 255u;

		hp[p] = lut[ch8[p]];
	}

	out.albedo_alpha = Image::create_from_data(static_cast<int>(width), static_cast<int>(height), false, Image::FORMAT_RGBA8, alb_bytes);
	out.normal_xy = Image::create_from_data(static_cast<int>(width), static_cast<int>(height), false, Image::FORMAT_RG8, nrm_bytes);
	out.rmos = Image::create_from_data(static_cast<int>(width), static_cast<int>(height), false, Image::FORMAT_RGBA8, rmos_bytes);
	out.height = Image::create_from_data(static_cast<int>(width), static_cast<int>(height), false, Image::FORMAT_R8, h_bytes);

	out.albedo_alpha->generate_mipmaps();
	out.normal_xy->generate_mipmaps();
	out.rmos->generate_mipmaps();
	out.height->generate_mipmaps();

	if (compress_bcn) {
		if ((width & 3u) != 0u || (height & 3u) != 0u) {
			out.compression_error = ERR_INVALID_PARAMETER;
			return out;
		}
		Error err = out.albedo_alpha->compress(Image::COMPRESS_BPTC, Image::COMPRESS_SOURCE_SRGB);
		if (err == OK) {
			err = out.normal_xy->compress(Image::COMPRESS_S3TC, Image::COMPRESS_SOURCE_NORMAL);
		}
		if (err == OK) {
			err = out.rmos->compress(Image::COMPRESS_BPTC, Image::COMPRESS_SOURCE_GENERIC);
		}
		if (err == OK) {
			err = out.height->compress(Image::COMPRESS_S3TC, Image::COMPRESS_SOURCE_GENERIC);
		}
		out.compression_error = err;
	}
	return out;
}

} // namespace RendererRD::Gnmp2
