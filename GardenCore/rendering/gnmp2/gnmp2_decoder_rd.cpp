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

bool Gnmp2DecoderRD::_ensure_scratch_buffers(uint32_t hidden) {
	if (allocated_hidden == hidden && f4_buf_a.is_valid() && f4_buf_b.is_valid() && f2_buf_a.is_valid() && f2_buf_b.is_valid() && pbr_tile_buf.is_valid()) {
		return true;
	}
	_free_scratch_buffers();
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		return false;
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
	if (!f4_buf_a.is_valid() || !f4_buf_b.is_valid() || !f2_buf_a.is_valid() || !f2_buf_b.is_valid() || !pbr_tile_buf.is_valid()) {
		_free_scratch_buffers();
		return false;
	}
	allocated_hidden = hidden;
	return true;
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
	if (!rd->has_feature(RD::SUPPORTS_HALF_FLOAT)) {
		err = "RenderingDevice does not support shader float16";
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

	if (!_ensure_scratch_buffers(weights_meta.hidden)) {
		shutdown();
		err = "Failed to allocate GNMP2 scratch storage buffers";
		return false;
	}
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

bool Gnmp2DecoderRD::_validate_decode_tile(const Gnmp2TileRect &tile, uint32_t coarse_ch, uint32_t mid_ch, uint32_t detail_ch) const {
	const bool src_ok = tile.src_w >= 8u && tile.src_h >= 8u &&
			tile.src_w <= GNMP2_TILE_MAX_PADDED && tile.src_h <= GNMP2_TILE_MAX_PADDED &&
			(tile.src_w & 7u) == 0u && (tile.src_h & 7u) == 0u;
	const bool dst_ok = tile.dst_w > 0u && tile.dst_h > 0u &&
			tile.dst_w <= GNMP2_TILE_INTERIOR && tile.dst_h <= GNMP2_TILE_INTERIOR &&
			tile.crop_x + tile.dst_w <= tile.src_w && tile.crop_y + tile.dst_h <= tile.src_h;
	const uint32_t hidden = weights_meta.hidden;
	const bool shape_ok = hidden > 0u && hidden <= 64u && (hidden & 3u) == 0u &&
			weights_meta.layers[0].in_ch == coarse_ch + mid_ch &&
			weights_meta.layers[2].in_ch == hidden + detail_ch;
	return src_ok && dst_ok && shape_ok;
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
	if (!initialized || !_validate_decode_tile(tile, coarse_ch, mid_ch, detail_ch)) {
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

	const RID fuse4_rid = fuse4_shader.version_get_shader(fuse4_version, 0);
	const RID fuse2_rid = fuse2_shader.version_get_shader(fuse2_version, 0);
	const RID out_rid = out_shader.version_get_shader(out_version, 0);
	const RID us0 = usc->get_cache(fuse4_rid, 0,
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, weights_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, z_coarse_buf),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, z_mid_buf),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, f4_buf_a));
	const RID us1 = usc->get_cache(fuse4_rid, 0,
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, weights_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, z_coarse_buf),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, f4_buf_a),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, f4_buf_b));
	const RID us2 = usc->get_cache(fuse2_rid, 0,
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, weights_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, f4_buf_b),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, z_detail_buf),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, f2_buf_a));
	const RID us3 = usc->get_cache(fuse2_rid, 0,
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, weights_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, f4_buf_b),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, f2_buf_a),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, f2_buf_b));
	const RID us4 = usc->get_cache(out_rid, 0,
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, weights_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, f2_buf_b),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, const_and_step_buf),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, residual_tile_buf),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, pbr_tile_buf));
	if (!us0.is_valid() || !us1.is_valid() || !us2.is_valid() || !us3.is_valid() || !us4.is_valid()) {
		return false;
	}

	RD::ComputeListID cl = rd->compute_list_begin();
	if (cl == RD::INVALID_ID) {
		return false;
	}

	Fuse4PushConstant pc0{ f4_w, f4_h, tile.src_w / 8u, tile.src_h / 8u, coarse_ch + mid_ch, hidden, coarse_ch, 0u,
		weights_meta.layers[0].weight_offset_f16, weights_meta.layers[0].bias_offset_f16, 0u, 0u };
	rd->compute_list_bind_compute_pipeline(cl, fuse4_pipeline);
	rd->compute_list_bind_uniform_set(cl, us0, 0);
	rd->compute_list_set_push_constant(cl, &pc0, sizeof(pc0));
	rd->compute_list_dispatch_threads(cl, f4_w, f4_h, hidden / 4u);
	rd->compute_list_add_barrier(cl);

	Fuse4PushConstant pc1{ f4_w, f4_h, tile.src_w / 8u, tile.src_h / 8u, hidden, hidden, coarse_ch, 1u,
		weights_meta.layers[1].weight_offset_f16, weights_meta.layers[1].bias_offset_f16, 0u, 0u };
	rd->compute_list_bind_uniform_set(cl, us1, 0);
	rd->compute_list_set_push_constant(cl, &pc1, sizeof(pc1));
	rd->compute_list_dispatch_threads(cl, f4_w, f4_h, hidden / 4u);
	rd->compute_list_end();
	cl = rd->compute_list_begin();

	Fuse2PushConstant pc2{ f2_w, f2_h, f4_w, f4_h, hidden + detail_ch, hidden, hidden, 0u,
		weights_meta.layers[2].weight_offset_f16, weights_meta.layers[2].bias_offset_f16 };
	rd->compute_list_bind_compute_pipeline(cl, fuse2_pipeline);
	rd->compute_list_bind_uniform_set(cl, us2, 0);
	rd->compute_list_set_push_constant(cl, &pc2, sizeof(pc2));
	rd->compute_list_dispatch_threads(cl, f2_w, f2_h, hidden / 4u);
	rd->compute_list_add_barrier(cl);

	Fuse2PushConstant pc3{ f2_w, f2_h, f4_w, f4_h, hidden, hidden, hidden, 1u,
		weights_meta.layers[3].weight_offset_f16, weights_meta.layers[3].bias_offset_f16 };
	rd->compute_list_bind_uniform_set(cl, us3, 0);
	rd->compute_list_set_push_constant(cl, &pc3, sizeof(pc3));
	rd->compute_list_dispatch_threads(cl, f2_w, f2_h, hidden / 4u);
	rd->compute_list_end();
	cl = rd->compute_list_begin();

	OutPushConstant pc4{ tile.dst_w, tile.dst_h, tile.crop_x, tile.crop_y, tile.src_w, tile.src_h, f2_w, f2_h,
		hidden, hidden / 2u,
		weights_meta.layers[4].weight_offset_f16, weights_meta.layers[4].bias_offset_f16,
		weights_meta.layers[5].weight_offset_f16, weights_meta.layers[5].bias_offset_f16,
		const_mask, has_residual ? 1u : 0u };
	rd->compute_list_bind_compute_pipeline(cl, out_pipeline);
	rd->compute_list_bind_uniform_set(cl, us4, 0);
	rd->compute_list_set_push_constant(cl, &pc4, sizeof(pc4));
	rd->compute_list_dispatch_threads(cl, tile.dst_w, tile.dst_h, 1u);

	rd->compute_list_end();
	return true;
}

} // namespace RendererRD::Gnmp2
