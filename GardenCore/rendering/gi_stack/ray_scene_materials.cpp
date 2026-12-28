/**************************************************************************/
/*  ray_scene_materials.cpp                                              */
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

#include "GardenCore/rendering/garden_render_hooks.h"
#include "GardenCore/rendering/gi_stack/gi_epochs.h"
#include "GardenCore/rendering/gi_stack/ray_scene.h"

#include "core/config/project_settings.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/templates/hashfuncs.h"
#include "core/templates/safe_refcount.h"
#include "core/templates/sort_array.h"
#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_method.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"

#include <cfloat>

using namespace RendererRD;

static bool _param_color(const Variant &p_value, Color &r_color) {
	if (p_value.get_type() == Variant::COLOR) {
		r_color = p_value;
		return true;
	}
	if (p_value.get_type() == Variant::VECTOR3) {
		const Vector3 v = p_value;
		r_color = Color(v.x, v.y, v.z);
		return true;
	}
	return false;
}

static float _param_float(const Variant &p_value, float p_default) {
	return (p_value.get_type() == Variant::FLOAT || p_value.get_type() == Variant::INT) ? float(p_value) : p_default;
}

static void _store_color(float *r_values, const Color &p_color, float p_scale) {
	r_values[0] = p_color.r * p_scale;
	r_values[1] = p_color.g * p_scale;
	r_values[2] = p_color.b * p_scale;
}

void RayScene::_instance_slots(RID p_material, CachedMaterial &r_cached) const {
	if (p_material.is_null()) {
		return;
	}
	const MaterialStorage *material_storage = MaterialStorage::get_singleton();
	r_cached.scale_index = material_storage->material_get_instance_float_index(p_material, SNAME("oc_emission_scale"));
	r_cached.bounce_index = material_storage->material_get_instance_float_index(p_material, SNAME("oc_emission_bounce"));
	r_cached.color_index = material_storage->material_get_instance_vec4_index(p_material, SNAME("oc_emission_color"));
	Color authored;
	if (_param_color(material_storage->material_get_declared_param(p_material, SNAME("emission_color")), authored)) {
		authored = authored.srgb_to_linear();
		r_cached.emission_color_luminance = 0.2126f * authored.r + 0.7152f * authored.g + 0.0722f * authored.b;
	}
}

static constexpr float ALBEDO_MAX = 0.9f;
static const Color TEXTURE_MEAN_ALBEDO = Color(0.1759f, 0.1502f, 0.1185f);

static float _albedo_max(float p_coverage) {
	if (!(p_coverage >= 0.0f)) {
		return ALBEDO_MAX;
	}
	return p_coverage > ALBEDO_MAX ? ALBEDO_MAX / MIN(p_coverage, 1.0f) : 1.0f;
}

static void _store_albedo(float *r_values, const Color &p_color, float p_scale, float p_max) {
	const Color albedo(MAX(p_color.r * p_scale, 0.0f), MAX(p_color.g * p_scale, 0.0f), MAX(p_color.b * p_scale, 0.0f));
	const float peak = albedo.get_v();
	const float scale = peak > p_max ? p_max / peak : 1.0f;
	r_values[0] = albedo.r * scale;
	r_values[1] = albedo.g * scale;
	r_values[2] = albedo.b * scale;
}

static RID _param_texture(const Variant &p_value) {
	return p_value.get_type() == Variant::RID ? RID(p_value) : RID();
}

static bool _material_chain_casts_shadows(MaterialStorage *p_storage, RID p_material) {
	return RayScene::material_chain_casts_shadows(
			p_material,
			[p_storage](RID p_pass) {
				const MaterialStorage::ShaderData *sd = p_storage->material_get_shader_data(p_pass);
				return !sd || sd->casts_shadows();
			},
			[p_storage](RID p_pass) { return p_storage->material_get_next_pass(p_pass); });
}

