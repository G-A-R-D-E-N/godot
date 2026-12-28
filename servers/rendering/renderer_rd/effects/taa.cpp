/**************************************************************************/
/*  taa.cpp                                                               */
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

#include "taa.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/effects/copy_effects.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"

using namespace RendererRD;

TAA::TAA() {
	const bool temporal_metadata = RenderSceneBuffersRD::get_temporal_metadata();
	Vector<String> taa_modes;
	taa_modes.push_back("\n#define MODE_TAA_RESOLVE");
	if (temporal_metadata) {
		taa_modes.push_back("\n#define MODE_TAA_RESOLVE\n#define GARDEN_TAA\n");
	}
	rejected_variant = int(taa_modes.size());
	taa_modes.push_back("\n#define MODE_TAA_RESOLVE\n#define MODE_REJECTED_HISTORY\n");
	if (temporal_metadata) {
		taa_modes.push_back("\n#define MODE_TAA_RESOLVE\n#define GARDEN_TAA\n#define MODE_REJECTED_HISTORY\n");
	}
	store_variant = int(taa_modes.size());
	taa_modes.push_back("\n#define MODE_STORE_PICTURE_AND_HISTORY\n");
	taa_shader.initialize(taa_modes, temporal_metadata ? "\n#define TEMPORAL_METADATA\n" : "");
	shader_version = taa_shader.version_create();
	pipeline = RD::get_singleton()->compute_pipeline_create(taa_shader.version_get_shader(shader_version, 0));
	rejected_pipeline = RD::get_singleton()->compute_pipeline_create(taa_shader.version_get_shader(shader_version, rejected_variant));
	store_pipeline = RD::get_singleton()->compute_pipeline_create(taa_shader.version_get_shader(shader_version, store_variant));
	if (temporal_metadata) {
		garden_pipeline = RD::get_singleton()->compute_pipeline_create(taa_shader.version_get_shader(shader_version, 1));
		garden_rejected_pipeline = RD::get_singleton()->compute_pipeline_create(taa_shader.version_get_shader(shader_version, rejected_variant + 1));
	}
}

TAA::~TAA() {
	taa_shader.version_free(shader_version);
}

