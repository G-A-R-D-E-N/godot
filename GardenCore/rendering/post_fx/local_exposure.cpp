/**************************************************************************/
/*  local_exposure.cpp                                                    */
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

#include "local_exposure.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

LocalExposure::LocalExposure() {
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/environment/local_exposure/method", PROPERTY_HINT_ENUM, "Bilateral Grid,Edge-Checked Blur"), 0);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, "rendering/environment/local_exposure/spatial_sigma", PROPERTY_HINT_RANGE, "0.25,2,0.01"), 1.0);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, "rendering/environment/local_exposure/range_sigma", PROPERTY_HINT_RANGE, "0.1,1.5,0.01"), 1.0);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, "rendering/environment/local_exposure/wide_blend", PROPERTY_HINT_RANGE, "0,1,0.01"), 0.0);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, "rendering/environment/local_exposure/edge_range", PROPERTY_HINT_RANGE, "0.1,6,0.01"), 1.0);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, "rendering/environment/local_exposure/temporal_seconds", PROPERTY_HINT_RANGE, "0,2,0.01"), 0.0);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/environment/local_exposure/pivot_source", PROPERTY_HINT_ENUM, "Fixed,Frame Median"), 0);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/environment/local_exposure/update_every_second_picture_above_fps", PROPERTY_HINT_RANGE, "0,1000,1,or_greater,suffix:FPS"), 0);
	const BitField<RD::TextureUsageBits> grid_usage = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
	two_channel_grid = bool(GLOBAL_DEF_RST("rendering/environment/local_exposure/two_channel_grid", false)) &&
			RD::get_singleton()->texture_is_format_supported_for_usage(RD::DATA_FORMAT_R16G16_SFLOAT, grid_usage) &&
			RD::get_singleton()->texture_is_format_supported_for_usage(RD::DATA_FORMAT_R32G32_SFLOAT, grid_usage);

	Vector<String> modes;
	modes.push_back("\n#define MODE_DOWNSAMPLE\n");
	modes.push_back("\n#define MODE_BUILD\n");
	modes.push_back("\n#define MODE_BLUR\n");
	modes.push_back("\n#define MODE_WIDE\n");
	modes.push_back("\n#define MODE_TEMPORAL\n");
	modes.push_back("\n#define MODE_MEDIAN\n");

	shader.initialize(modes, two_channel_grid ? "\n#define TWO_CHANNEL_GRID\n" : "");
	shader_version = shader.version_create();

	for (int i = 0; i < MODE_MAX; i++) {
		pipelines[i].create_compute_pipeline(shader.version_get_shader(shader_version, i));
	}
}

LocalExposure::~LocalExposure() {
	for (PipelineDeferredRD &pipeline : pipelines) {
		pipeline.free();
	}
	shader.version_free(shader_version);
}