void RayScene::_material_entry(RID p_material, RID p_mesh, uint32_t p_surface, Material &r_material, float &r_alpha_threshold, uint32_t &r_cull) {
	r_material = {};
	r_material.albedo[0] = r_material.albedo[1] = r_material.albedo[2] = 0.48f;
	r_material.emission_uv_scale[0] = 1.0f;
	r_material.emission_uv_scale[1] = 1.0f;
	r_material.pbr_packed = pack_material_pbr(0.7f, 0.0f, 0.04f);
	r_alpha_threshold = -1.0f;
	r_cull = uint32_t(RSE::CULL_MODE_DISABLED);
	if (p_material.is_null()) {
		albedo_sources[ALBEDO_DEFAULT]++;
		return;
	}
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	const float coverage = _param_float(material_storage->material_get_param(p_material, SNAME("gi_coverage")), -1.0f);
	const float albedo_max = _albedo_max(coverage);

	Color albedo;
	Color emission;
	if (_param_color(material_storage->material_get_param(p_material, SNAME("gi_albedo")), albedo) && albedo.r >= 0.0f && albedo.g >= 0.0f && albedo.b >= 0.0f) {
		if (albedo.get_v() > albedo_max) {
			albedo_sources[ALBEDO_GI_CAPPED]++;
		}
		_store_albedo(r_material.albedo, albedo, 1.0f, albedo_max);
		albedo_sources[ALBEDO_GI]++;
	} else if (_param_color(material_storage->material_get_declared_param(p_material, SNAME("base_color")), albedo)) {
		const float weight = CLAMP(_param_float(material_storage->material_get_declared_param(p_material, SNAME("base_weight")), 1.0f), 0.0f, 1.0f);
		RID texture;
		if (material_storage->material_get_declared_param(p_material, SNAME("use_base_color_opacity_texture")).booleanize()) {
			texture = _param_texture(material_storage->material_get_declared_param(p_material, SNAME("base_color_opacity_texture")));
		}
		if (texture.is_valid()) {
			Color tint = albedo;
			if (material_storage->material_get_declared_param(p_material, SNAME("use_texture_ranges")).booleanize()) {
				_param_color(material_storage->material_get_declared_param(p_material, SNAME("base_color_texture_tint")), tint);
			}
			albedo = tint.srgb_to_linear() * TEXTURE_MEAN_ALBEDO;
			_warn_albedo_fallback(p_material, texture, p_mesh, p_surface);
			albedo_sources[ALBEDO_TEXTURED]++;
		} else {
			albedo = albedo.srgb_to_linear();
			albedo_sources[ALBEDO_UNTEXTURED]++;
		}
		_store_albedo(r_material.albedo, albedo, weight, albedo_max);
	} else if (_param_color(material_storage->material_get_declared_param(p_material, SNAME("albedo")), albedo)) {
		albedo = albedo.srgb_to_linear();
		const RID texture = _param_texture(material_storage->material_get_declared_param(p_material, SNAME("texture_albedo")));
		if (texture.is_valid()) {
			albedo *= TEXTURE_MEAN_ALBEDO;
			_warn_albedo_fallback(p_material, texture, p_mesh, p_surface);
		}
		_store_albedo(r_material.albedo, albedo, 1.0f, albedo_max);
		albedo_sources[ALBEDO_STANDARD]++;
	} else {
		albedo_sources[ALBEDO_DEFAULT]++;
	}

	r_material.pbr_packed = pack_declared_material_pbr(p_material);

	const Variant gi_value = material_storage->material_get_param(p_material, SNAME("gi_emission"));
	Color gi_emission;
	const bool gi_present = _param_color(gi_value, gi_emission);
	if (RayScene::emission_has_value(gi_present ? gi_emission : Color())) {
		_store_color(r_material.emission, gi_emission, emission_scale);
	} else if (_param_color(material_storage->material_get_declared_param(p_material, SNAME("emission_color")), emission)) {
		const float luminance = _param_float(material_storage->material_get_declared_param(p_material, SNAME("emission_luminance")), 0.0f);
		const float bounce = _param_float(material_storage->material_get_declared_param(p_material, SNAME("emission_bounce_weight")), 1.0f);
		emission = emission.srgb_to_linear();
		const float multiplier = luminance * bounce * emission_scale;
		_store_color(r_material.emission, emission, multiplier);
	} else if (_param_color(material_storage->material_get_declared_param(p_material, SNAME("emission")), emission)) {
		const float multiplier = _param_float(material_storage->material_get_declared_param(p_material, SNAME("emission_energy")), 1.0f);
		emission = emission.srgb_to_linear();
		_store_color(r_material.emission, emission, multiplier);
	}
	if (emission_debug_logged < 32 && gi_present && !RayScene::emission_has_value(gi_emission) && RayScene::emission_has_value(Color(r_material.emission[0], r_material.emission[1], r_material.emission[2]))) {
		emission_debug_logged++;
		print_verbose(vformat("Ray scene emission debug: mesh \"%s\" surface %d gi_emission type %d value %s -> authored fallback %.3f %.3f %.3f", MeshStorage::get_singleton()->mesh_get_path(p_mesh), int(p_surface), int(gi_value.get_type()), String(gi_value), r_material.emission[0], r_material.emission[1], r_material.emission[2]));
	}
	r_material.emission_mean_luminance = 0.2126f * r_material.emission[0] + 0.7152f * r_material.emission[1] + 0.0722f * r_material.emission[2];
	if (material_storage->material_get_declared_param(p_material, SNAME("use_emission_mask_texture")).booleanize()) {
		const Variant atlas_index = material_storage->material_get_declared_param(p_material, SNAME("oc_emission_atlas_index"));
		if (atlas_index.get_type() == Variant::INT) {
			r_material.emission_texture = uint32_t(MAX(int(atlas_index), 0));
		}
		const Variant scale_value = material_storage->material_get_declared_param(p_material, SNAME("uv_scale"));
		if (scale_value.get_type() == Variant::VECTOR2) {
			const Vector2 scale = scale_value;
			r_material.emission_uv_scale[0] = scale.x;
			r_material.emission_uv_scale[1] = scale.y;
		}
		const Variant offset_value = material_storage->material_get_declared_param(p_material, SNAME("uv_offset"));
		if (offset_value.get_type() == Variant::VECTOR2) {
			const Vector2 offset = offset_value;
			r_material.emission_uv_offset[0] = offset.x;
			r_material.emission_uv_offset[1] = offset.y;
		}
		r_material.emission_nits_range[0] = 0.0f;
		r_material.emission_nits_range[1] = 1.0f;
		const Variant nits_value = material_storage->material_get_declared_param(p_material, SNAME("emission_luminance_texture_range"));
		if (nits_value.get_type() == Variant::VECTOR2) {
			const Vector2 nits = nits_value;
			r_material.emission_nits_range[0] = nits.x;
			r_material.emission_nits_range[1] = nits.y;
		}
		if (material_storage->material_get_declared_param(p_material, SNAME("use_texture_ranges")).booleanize()) {
			r_material.emission_flags |= EMISSION_FLAG_TEXTURE_RANGES;
		}
		r_material.emission_texel_scale = emission_scale;
		const float authored_luminance = _param_float(material_storage->material_get_declared_param(p_material, SNAME("emission_luminance")), 0.0f);
		if (!(r_material.emission_flags & EMISSION_FLAG_TEXTURE_RANGES) && authored_luminance > 0.0f) {
			const float bounce = _param_float(material_storage->material_get_declared_param(p_material, SNAME("emission_bounce_weight")), 1.0f);
			r_material.emission_texel_scale = authored_luminance * bounce * emission_scale;
		}
		if (!(r_material.emission_mean_luminance > 0.0f) && r_material.emission_texture != 0) {
			if (gi_present) {
				r_material.emission_mean_luminance = (0.2126f * gi_emission.r + 0.7152f * gi_emission.g + 0.0722f * gi_emission.b) * emission_scale;
			} else {
				r_material.emission_mean_luminance = 0.5f * (r_material.emission_nits_range[0] + r_material.emission_nits_range[1]) * r_material.emission_texel_scale;
			}
		}
	}

	const RSE::CullMode cull_mode = material_storage->material_get_cull_mode(p_material);
	r_cull = uint32_t(cull_mode);
	if (cull_mode == RSE::CULL_MODE_DISABLED) {
		r_material.flags |= MATERIAL_FLAG_TWO_SIDED;
	}
	const Variant sky_portal = material_storage->material_get_param(p_material, SNAME("gi_sky_portal"));
	const bool is_sky_portal = sky_portal.get_type() == Variant::BOOL ? bool(sky_portal) : _param_float(sky_portal, 0.0f) > 0.5f;
	const Variant scissor = material_storage->material_get_declared_param(p_material, SNAME("alpha_scissor_threshold"));
	const Variant body_alpha_test = material_storage->material_get_declared_param(p_material, SNAME("alpha_test"));
	if (scissor.get_type() != Variant::NIL) {
		r_alpha_threshold = _param_float(scissor, 0.5f);
	} else if (body_alpha_test.get_type() == Variant::BOOL && bool(body_alpha_test)) {
		r_alpha_threshold = _param_float(material_storage->material_get_declared_param(p_material, SNAME("alpha_threshold")), 0.5f);
	}
	const MaterialStorage::ShaderData *shader_data = material_storage->material_get_shader_data(p_material);
	const bool is_alpha_cutout = r_alpha_threshold >= 0.0f || (shader_data && shader_data->uses_alpha_discard());
	const bool is_additive = shader_data && shader_data->blends_additively();
	const bool has_emission = r_material.emission_mean_luminance > 0.0f || r_material.emission_texture != 0;
	if (is_additive) {
		if (material_skip_additive(is_additive, skip_additive)) {
			r_material.flags |= MATERIAL_FLAG_SKIP;
			additive_skipped++;
		}
	} else if (material_skip_non_caster(material_storage->material_casts_shadows(p_material), _material_chain_casts_shadows(material_storage, p_material), coverage, is_sky_portal, has_emission, is_alpha_cutout)) {
		r_material.flags |= MATERIAL_FLAG_SKIP;
	}
	if (coverage >= 0.0f) {
		r_material.flags |= MATERIAL_FLAG_BLEND;
		r_material.coverage = MIN(coverage, 1.0f);
	}
	const Variant shadow_pass = material_storage->material_get_param(p_material, SNAME("gi_shadow_pass"));
	if (shadow_pass.get_type() == Variant::BOOL ? bool(shadow_pass) : _param_float(shadow_pass, 0.0f) > 0.5f) {
		r_material.flags |= MATERIAL_FLAG_SHADOW_PASS;
	}
	if (is_sky_portal) {
		r_material.flags |= MATERIAL_FLAG_SKY_PORTAL;
		Color portal_tint(1.0f, 1.0f, 1.0f);
		if (_param_color(material_storage->material_get_param(p_material, SNAME("gi_portal_tint")), portal_tint)) {
			r_material.albedo[0] = CLAMP(portal_tint.r, 0.0f, 1.0f);
			r_material.albedo[1] = CLAMP(portal_tint.g, 0.0f, 1.0f);
			r_material.albedo[2] = CLAMP(portal_tint.b, 0.0f, 1.0f);
		} else {
			r_material.albedo[0] = r_material.albedo[1] = r_material.albedo[2] = 1.0f;
		}
	}
}

