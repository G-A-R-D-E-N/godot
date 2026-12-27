/**************************************************************************/
/*  ss_effects_hiz.cpp                                                    */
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

#include "servers/rendering/renderer_rd/effects/ss_effects_hiz.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/effects/copy_effects.h"
#include "servers/rendering/renderer_rd/effects/ss_effects.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"

using namespace RendererRD;

namespace {

static DepthPyramidCacheEntry s_last_hiz_pyramid;
static DepthPyramidCacheEntry s_unified_hiz_cache;
static DepthPyramidCacheEntry s_first_look_hiz;
static DepthPyramidCacheEntry s_half_normal_cache;

static DepthPyramidCacheEntry::Scope _scope_from_context(const StringName &p_context) {
	if (p_context == RB_SCOPE_SSR) {
		return DepthPyramidCacheEntry::SCOPE_SSR;
	}
	if (p_context == RB_SCOPE_SSGI) {
		return DepthPyramidCacheEntry::SCOPE_SSGI;
	}
	if (p_context == RB_SCOPE_UNIFIED_HIZ) {
		return DepthPyramidCacheEntry::SCOPE_UNIFIED;
	}
	return DepthPyramidCacheEntry::SCOPE_NONE;
}

static StringName _context_from_scope(DepthPyramidCacheEntry::Scope p_scope) {
	if (p_scope == DepthPyramidCacheEntry::SCOPE_SSR) {
		return RB_SCOPE_SSR;
	}
	if (p_scope == DepthPyramidCacheEntry::SCOPE_SSGI) {
		return RB_SCOPE_SSGI;
	}
	if (p_scope == DepthPyramidCacheEntry::SCOPE_UNIFIED) {
		return RB_SCOPE_UNIFIED_HIZ;
	}
	return StringName();
}

static bool _can_reuse_cached_pyramid(const Ref<RenderSceneBuffersRD> &p_render_buffers, const DepthPyramidCacheEntry &p_wanted, StringName &r_context) {
	if (!s_last_hiz_pyramid.matches(p_wanted) || s_last_hiz_pyramid.scope == DepthPyramidCacheEntry::SCOPE_NONE) {
		return false;
	}
	const StringName cached_context = _context_from_scope(s_last_hiz_pyramid.scope);
	if (!p_render_buffers->has_texture(cached_context, RB_HIZ)) {
		return false;
	}
	if (p_wanted.half_size && !p_render_buffers->has_texture(cached_context, RB_NORMAL_ROUGHNESS)) {
		return false;
	}
	r_context = cached_context;
	return true;
}

static int32_t _odd_mode(const Size2i &p_parent_size, int32_t p_default, int32_t p_odd_w, int32_t p_odd_h, int32_t p_odd_wh) {
	const bool is_width_odd = p_parent_size.width > 1 && (p_parent_size.width % 2) != 0;
	const bool is_height_odd = p_parent_size.height > 1 && (p_parent_size.height % 2) != 0;
	if (is_width_odd && is_height_odd) {
		return p_odd_wh;
	}
	if (is_width_odd) {
		return p_odd_w;
	}
	if (is_height_odd) {
		return p_odd_h;
	}
	return p_default;
}

static bool _unified_texture_matches(const Ref<RenderSceneBuffersRD> &p_render_buffers, const Size2i &p_size, uint32_t p_view_count, uint32_t p_mipmaps) {
	if (!p_render_buffers->has_texture(RB_SCOPE_UNIFIED_HIZ, RB_HIZ)) {
		return false;
	}
	if (p_render_buffers->get_texture(RB_SCOPE_UNIFIED_HIZ, RB_HIZ).is_null()) {
		return false;
	}
	const RD::TextureFormat fmt = p_render_buffers->get_texture_format(RB_SCOPE_UNIFIED_HIZ, RB_HIZ);
	return fmt.format == RD::DATA_FORMAT_R32G32_SFLOAT &&
			fmt.width == (uint32_t)p_size.width &&
			fmt.height == (uint32_t)p_size.height &&
			fmt.array_layers == p_view_count &&
			fmt.mipmaps == p_mipmaps;
}

static DepthPyramidCacheEntry _make_unified_entry(const Ref<RenderSceneBuffersRD> &p_render_buffers, uint32_t p_mipmaps) {
	DepthPyramidCacheEntry entry;
	entry.frame = RSG::rasterizer ? RSG::rasterizer->get_frame_number() : UINT64_MAX;
	entry.buffers_ptr = reinterpret_cast<uintptr_t>(p_render_buffers.ptr());
	entry.view_count = p_render_buffers->get_view_count();
	entry.depth_slice0 = p_render_buffers->get_depth_texture(0);
	entry.size = p_render_buffers->get_internal_size();
	entry.mipmaps = p_mipmaps;
	entry.half_size = false;
	entry.valid = true;
	entry.scope = DepthPyramidCacheEntry::SCOPE_UNIFIED;
	return entry;
}

static bool _ss_effects_refresh_unified_hiz(Ref<RenderSceneBuffersRD> p_render_buffers) {
	SSEffects *ss_effects = SSEffects::get_singleton();
	if (!ss_effects || !SSEffects::is_unified_hiz_enabled()) {
		return false;
	}
	if (GLOBAL_GET_CACHED(bool, "rendering/occlusion_culling/unified_hiz_once_per_picture") && p_render_buffers->has_hiz_pyramid()) {
		const DepthPyramidCacheEntry wanted = _make_unified_entry(p_render_buffers, p_render_buffers->get_texture_format(RB_SCOPE_UNIFIED_HIZ, RB_HIZ).mipmaps);
		if (wanted.frame != UINT64_MAX && (s_first_look_hiz.matches(wanted) || s_unified_hiz_cache.matches(wanted))) {
			return true;
		}
	}
	return ss_effects->build_unified_hiz(p_render_buffers, true, true, p_render_buffers->gives_half_size_hiz() && GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_hiz_without_copy"));
}

} //namespace

void SSEffects::_register_hiz_callback(bool p_register) {
	RenderSceneBuffersRD::set_hiz_refresh_callback(p_register ? &_ss_effects_refresh_unified_hiz : nullptr);
}

bool SSEffects::is_unified_hiz_enabled() {
	static const bool env_disabled = OS::get_singleton() != nullptr &&
			OS::get_singleton()->get_environment("OPENCW_UNIFIED_HIZ").strip_edges() == "0";
	if (env_disabled) {
		return false;
	}
	return GLOBAL_GET_CACHED(bool, "rendering/occlusion/unified_hiz");
}

uint32_t SSEffects::_unified_hiz_mipmaps(const Size2i &p_size) {
	uint32_t cur_width = MAX(1, p_size.width);
	uint32_t cur_height = MAX(1, p_size.height);
	uint32_t mipmaps = 1;
	while (cur_width > 1 || cur_height > 1) {
		cur_width = MAX(1u, cur_width >> 1);
		cur_height = MAX(1u, cur_height >> 1);
		++mipmaps;
	}
	return mipmaps;
}

bool SSEffects::_dispatch_hiz_mip_chain(Ref<RenderSceneBuffersRD> p_render_buffers, const StringName &p_context, const Size2i &p_size, uint32_t p_mipmaps, bool p_half_size, bool p_minmax, RID p_nearest_sampler, bool p_from_depth) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL_V(uniform_set_cache, false);

