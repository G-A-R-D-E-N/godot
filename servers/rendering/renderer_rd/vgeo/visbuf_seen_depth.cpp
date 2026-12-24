/**************************************************************************/
/*  visbuf_seen_depth.cpp                                                 */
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

#include "visbuf_seen_depth.h"

#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"

using namespace RendererRD;

VisbufSeenDepth *VisbufSeenDepth::singleton = nullptr;

VisbufSeenDepth::VisbufSeenDepth() {
	Vector<String> modes;
	modes.push_back("\n");
	shader.initialize(modes);
	version = shader.version_create();
	pipeline = RD::get_singleton()->compute_pipeline_create(shader.version_get_shader(version, 0));
}

VisbufSeenDepth::~VisbufSeenDepth() {
	shader.version_free(version);
	if (buffer.is_valid()) {
		RD::get_singleton()->free_rid(buffer);
	}
}

void VisbufSeenDepth::shutdown_singleton() {
	if (singleton) {
		memdelete(singleton);
		singleton = nullptr;
	}
}

void VisbufSeenDepth::_use(const Vector<uint8_t> &p_data) {
	constexpr uint32_t header = 4u * sizeof(uint32_t);
	if (!singleton || p_data.size() < int64_t(header)) {
		return;
	}
	const uint32_t arrived = *reinterpret_cast<const uint32_t *>(p_data.ptr());
	const RendererSceneSeenDepth::View &view = singleton->views[arrived % TICKETS];
	if (arrived == 0 || singleton->ticket - arrived >= TICKETS || view.cell_pixels <= 0) {
		return;
	}
	const Size2i cells = RendererSceneSeenDepth::get_cells(view.size, view.cell_pixels);
	if (p_data.size() < int64_t(header + uint64_t(cells.x) * uint64_t(cells.y) * sizeof(RendererSceneSeenDepth::Range))) {
		return;
	}
	RendererSceneSeenDepth::shared.fill(view, reinterpret_cast<const RendererSceneSeenDepth::Range *>(p_data.ptr() + header));
}

void VisbufSeenDepth::record(const RenderDataRD *p_render_data, const Ref<RenderSceneBuffersRD> &p_render_buffers, RID p_pyramid, uint32_t p_mipmaps, RID p_sampler) {
	const RenderSceneDataRD *scene_data = p_render_data->scene_data;
	if (GLOBAL_GET_CACHED(int, "rendering/occlusion/last_depth_hides") == 0 || scene_data->view_count != 1 || scene_data->cam_orthogonal || !scene_data->flip_y) {
		return;
	}
	const Size2i size = p_render_buffers->get_internal_size();
	int mip = 4;
	while ((MAX(size.x, size.y) >> mip) > RendererSceneSeenDepth::MAX_CELLS) {
		mip++;
	}
	if (mip >= int(p_mipmaps)) {
		return;
	}
	if (!singleton) {
		singleton = memnew(VisbufSeenDepth);
	}
	if (singleton->pipeline.is_null()) {
		return;
	}
	RD *rd = RD::get_singleton();
	const Size2i cells = RendererSceneSeenDepth::get_cells(size, 1 << mip);
	const uint32_t bytes = 4u * sizeof(uint32_t) + uint32_t(cells.x * cells.y) * sizeof(RendererSceneSeenDepth::Range);
	if (singleton->buffer_bytes != bytes) {
		if (singleton->buffer.is_valid()) {
			rd->free_rid(singleton->buffer);
		}
		singleton->buffer = rd->storage_buffer_create(bytes);
		singleton->buffer_bytes = bytes;
	}

	singleton->ticket = MAX(1u, singleton->ticket + 1u);
	RendererSceneSeenDepth::View &view = singleton->views[singleton->ticket % TICKETS];
	view.transform = scene_data->cam_transform;
	view.projection = scene_data->cam_projection;
	view.size = size;
	view.cell_pixels = 1 << mip;
	view.render_buffers = p_render_buffers->get_instance_id();
	view.picture = RSG::rasterizer->get_frame_number();
	view.usec = OS::get_singleton()->get_ticks_usec();

	const Projection clip = scene_data->get_cam_projection();
	const Vector2 half = Vector2(size) * 0.5;
	PushConstant push_constant = {};
	push_constant.cells[0] = cells.x;
	push_constant.cells[1] = cells.y;
	push_constant.mip = mip;
	push_constant.ticket = singleton->ticket;
	push_constant.ray_scale[0] = float(1.0 / (view.projection.columns[0][0] * half.x));
	push_constant.ray_scale[1] = float(-1.0 / (view.projection.columns[1][1] * half.y));
	push_constant.ray_offset[0] = float((1.0 - view.projection.columns[2][0]) * half.x);
	push_constant.ray_offset[1] = float((1.0 + view.projection.columns[2][1]) * half.y);
	push_constant.size[0] = size.x;
	push_constant.size[1] = size.y;
	push_constant.depth_scale = float(clip.columns[3][2]);
	push_constant.depth_offset = float(clip.columns[2][2]);

	const RID shader_rid = singleton->shader.version_get_shader(singleton->version, 0);
	RD::Uniform u_pyramid(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, p_sampler, p_pyramid);
	RD::Uniform u_seen(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, singleton->buffer);
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, singleton->pipeline);
	rd->compute_list_bind_uniform_set(list, UniformSetCacheRD::get_singleton()->get_cache(shader_rid, 0, u_pyramid, u_seen), 0);
	rd->compute_list_set_push_constant(list, &push_constant, sizeof(push_constant));
	rd->compute_list_dispatch_threads(list, cells.x, cells.y, 1);
	rd->compute_list_end();
	rd->buffer_get_data_async(singleton->buffer, callable_mp_static(&VisbufSeenDepth::_use));

	static const bool prints = OS::get_singleton()->has_environment("OPENCW_RCPU_SPLIT");
	if (prints && view.usec - singleton->last_print_usec > 1000000u) {
		singleton->last_print_usec = view.usec;
		print_line(vformat("[GARDEN_SEEN_DEPTH] pictures=%d asked=%d hidden=%d", int64_t(view.picture), RendererSceneSeenDepth::shared.get_asked(), RendererSceneSeenDepth::shared.get_hidden()));
	}
}