static bool _param_bool(const Variant &p_value) {
	return p_value.get_type() == Variant::BOOL && bool(p_value);
}

void RayScene::_alpha_entry(RID p_material, Material &r_material, float p_alpha_threshold, uint32_t p_cull, CachedMaterial *r_cached) {
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	RayAlphaStore::EntryKey key;
	Variant texture_value;
	Vector2 scale(1.0f, 1.0f);
	Vector2 offset(0.0f, 0.0f);
	float cutoff = 0.0f;
	if (_param_bool(material_storage->material_get_declared_param(p_material, SNAME("use_base_color_opacity_texture")))) {
		texture_value = material_storage->material_get_declared_param(p_material, SNAME("base_color_opacity_texture"));
		const float opacity = _param_float(material_storage->material_get_declared_param(p_material, SNAME("geometry_opacity")), 1.0f);
		if (_param_bool(material_storage->material_get_declared_param(p_material, SNAME("base_color_opacity_custom0")))) {
			alpha_counts.solid_custom0++;
			if (r_cached) {
				r_cached->alpha_solid_kind = 2;
			}
			return;
		}
		if (_param_bool(material_storage->material_get_declared_param(p_material, SNAME("use_vertex_alpha")))) {
			alpha_counts.vertex_alpha_ignored++;
			if (r_cached) {
				r_cached->alpha_vertex_ignored = true;
			}
		}
		const Variant scale_value = material_storage->material_get_declared_param(p_material, SNAME("uv_scale"));
		if (scale_value.get_type() == Variant::VECTOR2) {
			scale = scale_value;
		}
		const Variant offset_value = material_storage->material_get_declared_param(p_material, SNAME("uv_offset"));
		if (offset_value.get_type() == Variant::VECTOR2) {
			offset = offset_value;
		}
		if (material_storage->material_get_declared_param(p_material, SNAME("use_texture_ranges")).booleanize()) {
			Vector2 range(0.0f, 1.0f);
			const Variant range_value = material_storage->material_get_declared_param(p_material, SNAME("geometry_opacity_texture_range"));
			if (range_value.get_type() == Variant::VECTOR2) {
				range = range_value;
			}
			const float span = float(range.y - range.x);
			if (Math::abs(span) < 1e-6f) {
				alpha_counts.solid_degenerate++;
				if (r_cached) {
					r_cached->alpha_solid_kind = 3;
				}
				return;
			}
			cutoff = (p_alpha_threshold - float(range.x)) / span;
			if (span < 0.0f) {
				key.bits |= RayAlphaStore::ENTRY_ALPHA_INVERT_MASK;
			}
			key.far_affine[0] = span;
			key.far_affine[1] = float(range.x);
		} else {
			if (opacity <= 0.0f) {
				alpha_counts.solid_degenerate++;
				if (r_cached) {
					r_cached->alpha_solid_kind = 3;
				}
				return;
			}
			cutoff = p_alpha_threshold / opacity;
			key.far_affine[0] = opacity;
		}
	} else if (_param_bool(material_storage->material_get_declared_param(p_material, SNAME("has_albedo")))) {
		texture_value = material_storage->material_get_declared_param(p_material, SNAME("albedo_tex"));
		const float mat_alpha = _param_float(material_storage->material_get_declared_param(p_material, SNAME("mat_alpha")), 1.0f);
		if (mat_alpha <= 0.0f) {
			alpha_counts.solid_degenerate++;
			if (r_cached) {
				r_cached->alpha_solid_kind = 3;
			}
			return;
		}
		cutoff = p_alpha_threshold / mat_alpha;
		key.far_affine[0] = mat_alpha;
	} else {
		texture_value = material_storage->material_get_declared_param(p_material, SNAME("texture_albedo"));
		if (material_storage->material_get_declared_param(p_material, SNAME("uv1_blend_sharpness")).get_type() == Variant::NIL) {
			const Variant scale_value = material_storage->material_get_declared_param(p_material, SNAME("uv1_scale"));
			if (scale_value.get_type() == Variant::VECTOR3) {
				const Vector3 s = scale_value;
				scale = Vector2(s.x, s.y);
			}
			const Variant offset_value = material_storage->material_get_declared_param(p_material, SNAME("uv1_offset"));
			if (offset_value.get_type() == Variant::VECTOR3) {
				const Vector3 o = offset_value;
				offset = Vector2(o.x, o.y);
			}
		}
		Color albedo;
		if (!_param_color(material_storage->material_get_declared_param(p_material, SNAME("albedo")), albedo) || albedo.a <= 0.0f) {
			alpha_counts.solid_degenerate++;
			if (r_cached) {
				r_cached->alpha_solid_kind = 3;
			}
			return;
		}
		cutoff = p_alpha_threshold / albedo.a;
		key.far_affine[0] = albedo.a;
	}
	if (texture_value.get_type() != Variant::RID || RID(texture_value).is_null()) {
		alpha_counts.solid_no_texture++;
		if (r_cached) {
			r_cached->alpha_solid_kind = 1;
		}
		return;
	}
	const bool invert = (key.bits & RayAlphaStore::ENTRY_ALPHA_INVERT_MASK) != 0;
	const AlphaCutoffCoverage coverage = classify_alpha_cutoff(cutoff, invert);
	if (coverage == ALPHA_CUTOFF_SKIP) {
		r_material.flags |= MATERIAL_FLAG_SKIP;
		alpha_counts.solid_degenerate++;
		if (r_cached) {
			r_cached->alpha_solid_kind = 3;
		}
		return;
	}
	if (coverage == ALPHA_CUTOFF_SOLID) {
		alpha_counts.solid_always++;
		if (r_cached) {
			r_cached->alpha_solid_kind = 4;
		}
		return;
	}
	const uint32_t cutoff_k = invert ? uint32_t(Math::floor(cutoff * 255.0f)) : uint32_t(Math::ceil(cutoff * 255.0f));
	if (cutoff_k == 0 && !invert) {
		alpha_counts.solid_always++;
		if (r_cached) {
			r_cached->alpha_solid_kind = 4;
		}
		return;
	}
	if (!alpha_enabled) {
		r_material.flags |= 1u << MATERIAL_ALPHA_SHIFT;
		return;
	}
	key.scale[0] = float(scale.x);
	key.scale[1] = float(scale.y);
	key.offset[0] = float(offset.x);
	key.offset[1] = float(offset.y);
	key.bits = (p_cull & RayAlphaStore::ENTRY_CULL_MASK) | (key.bits & RayAlphaStore::ENTRY_ALPHA_INVERT_MASK);
	const Variant far_mode_value = material_storage->material_get_declared_param(p_material, SNAME("alpha_far_mode"));
	const int64_t far_mode = far_mode_value.get_type() == Variant::INT ? int64_t(far_mode_value) : 0;
	if (far_mode == 1 || far_mode == 2) {
		key.bits |= uint32_t(far_mode) << RayAlphaStore::ENTRY_FAR_MODE_SHIFT;
		key.far_gain = _param_float(material_storage->material_get_declared_param(p_material, SNAME("alpha_far_gain")), 0.0f);
		key.far_level = _param_float(material_storage->material_get_declared_param(p_material, SNAME("alpha_far_level")), 0.0f);
		key.far_veil_alpha = _param_float(material_storage->material_get_declared_param(p_material, SNAME("alpha_far_veil_alpha")), 0.0f);
	}
	if (r_cached) {
		r_cached->has_alpha_acquire = true;
		r_cached->alpha_texture = RID(texture_value);
		r_cached->alpha_cutoff_k = cutoff_k;
		r_cached->alpha_key = key;
	}
	const uint32_t index = alpha_store.acquire(RID(texture_value), cutoff_k, key);
	if (index == 0) {
		alpha_counts.solid_refused++;
		return;
	}
	r_material.flags |= index << MATERIAL_ALPHA_SHIFT;
	alpha_counts.cutout_materials++;
}

