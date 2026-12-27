/**************************************************************************/
/*  render_scene_buffers_rd_hiz.cpp                                       */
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

#include "render_scene_buffers_rd.h"

#include "core/object/class_db.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"

namespace {
static RenderSceneBuffersRD::HiZRefreshCallback s_hiz_refresh_callback = nullptr;
}

void RenderSceneBuffersRD::set_hiz_refresh_callback(HiZRefreshCallback p_callback) {
	s_hiz_refresh_callback = p_callback;
}

void RenderSceneBuffersRD::_bind_hiz_methods() {
	ClassDB::bind_method(D_METHOD("has_hiz_pyramid"), &RenderSceneBuffersRD::has_hiz_pyramid);
	ClassDB::bind_method(D_METHOD("get_hiz_texture", "view"), &RenderSceneBuffersRD::get_hiz_texture, DEFVAL(0));
	ClassDB::bind_method(D_METHOD("get_hiz_size"), &RenderSceneBuffersRD::get_hiz_size);
	ClassDB::bind_method(D_METHOD("get_hiz_mipmaps"), &RenderSceneBuffersRD::get_hiz_mipmaps);
	ClassDB::bind_method(D_METHOD("get_hiz_prev_view_proj", "view"), &RenderSceneBuffersRD::get_hiz_prev_view_proj, DEFVAL(0));
	ClassDB::bind_method(D_METHOD("refresh_unified_hiz"), &RenderSceneBuffersRD::refresh_unified_hiz);
}

void RenderSceneBuffersRD::_reset_hiz_metadata() {
	hiz_valid = false;
	hiz_has_full_size = false;
	hiz_first_mipmap = 0;
	hiz_size = Size2i(0, 0);
	hiz_mipmaps = 0;
	hiz_view_count = 0;
}

bool RenderSceneBuffersRD::has_depth_texture() {
	if (render_target.is_null()) {
		return false;
	}

	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();
	RID depth = texture_storage->render_target_get_override_depth(render_target);
	if (depth.is_valid()) {
		return true;
	}
	return has_texture(RB_SCOPE_BUFFERS, RB_TEX_DEPTH);
}

RID RenderSceneBuffersRD::get_depth_texture() {
	if (render_target.is_null()) {
		return RID();
	}

	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();
	RID depth = texture_storage->render_target_get_override_depth(render_target);
	if (depth.is_valid()) {
		return depth;
	}
	return get_texture(RB_SCOPE_BUFFERS, RB_TEX_DEPTH);
}

RID RenderSceneBuffersRD::get_depth_texture(const uint32_t p_layer) {
	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();
	RID depth_slice = texture_storage->render_target_get_override_depth_slice(render_target, p_layer);
	if (depth_slice.is_valid()) {
		return depth_slice;
	}
	return get_texture_slice(RB_SCOPE_BUFFERS, RB_TEX_DEPTH, p_layer, 0);
}

bool RenderSceneBuffersRD::has_hiz_pyramid() const {
	return hiz_valid && hiz_mipmaps > 0 && has_texture(RB_SCOPE_UNIFIED_HIZ, RB_TEX_HIZ);
}

RID RenderSceneBuffersRD::get_hiz_texture(uint32_t p_view) {
	if (!has_hiz_pyramid() || p_view >= hiz_view_count) {
		return RID();
	}
	return get_texture_slice(RB_SCOPE_UNIFIED_HIZ, RB_TEX_HIZ, p_view, hiz_first_mipmap, 1, hiz_mipmaps - hiz_first_mipmap);
}

Projection RenderSceneBuffersRD::get_hiz_prev_view_proj(uint32_t p_view) const {
	if (p_view >= HIZ_MAX_VIEWS) {
		return Projection();
	}
	return hiz_prev_view_proj[p_view];
}

void RenderSceneBuffersRD::set_hiz_metadata(const Size2i &p_size, uint32_t p_mipmaps, uint32_t p_view_count, bool p_has_full_size, bool p_give_half_size) {
	hiz_size = p_size;
	hiz_mipmaps = p_mipmaps;
	hiz_view_count = p_view_count;
	hiz_first_mipmap = p_give_half_size && p_mipmaps > 1 ? 1 : 0;
	hiz_has_full_size = p_has_full_size;
	hiz_valid = p_has_full_size || hiz_first_mipmap > 0;
}

void RenderSceneBuffersRD::set_hiz_prev_view_proj(uint32_t p_view, const Projection &p_view_proj) {
	if (p_view < HIZ_MAX_VIEWS) {
		hiz_prev_view_proj[p_view] = p_view_proj;
	}
}

bool RenderSceneBuffersRD::refresh_unified_hiz() {
	if (s_hiz_refresh_callback == nullptr) {
		return false;
	}
	return s_hiz_refresh_callback(Ref<RenderSceneBuffersRD>(this));
}
