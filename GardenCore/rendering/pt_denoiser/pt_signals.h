/**************************************************************************/
/*  pt_signals.h                                                          */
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
#include "servers/rendering/renderer_rd/pipeline_warm_up_rd.h"
#include "servers/rendering/rendering_device.h"

class PtDemodPackShaderRD;
class PtSpecularMvShaderRD;

namespace RendererRD {

class PtSignals {
public:
	struct DemodPackInputs {
		RID depth_texture;
		RID normal_roughness_texture;
		RID reactive_texture;
		RID gbuf_albedo_metallic_texture;
		RID gbuf_specular_f0_texture;
	};

	struct SpecularMvInputs {
		RID depth_texture;
		RID normal_roughness_texture;
		RID hit_distance_texture;
		Projection inv_projection;
		Transform3D inv_view;
		Projection prev_view_projection;
	};

	PtSignals() = default;
	~PtSignals();

	// Compiles the pipelines on a worker thread. Returns false until they are ready.
	bool warm_up_pipelines();
	bool sync_buffers(const Size2i &p_size);
	void dispatch_frame(const DemodPackInputs &p_demod, const SpecularMvInputs &p_mv);
	void compute_specular_mv(const SpecularMvInputs &p_inputs);
	void release_textures();
	void release();

	bool is_enabled() const { return enabled && diffuse_albedo.is_valid() && specular_f0_rough.is_valid() && specular_mv.is_valid(); }
	Size2i get_size() const { return allocated_size; }
	RID get_diffuse_albedo() const { return diffuse_albedo; }
	RID get_specular_f0_rough() const { return specular_f0_rough; }
	RID get_specular_mv() const { return specular_mv; }
	RID get_gbuf_albedo_metallic() const { return gbuf_albedo_metallic; }
	RID get_gbuf_specular_f0() const { return gbuf_specular_f0; }

private:
	struct DemodPackParamsUbo {
		float inv_size[2];
		uint32_t width;
		uint32_t height;
		uint32_t has_reactive;
		uint32_t has_material_gbuffer;
		uint32_t pad1;
		uint32_t pad2;
	};

	struct SpecularMvParamsUbo {
		float inv_proj[16];
		float inv_view[16];
		float prev_view_proj[16];
		float inv_size[2];
		uint32_t width;
		uint32_t height;
		uint32_t has_hit_distance;
		uint32_t pad0;
		uint32_t pad1;
		uint32_t pad2;
	};

	static_assert(sizeof(DemodPackParamsUbo) == 32);
	static_assert(sizeof(SpecularMvParamsUbo) == 224);

	bool enabled = false;
	Size2i allocated_size;
	RID diffuse_albedo;
	RID specular_f0_rough;
	RID specular_mv;
	RID gbuf_albedo_metallic;
	RID gbuf_specular_f0;
	RID dummy_hit_distance;
	RID dummy_reactive;
	RID nearest_sampler;
	RID demod_params_ubo;
	DemodPackParamsUbo last_demod_ubo = {};
	bool demod_ubo_valid = false;
	RID params_ubo;
	PtDemodPackShaderRD *demod_shader = nullptr;
	RID demod_version;
	RID demod_pipeline;
	PtSpecularMvShaderRD *mv_shader = nullptr;
	RID mv_version;
	RID mv_pipeline;
	PipelineWarmUpRD warm_up;

	void _warm_up() { _ensure_pipelines(); }
	bool _ensure_pipelines();
	bool _ensure_shared_resources(RD *p_rd);
	bool _allocate_textures(const Size2i &p_size);
	RID _build_demod_uniform_set(RD *p_rd, const DemodPackInputs &p_inputs);
	RID _build_mv_uniform_set(RD *p_rd, const SpecularMvInputs &p_inputs);
	static void _store_projection(const Projection &p_proj, float *r_out);
	static void _store_transform(const Transform3D &p_xform, float *r_out);
};

} // namespace RendererRD