void RayScene::_sync_material_cache_globals(uint64_t p_frame) {
	current_material_event_serial = ray_scene_material_event_serial();
	const uint64_t shader_serial = ray_scene_shader_code_serial();
	if (emission_scale != cached_emission_scale || skip_additive != cached_skip_additive || alpha_enabled != cached_alpha_enabled || emission_texture_array != cached_emission_texture_array || shader_serial != cached_shader_code_serial) {
		material_cache.clear();
		cached_emission_scale = emission_scale;
		cached_skip_additive = skip_additive;
		cached_alpha_enabled = alpha_enabled;
		cached_emission_texture_array = emission_texture_array;
		cached_shader_code_serial = shader_serial;
		last_material_prune_serial = 0;
		return;
	}
	if ((p_frame & 63u) == 0u && !material_cache.is_empty()) {
		const bool over_cap = material_cache.size() > 4096;
		if (!over_cap && last_material_prune_serial == current_material_event_serial) {
			return;
		}
		LocalVector<RID> stale;
		for (const KeyValue<RID, CachedMaterial> &kv : material_cache) {
			if (ray_scene_material_change_serial(kv.key) == 0 || (over_cap && p_frame > kv.value.last_used_frame && (p_frame - kv.value.last_used_frame) > 300u)) {
				stale.push_back(kv.key);
			}
		}
		for (const RID &rid : stale) {
			material_cache.erase(rid);
		}
		last_material_prune_serial = current_material_event_serial;
	}
}