	const uint32_t view_count = p_render_buffers->get_view_count();
	const int32_t dual_mode = p_minmax ? SCREEN_SPACE_REFLECTION_HIZ_MINMAX_DUAL : SCREEN_SPACE_REFLECTION_HIZ_DUAL;
	const int32_t def_mode = p_minmax ? SCREEN_SPACE_REFLECTION_HIZ_MINMAX_DEFAULT : SCREEN_SPACE_REFLECTION_HIZ_DEFAULT;
	const int32_t odd_w_mode = p_minmax ? SCREEN_SPACE_REFLECTION_HIZ_MINMAX_ODD_WIDTH : SCREEN_SPACE_REFLECTION_HIZ_ODD_WIDTH;
	const int32_t odd_h_mode = p_minmax ? SCREEN_SPACE_REFLECTION_HIZ_MINMAX_ODD_HEIGHT : SCREEN_SPACE_REFLECTION_HIZ_ODD_HEIGHT;
	const int32_t odd_wh_mode = p_minmax ? SCREEN_SPACE_REFLECTION_HIZ_MINMAX_ODD_WIDTH_AND_HEIGHT : SCREEN_SPACE_REFLECTION_HIZ_ODD_WIDTH_AND_HEIGHT;

	for (uint32_t v = 0; v < view_count; v++) {
		for (uint32_t m = 1; m < p_mipmaps; m++) {
			const bool from_depth = p_from_depth && m == 1;
			const int32_t first_mode = from_depth ? SCREEN_SPACE_REFLECTION_HIZ_FROM_DEPTH_DEFAULT - SCREEN_SPACE_REFLECTION_HIZ_MINMAX_DEFAULT : 0;
			ScreenSpaceReflectionHizPushConstant push_constant;
			push_constant.screen_size[0] = MAX(1, p_size.width >> m);
			push_constant.screen_size[1] = MAX(1, p_size.height >> m);
			push_constant.pad[0] = 0;
			push_constant.pad[1] = 0;

			RID source = (from_depth || (!p_minmax && !p_half_size && m == 1))
					? p_render_buffers->get_depth_texture(v)
					: p_render_buffers->get_texture_slice(p_context, RB_HIZ, v, m - 1);
			RID dest = p_render_buffers->get_texture_slice(p_context, RB_HIZ, v, m);
			if (source.is_null() || dest.is_null()) {
				return false;
			}

			const bool in_tail = p_minmax && !from_depth && m + 1 < p_mipmaps && push_constant.screen_size[0] <= 16 && push_constant.screen_size[1] <= 16;
			const bool in_tiles = p_from_depth && !from_depth && !in_tail && m + 3 < p_mipmaps;
			if (in_tail || in_tiles) {
				const int32_t tail_mode = in_tiles ? SCREEN_SPACE_REFLECTION_HIZ_MINMAX_TILES : SCREEN_SPACE_REFLECTION_HIZ_MINMAX_TAIL;
				const uint32_t tail_count = MIN(p_mipmaps - m, 4u);
				push_constant.pad[0] = int32_t(tail_count);
				RID dest2 = p_render_buffers->get_texture_slice(p_context, RB_HIZ, v, m + 1);
				RID dest3 = (tail_count >= 3u) ? p_render_buffers->get_texture_slice(p_context, RB_HIZ, v, m + 2) : dest;
				RID dest4 = (tail_count >= 4u) ? p_render_buffers->get_texture_slice(p_context, RB_HIZ, v, m + 3) : dest;
				RID hiz_shader = ssr.hiz_shader.version_get_shader(ssr.hiz_shader_version, tail_mode);
				RID hiz_pipeline = ssr.hiz_pipelines[tail_mode].get_rid();
				if (dest2.is_null() || dest3.is_null() || dest4.is_null() || hiz_shader.is_null() || hiz_pipeline.is_null() || !RD::get_singleton()->compute_pipeline_is_valid(hiz_pipeline)) {
					return false;
				}
				RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, p_nearest_sampler, source);
				RD::Uniform u_dest(RD::UNIFORM_TYPE_IMAGE, 1, dest);
				RD::Uniform u_dest2(RD::UNIFORM_TYPE_IMAGE, 2, dest2);
				RD::Uniform u_dest3(RD::UNIFORM_TYPE_IMAGE, 3, dest3);
				RD::Uniform u_dest4(RD::UNIFORM_TYPE_IMAGE, 4, dest4);
				const RID uniform_set = uniform_set_cache->get_cache(hiz_shader, 0, u_source, u_dest, u_dest2, u_dest3, u_dest4);
				if (uniform_set.is_null()) {
					return false;
				}
				RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
				RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, hiz_pipeline);
				RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set, 0);
				RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
				RD::get_singleton()->compute_list_dispatch(compute_list, in_tiles ? MAX(1, p_size.width >> (m + 3)) : 1, in_tiles ? MAX(1, p_size.height >> (m + 3)) : 1, 1);
				RD::get_singleton()->compute_list_end();
				m += tail_count - 1u;
				continue;
			}

			const Size2i src_size = RD::get_singleton()->texture_size(source);

			if (m + 1 < p_mipmaps && src_size.width >= 4 && src_size.height >= 4 && (src_size.width & 3) == 0 && (src_size.height & 3) == 0) {
				RID dest2 = p_render_buffers->get_texture_slice(p_context, RB_HIZ, v, m + 1);
				RID hiz_shader = ssr.hiz_shader.version_get_shader(ssr.hiz_shader_version, first_mode + dual_mode);
				RID hiz_pipeline = ssr.hiz_pipelines[first_mode + dual_mode].get_rid();
				if (dest2.is_null() || hiz_shader.is_null() || hiz_pipeline.is_null() || !RD::get_singleton()->compute_pipeline_is_valid(hiz_pipeline)) {
					return false;
				}
				RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, p_nearest_sampler, source);
				RD::Uniform u_dest(RD::UNIFORM_TYPE_IMAGE, 1, dest);
				RD::Uniform u_dest2(RD::UNIFORM_TYPE_IMAGE, 2, dest2);
				const RID uniform_set = uniform_set_cache->get_cache(hiz_shader, 0, u_source, u_dest, u_dest2);
				if (uniform_set.is_null()) {
					return false;
				}
				RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
				RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, hiz_pipeline);
				RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set, 0);
				RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
				RD::get_singleton()->compute_list_dispatch(compute_list, (push_constant.screen_size[0] + 15) / 16, (push_constant.screen_size[1] + 15) / 16, 1);
				RD::get_singleton()->compute_list_end();
				m++;
				continue;
			}

			const int32_t hiz_mode = first_mode + _odd_mode(src_size, def_mode, odd_w_mode, odd_h_mode, odd_wh_mode);
			RID hiz_shader = ssr.hiz_shader.version_get_shader(ssr.hiz_shader_version, hiz_mode);
			RID hiz_pipeline = ssr.hiz_pipelines[hiz_mode].get_rid();
			if (hiz_shader.is_null() || hiz_pipeline.is_null() || !RD::get_singleton()->compute_pipeline_is_valid(hiz_pipeline)) {
				return false;
			}
			RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, p_nearest_sampler, source);
			RD::Uniform u_dest(RD::UNIFORM_TYPE_IMAGE, 1, dest);
			const RID uniform_set = uniform_set_cache->get_cache(hiz_shader, 0, u_source, u_dest);
			if (uniform_set.is_null()) {
				return false;
			}

			RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, hiz_pipeline);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set, 0);
			RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, push_constant.screen_size[0], push_constant.screen_size[1], 1);
			RD::get_singleton()->compute_list_end();
		}
	}
	return true;
}

