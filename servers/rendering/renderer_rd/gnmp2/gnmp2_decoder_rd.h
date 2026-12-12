/**************************************************************************/
/*  gnmp2_decoder_rd.h                                                    */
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

#include "servers/rendering/renderer_rd/gnmp2/gnmp2_fuse2.glsl.gen.h"
#include "servers/rendering/renderer_rd/gnmp2/gnmp2_fuse4.glsl.gen.h"
#include "servers/rendering/renderer_rd/gnmp2/gnmp2_loader.h"
#include "servers/rendering/renderer_rd/gnmp2/gnmp2_out_residual.glsl.gen.h"
#include "servers/rendering/renderer_rd/gnmp2/gnmp2_tiled_decoder.h"
#include "servers/rendering/rendering_device.h"

namespace RendererRD::Gnmp2 {

class Gnmp2DecoderRD {
	Gnmp2Fuse4ShaderRD fuse4_shader;
	RID fuse4_version;
	RID fuse4_pipeline;

	Gnmp2Fuse2ShaderRD fuse2_shader;
	RID fuse2_version;
	RID fuse2_pipeline;

	Gnmp2OutResidualShaderRD out_shader;
	RID out_version;
	RID out_pipeline;

	Gmw2Weights weights_meta;
	RID weights_buffer;

	RID f4_buf_a;
	RID f4_buf_b;
	RID f2_buf_a;
	RID f2_buf_b;
	RID pbr_tile_buf;
	uint32_t allocated_hidden = 0;

	bool shaders_initialized = false;
	bool initialized = false;

	struct Fuse4PushConstant {
		uint32_t tile_w;
		uint32_t tile_h;
		uint32_t coarse_w;
		uint32_t coarse_h;
		uint32_t in_ch;
		uint32_t out_ch;
		uint32_t coarse_ch;
		uint32_t pass_idx;
		uint32_t weight_offset;
		uint32_t bias_offset;
		uint32_t reserved0;
		uint32_t reserved1;
	};

	struct Fuse2PushConstant {
		uint32_t tile_w;
		uint32_t tile_h;
		uint32_t f4_w;
		uint32_t f4_h;
		uint32_t in_ch;
		uint32_t out_ch;
		uint32_t f4_ch;
		uint32_t pass_idx;
		uint32_t weight_offset;
		uint32_t bias_offset;
	};

	struct OutPushConstant {
		uint32_t out_w;
		uint32_t out_h;
		uint32_t crop_x;
		uint32_t crop_y;
		uint32_t full_tile_w;
		uint32_t full_tile_h;
		uint32_t f2_w;
		uint32_t f2_h;
		uint32_t hidden_ch;
		uint32_t mid_out_ch;
		uint32_t conv1_w_off;
		uint32_t conv1_b_off;
		uint32_t proj_w_off;
		uint32_t proj_b_off;
		uint32_t const_mask;
		uint32_t has_residual;
	};

	bool _ensure_scratch_buffers(uint32_t hidden);
	void _free_scratch_buffers();
	bool _validate_decode_tile(const Gnmp2TileRect &tile, uint32_t coarse_ch, uint32_t mid_ch, uint32_t detail_ch) const;

public:
	Gnmp2DecoderRD() = default;
	~Gnmp2DecoderRD();

	bool initialize(const uint8_t *gmw2_data, size_t gmw2_size, std::string &err);
	void shutdown();
	bool is_initialized() const { return initialized; }
	uint32_t get_hidden_channels() const { return weights_meta.hidden; }

	bool decode_tile(
			const Gnmp2TileRect &tile,
			uint32_t coarse_ch,
			uint32_t mid_ch,
			uint32_t detail_ch,
			RID z_coarse_buf,
			RID z_mid_buf,
			RID z_detail_buf,
			RID const_and_step_buf,
			RID residual_tile_buf,
			uint32_t const_mask,
			bool has_residual);

	RID get_pbr_tile_buffer() const { return pbr_tile_buf; }
};

} // namespace RendererRD::Gnmp2