RayScene::CachedMaterial *RayScene::_resolve_cached_material(RID p_material, RID p_mesh, uint32_t p_surface, uint64_t p_frame) {
	CachedMaterial *cached = material_cache.getptr(p_material);
	const uint64_t obs = alpha_store.get_observation_revision();
	if (cached && cached->last_alpha_observation == obs && cached->validated_global_serial == current_material_event_serial) {
		cached->last_used_frame = p_frame;
		return cached;
	}
	uint64_t serial = 0;
	bool cache_hit = false;
	if (cached) {
		if (cached->validated_global_serial == current_material_event_serial) {
			cache_hit = true;
		} else {
			serial = ray_scene_material_change_serial(p_material);
			if (cached->material_serial == serial) {
				cached->validated_global_serial = current_material_event_serial;
				cache_hit = true;
			}
		}
	} else {
		serial = ray_scene_material_change_serial(p_material);
	}
	if (cache_hit) {
		cached->last_used_frame = p_frame;
		if (cached->last_alpha_observation != obs) {
			cached->last_alpha_observation = obs;
			for (uint32_t k = 0; k < ALBEDO_SOURCE_MAX; k++) {
				if ((cached->albedo_source_mask & (1u << k)) != 0u) {
					albedo_sources[k]++;
				}
			}
			if (cached->additive_skip) {
				additive_skipped++;
			}
			if (cached->alpha_vertex_ignored) {
				alpha_counts.vertex_alpha_ignored++;
			}
			switch (cached->alpha_solid_kind) {
				case 1: alpha_counts.solid_no_texture++; break;
				case 2: alpha_counts.solid_custom0++; break;
				case 3: alpha_counts.solid_degenerate++; break;
				case 4: alpha_counts.solid_always++; break;
				default: break;
			}
			if (cached->has_alpha_acquire) {
				const uint32_t index = alpha_store.acquire(cached->alpha_texture, cached->alpha_cutoff_k, cached->alpha_key);
				uint32_t flags = cached->base_flags;
				if (index == 0) {
					alpha_counts.solid_refused++;
				} else {
					flags |= index << MATERIAL_ALPHA_SHIFT;
					alpha_counts.cutout_materials++;
				}
				cached->alpha_flags = flags & MATERIAL_ALPHA_MASK;
				cached->entry.flags = alpha_slot_flags(flags, alpha_enabled);
			}
		}
		return cached;
	}
	uint32_t prev_albedo[ALBEDO_SOURCE_MAX];
	memcpy(prev_albedo, albedo_sources, sizeof(prev_albedo));
	const uint32_t prev_additive = additive_skipped;
	CachedMaterial entry;
	entry.material_serial = serial;
	entry.validated_global_serial = current_material_event_serial;
	entry.last_used_frame = p_frame;
	entry.last_alpha_observation = alpha_store.get_observation_revision();
	float alpha_threshold = -1.0f;
	uint32_t cull = 0;
	_material_entry(p_material, p_mesh, p_surface, entry.entry, alpha_threshold, cull);
	for (uint32_t k = 0; k < ALBEDO_SOURCE_MAX; k++) {
		if (albedo_sources[k] != prev_albedo[k]) {
			entry.albedo_source_mask |= (1u << k);
		}
	}
	entry.additive_skip = additive_skipped != prev_additive;
	entry.base_flags = entry.entry.flags & ~MATERIAL_ALPHA_MASK;
	if (alpha_threshold >= 0.0f && (entry.entry.flags & MATERIAL_FLAG_SKIP) == 0) {
		_alpha_entry(p_material, entry.entry, alpha_threshold, cull, &entry);
	}
	entry.alpha_flags = entry.entry.flags & MATERIAL_ALPHA_MASK;
	entry.entry.flags = alpha_slot_flags(entry.entry.flags, alpha_enabled);
	_instance_slots(p_material, entry);
	return &material_cache.insert(p_material, entry)->value;
}