void TAA::resolve(RID p_frame, RID p_temp, RID p_depth, RID p_velocity, RID p_prev_velocity, RID p_history, RID p_reactive, Size2 p_resolution, float p_z_near, float p_z_far, bool p_garden, RID p_rejected, RID p_reactivity, RID p_average_luminance, float p_exposure_scale, float p_step_ratio, float p_time_ratio, float p_new_share, uint32_t p_rounding_step) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	const bool garden = p_garden && garden_pipeline.is_valid();
	const bool rejected = p_rejected.is_valid();
	RID shader = taa_shader.version_get_shader(shader_version, (garden ? 1 : 0) + (rejected ? rejected_variant : 0));
	ERR_FAIL_COND(shader.is_null());

	RID default_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	float base_variance = 1.1f;
	float base_variance_min = 0.75f;
	float base_variance_max = 1.00f;
	float variance_scale = 1080.0f / p_resolution.height; // 1080p taken as baseline for calculation, as this is most commonly used resolution

	TAAResolvePushConstant push_constant;
	memset(&push_constant, 0, sizeof(TAAResolvePushConstant));
	push_constant.resolution_width = p_resolution.width;
	push_constant.resolution_height = p_resolution.height;
	push_constant.disocclusion_threshold = 2.5f; // If velocity changes by less than this amount of texels we can retain the accumulation buffer.
	push_constant.variance_dynamic = CLAMP(base_variance * variance_scale, base_variance_min, base_variance_max); // Variance dynamically scales based on resolution
	push_constant.exposure_scale = p_exposure_scale;
	push_constant.nearest_motion = GLOBAL_GET_CACHED(bool, "rendering/anti_aliasing/quality/taa_nearest_motion") ? 1 : 0;
	push_constant.spread_memory = p_exposure_scale > 0.0f ? CLAMP(GLOBAL_GET_CACHED(float, "rendering/anti_aliasing/quality/taa_spread_memory"), 0.0f, 0.98f) : 0.0f;
	if (p_rounding_step > 0) {
		push_constant.spread_memory = Math::pow(push_constant.spread_memory, p_new_share * 16.0f);
	}
	push_constant.step_ratio = p_step_ratio;
	push_constant.new_share = p_new_share;
	push_constant.rounding_step = p_rounding_step;
	const float travel = GLOBAL_GET_CACHED(float, "rendering/anti_aliasing/quality/taa_memory_travel_pixels");
	push_constant.share_per_pixel = travel > 0.0f ? 1.0f / travel : 0.0f;
	const float spread_travel = GLOBAL_GET_CACHED(float, "rendering/anti_aliasing/quality/taa_spread_travel_pixels");
	push_constant.spread_loss_per_pixel = spread_travel > 0.0f ? 1.0f / (spread_travel * (1.0f - push_constant.spread_memory)) : 0.0f;
	push_constant.time_ratio = p_time_ratio;
	push_constant.sharp_history = GLOBAL_GET_CACHED(bool, "rendering/anti_aliasing/quality/taa_sharp_history") ? 1 : 0;

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, rejected ? (garden ? garden_rejected_pipeline : rejected_pipeline) : (garden ? garden_pipeline : pipeline));

	RD::Uniform u_frame_source(RD::UNIFORM_TYPE_IMAGE, 0, { p_frame });
	RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, { default_sampler, p_depth });
	RD::Uniform u_velocity(RD::UNIFORM_TYPE_IMAGE, 2, { p_velocity });
	RD::Uniform u_prev_velocity(RD::UNIFORM_TYPE_IMAGE, 3, { p_prev_velocity });
	RD::Uniform u_history(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, { default_sampler, p_history });
	RD::Uniform u_frame_dest(RD::UNIFORM_TYPE_IMAGE, 5, { p_temp });
	RD::Uniform u_reactive(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, { default_sampler, p_reactive });
	RID water_reactivity = p_reactivity.is_valid() ? p_reactivity : TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	RD::Uniform u_reactivity(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 8, { default_sampler, water_reactivity });
	RID average_luminance = p_average_luminance.is_valid() ? p_average_luminance : TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	RD::Uniform u_average_luminance(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 9, { default_sampler, average_luminance });

	if (rejected) {
		RD::Uniform u_rejected(RD::UNIFORM_TYPE_IMAGE, 7, { p_rejected });
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_frame_source, u_depth, u_velocity, u_prev_velocity, u_history, u_frame_dest, u_reactive, u_rejected, u_reactivity, u_average_luminance), 0);
	} else {
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_frame_source, u_depth, u_velocity, u_prev_velocity, u_history, u_frame_dest, u_reactive, u_reactivity, u_average_luminance), 0);
	}
	RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(TAAResolvePushConstant));
	RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_resolution.width, p_resolution.height, 1);
	RD::get_singleton()->compute_list_end();
}

void TAA::_store(RID p_resolved, RID p_picture, RID p_history, Size2i p_size) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	RID shader = taa_shader.version_get_shader(shader_version, store_variant);
	ERR_FAIL_COND(shader.is_null());

	TAAResolvePushConstant push_constant = {};
	push_constant.resolution_width = p_size.width;
	push_constant.resolution_height = p_size.height;

	RD::Uniform u_resolved(RD::UNIFORM_TYPE_IMAGE, 0, { p_resolved });
	RD::Uniform u_picture(RD::UNIFORM_TYPE_IMAGE, 1, { p_picture });
	RD::Uniform u_history(RD::UNIFORM_TYPE_IMAGE, 2, { p_history });

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, store_pipeline);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_resolved, u_picture, u_history), 0);
	RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(TAAResolvePushConstant));
	RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_size.width, p_size.height, 1);
	RD::get_singleton()->compute_list_end();
}

bool TAA::_can_swap_motion(const Ref<RenderSceneBuffersRD> &p_render_buffers) {
	return p_render_buffers->has_texture(RB_SCOPE_BUFFERS, RB_TEX_VELOCITY) && p_render_buffers->get_velocity_buffer(false) == p_render_buffers->get_texture(RB_SCOPE_BUFFERS, RB_TEX_VELOCITY);
}

void TAA::begin_frame(const Ref<RenderSceneBuffersRD> &p_render_buffers) {
	History *kept = histories.getptr(p_render_buffers->get_instance_id());
	if (kept != nullptr && kept->swaps_motion) {
		kept->swaps_motion = false;
		p_render_buffers->swap_textures(RB_SCOPE_BUFFERS, RB_TEX_VELOCITY, SNAME("taa"), SNAME("prev_velocity"));
	}
}