void LocalExposure::Buffers::configure(RenderSceneBuffersRD *p_render_buffers) {
	const Size2i internal_size = p_render_buffers->get_internal_size();
	log_size = Size2i(MAX(Math::division_round_up(internal_size.x, LOG_DIVISOR), 1), MAX(Math::division_round_up(internal_size.y, LOG_DIVISOR), 1));
	grid_size = Size2i(MAX(Math::division_round_up(log_size.x, GRID_DIVISOR), 1), MAX(Math::division_round_up(log_size.y, GRID_DIVISOR), 1));

	RD::TextureFormat tf;
	tf.format = RD::DATA_FORMAT_R32_SFLOAT;
	tf.width = log_size.x;
	tf.height = log_size.y;
	tf.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
	log_luminance = RD::get_singleton()->texture_create(tf, RD::TextureView());
	if (log_luminance.is_null()) {
		free_data();
		return;
	}
	RD::get_singleton()->set_resource_name(log_luminance, "Local exposure log luminance");

	tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	tf.width = grid_size.x;
	tf.height = grid_size.y;
	wide = RD::get_singleton()->texture_create(tf, RD::TextureView());
	if (wide.is_null()) {
		free_data();
		return;
	}
	RD::get_singleton()->set_resource_name(wide, "Local exposure wide base");

	RD::TextureFormat median_format = tf;
	median_format.format = RD::DATA_FORMAT_R32_SFLOAT;
	median_format.width = 1;
	median_format.height = 1;
	median = RD::get_singleton()->texture_create(median_format, RD::TextureView());
	if (median.is_null()) {
		free_data();
		return;
	}
	RD::get_singleton()->set_resource_name(median, "Local exposure frame median");

	tf.texture_type = RD::TEXTURE_TYPE_3D;
	tf.depth = GRID_DEPTH;
	if (two_channel_grid) {
		tf.format = RD::DATA_FORMAT_R16G16_SFLOAT;
	}
	RD::TextureFormat history_format = tf;
	history_format.format = two_channel_grid ? RD::DATA_FORMAT_R32G32_SFLOAT : RD::DATA_FORMAT_R32G32B32A32_SFLOAT;
	for (int i = 0; i < 2; i++) {
		grid[i] = RD::get_singleton()->texture_create(tf, RD::TextureView());
		if (grid[i].is_null()) {
			free_data();
			return;
		}
		RD::get_singleton()->set_resource_name(grid[i], "Local exposure grid");
		history[i] = RD::get_singleton()->texture_create(history_format, RD::TextureView());
		if (history[i].is_null()) {
			free_data();
			return;
		}
		RD::get_singleton()->set_resource_name(history[i], "Local exposure grid history");
	}
	history_index = 0;
	history_valid = false;
}

void LocalExposure::Buffers::free_data() {
	if (log_luminance.is_valid()) {
		RD::get_singleton()->free_rid(log_luminance);
		log_luminance = RID();
	}
	if (wide.is_valid()) {
		RD::get_singleton()->free_rid(wide);
		wide = RID();
	}
	if (median.is_valid()) {
		RD::get_singleton()->free_rid(median);
		median = RID();
	}
	for (int i = 0; i < 2; i++) {
		if (grid[i].is_valid()) {
			RD::get_singleton()->free_rid(grid[i]);
			grid[i] = RID();
		}
		if (history[i].is_valid()) {
			RD::get_singleton()->free_rid(history[i]);
			history[i] = RID();
		}
	}
	history_valid = false;
	result = RID();
}

bool LocalExposure::Buffers::is_complete() const {
	return log_luminance.is_valid() && wide.is_valid() && median.is_valid() &&
			grid[0].is_valid() && grid[1].is_valid() &&
			history[0].is_valid() && history[1].is_valid();
}

bool LocalExposure::Buffers::start_update(bool p_can_skip, uint32_t p_settings_hash, uint64_t p_frame, double &r_time) {
	const bool follows_last_picture = result.is_valid() && p_frame == last_frame + 1;
	const bool same_settings = settings_hash == p_settings_hash;
	settings_hash = p_settings_hash;
	if (p_can_skip && follows_last_picture && same_settings) {
		last_frame = p_frame;
		waiting_time = r_time;
		return false;
	}
	if (follows_last_picture) {
		r_time += waiting_time;
	}
	waiting_time = 0.0;
	return true;
}

Ref<LocalExposure::Buffers> LocalExposure::get_buffers(Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (p_render_buffers->has_custom_data(RB_LOCAL_EXPOSURE_BUFFERS)) {
		Ref<Buffers> existing = p_render_buffers->get_custom_data(RB_LOCAL_EXPOSURE_BUFFERS);
		if (existing.is_valid() && !existing->is_complete()) {
			existing->configure(p_render_buffers.ptr());
		}
		if (existing.is_null() || !existing->is_complete()) {
			return Ref<Buffers>();
		}
		return existing;
	}

	Ref<Buffers> buffers;
	buffers.instantiate();
	buffers->configure(p_render_buffers.ptr());
	if (!buffers->is_complete()) {
		buffers->free_data();
		return Ref<Buffers>();
	}

	p_render_buffers->set_custom_data(RB_LOCAL_EXPOSURE_BUFFERS, buffers);

	return buffers;
}