bool RayScene::_surface_uv_unsafe(const MeshEntry &p_mesh, uint32_t p_surface, uint32_t p_entry) const {
	const float extent = p_surface < p_mesh.surface_uv_extent.size() ? p_mesh.surface_uv_extent[p_surface] : 0.0f;
	if (extent >= 65504.0f) {
		return true;
	}
	const RayAlphaStore::TableEntry &entry = alpha_store.get_entry(p_entry);
	return alpha_uv_unsafe(extent, MAX(Math::abs(entry.scale[0]), Math::abs(entry.scale[1])), alpha_store.get_layer_size());
}

bool RayScene::alpha_uv_unsafe(float p_extent, float p_scale, uint32_t p_layer_size) {
	if (p_extent >= 65504.0f) {
		return true;
	}
	const float spacing = Math::pow(2.0f, Math::floor(Math::log2(MAX(p_extent, 6.103515625e-5f))) - 10.0f);
	return spacing * p_scale > 1.0f / float(p_layer_size);
}

bool RayScene::_alpha_live(uint32_t p_flags) const {
	const uint32_t index = p_flags >> MATERIAL_ALPHA_SHIFT;
	return index != 0 && index < alpha_store.get_entry_count() && alpha_store.get_entry(index).state == RayAlphaStore::LAYER_READY;
}