RID TAA::rejected_history_texture(Ref<RenderSceneBuffersRD> p_render_buffers, uint32_t p_view) {
	if (!p_render_buffers->has_texture(RB_SCOPE_REJECTED_HISTORY, RB_REJECTED)) {
		p_render_buffers->create_texture(RB_SCOPE_REJECTED_HISTORY, RB_REJECTED, RD::DATA_FORMAT_R8G8B8A8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT);
	}
	return p_render_buffers->get_texture_slice(RB_SCOPE_REJECTED_HISTORY, RB_REJECTED, p_view, 0);
}

bool TAA::_can_write_to_blur_texture(const Ref<RenderSceneBuffersRD> &p_render_buffers, RD::DataFormat p_format) {
	if (!GLOBAL_GET_CACHED(bool, "rendering/anti_aliasing/quality/taa_keep_one_history") || !p_render_buffers->has_texture(RB_SCOPE_BUFFERS, RB_TEX_BLUR_0)) {
		return false;
	}
	const RD::TextureFormat blur = p_render_buffers->get_texture_format(RB_SCOPE_BUFFERS, RB_TEX_BLUR_0);
	const Size2i size = p_render_buffers->get_internal_size();
	return blur.format == p_format && (blur.usage_bits & RD::TEXTURE_USAGE_STORAGE_BIT) && int(blur.width) == size.x && int(blur.height) == size.y;
}

