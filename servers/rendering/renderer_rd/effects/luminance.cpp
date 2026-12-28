/**************************************************************************/
/*  luminance.cpp                                                         */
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

#include "luminance.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

Luminance::Luminance(bool p_prefer_raster_effects) {
	prefer_raster_effects = p_prefer_raster_effects;

	if (prefer_raster_effects) {
		Vector<String> luminance_reduce_modes;
		luminance_reduce_modes.push_back("\n#define FIRST_PASS\n"); // LUMINANCE_REDUCE_FRAGMENT_FIRST
		luminance_reduce_modes.push_back("\n"); // LUMINANCE_REDUCE_FRAGMENT
		luminance_reduce_modes.push_back("\n#define FINAL_PASS\n"); // LUMINANCE_REDUCE_FRAGMENT_FINAL
		luminance_reduce_modes.push_back("\n#define FIRST_PASS\n#define FINAL_PASS\n"); // LUMINANCE_REDUCE_FRAGMENT_FIRST_FINAL

		luminance_reduce_raster.shader.initialize(luminance_reduce_modes);
		luminance_reduce_raster.shader_version = luminance_reduce_raster.shader.version_create();

		for (int i = 0; i < LUMINANCE_REDUCE_FRAGMENT_MAX; i++) {
			luminance_reduce_raster.pipelines[i].setup(luminance_reduce_raster.shader.version_get_shader(luminance_reduce_raster.shader_version, i), RD::RENDER_PRIMITIVE_TRIANGLES, RD::PipelineRasterizationState(), RD::PipelineMultisampleState(), RD::PipelineDepthStencilState(), RD::PipelineColorBlendState::create_disabled(), 0);
		}
	} else {
		// Initialize luminance_reduce
		Vector<String> luminance_reduce_modes;
		luminance_reduce_modes.push_back("\n#define READ_TEXTURE\n");
		luminance_reduce_modes.push_back("\n");
		luminance_reduce_modes.push_back("\n#define WRITE_LUMINANCE\n");
		luminance_reduce_modes.push_back("\n#define READ_TEXTURE\n#define WRITE_LUMINANCE\n");
		luminance_reduce_modes.push_back("\n#define READ_TEXTURE\n#define SKIP_NEAR\n");
		luminance_reduce_modes.push_back("\n#define SKIP_NEAR\n");
		luminance_reduce_modes.push_back("\n#define WRITE_LUMINANCE\n#define SKIP_NEAR\n");
		luminance_reduce_modes.push_back("\n#define READ_TEXTURE\n#define WRITE_LUMINANCE\n#define SKIP_NEAR\n");
		luminance_reduce_modes.push_back("\n#define READ_TEXTURE\n#define LAST_LEVEL\n#define SKIP_NEAR\n");
		luminance_reduce_modes.push_back("\n#define LAST_LEVEL\n#define SKIP_NEAR\n");

		luminance_reduce.shader.initialize(luminance_reduce_modes);
		luminance_reduce.shader_version = luminance_reduce.shader.version_create();

		for (int i = 0; i < LUMINANCE_REDUCE_MAX; i++) {
			luminance_reduce.pipelines[i] = RD::get_singleton()->compute_pipeline_create(luminance_reduce.shader.version_get_shader(luminance_reduce.shader_version, i));
		}

		Vector<String> luminance_histogram_modes;
		luminance_histogram_modes.push_back("\n#define ACCUMULATE\n");
		luminance_histogram_modes.push_back("\n#define RESOLVE\n");

		luminance_histogram.shader.initialize(luminance_histogram_modes);
		luminance_histogram.shader_version = luminance_histogram.shader.version_create();

		for (int i = 0; i < LUMINANCE_HISTOGRAM_MAX; i++) {
			luminance_histogram.pipelines[i] = RD::get_singleton()->compute_pipeline_create(luminance_histogram.shader.version_get_shader(luminance_histogram.shader_version, i));
		}

		for (int i = 0; i < LUMINANCE_REDUCE_FRAGMENT_MAX; i++) {
			luminance_reduce_raster.pipelines[i].clear();
		}
	}
}

Luminance::~Luminance() {
	if (prefer_raster_effects) {
		luminance_reduce_raster.shader.version_free(luminance_reduce_raster.shader_version);
	} else {
		luminance_reduce.shader.version_free(luminance_reduce.shader_version);
		luminance_histogram.shader.version_free(luminance_histogram.shader_version);
	}
}

