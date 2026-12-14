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

static DepthPyramidCacheEntry::Scope _scope_from_context(const StringName &p_context) {
	if (p_context == RB_SCOPE_SSR) {
		return DepthPyramidCacheEntry::SCOPE_SSR;
	}
	if (p_context == RB_SCOPE_SSGI) {
		return DepthPyramidCacheEntry::SCOPE_SSGI;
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
	const bool is_width_odd = (p_parent_size.width % 2) != 0;
	const bool is_height_odd = (p_parent_size.height % 2) != 0;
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

} //namespace

StringName SSEffects::_build_depth_pyramid(Ref<RenderSceneBuffersRD> p_render_buffers, const StringName &p_context, const Size2i &p_size, uint32_t p_mipmaps, bool p_half_size, const RID *p_normal_roughness_slices, RendererRD::CopyEffects &p_copy_effects, const char *p_label) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL_V(uniform_set_cache, p_context);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL_V(material_storage, p_context);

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
		return cached_context;
	}

	RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	if (p_half_size) {
		RD::get_singleton()->draw_command_begin_label(vformat("%s Downsample", p_label).utf8().span());
		for (uint32_t v = 0; v < view_count; v++) {
			ScreenSpaceReflectionDownsamplePushConstant push_constant;
			push_constant.screen_size[0] = p_size.width;
			push_constant.screen_size[1] = p_size.height;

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

			RD::Uniform u_source_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest_sampler, source_depth_texture });
			RD::Uniform u_source_normal_roughness(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>{ nearest_sampler, p_normal_roughness_slices[v] });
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

	RENDER_TIMESTAMP(vformat("%s HI-Z", p_label));
	RD::get_singleton()->draw_command_begin_label(vformat("%s HI-Z", p_label).utf8().span());

	for (uint32_t v = 0; v < view_count; v++) {
		for (uint32_t m = 1; m < p_mipmaps; m++) {
			ScreenSpaceReflectionHizPushConstant push_constant;
			push_constant.screen_size[0] = MAX(1, p_size.width >> m);
			push_constant.screen_size[1] = MAX(1, p_size.height >> m);

			RID source = (!p_half_size && m == 1)
					? p_render_buffers->get_depth_texture(v)
					: p_render_buffers->get_texture_slice(p_context, RB_HIZ, v, m - 1);
			RID dest = p_render_buffers->get_texture_slice(p_context, RB_HIZ, v, m);
			const Size2i src_size = RD::get_singleton()->texture_size(source);

			if (m + 1 < p_mipmaps && src_size.width >= 4 && src_size.height >= 4 && (src_size.width & 3) == 0 && (src_size.height & 3) == 0) {
				RID dest2 = p_render_buffers->get_texture_slice(p_context, RB_HIZ, v, m + 1);
				RID hiz_shader = ssr.hiz_shader.version_get_shader(ssr.hiz_shader_version, SCREEN_SPACE_REFLECTION_HIZ_DUAL);
				RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest_sampler, source });
				RD::Uniform u_dest(RD::UNIFORM_TYPE_IMAGE, 1, dest);
				RD::Uniform u_dest2(RD::UNIFORM_TYPE_IMAGE, 2, dest2);
				RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
				RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssr.hiz_pipelines[SCREEN_SPACE_REFLECTION_HIZ_DUAL].get_rid());
				RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(hiz_shader, 0, u_source, u_dest, u_dest2), 0);
				RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
				RD::get_singleton()->compute_list_dispatch(compute_list, (push_constant.screen_size[0] + 15) / 16, (push_constant.screen_size[1] + 15) / 16, 1);
				RD::get_singleton()->compute_list_end();
				m++;
				continue;
			}

			const int32_t hiz_mode = _odd_mode(
					src_size,
					SCREEN_SPACE_REFLECTION_HIZ_DEFAULT,
					SCREEN_SPACE_REFLECTION_HIZ_ODD_WIDTH,
					SCREEN_SPACE_REFLECTION_HIZ_ODD_HEIGHT,
					SCREEN_SPACE_REFLECTION_HIZ_ODD_WIDTH_AND_HEIGHT);
			RID hiz_shader = ssr.hiz_shader.version_get_shader(ssr.hiz_shader_version, hiz_mode);

			RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>{ nearest_sampler, source });
			RD::Uniform u_dest(RD::UNIFORM_TYPE_IMAGE, 1, dest);

			RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssr.hiz_pipelines[hiz_mode].get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(hiz_shader, 0, u_source, u_dest), 0);
			RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, push_constant.screen_size[0], push_constant.screen_size[1], 1);
			RD::get_singleton()->compute_list_end();
		}
	}

	RD::get_singleton()->draw_command_end_label();

	if (req_scope != DepthPyramidCacheEntry::SCOPE_NONE && wanted.frame != UINT64_MAX) {
		wanted.scope = req_scope;
		s_last_hiz_pyramid = wanted;
	}
	return p_context;
}
