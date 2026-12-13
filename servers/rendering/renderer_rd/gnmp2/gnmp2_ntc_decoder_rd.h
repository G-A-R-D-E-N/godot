/**************************************************************************/
/*  gnmp2_ntc_decoder_rd.h                                                */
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

#include "core/io/image.h"
#include "servers/rendering/renderer_rd/gnmp2/gnmp2_ntc_decode.glsl.gen.h"
#include "servers/rendering/renderer_rd/gnmp2/gnmp2_ntc_loader.h"
#include "servers/rendering/rendering_device.h"

namespace RendererRD::Gnmp2 {

struct Gnmp2DecodedTextureSet {
	Ref<Image> albedo_alpha;
	Ref<Image> normal_xy;
	Ref<Image> rmos;
	Ref<Image> height;
	uint32_t decoded_width = 0;
	uint32_t decoded_height = 0;
	uint32_t mip_level = 0;
	Error compression_error = OK;
};

class Gnmp2NtcDecoderRD {
	Gnmp2NtcDecodeShaderRD ntc_shader;
	RID ntc_version;
	RID ntc_pipeline;
	bool shaders_initialized = false;
	bool initialized = false;

	struct NtcPushConstant {
		uint32_t out_w;
		uint32_t out_h;
		uint32_t fine_w;
		uint32_t fine_h;
		uint32_t coarse_w;
		uint32_t coarse_h;
		uint32_t c_micro;
		uint32_t c_fine;
		uint32_t c_coarse;
		uint32_t hidden;
		uint32_t total_weight_f16;
		uint32_t mip_level;
	};

public:
	Gnmp2NtcDecoderRD() = default;
	~Gnmp2NtcDecoderRD();

	bool initialize();
	void shutdown();
	bool is_initialized() const { return initialized; }

	bool decode_to_buffer(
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
			RID pbr_out_buf);

	static Gnmp2DecodedTextureSet transcode_pbr_to_bcn_images(
			const uint16_t *pbr_fp16_chw,
			uint32_t width,
			uint32_t height,
			uint32_t mip_level,
			bool compress_bcn = true);
};

} // namespace RendererRD::Gnmp2