void Luminance::LuminanceBuffers::set_prefer_raster_effects(bool p_prefer_raster_effects) {
	prefer_raster_effects = p_prefer_raster_effects;
}

bool Luminance::LuminanceBuffers::start_measurement(bool p_can_skip, uint32_t p_settings_hash, double &r_time) {
	measured_last_picture = !(p_can_skip && measured_last_picture && settings_hash == p_settings_hash);
	settings_hash = p_settings_hash;
	if (!measured_last_picture) {
		waiting_time = r_time;
		return false;
	}
	r_time += waiting_time;
	waiting_time = 0.0;
	return true;
}

void Luminance::LuminanceBuffers::configure(RenderSceneBuffersRD *p_render_buffers) {
	Size2i internal_size = p_render_buffers->get_internal_size();
	if (!prefer_raster_effects) {
		Vector<uint8_t> zeros;
		zeros.resize_initialized((LUMINANCE_HISTOGRAM_BINS + LUMINANCE_HISTOGRAM_STATE) * sizeof(uint32_t));
		histogram = RD::get_singleton()->storage_buffer_create(zeros.size(), zeros);
	}
	int w = internal_size.x;
	int h = internal_size.y;

	while (true) {
		w = MAX(Math::division_round_up(w, 8), 1);
		h = MAX(Math::division_round_up(h, 8), 1);

		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R32_SFLOAT;
		tf.width = w;
		tf.height = h;

		bool final = w == 1 && h == 1;

		if (prefer_raster_effects) {
			tf.usage_bits = RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		} else {
			tf.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT;
		}

		if (final) {
			tf.usage_bits |= RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
			if (GLOBAL_GET_CACHED(bool, "rendering/environment/auto_exposure/debug_log")) {
				tf.usage_bits |= RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;
			}
		}

		RID texture = RD::get_singleton()->texture_create(tf, RD::TextureView());
		reduce.push_back(texture);

		if (final) {
			if (current.is_valid() && (current_usage != tf.usage_bits || current_multiplier != p_render_buffers->get_luminance_multiplier())) {
				RD::get_singleton()->free_rid(current);
				current = RID();
			}
			if (current.is_null()) {
				current = RD::get_singleton()->texture_create(tf, RD::TextureView());
				RD::get_singleton()->texture_clear(current, Color(0.0, 0.0, 0.0), 0u, 1u, 0u, 1u);
				current_usage = tf.usage_bits;
				current_multiplier = p_render_buffers->get_luminance_multiplier();
			}
			break;
		}
	}
}

void Luminance::LuminanceBuffers::free_data() {
	measured_last_picture = false;
	waiting_time = 0.0;
	for (int i = 0; i < reduce.size(); i++) {
		RD::get_singleton()->free_rid(reduce[i]);
	}
	reduce.clear();
	for (const RID &sums : near_sums) {
		RD::get_singleton()->free_rid(sums);
	}
	near_sums.clear();

	if (histogram.is_valid()) {
		RD::get_singleton()->free_rid(histogram);
		histogram = RID();
	}
}

Luminance::LuminanceBuffers::~LuminanceBuffers() {
	if (RD::get_singleton()) {
		free_data();
		if (current.is_valid()) {
			RD::get_singleton()->free_rid(current);
		}
	}
}

Ref<Luminance::LuminanceBuffers> Luminance::get_luminance_buffers(Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (p_render_buffers->has_custom_data(RB_LUMINANCE_BUFFERS)) {
		return p_render_buffers->get_custom_data(RB_LUMINANCE_BUFFERS);
	}

	Ref<LuminanceBuffers> buffers;
	buffers.instantiate();
	buffers->set_prefer_raster_effects(prefer_raster_effects);
	buffers->configure(p_render_buffers.ptr());

	p_render_buffers->set_custom_data(RB_LUMINANCE_BUFFERS, buffers);

	return buffers;
}

RID Luminance::get_current_luminance_buffer(Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (p_render_buffers->has_custom_data(RB_LUMINANCE_BUFFERS)) {
		Ref<LuminanceBuffers> buffers = p_render_buffers->get_custom_data(RB_LUMINANCE_BUFFERS);
		return buffers->current;
	}

	return RID();
}

