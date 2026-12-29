/**************************************************************************/
/*  pipeline_cache_rd.cpp                                                 */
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

#include "pipeline_cache_rd.h"

#include "core/os/memory.h"
#include "servers/rendering/pipeline_build_tracker.h"

RID PipelineCacheRD::_create_pipeline(RD::VertexFormatID p_vertex_format_id, RD::FramebufferFormatID p_framebuffer_format_id, bool p_wireframe, uint32_t p_render_pass, uint32_t p_bool_specializations) const {
	RD::PipelineMultisampleState multisample_state_version = multisample_state;
	multisample_state_version.sample_count = RD::get_singleton()->framebuffer_format_get_texture_samples(p_framebuffer_format_id, p_render_pass);

	bool wireframe = p_wireframe;

	RD::PipelineRasterizationState raster_state_version = rasterization_state;
	raster_state_version.wireframe = wireframe;

	Vector<RD::PipelineSpecializationConstant> specialization_constants = base_specialization_constants;

	if (p_bool_specializations != 0) {
		uint32_t tmp = p_bool_specializations;
		uint32_t bit_count = 0;
		while (tmp) {
			tmp >>= 1u;
			bit_count++;
		}
		specialization_constants.reserve(specialization_constants.size() + bit_count);

		uint32_t bool_index = 0;
		uint32_t bool_specializations = p_bool_specializations;
		while (bool_specializations) {
			RD::PipelineSpecializationConstant sc;
			sc.bool_value = bool(bool_specializations & (1u << bool_index));
			sc.constant_id = bool_index;
			sc.type = RD::PIPELINE_SPECIALIZATION_CONSTANT_TYPE_BOOL;
			specialization_constants.push_back(sc);
			bool_specializations &= ~(1u << bool_index);
			bool_index++;
		}
	}

	return RD::get_singleton()->render_pipeline_create(shader, p_framebuffer_format_id, p_vertex_format_id, render_primitive, raster_state_version, multisample_state_version, depth_stencil_state, blend_state, dynamic_state_flags, p_render_pass, specialization_constants);
}

void PipelineCacheRD::_add_version(RD::VertexFormatID p_vertex_format_id, RD::FramebufferFormatID p_framebuffer_format_id, bool p_wireframe, uint32_t p_render_pass, uint32_t p_bool_specializations, RID p_pipeline) {
	versions.push_back({ p_vertex_format_id, p_framebuffer_format_id, p_render_pass, p_wireframe, p_bool_specializations, p_pipeline });
}

RID PipelineCacheRD::_generate_version(RD::VertexFormatID p_vertex_format_id, RD::FramebufferFormatID p_framebuffer_format_id, bool p_wireframe, uint32_t p_render_pass, uint32_t p_bool_specializations) {
	if (p_vertex_format_id == RD::INVALID_ID && p_wireframe == rasterization_state.wireframe && p_bool_specializations == 0) {
		for (uint32_t i = 0; i < orders.size(); i++) {
			if (orders[i]->framebuffer_id == p_framebuffer_format_id && orders[i]->render_pass == p_render_pass) {
				return _finish_order(i);
			}
		}
	}

	RID pipeline = _create_pipeline(p_vertex_format_id, p_framebuffer_format_id, p_wireframe, p_render_pass, p_bool_specializations);
	ERR_FAIL_COND_V(pipeline.is_null(), RID());
	_add_version(p_vertex_format_id, p_framebuffer_format_id, p_wireframe, p_render_pass, p_bool_specializations, pipeline);
	return pipeline;
}

void PipelineCacheRD::_make_order(Order *p_order) {
	PipelineBuildTracker::QueuedScope queued_scope;
	p_order->pipeline = _create_pipeline(RD::INVALID_ID, p_order->framebuffer_id, rasterization_state.wireframe, p_order->render_pass, 0);
}

RID PipelineCacheRD::_finish_order(uint32_t p_index) {
	Order *order = orders[p_index];
	orders.remove_at_unordered(p_index);
	WorkerThreadPool::get_singleton()->move_task_to_front(order->task);
	WorkerThreadPool::get_singleton()->wait_for_task_completion(order->task);
	const RID pipeline = order->pipeline;
	if (pipeline.is_valid()) {
		_add_version(RD::INVALID_ID, order->framebuffer_id, rasterization_state.wireframe, order->render_pass, 0, pipeline);
	}
	memdelete(order);
	return pipeline;
}