void TAA::process(Ref<RenderSceneBuffersRD> p_render_buffers, RD::DataFormat p_format, float p_z_near, float p_z_far, bool p_garden, bool p_reset, bool p_rejected_history, const RID *p_reactivity, RID p_average_luminance, float p_exposure_scale) {
	CopyEffects *copy_effects = CopyEffects::get_singleton();

	uint32_t view_count = p_render_buffers->get_view_count();
	Size2i internal_size = p_render_buffers->get_internal_size();

	const bool swaps_motion = GLOBAL_GET_CACHED(bool, "rendering/anti_aliasing/quality/taa_swap_motion") && _can_swap_motion(p_render_buffers);
	if (swaps_motion && p_render_buffers->has_texture(SNAME("taa"), SNAME("prev_velocity")) && !(p_render_buffers->get_texture_format(SNAME("taa"), SNAME("prev_velocity")) == p_render_buffers->get_texture_format(RB_SCOPE_BUFFERS, RB_TEX_VELOCITY))) {
		p_render_buffers->clear_context(SNAME("taa"));
	}

	bool just_allocated = false;
	if (!p_render_buffers->has_texture(SNAME("taa"), SNAME("history"))) {
		uint32_t usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;

		p_render_buffers->create_texture(SNAME("taa"), SNAME("history"), p_format, usage_bits);
		if (swaps_motion) {
			p_render_buffers->create_texture_from_format(SNAME("taa"), SNAME("prev_velocity"), p_render_buffers->get_texture_format(RB_SCOPE_BUFFERS, RB_TEX_VELOCITY));
		} else {
			p_render_buffers->create_texture(SNAME("taa"), SNAME("prev_velocity"), RenderSceneBuffersRD::get_velocity_format(), usage_bits);
		}

		just_allocated = true;
	}

	ObjectID rb_id = p_render_buffers->get_instance_id();
	if (histories.size() > 64) {
		LocalVector<ObjectID> stale;
		for (const KeyValue<ObjectID, History> &E : histories) {
			if (ObjectDB::get_instance(E.key) == nullptr) {
				stale.push_back(E.key);
			}
		}
		for (ObjectID id : stale) {
			histories.erase(id);
		}
	}
	History &kept = histories[rb_id];
	bool &flip = kept.flip;
	if (just_allocated || p_reset) {
		flip = false;
	}
	const bool resolves = !just_allocated && !p_reset;
	const double time = RSG::rasterizer->get_unscaled_time();
	const float time_step = float(time - kept.time);
	const float time_ratio = resolves && time_step > 0.0f && kept.time_step > 0.0f ? CLAMP(time_step / kept.time_step, 0.05f, 20.0f) : 1.0f;
	const float step_ratio = GLOBAL_GET_CACHED(bool, "rendering/anti_aliasing/quality/taa_even_motion") ? time_ratio : 1.0f;
	kept.time = time;
	kept.time_step = resolves ? time_step : 0.0f;
	kept.remembered = resolves ? MIN(kept.remembered + 1, 64u) : 0;
	const float memory_step = GLOBAL_GET_CACHED(float, "rendering/anti_aliasing/quality/taa_memory_msec") * 0.001f;
	const bool remembers_by_time = memory_step > 0.0f;
	const float new_share = remembers_by_time ? MAX(CLAMP(time_step / memory_step, 1.0f / 64.0f, 1.0f / 16.0f), 1.0f / (1.0f + float(kept.remembered))) : 1.0f / 16.0f;
	kept.rounding_step = remembers_by_time ? kept.rounding_step % 64 + 1 : 0;
	const bool keeps_one = _can_write_to_blur_texture(p_render_buffers, p_format);
	const bool stores_at_once = keeps_one && p_format == RD::DATA_FORMAT_R16G16B16A16_SFLOAT && GLOBAL_GET_CACHED(bool, "rendering/anti_aliasing/quality/taa_store_at_once");
	kept.swaps_motion = swaps_motion;
	const bool has_second = p_render_buffers->has_texture(RB_SCOPE_TAA_SECOND, RB_TAA_HISTORY);
	if (keeps_one && has_second && !flip) {
		p_render_buffers->clear_context(RB_SCOPE_TAA_SECOND);
	} else if (!keeps_one && !has_second && resolves) {
		p_render_buffers->create_texture(RB_SCOPE_TAA_SECOND, RB_TAA_HISTORY, p_format, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT);
	}
	const StringName &read_scope = flip ? RB_SCOPE_TAA_SECOND : SNAME("taa");
	const StringName &write_scope = flip ? SNAME("taa") : RB_SCOPE_TAA_SECOND;

	RD::get_singleton()->draw_command_begin_label("TAA");

	for (uint32_t v = 0; v < view_count; v++) {
		// Get our (cached) slices
		RID internal_texture = p_render_buffers->get_internal_texture(v);
		RID velocity_buffer = p_render_buffers->get_velocity_buffer(false, v);
		RID taa_history = p_render_buffers->get_texture_slice(read_scope, RB_TAA_HISTORY, v, 0);
		RID taa_prev_velocity = p_render_buffers->get_texture_slice(SNAME("taa"), SNAME("prev_velocity"), v, 0);
		RID rejected = p_rejected_history ? rejected_history_texture(p_render_buffers, v) : RID();

		if (resolves) {
			RID depth_texture = p_render_buffers->get_depth_texture(v);
			RID taa_write = keeps_one ? p_render_buffers->get_texture_slice(RB_SCOPE_BUFFERS, RB_TEX_BLUR_0, v, 0) : p_render_buffers->get_texture_slice(write_scope, RB_TAA_HISTORY, v, 0);
			RID reactive = p_render_buffers->has_texture(RB_SCOPE_BUFFERS, RB_TEX_REACTIVE) ? p_render_buffers->get_reactive_buffer(false, v) : TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
			resolve(internal_texture, taa_write, depth_texture, velocity_buffer, taa_prev_velocity, taa_history, reactive, Size2(internal_size.x, internal_size.y), p_z_near, p_z_far, p_garden, rejected, p_reactivity ? p_reactivity[v] : RID(), p_average_luminance, p_exposure_scale, step_ratio, time_ratio, new_share, kept.rounding_step);
			if (stores_at_once) {
				_store(taa_write, internal_texture, p_render_buffers->get_texture_slice(SNAME("taa"), RB_TAA_HISTORY, v, 0), internal_size);
			} else {
				copy_effects->copy_to_rect(taa_write, internal_texture, Rect2(0, 0, internal_size.x, internal_size.y), false, false, false, false, true);
			}
			if (keeps_one && !stores_at_once) {
				copy_effects->copy_to_rect(taa_write, p_render_buffers->get_texture_slice(SNAME("taa"), RB_TAA_HISTORY, v, 0), Rect2(0, 0, internal_size.x, internal_size.y));
			}
		} else {
			if (rejected.is_valid()) {
				RD::get_singleton()->texture_clear(p_render_buffers->get_texture(RB_SCOPE_REJECTED_HISTORY, RB_REJECTED), Color(1, 1, 1, 1), 0, 1, v, 1);
			}
			copy_effects->copy_to_rect(internal_texture, taa_history, Rect2(0, 0, internal_size.x, internal_size.y), false, false, false, false, true);
		}

		if (!swaps_motion) {
			copy_effects->copy_to_rect(velocity_buffer, taa_prev_velocity, Rect2(0, 0, internal_size.x, internal_size.y), false, false, false, false, false, false, RenderSceneBuffersRD::get_velocity_format() == RD::DATA_FORMAT_R16G16_SFLOAT);
		}
	}

	if (resolves) {
		flip = !keeps_one && !flip;
	}

	RD::get_singleton()->draw_command_end_label();
}
