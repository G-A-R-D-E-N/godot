/**************************************************************************/
/*  pt_restir.h                                                           */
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

#include "core/math/projection.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2i.h"
#include "servers/rendering/rendering_device.h"

class PtRestirTemporalShaderRD;
class PtRestirSpatialShaderRD;

namespace RendererRD {

class RayScene;

class PtRestir {
public:
	static constexpr uint32_t RESERVOIR_STRIDE_BYTES = 64;

	struct RunInputs {
		RID depth_texture;
		RID normal_roughness_texture;
		RID prev_depth_texture;
		RID prev_normal_roughness_texture;
		RID in_diffuse_rad_dist;
		RID in_specular_rad_dist;
		RID out_diffuse_rad_dist;
		RID out_specular_rad_dist;
		Projection inv_projection;
		Transform3D inv_view;
		Projection prev_view_projection;
		uint32_t frame_index = 0;
		bool has_initial_reservoirs = false;
		bool has_prev_gbuffer = false;
		bool unified_direct = false;
		float spatial_radius = 24.0f;
		float max_temporal_m = 20.0f;
		float max_spatial_m = 40.0f;
		RayScene *ray_scene = nullptr;
	};

	PtRestir() = default;
	~PtRestir();

	bool sync_buffers(const Size2i &p_size);
	// May run on a worker thread once drop_stale_pipelines() was called on the render thread.
	void warm_up_pipelines(bool p_hardware, uint32_t p_alpha_gen);
	void drop_stale_pipelines(uint32_t p_alpha_gen);
	void reset_history();
	bool run(const RunInputs &p_inputs);
	void release_buffers();
	void release();

	bool is_ready() const { return allocated_size.width > 0 && allocated_size.height > 0 && initial_reservoirs.is_valid(); }
	Size2i get_size() const { return allocated_size; }
	RID get_initial_reservoir_buffer() const { return initial_reservoirs; }

private:
	struct ParamsUbo {
		float inv_proj[16];
		float inv_view[16];
		float prev_view_proj[16];
		float inv_size[2];
		uint32_t width;
		uint32_t height;
		uint32_t frame_index;
		uint32_t has_initial_reservoirs;
		uint32_t has_history;
		float spatial_radius;
		float max_temporal_m;
		float max_spatial_m;
		float depth_threshold;
		float normal_threshold;
	};

	static_assert(sizeof(ParamsUbo) == 240);

	Size2i allocated_size;
	bool history_valid = false;
	uint32_t history_slot = 0;
	uint32_t last_frame_index = 0;

	RID initial_reservoirs;
	RID temporal_reservoirs;
	RID history_reservoirs[2];
	RID nearest_sampler;
	RID params_ubo;

	PtRestirTemporalShaderRD *temporal_shader = nullptr;
	RID temporal_version;
	RID temporal_pipeline;

	PtRestirSpatialShaderRD *spatial_shader = nullptr;
	RID spatial_version;
	RID spatial_pipeline;

	PtRestirSpatialShaderRD *spatial_shader_hw = nullptr;
	RID spatial_version_hw;
	RID spatial_pipeline_hw;
	bool spatial_hw_attempted = false;
	uint32_t spatial_hw_alpha_gen = 0;
	LocalVector<RD::Uniform> uniforms_scratch;
	LocalVector<RD::Uniform> scene_uniforms_scratch;

	bool _ensure_pipelines();
	bool _ensure_spatial_hw_pipeline(uint32_t p_alpha_gen);
	bool _ensure_shared_resources(RD *p_rd);
	bool _allocate_buffers(const Size2i &p_size);
	bool _update_params(RD *p_rd, const RunInputs &p_inputs, bool p_use_history);
	RID _build_temporal_uniform_set(RD *p_rd, const RunInputs &p_inputs, RID p_prev_reservoirs);
	RID _build_spatial_uniform_set(RD *p_rd, const RunInputs &p_inputs, RID p_out_reservoirs, RID p_shader_rid);
	static void _store_projection(const Projection &p_proj, float *r_out);
	static void _store_transform(const Transform3D &p_xform, float *r_out);
};

} // namespace RendererRD