bool RayScene::_alpha_ready() const {
	if (!triangle_uv_buffer.is_valid() || !alpha_store.get_table_buffer().is_valid()) {
		return false;
	}
	if (!alpha_enabled) {
		return true;
	}
	return alpha_store.has_bindable_textures();
}

String RayScene::position_fetch_shader_defines() {
	RD *rd = RD::get_singleton();
	if (!rd || !rd->has_feature(RD::SUPPORTS_RAY_TRACING_POSITION_FETCH)) {
		return String();
	}
	return "\n#extension GL_EXT_ray_tracing_position_fetch : require\n#define RAY_SCENE_POSITION_FETCH\n";
}

String RayScene::alpha_shader_defines() {
	if (!singleton || !singleton->alpha_enabled) {
		return String();
	}
	String defines = "\n#define RAY_SCENE_ALPHA\n";
	if (GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/alpha_mode") == 1) {
		defines += "\n#define RAY_SCENE_ALPHA_THRESHOLD\n";
	}
	return defines;
}

void RayScene::_alpha_instance(const MeshEntry &p_mesh, uint32_t p_surface, Material &r_material) {
	if (_surface_uv_unsafe(p_mesh, p_surface, r_material.flags >> MATERIAL_ALPHA_SHIFT)) {
		r_material.flags &= ~MATERIAL_ALPHA_MASK;
		alpha_counts.solid_unsafe_uv++;
	} else if (!_alpha_live(r_material.flags)) {
		r_material.flags &= ~MATERIAL_ALPHA_MASK;
		alpha_counts.pending_surfaces++;
	} else {
		alpha_counts.live_surfaces++;
	}
}

void RayScene::_print_alpha() {
	const RayAlphaStore::Stats &stats = alpha_store.get_stats();
	alpha_counts.layers = stats.layers;
	alpha_counts.layers_ready = stats.layers_ready;
	alpha_counts.table_entries = stats.table_entries;
	alpha_counts.layers_released = uint32_t(stats.layers_released_total);
	alpha_counts.layers_evicted = uint32_t(stats.layers_evicted_total);
	alpha_counts.far_invalid = stats.far_invalid;
	alpha_counts.entries_retired = uint32_t(stats.entries_retired_total);
	if (!OS::get_singleton()->is_stdout_verbose() || memcmp(&alpha_counts, &reported_alpha_counts, sizeof(AlphaCounts)) == 0) {
		return;
	}
	reported_alpha_counts = alpha_counts;
	print_line(vformat("Ray scene alpha: %d cut-out materials (solid: %d no texture, %d custom0, %d degenerate, %d cutoff 0, %d store full; %d vertex alpha ignored), surfaces %d live, %d pending, %d unsafe UVs, layers %d ready of %d, %d table entries, %d layers released, %d evicted, %d far values invalid, %d entries retired.",
			alpha_counts.cutout_materials, alpha_counts.solid_no_texture, alpha_counts.solid_custom0, alpha_counts.solid_degenerate, alpha_counts.solid_always, alpha_counts.solid_refused, alpha_counts.vertex_alpha_ignored,
			alpha_counts.live_surfaces, alpha_counts.pending_surfaces, alpha_counts.solid_unsafe_uv, alpha_counts.layers_ready, alpha_counts.layers, alpha_counts.table_entries, alpha_counts.layers_released, alpha_counts.layers_evicted, alpha_counts.far_invalid, alpha_counts.entries_retired));
}

