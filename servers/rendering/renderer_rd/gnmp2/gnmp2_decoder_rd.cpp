/**************************************************************************/
/*  gnmp2_decoder_rd.cpp                                                  */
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

#include "gnmp2_decoder_rd.h"

#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

namespace RendererRD::Gnmp2 {

Gnmp2DecoderRD::~Gnmp2DecoderRD() {
	shutdown();
}

void Gnmp2DecoderRD::_ensure_scratch_buffers(uint32_t hidden) {
	if (allocated_hidden == hidden && f4_buf_a.is_valid()) {
		return;
	}
	_free_scratch_buffers();
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		return;
	}
	const Gnmp2ScratchBudget b = compute_scratch_vram_budget(hidden);
	const uint32_t f4_single = static_cast<uint32_t>(b.f4_pingpong_bytes / 2u);
	const uint32_t f2_single = static_cast<uint32_t>(b.f2_pingpong_bytes / 2u);
	const uint32_t pbr_bytes = static_cast<uint32_t>(b.pbr_tile_bytes);

	f4_buf_a = rd->storage_buffer_create(f4_single);
	f4_buf_b = rd->storage_buffer_create(f4_single);
	f2_buf_a = rd->storage_buffer_create(f2_single);
	f2_buf_b = rd->storage_buffer_create(f2_single);
	pbr_tile_buf = rd->storage_buffer_create(pbr_bytes);
	allocated_hidden = hidden;
}

void Gnmp2DecoderRD::_free_scratch_buffers() {
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		return;
	}
	if (f4_buf_a.is_valid()) {
		rd->free_rid(f4_buf_a);
		f4_buf_a = RID();
	}
	if (f4_buf_b.is_valid()) {
		rd->free_rid(f4_buf_b);
		f4_buf_b = RID();
	}
	if (f2_buf_a.is_valid()) {
		rd->free_rid(f2_buf_a);
		f2_buf_a = RID();
	}
	if (f2_buf_b.is_valid()) {
		rd->free_rid(f2_buf_b);
		f2_buf_b = RID();
	}
	if (pbr_tile_buf.is_valid()) {
		rd->free_rid(pbr_tile_buf);
		pbr_tile_buf = RID();
	}
	allocated_hidden = 0;
}

bool Gnmp2DecoderRD::initialize(const uint8_t *gmw2_data, size_t gmw2_size, std::string &err) {
	shutdown();
	if (!parse_gmw2_weights(gmw2_data, gmw2_size, weights_meta, err)) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		err = "RenderingDevice singleton is unavailable";
		return false;
	}

	if (!shaders_initialized) {
		Vector<String> modes;
		modes.push_back("\n");
		fuse4_shader.initialize(modes);
		fuse2_shader.initialize(modes);
		out_shader.initialize(modes);
		shaders_initialized = true;
	}

	fuse4_version = fuse4_shader.version_create();
	RID fuse4_rid = fuse4_version.is_valid() ? fuse4_shader.version_get_shader(fuse4_version, 0) : RID();
	if (fuse4_rid.is_valid()) {
		fuse4_pipeline = rd->compute_pipeline_create(fuse4_rid);
	}

	fuse2_version = fuse2_shader.version_create();
	RID fuse2_rid = fuse2_version.is_valid() ? fuse2_shader.version_get_shader(fuse2_version, 0) : RID();
	if (fuse2_rid.is_valid()) {
		fuse2_pipeline = rd->compute_pipeline_create(fuse2_rid);
	}

	out_version = out_shader.version_create();
	RID out_rid = out_version.is_valid() ? out_shader.version_get_shader(out_version, 0) : RID();
	if (out_rid.is_valid()) {
		out_pipeline = rd->compute_pipeline_create(out_rid);
	}

	if (!fuse4_pipeline.is_valid() || !fuse2_pipeline.is_valid() || !out_pipeline.is_valid()) {
		shutdown();
		err = "Failed to initialize GNMP2 compute shader pipelines";
		return false;
	}

	const uint32_t weight_bytes = static_cast<uint32_t>(weights_meta.packed_fp16.size() * sizeof(uint16_t));
	Vector<uint8_t> weight_vec;
	weight_vec.resize(weight_bytes);
	std::memcpy(weight_vec.ptrw(), weights_meta.packed_fp16.data(), weight_bytes);
	weights_buffer = rd->storage_buffer_create(weight_bytes, weight_vec);
	if (!weights_buffer.is_valid()) {
		shutdown();
		err = "Failed to allocate GNMP2 weights storage buffer";
		return false;
	}

	_ensure_scratch_buffers(weights_meta.hidden);
	initialized = true;
	return true;
}

void Gnmp2DecoderRD::shutdown() {
	RD *rd = RD::get_singleton();
	if (rd != nullptr) {
		_free_scratch_buffers();
		if (weights_buffer.is_valid()) {
			rd->free_rid(weights_buffer);
			weights_buffer = RID();
		}
		if (fuse4_pipeline.is_valid()) {
			rd->free_rid(fuse4_pipeline);
			fuse4_pipeline = RID();
		}
		if (fuse2_pipeline.is_valid()) {
			rd->free_rid(fuse2_pipeline);
			fuse2_pipeline = RID();
		}
		if (out_pipeline.is_valid()) {
			rd->free_rid(out_pipeline);
			out_pipeline = RID();
		}
		if (fuse4_version.is_valid()) {
			fuse4_shader.version_free(fuse4_version);
			fuse4_version = RID();
		}
		if (fuse2_version.is_valid()) {
			fuse2_shader.version_free(fuse2_version);
			fuse2_version = RID();
		}
		if (out_version.is_valid()) {
			out_shader.version_free(out_version);
			out_version = RID();
		}
	}
	initialized = false;
}