static _FORCE_INLINE_ RD::Uniform _make_sampler_tex(int p_binding, RID p_sampler, RID p_tex) {
	RD::Uniform u(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, p_binding, p_sampler);
	u.append_id(p_tex);
	return u;
}

RID LocalExposure::process(RID p_source_texture, const Size2i p_source_size, Ref<Buffers> p_buffers, const Settings &p_settings) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL_V(uniform_set_cache, RID());
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL_V(material_storage, RID());
	ERR_FAIL_COND_V(p_source_texture.is_null() || p_source_size.x <= 0 || p_source_size.y <= 0, RID());
	ERR_FAIL_COND_V(p_buffers.is_null() || p_buffers->log_luminance.is_null() || p_buffers->grid[0].is_null() || p_buffers->grid[1].is_null(), RID());
	ERR_FAIL_COND_V(p_buffers->log_size.x <= 0 || p_buffers->log_size.y <= 0 || p_buffers->grid_size.x <= 0 || p_buffers->grid_size.y <= 0, RID());

	const bool use_temporal = p_settings.temporal_alpha < 1.0;
	if (use_temporal) {
		ERR_FAIL_COND_V(p_buffers->history[0].is_null() || p_buffers->history[1].is_null(), RID());
	}
	if (p_settings.compute_wide) {
		ERR_FAIL_COND_V(p_buffers->wide.is_null(), RID());
	}
	if (p_settings.frame_median) {
		ERR_FAIL_COND_V(p_buffers->median.is_null(), RID());
	}

	RD *rd = RD::get_singleton();
	RID linear_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	const RID downsample_shader = shader.version_get_shader(shader_version, MODE_DOWNSAMPLE);
	const RID downsample_pipeline = pipelines[MODE_DOWNSAMPLE].get_rid();
	const RID build_shader = shader.version_get_shader(shader_version, MODE_BUILD);
	const RID build_pipeline = pipelines[MODE_BUILD].get_rid();
	const RID blur_shader = shader.version_get_shader(shader_version, MODE_BLUR);
	const RID blur_pipeline = pipelines[MODE_BLUR].get_rid();
	ERR_FAIL_COND_V(downsample_shader.is_null() || downsample_pipeline.is_null() || !rd->compute_pipeline_is_valid(downsample_pipeline), RID());
	ERR_FAIL_COND_V(build_shader.is_null() || build_pipeline.is_null() || !rd->compute_pipeline_is_valid(build_pipeline), RID());
	ERR_FAIL_COND_V(blur_shader.is_null() || blur_pipeline.is_null() || !rd->compute_pipeline_is_valid(blur_pipeline), RID());

	const int next_history = 1 - p_buffers->history_index;
	RID result = use_temporal ? p_buffers->history[next_history] : p_buffers->grid[1];
	const RID base_grid = use_temporal ? result : p_buffers->grid[0];

	RID u_downsample_set0 = uniform_set_cache->get_cache(downsample_shader, 0, _make_sampler_tex(0, linear_sampler, p_source_texture));
	RID u_downsample_set1 = uniform_set_cache->get_cache(downsample_shader, 1, RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 0, p_buffers->log_luminance));
	ERR_FAIL_COND_V(u_downsample_set0.is_null() || u_downsample_set1.is_null(), RID());

	RID u_build_set0 = uniform_set_cache->get_cache(build_shader, 0, _make_sampler_tex(0, nearest_sampler, p_buffers->log_luminance));
	RID u_build_set1 = uniform_set_cache->get_cache(build_shader, 1, RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 0, p_buffers->grid[0]));
	ERR_FAIL_COND_V(u_build_set0.is_null() || u_build_set1.is_null(), RID());

	const int blur_axis[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
	const int blur_source[3] = { 0, 1, 0 };
	RID u_blur_set0[3];
	RID u_blur_set1[3];
	for (int pass = 0; pass < 3; pass++) {
		u_blur_set0[pass] = uniform_set_cache->get_cache(blur_shader, 0, _make_sampler_tex(0, nearest_sampler, p_buffers->grid[blur_source[pass]]));
		u_blur_set1[pass] = uniform_set_cache->get_cache(blur_shader, 1, RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 0, p_buffers->grid[1 - blur_source[pass]]));
		ERR_FAIL_COND_V(u_blur_set0[pass].is_null() || u_blur_set1[pass].is_null(), RID());
	}

	RID temporal_pipeline;
	RID u_temporal_set0;
	RID u_temporal_set1;
	if (use_temporal) {
		const RID temporal_shader = shader.version_get_shader(shader_version, MODE_TEMPORAL);
		temporal_pipeline = pipelines[MODE_TEMPORAL].get_rid();
		ERR_FAIL_COND_V(temporal_shader.is_null() || temporal_pipeline.is_null() || !rd->compute_pipeline_is_valid(temporal_pipeline), RID());
		u_temporal_set0 = uniform_set_cache->get_cache(temporal_shader, 0, _make_sampler_tex(0, nearest_sampler, p_buffers->grid[1]), _make_sampler_tex(1, nearest_sampler, p_buffers->history[p_buffers->history_index]));
		u_temporal_set1 = uniform_set_cache->get_cache(temporal_shader, 1, RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 0, p_buffers->history[next_history]));
		ERR_FAIL_COND_V(u_temporal_set0.is_null() || u_temporal_set1.is_null(), RID());
	}

	RID wide_pipeline;
	RID u_wide_set0;
	RID u_wide_set1;
	if (p_settings.compute_wide) {
		const RID wide_shader = shader.version_get_shader(shader_version, MODE_WIDE);
		wide_pipeline = pipelines[MODE_WIDE].get_rid();
		ERR_FAIL_COND_V(wide_shader.is_null() || wide_pipeline.is_null() || !rd->compute_pipeline_is_valid(wide_pipeline), RID());
		u_wide_set0 = uniform_set_cache->get_cache(wide_shader, 0, _make_sampler_tex(0, nearest_sampler, base_grid));
		u_wide_set1 = uniform_set_cache->get_cache(wide_shader, 1, RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 0, p_buffers->wide));
		ERR_FAIL_COND_V(u_wide_set0.is_null() || u_wide_set1.is_null(), RID());
	}

	RID median_pipeline;
	RID u_median_set0;
	RID u_median_set1;
	if (p_settings.frame_median) {
		const RID median_shader = shader.version_get_shader(shader_version, MODE_MEDIAN);
		median_pipeline = pipelines[MODE_MEDIAN].get_rid();
		ERR_FAIL_COND_V(median_shader.is_null() || median_pipeline.is_null() || !rd->compute_pipeline_is_valid(median_pipeline), RID());
		u_median_set0 = uniform_set_cache->get_cache(median_shader, 0, _make_sampler_tex(0, nearest_sampler, base_grid));
		u_median_set1 = uniform_set_cache->get_cache(median_shader, 1, RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 0, p_buffers->median));
		ERR_FAIL_COND_V(u_median_set0.is_null() || u_median_set1.is_null(), RID());
	}

	const Size2i log_size = p_buffers->log_size;
	const Size2i grid_size = p_buffers->grid_size;
	const float spatial_cells = CLAMP(p_settings.spatial_sigma, 0.25f, 2.0f);
	const float range_cells = CLAMP(p_settings.range_sigma, 0.1f, 1.5f) * float(GRID_DEPTH) / (LOG_MAX - LOG_MIN);
	const bool prev_history_valid = p_buffers->history_valid && p_settings.frame == p_buffers->last_frame + 1;
	const float blur_sigma[3] = { spatial_cells, spatial_cells, range_cells };

	PushConstant push_constant;
	memset(&push_constant, 0, sizeof(PushConstant));

	RD::ComputeListID compute_list = rd->compute_list_begin();

	{
		push_constant.source_size[0] = p_source_size.x;
		push_constant.source_size[1] = p_source_size.y;
		push_constant.dest_size[0] = log_size.x;
		push_constant.dest_size[1] = log_size.y;
		rd->compute_list_bind_compute_pipeline(compute_list, downsample_pipeline);
		rd->compute_list_bind_uniform_set(compute_list, u_downsample_set0, 0);
		rd->compute_list_bind_uniform_set(compute_list, u_downsample_set1, 1);
		rd->compute_list_set_push_constant(compute_list, &push_constant, sizeof(PushConstant));
		rd->compute_list_dispatch_threads(compute_list, log_size.x, log_size.y, 1);
		rd->compute_list_end();
		compute_list = rd->compute_list_begin();
	}

	{
		push_constant.source_size[0] = log_size.x;
		push_constant.source_size[1] = log_size.y;
		push_constant.dest_size[0] = grid_size.x;
		push_constant.dest_size[1] = grid_size.y;
		rd->compute_list_bind_compute_pipeline(compute_list, build_pipeline);
		rd->compute_list_bind_uniform_set(compute_list, u_build_set0, 0);
		rd->compute_list_bind_uniform_set(compute_list, u_build_set1, 1);
		rd->compute_list_set_push_constant(compute_list, &push_constant, sizeof(PushConstant));
		rd->compute_list_dispatch_threads(compute_list, grid_size.x, grid_size.y, 1);
		rd->compute_list_end();
		compute_list = rd->compute_list_begin();
	}

	for (int pass = 0; pass < 3; pass++) {
		if (pass > 0) {
			rd->compute_list_end();
			compute_list = rd->compute_list_begin();
		}
		rd->compute_list_bind_compute_pipeline(compute_list, blur_pipeline);
		push_constant.axis[0] = blur_axis[pass][0];
		push_constant.axis[1] = blur_axis[pass][1];
		push_constant.axis[2] = blur_axis[pass][2];
		push_constant.sigma = blur_sigma[pass];
		rd->compute_list_bind_uniform_set(compute_list, u_blur_set0[pass], 0);
		rd->compute_list_bind_uniform_set(compute_list, u_blur_set1[pass], 1);
		rd->compute_list_set_push_constant(compute_list, &push_constant, sizeof(PushConstant));
		rd->compute_list_dispatch_threads(compute_list, grid_size.x, grid_size.y, GRID_DEPTH);
	}

	if (use_temporal) {
		rd->compute_list_end();
		compute_list = rd->compute_list_begin();
		push_constant.sigma = prev_history_valid && !p_settings.reset_history ? p_settings.temporal_alpha : 1.0;
		rd->compute_list_bind_compute_pipeline(compute_list, temporal_pipeline);
		rd->compute_list_bind_uniform_set(compute_list, u_temporal_set0, 0);
		rd->compute_list_bind_uniform_set(compute_list, u_temporal_set1, 1);
		rd->compute_list_set_push_constant(compute_list, &push_constant, sizeof(PushConstant));
		rd->compute_list_dispatch_threads(compute_list, grid_size.x, grid_size.y, GRID_DEPTH);
	}

	if (p_settings.compute_wide || p_settings.frame_median) {
		rd->compute_list_end();
		compute_list = rd->compute_list_begin();
	}

	if (p_settings.compute_wide) {
		rd->compute_list_bind_compute_pipeline(compute_list, wide_pipeline);
		rd->compute_list_bind_uniform_set(compute_list, u_wide_set0, 0);
		rd->compute_list_bind_uniform_set(compute_list, u_wide_set1, 1);
		rd->compute_list_set_push_constant(compute_list, &push_constant, sizeof(PushConstant));
		rd->compute_list_dispatch_threads(compute_list, grid_size.x, grid_size.y, 1);
	}

	if (p_settings.frame_median) {
		rd->compute_list_bind_compute_pipeline(compute_list, median_pipeline);
		rd->compute_list_bind_uniform_set(compute_list, u_median_set0, 0);
		rd->compute_list_bind_uniform_set(compute_list, u_median_set1, 1);
		rd->compute_list_set_push_constant(compute_list, &push_constant, sizeof(PushConstant));
		rd->compute_list_dispatch(compute_list, 1, 1, 1);
	}

	rd->compute_list_end();

	p_buffers->last_frame = p_settings.frame;
	if (use_temporal) {
		p_buffers->history_index = next_history;
		p_buffers->history_valid = true;
	} else {
		p_buffers->history_valid = false;
	}
	p_buffers->result = result;
	return result;
}
