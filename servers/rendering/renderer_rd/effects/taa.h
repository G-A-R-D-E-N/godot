/**************************************************************************/
/*  taa.h                                                                 */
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

#include "core/templates/hash_map.h"
#include "servers/rendering/renderer_rd/shaders/effects/taa_resolve.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"

#define RB_SCOPE_REJECTED_HISTORY SNAME("rb_rejected_history")
#define RB_REJECTED SNAME("rejected")
#define RB_SCOPE_TAA_SECOND SNAME("taa_second")
#define RB_TAA_HISTORY SNAME("history")

namespace RendererRD {

class TAA {
public:
	TAA();
	~TAA();

	void process(Ref<RenderSceneBuffersRD> p_render_buffers, RD::DataFormat p_format, float p_z_near, float p_z_far, bool p_garden, bool p_reset, bool p_rejected_history, const RID *p_reactivity = nullptr, RID p_average_luminance = RID(), float p_exposure_scale = 0.0f);
	void begin_frame(const Ref<RenderSceneBuffersRD> &p_render_buffers);
	static RID rejected_history_texture(Ref<RenderSceneBuffersRD> p_render_buffers, uint32_t p_view);

private:
	struct TAAResolvePushConstant {
		float resolution_width;
		float resolution_height;
		float disocclusion_threshold;
		float variance_dynamic;
		float exposure_scale;
		uint32_t nearest_motion;
		float spread_memory;
		float step_ratio;
		float new_share;
		uint32_t rounding_step;
		float share_per_pixel;
		float spread_loss_per_pixel;
		float time_ratio;
		uint32_t sharp_history;
		float pad[2];
	};

	TaaResolveShaderRD taa_shader;
	RID shader_version;
	RID pipeline;
	RID garden_pipeline;
	RID rejected_pipeline;
	RID garden_rejected_pipeline;
	RID store_pipeline;
	int rejected_variant = 1;
	int store_variant = 2;
	struct History {
		bool flip = false;
		bool swaps_motion = false;
		double time = 0.0;
		float time_step = 0.0f;
		uint32_t rounding_step = 0;
		uint32_t remembered = 0;
	};
	HashMap<ObjectID, History> histories;

	void _store(RID p_resolved, RID p_picture, RID p_history, Size2i p_size);
	static bool _can_swap_motion(const Ref<RenderSceneBuffersRD> &p_render_buffers);
	static bool _can_write_to_blur_texture(const Ref<RenderSceneBuffersRD> &p_render_buffers, RD::DataFormat p_format);
	void resolve(RID p_frame, RID p_temp, RID p_depth, RID p_velocity, RID p_prev_velocity, RID p_history, RID p_reactive, Size2 p_resolution, float p_z_near, float p_z_far, bool p_garden, RID p_rejected, RID p_reactivity, RID p_average_luminance, float p_exposure_scale, float p_step_ratio, float p_time_ratio, float p_new_share, uint32_t p_rounding_step);
};

} // namespace RendererRD