bool Gnmp2DecoderRD::decode_tile(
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
		bool has_residual) {
	if (!initialized) {
		return false;
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	if (rd == nullptr || usc == nullptr) {
		return false;
	}

	const uint32_t hidden = weights_meta.hidden;
	const uint32_t f4_w = tile.src_w / 4u;
	const uint32_t f4_h = tile.src_h / 4u;
	const uint32_t f2_w = tile.src_w / 2u;
	const uint32_t f2_h = tile.src_h / 2u;

	RD::ComputeListID cl = rd->compute_list_begin();

	{
		RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, weights_buffer);
		RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, z_coarse_buf);
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, z_mid_buf);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, f4_buf_a);
		RID us = usc->get_cache(fuse4_shader.version_get_shader(fuse4_version, 0), 0, u0, u1, u2, u3);
		Fuse4PushConstant pc{ f4_w, f4_h, tile.src_w / 8u, tile.src_h / 8u, coarse_ch + mid_ch, hidden, coarse_ch, 0u,
			weights_meta.layers[0].weight_offset_f16, weights_meta.layers[0].bias_offset_f16,
			tile.src_x == 0u ? 1u : 0u, tile.src_y == 0u ? 1u : 0u };
		rd->compute_list_bind_compute_pipeline(cl, fuse4_pipeline);
		rd->compute_list_bind_uniform_set(cl, us, 0);
		rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
		rd->compute_list_dispatch_threads(cl, f4_w, f4_h, hidden / 4u);
		rd->compute_list_add_barrier(cl);
	}

	{
		RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, weights_buffer);
		RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, z_coarse_buf);
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, f4_buf_a);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, f4_buf_b);
		RID us = usc->get_cache(fuse4_shader.version_get_shader(fuse4_version, 0), 0, u0, u1, u2, u3);
		Fuse4PushConstant pc{ f4_w, f4_h, tile.src_w / 8u, tile.src_h / 8u, hidden, hidden, coarse_ch, 1u,
			weights_meta.layers[1].weight_offset_f16, weights_meta.layers[1].bias_offset_f16, 0u, 0u };
		rd->compute_list_bind_uniform_set(cl, us, 0);
		rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
		rd->compute_list_dispatch_threads(cl, f4_w, f4_h, hidden / 4u);
		rd->compute_list_add_barrier(cl);
	}

	{
		RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, weights_buffer);
		RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, f4_buf_b);
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, z_detail_buf);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, f2_buf_a);
		RID us = usc->get_cache(fuse2_shader.version_get_shader(fuse2_version, 0), 0, u0, u1, u2, u3);
		Fuse2PushConstant pc{ f2_w, f2_h, f4_w, f4_h, hidden + detail_ch, hidden, hidden, 0u,
			weights_meta.layers[2].weight_offset_f16, weights_meta.layers[2].bias_offset_f16 };
		rd->compute_list_bind_compute_pipeline(cl, fuse2_pipeline);
		rd->compute_list_bind_uniform_set(cl, us, 0);
		rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
		rd->compute_list_dispatch_threads(cl, f2_w, f2_h, hidden / 4u);
		rd->compute_list_add_barrier(cl);
	}

	{
		RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, weights_buffer);
		RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, f4_buf_b);
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, f2_buf_a);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, f2_buf_b);
		RID us = usc->get_cache(fuse2_shader.version_get_shader(fuse2_version, 0), 0, u0, u1, u2, u3);
		Fuse2PushConstant pc{ f2_w, f2_h, f4_w, f4_h, hidden, hidden, hidden, 1u,
			weights_meta.layers[3].weight_offset_f16, weights_meta.layers[3].bias_offset_f16 };
		rd->compute_list_bind_uniform_set(cl, us, 0);
		rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
		rd->compute_list_dispatch_threads(cl, f2_w, f2_h, hidden / 4u);
		rd->compute_list_add_barrier(cl);
	}

	{
		RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, weights_buffer);
		RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, f2_buf_b);
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, const_and_step_buf);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, residual_tile_buf);
		RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, pbr_tile_buf);
		RID us = usc->get_cache(out_shader.version_get_shader(out_version, 0), 0, u0, u1, u2, u3, u4);
		OutPushConstant pc{ tile.dst_w, tile.dst_h, tile.crop_x, tile.crop_y, tile.src_w, tile.src_h, f2_w, f2_h,
			hidden, hidden / 2u,
			weights_meta.layers[4].weight_offset_f16, weights_meta.layers[4].bias_offset_f16,
			weights_meta.layers[5].weight_offset_f16, weights_meta.layers[5].bias_offset_f16,
			const_mask, has_residual ? 1u : 0u };
		rd->compute_list_bind_compute_pipeline(cl, out_pipeline);
		rd->compute_list_bind_uniform_set(cl, us, 0);
		rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
		rd->compute_list_dispatch_threads(cl, tile.dst_w, tile.dst_h, 1u);
	}

	rd->compute_list_end();
	return true;
}

} // namespace RendererRD::Gnmp2
