/**************************************************************************/
/*  cas.cpp                                                               */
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

#include "cas.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

CAS::CAS() {
	Vector<String> cas_modes;
	cas_modes.push_back("\n#define MODE_SHARPEN\n");
	cas_modes.push_back("\n#define MODE_SCALE\n");
	cas_shader.initialize(cas_modes);

	shader_version = cas_shader.version_create();
	for (int i = 0; i < CAS_MODE_MAX; i++) {
		pipelines[i].create_compute_pipeline(cas_shader.version_get_shader(shader_version, i));
	}
}

CAS::~CAS() {
	for (int i = 0; i < CAS_MODE_MAX; i++) {
		pipelines[i].free();
	}
	cas_shader.version_free(shader_version);
}

bool CAS::supports_sizes(const Size2i &p_source_size, const Size2i &p_dest_size) {
	if (p_source_size.x <= 0 || p_source_size.y <= 0 || p_source_size.x > p_dest_size.x || p_source_size.y > p_dest_size.y) {
		return false;
	}
	return int64_t(p_dest_size.x) * int64_t(p_dest_size.y) <= int64_t(p_source_size.x) * int64_t(p_source_size.y) * 4;
}

void CAS::process(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_source_rd_texture, RID p_destination_texture) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	RD::TextureFormat source_format = RD::get_singleton()->texture_get_format(p_source_rd_texture);
	Size2i source_size = Size2i(source_format.width, source_format.height);
	Size2i dest_size = p_render_buffers->get_target_size();

	CASMode mode = source_size == dest_size ? CAS_MODE_SHARPEN : CAS_MODE_SCALE;

	CASPushConstant push_constant;
	memset(&push_constant, 0, sizeof(CASPushConstant));
	push_constant.source_size[0] = source_size.x;
	push_constant.source_size[1] = source_size.y;
	push_constant.dest_size[0] = dest_size.x;
	push_constant.dest_size[1] = dest_size.y;
	push_constant.sharpness = CLAMP(GLOBAL_GET_CACHED(float, "rendering/anti_aliasing/cas/sharpness"), 0.0f, 1.0f);
	push_constant.amount = CLAMP(GLOBAL_GET_CACHED(float, "rendering/anti_aliasing/cas/amount"), 0.0f, 1.0f);

	RID shader = cas_shader.version_get_shader(shader_version, mode);
	ERR_FAIL_COND(shader.is_null());

	RID default_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, { default_sampler, p_source_rd_texture });
	RD::Uniform u_destination(RD::UNIFORM_TYPE_IMAGE, 0, { p_destination_texture });

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, pipelines[mode].get_rid());
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_source), 0);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_destination), 1);
	RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(CASPushConstant));
	RD::get_singleton()->compute_list_dispatch(compute_list, (dest_size.x + 15) / 16, (dest_size.y + 15) / 16, 1);
	RD::get_singleton()->compute_list_end();
}