void RayScene::_print_tlas_rebuilds(bool p_final) {
	if ((!p_final && !OS::get_singleton()->is_stdout_verbose()) || (tlas_rebuilds == reported_tlas_rebuilds && hw_tlas_builds == reported_hw_tlas_builds)) {
		return;
	}
	const uint64_t now = OS::get_singleton()->get_ticks_msec();
	if (!p_final && (reported_tlas_rebuilds != 0 || reported_hw_tlas_builds != 0) && now - tlas_report_msec < 1000) {
		return;
	}
	tlas_report_msec = now;
	reported_tlas_rebuilds = tlas_rebuilds;
	reported_hw_tlas_builds = hw_tlas_builds;
	print_line(vformat("RAYSCENE_TLAS rebuilds %d hw_builds %d%s", tlas_rebuilds, hw_tlas_builds, p_final ? " final" : ""));
	_hw_log_stats();
}

uint32_t RayScene::shadow_cast_flags(RSE::ShadowCastingSetting p_setting, bool p_occluder) {
	if (p_setting == RSE::SHADOW_CASTING_SETTING_OFF) {
		return p_occluder ? 0 : MATERIAL_FLAG_SHADOW_PASS;
	}
	if (p_setting == RSE::SHADOW_CASTING_SETTING_SHADOWS_ONLY) {
		return MATERIAL_FLAG_SHADOW_ONLY;
	}
	if (p_setting == RSE::SHADOW_CASTING_SETTING_DOUBLE_SIDED) {
		return MATERIAL_FLAG_SHADOW_TWO_SIDED;
	}
	return 0;
}

float RayScene::light_energy(float p_energy, float p_intensity, RSE::LightType p_type, bool p_physical_units, float p_exposure, const Vector2 &p_area_size, bool p_area_normalize) {
	float energy = LightStorage::light_render_energy(p_energy, p_intensity, p_type, p_physical_units);
	energy *= p_exposure;
	if (p_type == RSE::LIGHT_AREA && p_area_normalize) {
		energy /= p_area_size.x * p_area_size.y;
	}
	return energy;
}

static SafeNumeric<uint64_t> s_next_material_change_serial(1);
static SafeNumeric<uint64_t> s_material_event_serial(1);
static SafeNumeric<uint64_t> s_shader_code_serial(1);
static Mutex s_material_serial_mutex;
static HashMap<RID, uint64_t> s_material_change_serials;

void RendererRD::garden_ray_scene_material_changed(RID p_material) {
	MutexLock lock(s_material_serial_mutex);
	const uint64_t next = s_next_material_change_serial.increment();
	s_material_change_serials[p_material] = next;
	s_material_event_serial.increment();
}

void RendererRD::garden_ray_scene_material_freed(RID p_material) {
	MutexLock lock(s_material_serial_mutex);
	if (s_material_change_serials.erase(p_material)) {
		s_material_event_serial.increment();
	}
}

void RendererRD::garden_ray_scene_shader_changed() {
	s_shader_code_serial.increment();
}

uint64_t RendererRD::ray_scene_material_change_serial(RID p_material) {
	MaterialStorage *storage = MaterialStorage::get_singleton();
	if (!storage || p_material.is_null()) {
		return 0;
	}
	MutexLock lock(s_material_serial_mutex);
	const uint64_t *base = s_material_change_serials.getptr(p_material);
	if (!base) {
		return 0;
	}
	uint64_t serial = *base;
	RID next = storage->material_get_next_pass(p_material);
	for (int depth = 0; depth < 16 && next.is_valid(); depth++) {
		const uint64_t *np = s_material_change_serials.getptr(next);
		if (!np) {
			break;
		}
		serial = serial * 1099511628211ULL ^ *np;
		next = storage->material_get_next_pass(next);
	}
	return serial == 0 ? 1 : serial;
}

uint64_t RendererRD::ray_scene_material_event_serial() {
	return s_material_event_serial.get();
}

uint64_t RendererRD::ray_scene_shader_code_serial() {
	return s_shader_code_serial.get();
}