void Luminance::luminance_reduction(RID p_source_texture, const Size2i p_source_size, Ref<LuminanceBuffers> p_luminance_buffers, float p_min_luminance, float p_max_luminance, float p_adjust, bool p_set, float p_highlight_limit, float p_adaptation, float p_adaptation_pivot, float p_light_limit, bool p_hold, RID p_depth, float p_near_depth) {
	p_luminance_buffers->histogram_shift_stale = true;
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	// setup our uniforms
	RID default_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	const int level_count = p_luminance_buffers->reduce.size();
	const float level_scale = 1.0f / 64.0f;
	const float final_scale = float(Math::pow(64.0, double(level_count - 1)) / (double(p_source_size.x) * double(p_source_size.y)));
	const float highlight_multiplier = (p_highlight_limit > 0.0f && !p_set) ? Math::pow(2.0f, p_highlight_limit) : 0.0f;

	if (prefer_raster_effects) {
		LuminanceReduceRasterPushConstant push_constant;
		memset(&push_constant, 0, sizeof(LuminanceReduceRasterPushConstant));

		push_constant.max_luminance = p_max_luminance;
		push_constant.min_luminance = p_min_luminance;
		push_constant.exposure_adjust = p_adjust;
		push_constant.highlight_limit = highlight_multiplier;
		push_constant.adaptation = p_adaptation;
		push_constant.adaptation_pivot = p_adaptation_pivot;
		push_constant.light_limit = p_set ? 0.0f : p_light_limit;
		push_constant.hold = (p_hold && !p_set) ? 1 : 0;

		Size2i dest_size = p_source_size;

		for (int i = 0; i < level_count; i++) {
			push_constant.source_size[0] = dest_size.x;
			push_constant.source_size[1] = dest_size.y;
			dest_size.x = MAX(Math::division_round_up(dest_size.x, 8), 1);
			dest_size.y = MAX(Math::division_round_up(dest_size.y, 8), 1);
			push_constant.block_scale = i == level_count - 1 ? final_scale : level_scale;
			push_constant.final_level = i == level_count - 1 ? 1 : 0;

			bool final = !p_set && (dest_size.x == 1) && (dest_size.y == 1);
			LuminanceReduceRasterMode mode;
			if (i == 0 && final) {
				mode = LUMINANCE_REDUCE_FRAGMENT_FIRST_FINAL;
			} else if (final) {
				mode = LUMINANCE_REDUCE_FRAGMENT_FINAL;
			} else if (i == 0) {
				mode = LUMINANCE_REDUCE_FRAGMENT_FIRST;
			} else {
				mode = LUMINANCE_REDUCE_FRAGMENT;
			}
			RID shader = luminance_reduce_raster.shader.version_get_shader(luminance_reduce_raster.shader_version, mode);

			RID framebuffer = FramebufferCacheRD::get_singleton()->get_cache(p_luminance_buffers->reduce[i]);

			RD::Uniform u_source_texture(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, i == 0 ? p_source_texture : p_luminance_buffers->reduce[i - 1]);

			RD::DrawListID draw_list = RD::get_singleton()->draw_list_begin(framebuffer);
			RD::get_singleton()->draw_list_bind_render_pipeline(draw_list, luminance_reduce_raster.pipelines[mode].get_render_pipeline(RD::INVALID_ID, RD::get_singleton()->framebuffer_get_format(framebuffer)));
			RD::get_singleton()->draw_list_bind_uniform_set(draw_list, uniform_set_cache->get_cache(shader, 0, u_source_texture), 0);
			if (final || i == 0) {
				RD::Uniform u_current_texture(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, p_luminance_buffers->current);
				RD::get_singleton()->draw_list_bind_uniform_set(draw_list, uniform_set_cache->get_cache(shader, 1, u_current_texture), 1);
			}

			RD::get_singleton()->draw_list_set_push_constant(draw_list, &push_constant, sizeof(LuminanceReduceRasterPushConstant));

			RD::get_singleton()->draw_list_draw(draw_list, false, 1u, 3u);
			RD::get_singleton()->draw_list_end();
		}
	} else {
		LuminanceReducePushConstant push_constant;
		memset(&push_constant, 0, sizeof(LuminanceReducePushConstant));

		push_constant.source_size[0] = p_source_size.x;
		push_constant.source_size[1] = p_source_size.y;
		push_constant.max_luminance = p_max_luminance;
		push_constant.min_luminance = p_min_luminance;
		push_constant.exposure_adjust = p_adjust;
		push_constant.highlight_limit = highlight_multiplier;
		push_constant.adaptation = p_adaptation;
		push_constant.adaptation_pivot = p_adaptation_pivot;
		push_constant.light_limit = p_set ? 0.0f : p_light_limit;
		push_constant.hold = (p_hold && !p_set) ? 1 : 0;
		push_constant.near_depth = p_near_depth;

		const bool skips_near = p_depth.is_valid();
		if (skips_near && p_luminance_buffers->near_sums.is_empty()) {
			RD::TextureFormat tf;
			tf.format = RD::DATA_FORMAT_R32G32B32A32_SFLOAT;
			tf.width = p_source_size.x;
			tf.height = p_source_size.y;
			tf.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT;
			for (int i = 0; i < level_count - 1; i++) {
				tf.width = MAX(Math::division_round_up(tf.width, 8u), 1u);
				tf.height = MAX(Math::division_round_up(tf.height, 8u), 1u);
				p_luminance_buffers->near_sums.push_back(RD::get_singleton()->texture_create(tf, RD::TextureView()));
			}
		}

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();

		for (int i = 0; i < level_count; i++) {
			RID shader;
			push_constant.block_scale = i == level_count - 1 ? final_scale : level_scale;
			push_constant.final_level = i == level_count - 1 ? 1 : 0;

			if (i == 0) {
				const LuminanceReduceMode mode = skips_near
						? (i == level_count - 1 ? (!p_set ? LUMINANCE_REDUCE_SKIP_NEAR_READ_WRITE : LUMINANCE_REDUCE_SKIP_NEAR_READ_LAST) : LUMINANCE_REDUCE_SKIP_NEAR_READ)
						: (i == level_count - 1 && !p_set ? LUMINANCE_REDUCE_READ_WRITE : LUMINANCE_REDUCE_READ);
				shader = luminance_reduce.shader.version_get_shader(luminance_reduce.shader_version, mode);
				RD::Uniform u_source_texture(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, p_source_texture);

				RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, luminance_reduce.pipelines[mode]);
				if (skips_near) {
					RD::Uniform u_source_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, default_sampler, p_depth);
					RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_source_texture, u_source_depth), 0);
				} else {
					RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_source_texture), 0);
				}
				RD::Uniform u_prev_texture(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, p_luminance_buffers->current);
				RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 2, u_prev_texture), 2);
			} else {
				RD::get_singleton()->compute_list_end();
				compute_list = RD::get_singleton()->compute_list_begin();

				if (i == level_count - 1 && !p_set) {
					const LuminanceReduceMode mode = skips_near ? LUMINANCE_REDUCE_SKIP_NEAR_WRITE : LUMINANCE_REDUCE_WRITE;
					shader = luminance_reduce.shader.version_get_shader(luminance_reduce.shader_version, mode);
					RD::Uniform u_current_texture(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, p_luminance_buffers->current);

					RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, luminance_reduce.pipelines[mode]);
					RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 2, u_current_texture), 2);
				} else {
					const LuminanceReduceMode mode = !skips_near ? LUMINANCE_REDUCE : (i == level_count - 1 ? LUMINANCE_REDUCE_SKIP_NEAR_LAST : LUMINANCE_REDUCE_SKIP_NEAR);
					shader = luminance_reduce.shader.version_get_shader(luminance_reduce.shader_version, mode);
					RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, luminance_reduce.pipelines[mode]);
				}

				RD::Uniform u_source_texture(RD::UNIFORM_TYPE_IMAGE, 0, skips_near ? p_luminance_buffers->near_sums[i - 1] : p_luminance_buffers->reduce[i - 1]);
				RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_source_texture), 0);
			}

			RD::Uniform u_reduce_texture(RD::UNIFORM_TYPE_IMAGE, 0, skips_near && i < level_count - 1 ? p_luminance_buffers->near_sums[i] : p_luminance_buffers->reduce[i]);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_reduce_texture), 1);

			RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(LuminanceReducePushConstant));

			RD::get_singleton()->compute_list_dispatch_threads(compute_list, push_constant.source_size[0], push_constant.source_size[1], 1);

			push_constant.source_size[0] = MAX(Math::division_round_up(push_constant.source_size[0], 8), 1);
			push_constant.source_size[1] = MAX(Math::division_round_up(push_constant.source_size[1], 8), 1);
		}

		RD::get_singleton()->compute_list_end();
	}

	SWAP(p_luminance_buffers->current, p_luminance_buffers->reduce.write[p_luminance_buffers->reduce.size() - 1]);
}