void SSEffects::_ensure_unified_half_normal_roughness(Ref<RenderSceneBuffersRD> p_render_buffers, const Size2i &p_size, const RID *p_normal_roughness_slices, RID p_nearest_sampler, bool p_write_depth, const char *p_label) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	ERR_FAIL_NULL(p_normal_roughness_slices);

	const uint32_t view_count = p_render_buffers->get_view_count();
	DepthPyramidCacheEntry wanted;
	wanted.frame = RSG::rasterizer ? RSG::rasterizer->get_frame_number() : UINT64_MAX;
	wanted.buffers_ptr = reinterpret_cast<uintptr_t>(p_render_buffers.ptr());
	wanted.view_count = view_count;
	wanted.depth_slice0 = view_count > 0 ? p_render_buffers->get_depth_texture(0) : RID();
	wanted.normal_slice0 = view_count > 0 ? p_normal_roughness_slices[0] : RID();
	wanted.size = p_size;
	wanted.mipmaps = 1;
	wanted.half_size = true;
	wanted.valid = true;
	wanted.scope = DepthPyramidCacheEntry::SCOPE_UNIFIED;

	if (wanted.frame != UINT64_MAX && s_half_normal_cache.matches(wanted) && p_render_buffers->has_texture(RB_SCOPE_UNIFIED_HIZ, RB_NORMAL_ROUGHNESS)) {
		return;
	}

	if (!p_render_buffers->has_texture(RB_SCOPE_UNIFIED_HIZ, RB_NORMAL_ROUGHNESS)) {
		p_render_buffers->create_texture(RB_SCOPE_UNIFIED_HIZ, RB_NORMAL_ROUGHNESS, RD::DATA_FORMAT_R8G8B8A8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, p_size, view_count);
	}

	RD::get_singleton()->draw_command_begin_label(vformat("%s Normal Downsample", p_label).utf8().span());
	for (uint32_t v = 0; v < view_count; v++) {
		ScreenSpaceReflectionDownsamplePushConstant push_constant;
		push_constant.screen_size[0] = p_size.width;
		push_constant.screen_size[1] = p_size.height;
		push_constant.pad[0] = 0;
		push_constant.pad[1] = 0;

		RID source_depth_texture = p_render_buffers->get_depth_texture(v);
		RID dest_normal_roughness_texture = p_render_buffers->get_texture_slice(RB_SCOPE_UNIFIED_HIZ, RB_NORMAL_ROUGHNESS, v, 0);

		const int32_t downsample_mode = _odd_mode(
												RD::get_singleton()->texture_size(source_depth_texture),
												SCREEN_SPACE_REFLECTION_DOWNSAMPLE_DEFAULT,
												SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_WIDTH,
												SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_HEIGHT,
												SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_WIDTH_AND_HEIGHT) +
				(p_write_depth ? SCREEN_SPACE_REFLECTION_DOWNSAMPLE_MINMAX_DEFAULT : SCREEN_SPACE_REFLECTION_DOWNSAMPLE_NORMAL_ONLY_DEFAULT);
		RID downsample_shader = ssr.downsample_shader.version_get_shader(ssr.downsample_shader_version, downsample_mode);

		RD::Uniform u_source_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, p_nearest_sampler, source_depth_texture);
		RD::Uniform u_source_normal_roughness(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, p_nearest_sampler, p_normal_roughness_slices[v]);
		RD::Uniform u_dest_normal_roughness(RD::UNIFORM_TYPE_IMAGE, 3, dest_normal_roughness_texture);

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssr.downsample_pipelines[downsample_mode].get_rid());
		if (p_write_depth) {
			RD::Uniform u_dest_depth(RD::UNIFORM_TYPE_IMAGE, 2, p_render_buffers->get_texture_slice(RB_SCOPE_UNIFIED_HIZ, RB_HIZ, v, 1));
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(downsample_shader, 0, u_source_depth, u_source_normal_roughness, u_dest_depth, u_dest_normal_roughness), 0);
		} else {
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(downsample_shader, 0, u_source_depth, u_source_normal_roughness, u_dest_normal_roughness), 0);
		}
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, push_constant.screen_size[0], push_constant.screen_size[1], 1);
		RD::get_singleton()->compute_list_end();
	}
	RD::get_singleton()->draw_command_end_label();

	if (wanted.frame != UINT64_MAX) {
		s_half_normal_cache = wanted;
	}
}