bool PipelineCacheRD::order_render_pipeline(RD::FramebufferFormatID p_framebuffer_format_id, uint32_t p_render_pass) {
	ERR_FAIL_COND_V(shader.is_null(), true);

	for (const Version &v : versions) {
		if (v.vertex_id == RD::INVALID_ID && v.framebuffer_id == p_framebuffer_format_id && v.wireframe == rasterization_state.wireframe && v.render_pass == p_render_pass && v.bool_specializations == 0) {
			return true;
		}
	}
	for (uint32_t i = 0; i < orders.size(); i++) {
		if (orders[i]->framebuffer_id == p_framebuffer_format_id && orders[i]->render_pass == p_render_pass) {
			if (!WorkerThreadPool::get_singleton()->is_task_completed(orders[i]->task)) {
				return false;
			}
			spin_lock.lock();
			_finish_order(i);
			spin_lock.unlock();
			return true;
		}
	}

	Order *order = memnew(Order);
	order->framebuffer_id = p_framebuffer_format_id;
	order->render_pass = p_render_pass;
	PipelineBuildTracker::build_queued();
	order->task = WorkerThreadPool::get_singleton()->add_shader_task(this, &PipelineCacheRD::_make_order, order, true, 0, "PipelineCompilation");
	orders.push_back(order);
	return false;
}

bool PipelineCacheRD::has_unfinished_orders() const {
	spin_lock.lock();
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	bool unfinished = false;
	if (pool != nullptr) {
		for (uint32_t i = 0; i < orders.size(); i++) {
			if (orders[i]->task != WorkerThreadPool::INVALID_TASK_ID && !pool->is_task_completed(orders[i]->task)) {
				unfinished = true;
				break;
			}
		}
	}
	spin_lock.unlock();
	return unfinished;
}

void PipelineCacheRD::_clear() {
	while (!orders.is_empty()) {
		_finish_order(orders.size() - 1);
	}
	// TODO: Clear should probably recompile all the variants already compiled instead to avoid stalls? Needs discussion.
	if (!versions.is_empty()) {
		RD *rd = RD::get_singleton();
		for (const Version &v : versions) {
			//shader may be gone, so this may not be valid
			if (rd->render_pipeline_is_valid(v.pipeline)) {
				rd->free_rid(v.pipeline);
			}
		}
		versions.clear();
	}
}

void PipelineCacheRD::setup(RID p_shader, RD::RenderPrimitive p_primitive, const RD::PipelineRasterizationState &p_rasterization_state, RD::PipelineMultisampleState p_multisample, const RD::PipelineDepthStencilState &p_depth_stencil_state, const RD::PipelineColorBlendState &p_blend_state, int p_dynamic_state_flags, const Vector<RD::PipelineSpecializationConstant> &p_base_specialization_constants) {
	ERR_FAIL_COND(p_shader.is_null());
	_clear();
	shader = p_shader;
	render_primitive = p_primitive;
	rasterization_state = p_rasterization_state;
	multisample_state = p_multisample;
	depth_stencil_state = p_depth_stencil_state;
	blend_state = p_blend_state;
	dynamic_state_flags = p_dynamic_state_flags;
	base_specialization_constants = p_base_specialization_constants;
}
void PipelineCacheRD::update_specialization_constants(const Vector<RD::PipelineSpecializationConstant> &p_base_specialization_constants) {
	base_specialization_constants = p_base_specialization_constants;
	_clear();
}

void PipelineCacheRD::update_shader(RID p_shader) {
	ERR_FAIL_COND(p_shader.is_null());
	_clear();
	shader = p_shader;
}

void PipelineCacheRD::clear() {
	_clear();
	shader = RID(); //clear shader
}

PipelineCacheRD::PipelineCacheRD() {
}

PipelineCacheRD::~PipelineCacheRD() {
	_clear();
}
