/**************************************************************************/
/*  ray_scene_pbr.cpp                                                     */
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

#include "servers/rendering/renderer_rd/environment/ray_scene.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"

using namespace RendererRD;

static float _pbr_param_float(const Variant &p_value, float p_default) {
	return (p_value.get_type() == Variant::FLOAT || p_value.get_type() == Variant::INT) ? float(p_value) : p_default;
}

uint32_t RayScene::pack_material_pbr(float p_roughness, float p_metallic, float p_f0) {
	const uint32_t r = uint32_t(CLAMP(p_roughness, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
	const uint32_t m = uint32_t(CLAMP(p_metallic, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
	const uint32_t f = uint32_t(CLAMP(p_f0 * 4.0f, 0.0f, 1.0f) * 255.0f + 0.5f) & 0xFFu;
	return r | (m << 8u) | (f << 16u) | (1u << 24u);
}

uint32_t RayScene::pack_declared_material_pbr(RID p_material) {
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	float pbr_roughness = _pbr_param_float(material_storage->material_get_declared_param(p_material, SNAME("specular_roughness")), -1.0f);
	if (pbr_roughness < 0.0f) {
		pbr_roughness = _pbr_param_float(material_storage->material_get_declared_param(p_material, SNAME("roughness")), 0.7f);
	}
	float pbr_metallic = _pbr_param_float(material_storage->material_get_declared_param(p_material, SNAME("base_metalness")), -1.0f);
	if (pbr_metallic < 0.0f) {
		pbr_metallic = _pbr_param_float(material_storage->material_get_declared_param(p_material, SNAME("metallic")), 0.0f);
	}
	float pbr_f0 = 0.04f;
	const float spec_ior = _pbr_param_float(material_storage->material_get_declared_param(p_material, SNAME("specular_ior")), -1.0f);
	if (spec_ior > 1.0f) {
		const float k = (spec_ior - 1.0f) / (spec_ior + 1.0f);
		const float spec_w = CLAMP(_pbr_param_float(material_storage->material_get_declared_param(p_material, SNAME("specular_weight")), 1.0f), 0.0f, 1.0f);
		pbr_f0 = CLAMP(k * k * spec_w, 0.0f, 0.25f);
	} else {
		const float spec = CLAMP(_pbr_param_float(material_storage->material_get_declared_param(p_material, SNAME("specular")), 0.5f), 0.0f, 1.0f);
		pbr_f0 = CLAMP(0.16f * spec * spec, 0.0f, 0.25f);
	}
	return pack_material_pbr(pbr_roughness, pbr_metallic, pbr_f0);
}

void RayScene::_warn_albedo_fallback(RID p_material, RID p_texture, RID p_mesh, uint32_t p_surface) {
	if (albedo_fallback_warned.has(p_material)) {
		return;
	}
	albedo_fallback_warned.insert(p_material);
	WARN_PRINT(vformat("Ray scene: a material without gi_albedo takes the texture-mean albedo fallback (mesh \"%s\", surface %d, texture \"%s\").", MeshStorage::get_singleton()->mesh_get_path(p_mesh), p_surface, TextureStorage::get_singleton()->texture_get_path(p_texture)));
}

bool RayScene::emission_has_value(const Color &p_emission) {
	return p_emission.r > 0.0f || p_emission.g > 0.0f || p_emission.b > 0.0f;
}