bool SSEffects::build_unified_hiz(Ref<RenderSceneBuffersRD> p_render_buffers, bool p_force_rebuild, bool p_depth_is_finished, bool p_without_full_size) {
	if (!is_unified_hiz_enabled() || p_render_buffers.is_null() || !p_render_buffers->has_depth_texture()) {
		return false;
	}

	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL_V(uniform_set_cache, false);
	ERR_FAIL_NULL_V(material_storage, false);

	const Size2i size = p_render_buffers->get_internal_size();
	const uint32_t view_count = p_render_buffers->get_view_count();
	if (size.width <= 0 || size.height <= 0 || view_count == 0) {
		return false;
	}

	const uint32_t mipmaps = _unified_hiz_mipmaps(size);
	DepthPyramidCacheEntry wanted = _make_unified_entry(p_render_buffers, mipmaps);

	if (!p_force_rebuild && wanted.frame != UINT64_MAX && s_unified_hiz_cache.matches(wanted) && p_render_buffers->has_full_size_hiz() && p_render_buffers->has_texture(RB_SCOPE_UNIFIED_HIZ, RB_HIZ)) {
		return true;
	}

	auto invalidate_unified_cache = [&]() {
		p_render_buffers->set_hiz_metadata(Size2i(), 0, 0, false, false);
		const uintptr_t buffers_ptr = reinterpret_cast<uintptr_t>(p_render_buffers.ptr());
		if (s_unified_hiz_cache.buffers_ptr == buffers_ptr) {
			s_unified_hiz_cache.valid = false;
		}
		if (s_first_look_hiz.buffers_ptr == buffers_ptr) {
			s_first_look_hiz.valid = false;
		}
		if (s_half_normal_cache.buffers_ptr == buffers_ptr) {
			s_half_normal_cache.valid = false;
		}
	};

	if (p_force_rebuild) {
		s_half_normal_cache.valid = false;
	}

	const bool gives_half_size = GLOBAL_GET_CACHED(bool, "rendering/occlusion_culling/unified_hiz_half_size");
	if (!_unified_texture_matches(p_render_buffers, size, view_count, mipmaps) || p_render_buffers->gives_half_size_hiz() != (gives_half_size && mipmaps > 1)) {
		p_render_buffers->clear_context(RB_SCOPE_UNIFIED_HIZ);
		const RID created = p_render_buffers->create_texture(RB_SCOPE_UNIFIED_HIZ, RB_HIZ, RD::DATA_FORMAT_R32G32_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, size, view_count, mipmaps);
		if (created.is_null()) {
			invalidate_unified_cache();
			return false;
		}
	}

	const RID depth0 = p_render_buffers->get_depth_texture(0);
	if (depth0.is_null()) {
		invalidate_unified_cache();
		return false;
	}

	const bool from_depth = p_without_full_size && mipmaps > 1 && RD::get_singleton()->texture_size(depth0) == size;
	RID copy_shader = ssr.hiz_shader.version_get_shader(ssr.hiz_shader_version, SCREEN_SPACE_REFLECTION_HIZ_MINMAX_COPY);
	if (!from_depth && (copy_shader.is_null() || ssr.hiz_pipelines[SCREEN_SPACE_REFLECTION_HIZ_MINMAX_COPY].get_rid().is_null())) {
		invalidate_unified_cache();
		return false;
	}

	for (uint32_t v = 0; v < view_count; v++) {
		if (p_render_buffers->get_depth_texture(v).is_null()) {
			invalidate_unified_cache();
			return false;
		}
		const uint32_t first_mip = from_depth ? 1u : 0u;
		for (uint32_t m = first_mip; m < mipmaps; m++) {
			if (p_render_buffers->get_texture_slice(RB_SCOPE_UNIFIED_HIZ, RB_HIZ, v, m).is_null()) {
				invalidate_unified_cache();
				return false;
			}
		}
	}

	RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	RENDER_TIMESTAMP("Unified HI-Z");
	RD::get_singleton()->draw_command_begin_label("Unified HI-Z");

	for (uint32_t v = 0; v < view_count && !from_depth; v++) {
		ScreenSpaceReflectionHizPushConstant push_constant;
		push_constant.screen_size[0] = size.width;
		push_constant.screen_size[1] = size.height;
		push_constant.pad[0] = 0;
		push_constant.pad[1] = 0;

		RID src_depth = p_render_buffers->get_depth_texture(v);
		RID dst_mip0 = p_render_buffers->get_texture_slice(RB_SCOPE_UNIFIED_HIZ, RB_HIZ, v, 0);
		RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, nearest_sampler, src_depth);
		RD::Uniform u_dest(RD::UNIFORM_TYPE_IMAGE, 1, dst_mip0);
		const RID copy_pipeline = ssr.hiz_pipelines[SCREEN_SPACE_REFLECTION_HIZ_MINMAX_COPY].get_rid();
		const RID copy_uniform_set = uniform_set_cache->get_cache(copy_shader, 0, u_source, u_dest);
		if (copy_pipeline.is_null() || !RD::get_singleton()->compute_pipeline_is_valid(copy_pipeline) || copy_uniform_set.is_null()) {
			RD::get_singleton()->draw_command_end_label();
			invalidate_unified_cache();
			return false;
		}

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, copy_pipeline);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, copy_uniform_set, 0);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, size.width, size.height, 1);
		RD::get_singleton()->compute_list_end();
	}

	const bool mip_chain_ok = _dispatch_hiz_mip_chain(p_render_buffers, RB_SCOPE_UNIFIED_HIZ, size, mipmaps, false, true, nearest_sampler, from_depth);

	RD::get_singleton()->draw_command_end_label();

	if (!mip_chain_ok) {
		invalidate_unified_cache();
		return false;
	}

	p_render_buffers->set_hiz_metadata(size, mipmaps, view_count, !from_depth, gives_half_size);
	wanted.valid = p_depth_is_finished && !from_depth;
	if (wanted.frame != UINT64_MAX) {
		s_unified_hiz_cache = wanted;
		s_first_look_hiz = wanted;
		s_first_look_hiz.valid = !p_depth_is_finished;
	}
	return true;
}