int Luminance::histogram_stride(const Size2i p_size) {
	return MAX(1, int(Math::ceil(Math::sqrt(double(p_size.x) * double(p_size.y) / double(LUMINANCE_HISTOGRAM_MAX_SAMPLES)))));
}

void Luminance::luminance_histogram_meter(RID p_source_texture, const Size2i p_source_size, Ref<LuminanceBuffers> p_luminance_buffers, float p_min_luminance, float p_max_luminance, float p_adjust, bool p_set, float p_clip_low, float p_clip_high, float p_center_weight, float p_adaptation, float p_adaptation_pivot, const HistogramPolicy &p_policy) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);
	ERR_FAIL_COND(prefer_raster_effects || p_luminance_buffers->histogram.is_null());

	RID default_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	const int stride = histogram_stride(p_source_size);

	LuminanceHistogramPushConstant push_constant;
	memset(&push_constant, 0, sizeof(LuminanceHistogramPushConstant));
	push_constant.source_size[0] = p_source_size.x;
	push_constant.source_size[1] = p_source_size.y;
	push_constant.stride = stride;
	push_constant.center_weight = p_center_weight;
	push_constant.clip_low = p_clip_low;
	push_constant.clip_high = p_clip_high;
	push_constant.min_luminance = p_min_luminance;
	push_constant.max_luminance = p_max_luminance;
	push_constant.exposure_adjust = p_adjust;
	push_constant.set_immediate = p_set ? 1 : 0;
	push_constant.adaptation = p_adaptation;
	push_constant.adaptation_pivot = p_adaptation_pivot;
	push_constant.highlight_percentile = p_policy.highlight_percentile;
	push_constant.highlight_ceiling = p_policy.highlight_ceiling;
	push_constant.highlight_max_shift = p_policy.highlight_max_shift;
	push_constant.light_adjust = p_policy.light_adjust;
	push_constant.dark_adjust = p_policy.dark_adjust;
	push_constant.exponential = p_policy.exponential ? 1 : 0;
	push_constant.light_limit = p_set ? 0.0f : p_policy.light_limit;
	push_constant.hold = (p_policy.hold && !p_set) ? 1 : 0;
	push_constant.highlight_rise = p_set ? 1.0f : p_policy.highlight_rise;
	push_constant.highlight_fall = p_set ? 1.0f : p_policy.highlight_fall;
	push_constant.shift_stale = p_luminance_buffers->histogram_shift_stale ? 1 : 0;
	p_luminance_buffers->histogram_shift_stale = false;

	RD::get_singleton()->buffer_clear(p_luminance_buffers->histogram, 0, LUMINANCE_HISTOGRAM_BINS * sizeof(uint32_t));

	RD::Uniform u_histogram(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_luminance_buffers->histogram);
	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();

	RID shader = luminance_histogram.shader.version_get_shader(luminance_histogram.shader_version, LUMINANCE_HISTOGRAM_ACCUMULATE);
	RD::Uniform u_source_texture(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, p_source_texture);
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, luminance_histogram.pipelines[LUMINANCE_HISTOGRAM_ACCUMULATE]);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_histogram), 0);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_source_texture), 1);
	RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(LuminanceHistogramPushConstant));
	RD::get_singleton()->compute_list_dispatch_threads(compute_list, Math::division_round_up(p_source_size.x, stride), Math::division_round_up(p_source_size.y, stride), 1);

	RD::get_singleton()->compute_list_end();
	compute_list = RD::get_singleton()->compute_list_begin();

	shader = luminance_histogram.shader.version_get_shader(luminance_histogram.shader_version, LUMINANCE_HISTOGRAM_RESOLVE);
	RD::Uniform u_prev_texture(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, p_luminance_buffers->current);
	RD::Uniform u_dest_texture(RD::UNIFORM_TYPE_IMAGE, 0, p_luminance_buffers->reduce[p_luminance_buffers->reduce.size() - 1]);
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, luminance_histogram.pipelines[LUMINANCE_HISTOGRAM_RESOLVE]);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_histogram), 0);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_prev_texture), 1);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 2, u_dest_texture), 2);
	RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(LuminanceHistogramPushConstant));
	RD::get_singleton()->compute_list_dispatch(compute_list, 1, 1, 1);

	RD::get_singleton()->compute_list_end();

	SWAP(p_luminance_buffers->current, p_luminance_buffers->reduce.write[p_luminance_buffers->reduce.size() - 1]);
}