void SSEffects::_build_legacy_depth_pyramid_mip0(Ref<RenderSceneBuffersRD> p_render_buffers, const StringName &p_context, const Size2i &p_size, bool p_half_size, const RID *p_normal_roughness_slices, RendererRD::CopyEffects &p_copy_effects, RID p_nearest_sampler, const char *p_label) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	const uint32_t view_count = p_render_buffers->get_view_count();

	if (p_half_size) {
		RD::get_singleton()->draw_command_begin_label(vformat("%s Downsample", p_label).utf8().span());
		for (uint32_t v = 0; v < view_count; v++) {
			ScreenSpaceReflectionDownsamplePushConstant push_constant;
			push_constant.screen_size[0] = p_size.width;
			push_constant.screen_size[1] = p_size.height;
			push_constant.pad[0] = 0;
			push_constant.pad[1] = 0;

			RID source_depth_texture = p_render_buffers->get_depth_texture(v);
			RID dest_depth_texture = p_render_buffers->get_texture_slice(p_context, RB_HIZ, v, 0);
			RID dest_normal_roughness_texture = p_render_buffers->get_texture_slice(p_context, RB_NORMAL_ROUGHNESS, v, 0);

			const int32_t downsample_mode = _odd_mode(
					RD::get_singleton()->texture_size(source_depth_texture),
					SCREEN_SPACE_REFLECTION_DOWNSAMPLE_DEFAULT,
					SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_WIDTH,
					SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_HEIGHT,
					SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_WIDTH_AND_HEIGHT);
			RID downsample_shader = ssr.downsample_shader.version_get_shader(ssr.downsample_shader_version, downsample_mode);

			RD::Uniform u_source_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, p_nearest_sampler, source_depth_texture);
			RD::Uniform u_source_normal_roughness(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, p_nearest_sampler, p_normal_roughness_slices[v]);
			RD::Uniform u_dest_depth(RD::UNIFORM_TYPE_IMAGE, 2, dest_depth_texture);
			RD::Uniform u_dest_normal_roughness(RD::UNIFORM_TYPE_IMAGE, 3, dest_normal_roughness_texture);

			RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssr.downsample_pipelines[downsample_mode].get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(downsample_shader, 0, u_source_depth, u_source_normal_roughness, u_dest_depth, u_dest_normal_roughness), 0);
			RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, push_constant.screen_size[0], push_constant.screen_size[1], 1);
			RD::get_singleton()->compute_list_end();
		}
		RD::get_singleton()->draw_command_end_label();
	} else {
		RD::get_singleton()->draw_command_begin_label(vformat("%s Copy Depth", p_label).utf8().span());
		for (uint32_t v = 0; v < view_count; v++) {
			RID src_texture = p_render_buffers->get_depth_texture(v);
			RID dest_texture = p_render_buffers->get_texture_slice(p_context, RB_HIZ, v, 0);
			p_copy_effects.copy_depth_to_rect(src_texture, dest_texture, Rect2i(Vector2i(), p_size));
		}
		RD::get_singleton()->draw_command_end_label();
	}
}

DepthPyramidBinding SSEffects::_build_depth_pyramid(Ref<RenderSceneBuffersRD> p_render_buffers, const StringName &p_context, const Size2i &p_size, uint32_t p_mipmaps, bool p_half_size, const RID *p_normal_roughness_slices, RendererRD::CopyEffects &p_copy_effects, const char *p_label) {
	DepthPyramidBinding binding;
	binding.hiz_scope = p_context;
	binding.normal_scope = p_context;
	binding.hiz_base_mip = 0;

	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL_V(material_storage, binding);

	RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	const uint32_t all_mips = _unified_hiz_mipmaps(p_render_buffers->get_internal_size());
	const bool share_first_look = p_half_size && p_context == RB_SCOPE_SSR && is_unified_hiz_enabled() && GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_reflections_share_hiz") &&
			s_first_look_hiz.frame != UINT64_MAX && s_first_look_hiz.matches(_make_unified_entry(p_render_buffers, all_mips)) && p_render_buffers->has_texture(RB_SCOPE_UNIFIED_HIZ, RB_HIZ);
	if (share_first_look || (is_unified_hiz_enabled() && build_unified_hiz(p_render_buffers, false))) {
		const uint32_t unified_mips = all_mips;
		const uint32_t base_mip = (p_half_size && unified_mips > 1) ? 1u : 0u;
		if (unified_mips >= base_mip + p_mipmaps &&
				p_render_buffers->get_texture_slice_size(RB_SCOPE_UNIFIED_HIZ, RB_HIZ, base_mip) == p_size) {
			if (p_half_size) {
				_ensure_unified_half_normal_roughness(p_render_buffers, p_size, p_normal_roughness_slices, nearest_sampler, share_first_look, p_label);
			}
			binding.hiz_scope = RB_SCOPE_UNIFIED_HIZ;
			binding.normal_scope = RB_SCOPE_UNIFIED_HIZ;
			binding.hiz_base_mip = base_mip;
			return binding;
		}
	}

	const uint32_t view_count = p_render_buffers->get_view_count();
	DepthPyramidCacheEntry wanted;
	wanted.frame = RSG::rasterizer ? RSG::rasterizer->get_frame_number() : UINT64_MAX;
	wanted.buffers_ptr = reinterpret_cast<uintptr_t>(p_render_buffers.ptr());
	wanted.view_count = view_count;
	wanted.depth_slice0 = view_count > 0 ? p_render_buffers->get_depth_texture(0) : RID();
	wanted.normal_slice0 = (p_half_size && view_count > 0 && p_normal_roughness_slices != nullptr) ? p_normal_roughness_slices[0] : RID();
	wanted.size = p_size;
	wanted.mipmaps = p_mipmaps;
	wanted.half_size = p_half_size;
	wanted.valid = true;

	const DepthPyramidCacheEntry::Scope req_scope = _scope_from_context(p_context);
	StringName cached_context;
	if (req_scope != DepthPyramidCacheEntry::SCOPE_NONE && wanted.frame != UINT64_MAX && _can_reuse_cached_pyramid(p_render_buffers, wanted, cached_context)) {
		binding.hiz_scope = cached_context;
		binding.normal_scope = cached_context;
		return binding;
	}

	if (!p_render_buffers->has_texture(p_context, RB_HIZ)) {
		p_render_buffers->create_texture(p_context, RB_HIZ, RD::DATA_FORMAT_R32_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, p_size, view_count, p_mipmaps);
	}
	if (p_half_size && !p_render_buffers->has_texture(p_context, RB_NORMAL_ROUGHNESS)) {
		p_render_buffers->create_texture(p_context, RB_NORMAL_ROUGHNESS, RD::DATA_FORMAT_R8G8B8A8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, p_size, view_count);
	}

	_build_legacy_depth_pyramid_mip0(p_render_buffers, p_context, p_size, p_half_size, p_normal_roughness_slices, p_copy_effects, nearest_sampler, p_label);

	RENDER_TIMESTAMP(vformat("%s HI-Z", p_label));
	RD::get_singleton()->draw_command_begin_label(vformat("%s HI-Z", p_label).utf8().span());
	const bool mip_chain_ok = _dispatch_hiz_mip_chain(p_render_buffers, p_context, p_size, p_mipmaps, p_half_size, false, nearest_sampler);
	RD::get_singleton()->draw_command_end_label();

	if (!mip_chain_ok) {
		if (s_last_hiz_pyramid.buffers_ptr == reinterpret_cast<uintptr_t>(p_render_buffers.ptr())) {
			s_last_hiz_pyramid.valid = false;
		}
		return DepthPyramidBinding{};
	}

	if (req_scope != DepthPyramidCacheEntry::SCOPE_NONE && wanted.frame != UINT64_MAX) {
		wanted.scope = req_scope;
		s_last_hiz_pyramid = wanted;
	}
	return binding;
}
