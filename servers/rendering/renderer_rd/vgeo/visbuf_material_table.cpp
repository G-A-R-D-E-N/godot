/**************************************************************************/
/*  visbuf_material_table.cpp                                             */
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

#include "visbuf_material_table.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"
#include "servers/rendering/rendering_device.h"

#include "modules/modules_enabled.gen.h"

#ifdef MODULE_TEXTURE_STREAMING_ENABLED
#include "modules/texture_streaming/texture_streaming.h"
#endif

using namespace RendererRD;

namespace {

static bool _read_color(const Variant &p_val, Color &r_out) {
	if (p_val.get_type() == Variant::COLOR) {
		r_out = p_val;
		return true;
	}
	if (p_val.get_type() == Variant::VECTOR3) {
		const Vector3 v = p_val;
		r_out = Color(float(v.x), float(v.y), float(v.z), 1.0f);
		return true;
	}
	return false;
}

static float _read_float(const Variant &p_val, float p_default) {
	if (p_val.get_type() == Variant::FLOAT || p_val.get_type() == Variant::INT) {
		return float(p_val);
	}
	return p_default;
}

static RID _read_rid(const Variant &p_val) {
	if (p_val.get_type() == Variant::RID) {
		return p_val;
	}
	return RID();
}

static uint32_t _pack_instance_params(RID p_material) {
	const MaterialStorage *ms = MaterialStorage::get_singleton();
	static_assert(ShaderLanguage::MAX_INSTANCE_UNIFORM_INDICES < 31);
	const uint32_t scale = uint32_t(ms->material_get_instance_float_index(p_material, SNAME("oc_emission_scale"))) & 31u;
	const uint32_t flicker = uint32_t(ms->material_get_instance_float_index(p_material, SNAME("oc_emission_flicker"))) & 31u;
	const uint32_t color = uint32_t(ms->material_get_instance_vec4_index(p_material, SNAME("oc_emission_color"))) & 31u;
	const uint32_t bounce = uint32_t(ms->material_get_instance_float_index(p_material, SNAME("oc_emission_bounce"))) & 31u;
	const float bounce_weight = CLAMP(_read_float(ms->material_get_declared_param(p_material, SNAME("emission_bounce_weight")), 1.0f), 0.0f, 1.0f);
	return scale | (flicker << 5u) | (color << 10u) | (bounce << 15u) | (uint32_t(Math::round(bounce_weight * 4095.0f)) << 20u);
}

} // namespace

VisbufMaterialTable::~VisbufMaterialTable() {
	cleanup();
}

void VisbufMaterialTable::cleanup() {
	RD *rd = RD::get_singleton();
	if (rd) {
		_free_texture_list(resolve_list);
		_free_texture_list(hw_list);
		if (linear_sampler.is_valid()) {
			rd->free_rid(linear_sampler);
		}
		if (material_buffer.is_valid()) {
			rd->free_rid(material_buffer);
		}
	}
	resolve_list = TextureList();
	hw_list = TextureList();
	linear_sampler = RID();
	material_buffer = RID();
	materials.clear();
	material_versions.clear();
	material_rids.clear();
	material_feedback.clear();
	material_traits.clear();
	free_material_ids.clear();
	blank_material = UINT32_MAX;
	streamed_materials = 0;
	largest_depth_offset = 0;
	feedback_buffer = RID();
	for (KnownMaterials &known : known_materials) {
		known.ids.clear();
		known.rejected.clear();
	}
	texture_retry_materials.clear();
	known_code.clear();
	texture_rids.clear();
	texture_sources.clear();
	free_texture_slots.clear();
	changed_texture_slots.clear();
	doubled_texture_slots.clear();
	texture_to_slot.clear();
	uploaded_materials = 0;
	dirty_material_min = UINT32_MAX;
	dirty_material_max = 0;
}

RID VisbufMaterialTable::_get_rd_texture(RID p_texture, bool p_srgb) {
	const TextureStorage::Texture *texture = TextureStorage::get_singleton()->get_texture(p_texture);
	if (texture == nullptr) {
		return RID();
	}
	return p_srgb && texture->rd_texture_srgb.is_valid() ? texture->rd_texture_srgb : texture->rd_texture;
}

bool VisbufMaterialTable::_texture_has_alpha(RID p_texture) {
	const TextureStorage::Texture *texture = TextureStorage::get_singleton()->get_texture(p_texture);
	return texture == nullptr || texture->rd_view.swizzle_a != RD::TEXTURE_SWIZZLE_ONE;
}

bool VisbufMaterialTable::material_may_have_holes(uint32_t p_mat_id) const {
	if (p_mat_id >= materials.size() || !GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_solid_without_holes")) {
		return true;
	}
	const VisbufMaterialDescGpu &desc = materials[p_mat_id];
	const uint32_t threshold = (desc.flags >> 8u) & 0xFFu;
	const uint32_t opacity = (desc.flags >> 16u) & 0xFFu;
	if (opacity <= threshold || (desc.extra_flags & MAT_EXTRA_VERTEX_ALPHA) != 0u) {
		return true;
	}
	return (desc.flags & MAT_FLAG_HAS_ALBEDO_TEX) != 0u && (desc.albedo_tex_index >= texture_sources.size() || texture_sources[desc.albedo_tex_index].has_alpha);
}

uint32_t VisbufMaterialTable::_register_texture(RID p_tex_rid, bool p_srgb) {
	if (p_tex_rid.is_null()) {
		return INVALID_TEX_INDEX;
	}
	TextureStorage *ts = TextureStorage::get_singleton();
	if (!ts) {
		return INVALID_TEX_INDEX;
	}
	const RID rd_tex = _get_rd_texture(p_tex_rid, p_srgb);
	RD *rd = RD::get_singleton();
	if (rd_tex.is_null() || !rd || !rd->texture_is_valid(rd_tex)) {
		return INVALID_TEX_INDEX;
	}
	if (const uint32_t *existing = texture_to_slot.getptr(rd_tex)) {
		return *existing;
	}
	const RD::TextureFormat format = rd->texture_get_format(rd_tex);
	if (format.texture_type != RD::TEXTURE_TYPE_2D || !(format.usage_bits & RD::TEXTURE_USAGE_SAMPLING_BIT)) {
		return INVALID_TEX_INDEX;
	}
	uint32_t slot = INVALID_TEX_INDEX;
	if (!free_texture_slots.is_empty()) {
		slot = free_texture_slots[free_texture_slots.size() - 1];
		free_texture_slots.resize(free_texture_slots.size() - 1);
		texture_rids[slot] = rd_tex;
		texture_sources[slot] = { p_tex_rid, p_srgb, _texture_has_alpha(p_tex_rid) };
	} else if (texture_rids.size() < MAX_BINDLESS_TEXTURES) {
		slot = texture_rids.size();
		texture_rids.push_back(rd_tex);
		texture_sources.push_back({ p_tex_rid, p_srgb, _texture_has_alpha(p_tex_rid) });
	} else {
		return INVALID_TEX_INDEX;
	}
	texture_to_slot.insert(rd_tex, slot);
	changed_texture_slots.push_back(slot);
	return slot;
}

bool VisbufMaterialTable::_is_full_shader(RID p_material_rid) {
	const String code = MaterialStorage::get_singleton()->material_get_shader_code(p_material_rid);
	if (const ShaderCode *known = known_code.getptr(code.ptr())) {
		return known->full;
	}
	const bool full = code.contains("v_opbr_terms");
	known_code.insert(code.ptr(), { code, full });
	return full;
}

bool VisbufMaterialTable::_set_emission(VisbufMaterialDescGpu &r_desc, const Color &p_color, const Vector2 &p_strength, RID p_texture, RejectReason &r_reason) {
	if (!(light_parts & LIGHT_PART_GLOW)) {
		return false;
	}
	const Color lin = p_color.srgb_to_linear();
	r_desc.emission_color[0] = lin.r;
	r_desc.emission_color[1] = lin.g;
	r_desc.emission_color[2] = lin.b;
	r_desc.emission_min = float(p_strength.x);
	r_desc.emission_max = float(p_strength.y);
	r_desc.extra_flags |= MAT_EXTRA_GLOWS;
	if (p_texture.is_valid()) {
		r_desc.emission_tex_index = _register_texture(p_texture, true);
		if (r_desc.emission_tex_index == INVALID_TEX_INDEX) {
			r_reason = REJECT_TEXTURE_NOT_READY;
			return false;
		}
		r_desc.extra_flags |= MAT_EXTRA_HAS_EMISSION_TEX;
	}
	return true;
}

bool VisbufMaterialTable::_extract_material_desc(RID p_material_rid, VisbufMaterialDescGpu &r_desc, const ShaderTraits &p_traits, RejectReason &r_reason) {
	r_reason = REJECT_UNSUPPORTED;
	MaterialStorage *ms = MaterialStorage::get_singleton();
	if (!ms) {
		return false;
	}
	const uint32_t normal_scale = uint32_t(Math::make_half_float(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("normal_scale")), 1.0f))) << MAT_EXTRA_NORMAL_SCALE_SHIFT;
	const Variant has_albedo_v = ms->material_get_declared_param(p_material_rid, SNAME("use_base_color_opacity_texture"));
	const Variant rough_v = ms->material_get_declared_param(p_material_rid, SNAME("specular_roughness"));
	if (has_albedo_v.get_type() != Variant::BOOL || (rough_v.get_type() != Variant::FLOAT && rough_v.get_type() != Variant::INT)) {
		if (p_traits.uses_vertex) {
			return false;
		}
		const Variant std_albedo_v = ms->material_get_declared_param(p_material_rid, SNAME("albedo"));
		const Variant std_rough_v = ms->material_get_declared_param(p_material_rid, SNAME("roughness"));
		if (std_albedo_v.get_type() != Variant::COLOR || (std_rough_v.get_type() != Variant::FLOAT && std_rough_v.get_type() != Variant::INT)) {
			return false;
		}
		if (ms->material_get_declared_param(p_material_rid, SNAME("texture_heightmap")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("distance_fade_min")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("grow")).get_type() != Variant::NIL) {
			return false;
		}
		if (!p_traits.depth_only && (ms->material_get_declared_param(p_material_rid, SNAME("texture_roughness")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_metallic")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_orm")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_ambient_occlusion")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_detail_albedo")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_detail_mask")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_detail_normal")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("rim")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("clearcoat")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("anisotropy_ratio")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("backlight")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("subsurface_scattering_strength")).get_type() != Variant::NIL)) {
			return false;
		}
		const String shader_code = ms->material_get_shader_code(p_material_rid);
		const bool tinted_by_vertices = shader_code.contains("*= COLOR");
		if (shader_code.contains("triplanar_texture(") || (tinted_by_vertices && !p_traits.depth_only)) {
			return false;
		}
		static const char *OTHER_LIGHTING[] = { "specular_disabled", "specular_toon", "diffuse_toon", "diffuse_lambert_wrap", "ambient_light_disabled", "shadows_disabled", "vertex_lighting", "fog_disabled", "specular_occlusion_" };
		for (const char *mode : OTHER_LIGHTING) {
			if (!p_traits.depth_only && shader_code.contains(mode)) {
				return false;
			}
		}
		static const bool burley_allowed = !bool(GLOBAL_GET("rendering/shading/overrides/force_lambert_over_burley"));
		VisbufMaterialDescGpu sdesc = {};
		Color col(1.0f, 1.0f, 1.0f, 1.0f);
		_read_color(std_albedo_v, col);
		const Color lin = col.srgb_to_linear();
		sdesc.base_color_factor[0] = lin.r;
		sdesc.base_color_factor[1] = lin.g;
		sdesc.base_color_factor[2] = lin.b;
		sdesc.base_color_factor[3] = 1.0f;
		sdesc.metallic_roughness_emissive[0] = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("metallic")), 0.0f), 0.0f, 1.0f);
		sdesc.metallic_roughness_emissive[1] = CLAMP(_read_float(std_rough_v, 0.5f), 0.0f, 1.0f);
		sdesc.metallic_roughness_emissive[2] = 1.0f;
		const float std_specular = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("specular")), 0.5f), 0.0f, 1.0f);
		sdesc.metallic_roughness_emissive[3] = 4.0f * std_specular * std_specular;
		sdesc.uv_scale_offset[0] = 1.0f;
		sdesc.uv_scale_offset[1] = 1.0f;
		sdesc.uv_scale_offset[2] = 0.0f;
		sdesc.uv_scale_offset[3] = 0.0f;
		const Variant uv1_s = ms->material_get_declared_param(p_material_rid, SNAME("uv1_scale"));
		if (uv1_s.get_type() == Variant::VECTOR3) {
			const Vector3 s = uv1_s;
			sdesc.uv_scale_offset[0] = float(s.x);
			sdesc.uv_scale_offset[1] = float(s.y);
		}
		const Variant uv1_o = ms->material_get_declared_param(p_material_rid, SNAME("uv1_offset"));
		if (uv1_o.get_type() == Variant::VECTOR3) {
			const Vector3 o = uv1_o;
			sdesc.uv_scale_offset[2] = float(o.x);
			sdesc.uv_scale_offset[3] = float(o.y);
		}
		sdesc.albedo_tex_index = INVALID_TEX_INDEX;
		sdesc.normal_tex_index = INVALID_TEX_INDEX;
		sdesc.orm_tex_index = INVALID_TEX_INDEX;
		sdesc.flags = 0u;
		sdesc.specular_color_ior[0] = 1.0f;
		sdesc.specular_color_ior[1] = 1.0f;
		sdesc.specular_color_ior[2] = 1.0f;
		sdesc.specular_color_ior[3] = 1.5f;
		sdesc.specular_ior_min = 1.5f;
		sdesc.specular_weight_range[0] = 0.0f;
		sdesc.specular_weight_range[1] = 1.0f;
		sdesc.spec_tex_index = INVALID_TEX_INDEX;
		sdesc.emission_tex_index = INVALID_TEX_INDEX;
		sdesc.base_weight_tex_index = INVALID_TEX_INDEX;
		sdesc.instance_params = UINT32_MAX;
		sdesc.extra_flags = normal_scale | MAT_EXTRA_ENGINE_SKY | (burley_allowed && shader_code.contains("diffuse_burley") ? MAT_EXTRA_BURLEY : 0u) | (tinted_by_vertices ? MAT_EXTRA_VERTEX_ALPHA : 0u);
		const RID alb_tex = _read_rid(ms->material_get_declared_param(p_material_rid, SNAME("texture_albedo")));
		if (alb_tex.is_valid()) {
			const uint32_t slot = _register_texture(alb_tex, true);
			if (slot != INVALID_TEX_INDEX) {
				sdesc.albedo_tex_index = slot;
				sdesc.flags |= MAT_FLAG_HAS_ALBEDO_TEX;
			} else {
				r_reason = REJECT_TEXTURE_NOT_READY;
				return false;
			}
		}
		const float alpha_thresh = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("alpha_scissor_threshold")), 0.5f), 0.0f, 1.0f);
		const float base_alpha = CLAMP(col.a, 0.0f, 1.0f);
		sdesc.flags |= (uint32_t(Math::round(alpha_thresh * 255.0f)) & 0xFFu) << 8u;
		sdesc.flags |= (uint32_t(Math::round(base_alpha * 255.0f)) & 0xFFu) << 16u;
		const RID nrm_tex = _read_rid(ms->material_get_declared_param(p_material_rid, SNAME("texture_normal")));
		if (nrm_tex.is_valid() && !p_traits.depth_only) {
			const uint32_t slot = _register_texture(nrm_tex, false);
			if (slot != INVALID_TEX_INDEX) {
				sdesc.normal_tex_index = slot;
				sdesc.flags |= MAT_FLAG_HAS_NORMAL_TEX;
			} else {
				r_reason = REJECT_TEXTURE_NOT_READY;
				return false;
			}
		}
		const float glow_energy = _read_float(ms->material_get_declared_param(p_material_rid, SNAME("emission_energy")), 0.0f);
		if (!p_traits.depth_only && glow_energy > 0.001f) {
			Color glow_color(0.0f, 0.0f, 0.0f, 1.0f);
			_read_color(ms->material_get_declared_param(p_material_rid, SNAME("emission")), glow_color);
			const RID glow_tex = _read_rid(ms->material_get_declared_param(p_material_rid, SNAME("texture_emission")));
			const bool multiplies = shader_code.contains("(emission.rgb * emission_tex)");
			const bool is_black = glow_color.r + glow_color.g + glow_color.b <= 0.0f;
			if (glow_tex.is_valid() && !multiplies) {
				if (!is_black) {
					return false;
				}
				glow_color = Color(1.0f, 1.0f, 1.0f, 1.0f);
			}
			if (glow_tex.is_valid() && shader_code.contains("texture(texture_emission, base_uv2)")) {
				return false;
			}
			if (glow_tex.is_valid() || (!multiplies && !is_black)) {
				if (!_set_emission(sdesc, glow_color, Vector2(glow_energy, glow_energy), glow_tex, r_reason)) {
					return false;
				}
			}
		}
		r_desc = sdesc;
		return true;
	}
	const bool has_weight_tex = !p_traits.depth_only && ms->material_get_declared_param(p_material_rid, SNAME("use_diffuse_roughness_anisotropy_base_weight_coat_weight_texture")).booleanize();
	const float coat_weight = p_traits.depth_only ? 0.0f : _read_float(ms->material_get_declared_param(p_material_rid, SNAME("coat_weight")), 0.0f);
	const bool has_subsurface = !p_traits.depth_only && _read_float(ms->material_get_declared_param(p_material_rid, SNAME("subsurface_weight")), 0.0f) > 0.001f;
	const bool full_shader = !p_traits.depth_only && _is_full_shader(p_material_rid);
	if ((has_weight_tex || has_subsurface || coat_weight > 0.001f) && full_shader) {
		r_reason = has_weight_tex ? REJECT_BASE_WEIGHT_TEXTURE : REJECT_UNSUPPORTED;
		return false;
	}
	const bool has_weather = ms->material_declares_param(p_material_rid, SNAME("weather_surface_wetness"));
	if (full_shader && has_weather && water_shown) {
		return false;
	}
	if (p_traits.uses_vertex && ms->material_get_declared_param(p_material_rid, SNAME("depth_offset")).get_type() == Variant::NIL) {
		return false;
	}
	const float depth_off = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("depth_offset")), 0.0f), 0.0f, 1.0f);
	if (depth_off > 0.0255f ||
			ms->material_get_declared_param(p_material_rid, SNAME("base_color_opacity_custom0")).booleanize() ||
			ms->material_get_declared_param(p_material_rid, SNAME("hex_lattice")).get_type() != Variant::NIL ||
			ms->material_get_declared_param(p_material_rid, SNAME("layer_count")).get_type() != Variant::NIL ||
			ms->material_get_declared_param(p_material_rid, SNAME("flora_top")).get_type() != Variant::NIL ||
			ms->material_get_declared_param(p_material_rid, SNAME("strand_count")).get_type() != Variant::NIL ||
			ms->material_get_declared_param(p_material_rid, SNAME("cloth_positions")).get_type() != Variant::NIL) {
		return false;
	}
	if (!p_traits.depth_only && (_read_float(ms->material_get_declared_param(p_material_rid, SNAME("transmission_weight")), 0.0f) > 0.001f ||
			_read_float(ms->material_get_declared_param(p_material_rid, SNAME("flake_coverage")), 0.0f) > 0.001f ||
			ms->material_get_declared_param(p_material_rid, SNAME("use_coat_color_roughness_texture")).booleanize() ||
			ms->material_get_declared_param(p_material_rid, SNAME("use_fuzz_color_weight_texture")).booleanize() ||
			ms->material_get_declared_param(p_material_rid, SNAME("use_thin_film_weight_thickness_ior_thin_walled_texture")).booleanize() ||
			ms->material_get_declared_param(p_material_rid, SNAME("use_coat_normal_texture")).get_type() != Variant::NIL)) {
		return false;
	}

	VisbufMaterialDescGpu desc = {};
	desc.base_color_factor[0] = 0.8f;
	desc.base_color_factor[1] = 0.8f;
	desc.base_color_factor[2] = 0.8f;
	desc.base_color_factor[3] = 1.0f;
	desc.metallic_roughness_emissive[0] = 0.0f;
	desc.metallic_roughness_emissive[1] = 0.5f;
	desc.metallic_roughness_emissive[2] = 0.0f;
	desc.metallic_roughness_emissive[3] = 1.0f;
	desc.uv_scale_offset[0] = 1.0f;
	desc.uv_scale_offset[1] = 1.0f;
	desc.uv_scale_offset[2] = 0.0f;
	desc.uv_scale_offset[3] = 0.0f;
	desc.albedo_tex_index = INVALID_TEX_INDEX;
	desc.normal_tex_index = INVALID_TEX_INDEX;
	desc.orm_tex_index = INVALID_TEX_INDEX;
	desc.flags = 0u;
	desc.specular_color_ior[0] = 1.0f;
	desc.specular_color_ior[1] = 1.0f;
	desc.specular_color_ior[2] = 1.0f;
	desc.specular_color_ior[3] = 1.5f;
	desc.specular_weight_range[0] = 0.0f;
	desc.specular_weight_range[1] = 1.0f;
	desc.spec_tex_index = INVALID_TEX_INDEX;
	desc.emission_tex_index = INVALID_TEX_INDEX;
	desc.base_weight_tex_index = INVALID_TEX_INDEX;
	desc.instance_params = UINT32_MAX;
	desc.extra_flags = normal_scale | MAT_EXTRA_ISOTROPIC_ALPHA;
	if (ms->material_get_declared_param(p_material_rid, SNAME("use_vertex_alpha")).booleanize()) {
		desc.extra_flags |= MAT_EXTRA_VERTEX_ALPHA;
	}

	if (has_weather) {
		desc.extra_flags |= MAT_EXTRA_WEATHER | (full_shader ? MAT_EXTRA_FULL_WEATHER : 0u);
	}
	if (ms->material_declares_param(p_material_rid, SNAME("leaf_through"))) {
		desc.extra_flags |= MAT_EXTRA_NO_PUDDLES;
	}

	const bool has_albedo_tex = has_albedo_v.booleanize();
	const bool use_tex_ranges = ms->material_get_declared_param(p_material_rid, SNAME("use_texture_ranges")).booleanize();
	float base_w = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("base_weight")), 1.0f), 0.0f, 1.0f);
	float most_coat = coat_weight;
	if (has_weight_tex) {
		Vector2 range(0.0f, base_w);
		if (use_tex_ranges) {
			const Variant range_v = ms->material_get_declared_param(p_material_rid, SNAME("base_weight_texture_range"));
			range = range_v.get_type() == Variant::VECTOR2 ? Vector2(range_v) : Vector2(0.0f, 1.0f);
			const Variant coat_range_v = ms->material_get_declared_param(p_material_rid, SNAME("coat_weight_texture_range"));
			most_coat = coat_range_v.get_type() == Variant::VECTOR2 ? float(MAX(Vector2(coat_range_v).x, Vector2(coat_range_v).y)) : 1.0f;
		}
		const RID tex = _read_rid(ms->material_get_declared_param(p_material_rid, SNAME("diffuse_roughness_anisotropy_base_weight_coat_weight_texture")));
		base_w = float(range.y);
		if (tex.is_valid()) {
			desc.base_weight_tex_index = _register_texture(tex, false);
			if (desc.base_weight_tex_index == INVALID_TEX_INDEX) {
				r_reason = REJECT_TEXTURE_NOT_READY;
				return false;
			}
			desc.extra_flags |= MAT_EXTRA_HAS_BASE_WEIGHT_TEX;
			desc.base_weight_range = uint32_t(Math::make_half_float(float(range.x))) | (uint32_t(Math::make_half_float(float(range.y))) << 16u);
			base_w = 1.0f;
		}
	}
	if (!(desc.extra_flags & MAT_EXTRA_HAS_BASE_WEIGHT_TEX)) {
		desc.base_weight_range = Math::make_half_float(base_w);
	}
	if (has_albedo_tex && use_tex_ranges) {
		Color tint(1.0f, 1.0f, 1.0f, 1.0f);
		_read_color(ms->material_get_declared_param(p_material_rid, SNAME("base_color_texture_tint")), tint);
		const Color lin = tint.srgb_to_linear();
		desc.base_color_factor[0] = lin.r * base_w;
		desc.base_color_factor[1] = lin.g * base_w;
		desc.base_color_factor[2] = lin.b * base_w;
		desc.base_color_factor[3] = base_w;
	} else {
		Color base_col(0.906332f, 0.906332f, 0.906332f, 1.0f);
		_read_color(ms->material_get_declared_param(p_material_rid, SNAME("base_color")), base_col);
		const Color lin = base_col.srgb_to_linear();
		desc.base_color_factor[0] = lin.r * base_w;
		desc.base_color_factor[1] = lin.g * base_w;
		desc.base_color_factor[2] = lin.b * base_w;
		desc.base_color_factor[3] = base_w;
	}

	desc.metallic_roughness_emissive[0] = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("base_metalness")), 0.0f), 0.0f, 1.0f);
	desc.metallic_roughness_emissive[1] = CLAMP(_read_float(rough_v, 0.3f), 0.0f, 1.0f);
	desc.metallic_roughness_emissive[2] = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("ambient_occlusion_strength")), 1.0f), 0.0f, 1.0f);
	desc.metallic_roughness_emissive[3] = MAX(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("specular_weight")), 1.0f), 0.0f);
	const float spec_ior = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("specular_ior")), 1.5f), 0.0f, 3.0f);
	desc.specular_color_ior[3] = spec_ior;
	desc.specular_ior_min = spec_ior;
	if (!ms->material_get_declared_param(p_material_rid, SNAME("indirect_specular_enabled")).booleanize()) {
		desc.extra_flags |= MAT_EXTRA_NO_SKY_MIRROR;
	}
	if (ms->material_get_declared_param(p_material_rid, SNAME("specular_adds_to_diffuse")).booleanize()) {
		desc.extra_flags |= MAT_EXTRA_SPECULAR_ADDS;
	}
	const bool has_spec_tex = !p_traits.depth_only && ms->material_get_declared_param(p_material_rid, SNAME("use_specular_color_ior_texture")).booleanize();
	if (has_spec_tex) {
		const RID tex = _read_rid(ms->material_get_declared_param(p_material_rid, SNAME("specular_color_ior_texture")));
		const uint32_t slot = _register_texture(tex, true);
		if (slot != INVALID_TEX_INDEX) {
			desc.spec_tex_index = slot;
			desc.extra_flags |= MAT_EXTRA_HAS_SPEC_TEX;
		} else if (tex.is_valid()) {
			r_reason = REJECT_TEXTURE_NOT_READY;
			return false;
		}
		const Variant ior_range_v = ms->material_get_declared_param(p_material_rid, SNAME("specular_ior_texture_range"));
		if (ior_range_v.get_type() == Variant::VECTOR2) {
			const Vector2 ior_range = ior_range_v;
			desc.specular_ior_min = float(ior_range.x);
			desc.specular_color_ior[3] = float(ior_range.y);
		}
	}
	if (most_coat > 0.001f && desc.specular_color_ior[3] >= 0.0001f) {
		if (has_weight_tex || desc.specular_ior_min != desc.specular_color_ior[3]) {
			r_reason = has_weight_tex ? REJECT_BASE_WEIGHT_TEXTURE : REJECT_UNSUPPORTED;
			return false;
		}
		const float coat_ior = MAX(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("coat_ior")), 1.6f), 0.0001f);
		desc.extra_flags |= MAT_EXTRA_COATED;
		desc.base_weight_tex_index = uint32_t(Math::make_half_float(MIN(most_coat, 1.0f))) | (uint32_t(Math::make_half_float(coat_ior)) << 16u);
		desc.base_weight_range |= uint32_t(Math::make_half_float(desc.specular_ior_min)) << 16u;
		const float under_coat = MAX(desc.specular_ior_min / coat_ior, coat_ior / desc.specular_ior_min);
		desc.specular_ior_min = Math::lerp(desc.specular_ior_min, under_coat, MIN(most_coat, 1.0f));
		desc.specular_color_ior[3] = desc.specular_ior_min;
	}
	Color spec_col(1.0f, 1.0f, 1.0f, 1.0f);
	if (has_spec_tex && use_tex_ranges) {
		_read_color(ms->material_get_declared_param(p_material_rid, SNAME("specular_color_texture_tint")), spec_col);
	} else {
		_read_color(ms->material_get_declared_param(p_material_rid, SNAME("specular_color")), spec_col);
	}
	const Color spec_lin = spec_col.srgb_to_linear();
	desc.specular_color_ior[0] = spec_lin.r;
	desc.specular_color_ior[1] = spec_lin.g;
	desc.specular_color_ior[2] = spec_lin.b;
	if (use_tex_ranges) {
		const Variant sw_range_v = ms->material_get_declared_param(p_material_rid, SNAME("specular_weight_texture_range"));
		if (sw_range_v.get_type() == Variant::VECTOR2) {
			const Vector2 swr = sw_range_v;
			desc.specular_weight_range[0] = MAX(float(swr.x), 0.0f);
			desc.specular_weight_range[1] = MAX(float(swr.y), 0.0f);
			desc.extra_flags |= MAT_EXTRA_USE_SPEC_WEIGHT_RANGE;
		}
	}
	desc.base_color_factor[3] = 0.0f;
	if (use_tex_ranges && ms->material_get_declared_param(p_material_rid, SNAME("use_roughness_metalness_occlusion_specular_weight_texture")).booleanize()) {
		desc.flags |= (1u << 6);
		const Variant r_range_v = ms->material_get_declared_param(p_material_rid, SNAME("specular_roughness_texture_range"));
		if (r_range_v.get_type() == Variant::VECTOR2) {
			const Vector2 rr = r_range_v;
			desc.base_color_factor[3] = CLAMP(float(rr.x), 0.0f, 1.0f);
			desc.metallic_roughness_emissive[1] = CLAMP(float(rr.y), 0.0f, 1.0f);
		} else {
			desc.base_color_factor[3] = 0.0f;
			desc.metallic_roughness_emissive[1] = 1.0f;
		}
		const Variant m_range_v = ms->material_get_declared_param(p_material_rid, SNAME("base_metalness_texture_range"));
		if (m_range_v.get_type() == Variant::VECTOR2) {
			const Vector2 mr = m_range_v;
			desc.metallic_roughness_emissive[0] = CLAMP(float(mr.y), 0.0f, 1.0f);
			desc.metalness_min = CLAMP(float(mr.x), 0.0f, 1.0f);
		} else {
			desc.metallic_roughness_emissive[0] = 1.0f;
		}
	}

	const Variant uv_scale_v = ms->material_get_declared_param(p_material_rid, SNAME("uv_scale"));
	if (uv_scale_v.get_type() == Variant::VECTOR2) {
		const Vector2 s = uv_scale_v;
		desc.uv_scale_offset[0] = float(s.x);
		desc.uv_scale_offset[1] = float(s.y);
	}
	const Variant uv_off_v = ms->material_get_declared_param(p_material_rid, SNAME("uv_offset"));
	if (uv_off_v.get_type() == Variant::VECTOR2) {
		const Vector2 o = uv_off_v;
		desc.uv_scale_offset[2] = float(o.x);
		desc.uv_scale_offset[3] = float(o.y);
	}

	if (has_albedo_tex) {
		const RID tex = _read_rid(ms->material_get_declared_param(p_material_rid, SNAME("base_color_opacity_texture")));
		const uint32_t slot = _register_texture(tex, true);
		if (slot != INVALID_TEX_INDEX) {
			desc.albedo_tex_index = slot;
			desc.flags |= MAT_FLAG_HAS_ALBEDO_TEX;
		} else if (tex.is_valid()) {
			r_reason = REJECT_TEXTURE_NOT_READY;
			return false;
		}
	}
	float opbr_thresh = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("alpha_scissor_threshold")), 0.5f), 0.0f, 1.0f);
	float opbr_alpha = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("geometry_opacity")), 1.0f), 0.0f, 1.0f);
	if (p_traits.alpha_clip && has_albedo_tex && use_tex_ranges) {
		const Variant opacity_range_v = ms->material_get_declared_param(p_material_rid, SNAME("geometry_opacity_texture_range"));
		const Vector2 opacity_range = opacity_range_v.get_type() == Variant::VECTOR2 ? Vector2(opacity_range_v) : Vector2(0.0f, 1.0f);
		opbr_alpha = float(opacity_range.y);
		if (Math::abs(opacity_range.x) > 0.001f || opacity_range.y < 0.0f || opacity_range.y > 1.0f) {
			const float span = float(opacity_range.y - opacity_range.x);
			opbr_thresh = span > 0.001f ? (opbr_thresh - float(opacity_range.x)) / span : -1.0f;
			if (opbr_thresh < 0.0f || opbr_thresh > 1.0f || (desc.extra_flags & MAT_EXTRA_VERTEX_ALPHA) != 0u) {
				r_reason = REJECT_OPACITY_RANGE;
				return false;
			}
			opbr_alpha = 1.0f;
		}
	}
	desc.flags |= (uint32_t(Math::round(opbr_thresh * 255.0f)) & 0xFFu) << 8u;
	desc.flags |= (uint32_t(Math::round(opbr_alpha * 255.0f)) & 0xFFu) << 16u;
	if (ms->material_get_declared_param(p_material_rid, SNAME("use_vertex_color")).booleanize()) {
		desc.flags |= MAT_FLAG_USE_VERTEX_COLOR;
		if (ms->material_get_declared_param(p_material_rid, SNAME("vertex_color_is_srgb")).booleanize()) {
			desc.flags |= MAT_FLAG_VCOL_SRGB;
		}
	}
	desc.flags |= (uint32_t(Math::round(depth_off * 10000.0f)) & 0xFFu) << 24u;
	if (!p_traits.depth_only && ms->material_get_declared_param(p_material_rid, SNAME("use_normal_texture")).booleanize()) {
		const RID tex = _read_rid(ms->material_get_declared_param(p_material_rid, SNAME("normal_texture")));
		const uint32_t slot = _register_texture(tex, false);
		if (slot != INVALID_TEX_INDEX) {
			desc.normal_tex_index = slot;
			desc.flags |= MAT_FLAG_HAS_NORMAL_TEX;
			if (ms->material_get_declared_param(p_material_rid, SNAME("normal_texture_green_down")).booleanize()) {
				desc.flags |= (1u << 3);
			}
		} else if (tex.is_valid()) {
			r_reason = REJECT_TEXTURE_NOT_READY;
			return false;
		}
	}
	if (!p_traits.depth_only && ms->material_get_declared_param(p_material_rid, SNAME("use_roughness_metalness_occlusion_specular_weight_texture")).booleanize()) {
		const RID tex = _read_rid(ms->material_get_declared_param(p_material_rid, SNAME("roughness_metalness_occlusion_specular_weight_texture")));
		const uint32_t slot = _register_texture(tex, false);
		if (slot != INVALID_TEX_INDEX) {
			desc.orm_tex_index = slot;
			desc.flags |= MAT_FLAG_HAS_ORM_TEX;
			const int sp = int(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("specular_packing")), 0.0f));
			if (sp != 0) {
				desc.flags |= (1u << 4);
				if (sp == 2) {
					desc.extra_flags |= MAT_EXTRA_SPEC_PACKING_2;
				}
			}
		} else if (tex.is_valid()) {
			r_reason = REJECT_TEXTURE_NOT_READY;
			return false;
		}
	}

	const bool has_glow_tex = ms->material_get_declared_param(p_material_rid, SNAME("use_emission_mask_texture")).booleanize();
	const bool glows_by_range = has_glow_tex && use_tex_ranges;
	Vector2 luminance(0.0f, _read_float(ms->material_get_declared_param(p_material_rid, SNAME("emission_luminance")), 0.0f));
	if (!p_traits.depth_only && (glows_by_range || luminance.y > 0.001f)) {
		Color glow_color(1.0f, 1.0f, 1.0f, 1.0f);
		_read_color(ms->material_get_declared_param(p_material_rid, glows_by_range ? SNAME("emission_color_texture_tint") : SNAME("emission_color")), glow_color);
		if (glows_by_range) {
			const Variant range_v = ms->material_get_declared_param(p_material_rid, SNAME("emission_luminance_texture_range"));
			luminance = range_v.get_type() == Variant::VECTOR2 ? Vector2(range_v) : Vector2(0.0f, 1000.0f);
		}
		if (!_set_emission(desc, glow_color, luminance, has_glow_tex ? _read_rid(ms->material_get_declared_param(p_material_rid, SNAME("emission_mask_texture"))) : RID(), r_reason)) {
			return false;
		}
		desc.instance_params = _pack_instance_params(p_material_rid);
	}

	r_desc = desc;
	return true;
}

void VisbufMaterialTable::_reject_material(RID p_material_rid, uint32_t p_version, bool p_depth_only, RejectReason p_reason) {
	known_materials[p_depth_only].rejected.insert(p_material_rid, p_version);
	if (p_reason == REJECT_TEXTURE_NOT_READY) {
		texture_retry_materials.push_back(p_material_rid);
		if (free_texture_slots.is_empty() && texture_rids.size() >= MAX_BINDLESS_TEXTURES) {
			p_reason = REJECT_TABLE_FULL;
		}
	}
	reject_counts[p_reason]++;
	static const bool log = !OS::get_singleton()->get_environment("OPENCW_VISBUF_REJECTS").is_empty();
	if (unlikely(log)) {
		static const char *names[REJECT_MAX] = { "unsupported", "texture not ready", "opacity range", "base weight texture", "next pass", "table full" };
		const RID tex = _read_rid(MaterialStorage::get_singleton()->material_get_declared_param(p_material_rid, SNAME("base_color_opacity_texture")));
		static const char *inputs[] = { "transmission_weight", "subsurface_weight", "coat_weight", "flake_coverage", "depth_offset", "emission_luminance", "base_color_opacity_custom0", "use_coat_color_roughness_texture", "use_fuzz_color_weight_texture", "use_thin_film_weight_thickness_ior_thin_walled_texture", "use_diffuse_roughness_anisotropy_base_weight_coat_weight_texture", "use_coat_normal_texture", "hex_lattice", "layer_count", "flora_top", "strand_count", "cloth_positions", "albedo", "texture_heightmap", "distance_fade_min", "grow", "texture_roughness", "texture_metallic", "texture_orm", "texture_ambient_occlusion", "texture_detail_albedo", "texture_detail_mask", "texture_detail_normal", "rim", "clearcoat", "anisotropy_ratio", "backlight", "subsurface_scattering_strength" };
		String used;
		for (const char *input : inputs) {
			const Variant value = MaterialStorage::get_singleton()->material_get_declared_param(p_material_rid, input);
			if (value.get_type() != Variant::NIL && value.booleanize()) {
				used += vformat(" %s=%s", input, value.is_num() || value.get_type() == Variant::BOOL ? String(value) : String("set"));
			}
		}
		const String code = MaterialStorage::get_singleton()->material_get_shader_code(p_material_rid);
		print_line(vformat("[GARDEN_VISBUF_REJECT] %s | %s | shader %d %s |%s", names[p_reason], tex.is_valid() ? TextureStorage::get_singleton()->texture_get_path(tex) : String("no colour texture"), int64_t(code.length()), code.get_slicec('\n', 1).left(120), used));
	}
}

void VisbufMaterialTable::set_texture_filter(float p_mipmap_bias, uint32_t p_anisotropy_level) {
	RD *rd = RD::get_singleton();
	if (sampler_bias == p_mipmap_bias && sampler_anisotropy == p_anisotropy_level) {
		return;
	}
	if (linear_sampler.is_valid()) {
		if (rd->get_frames_drawn() < sampler_change_frame + 60u) {
			return;
		}
		rd->free_rid(linear_sampler);
		linear_sampler = RID();
	}
	sampler_change_frame = rd->get_frames_drawn();
	sampler_bias = p_mipmap_bias;
	sampler_anisotropy = p_anisotropy_level;
}

void VisbufMaterialTable::_read_material_again(uint32_t p_id) {
	material_versions[p_id] = 0;
	MaterialStorage::get_singleton()->visbuf_look_up_again(material_rids[p_id]);
}

void VisbufMaterialTable::_look_up_refused_again() {
	for (const KeyValue<RID, uint32_t> &refused : known_materials[0].rejected) {
		MaterialStorage::get_singleton()->visbuf_look_up_again(refused.key);
	}
	known_materials[0].rejected.clear();
}

void VisbufMaterialTable::begin_frame() {
	if (!texture_retry_materials.is_empty()) {
		const uint64_t now = OS::get_singleton()->get_ticks_usec();
		if (now - texture_retry_usec > TEXTURE_RETRY_INTERVAL_USEC) {
			texture_retry_usec = now;
			for (const RID &material : texture_retry_materials) {
				known_materials[0].rejected.erase(material);
				known_materials[1].rejected.erase(material);
				MaterialStorage::get_singleton()->visbuf_look_up_again(material);
			}
			texture_retry_materials.clear();
		}
	}
	const uint32_t all_parts = GLOBAL_GET_CACHED(uint32_t, "rendering/occlusion/visbuf_own_light_parts");
	const uint32_t parts = all_parts & LIGHT_PART_GLOW;
	if (parts != light_parts) {
		light_parts = parts;
		_look_up_refused_again();
		for (uint32_t i = 0; i < materials.size(); i++) {
			_read_material_again(i);
		}
	}
	float water = 0.0f;
	if (all_parts & LIGHT_PART_WET) {
		const MaterialStorage *ms = MaterialStorage::get_singleton();
		water = MAX(water, _read_float(ms->global_shader_parameter_get_shown(SNAME("weather_surface_wetness")), 0.0f));
		water = MAX(water, _read_float(ms->global_shader_parameter_get_shown(SNAME("weather_puddle_level")), 0.0f));
		water = MAX(water, _read_float(ms->global_shader_parameter_get_shown(SNAME("weather_surface_ice")), 0.0f));
	}
	if ((water > (water_shown ? 0.002f : 0.01f)) != water_shown) {
		water_shown = !water_shown;
		if (water_shown) {
			for (uint32_t i = 0; i < materials.size(); i++) {
				if (materials[i].extra_flags & MAT_EXTRA_FULL_WEATHER) {
					_read_material_again(i);
				}
			}
		} else {
			_look_up_refused_again();
		}
	}
	_collect_lost_textures();
	_sweep_materials();
}

void VisbufMaterialTable::_mark_material_dirty(uint32_t p_id) {
	dirty_material_min = MIN(dirty_material_min, p_id);
	dirty_material_max = MAX(dirty_material_max, p_id + 1u);
	largest_depth_offset = MAX(largest_depth_offset, materials[p_id].flags >> 24u);
}

void VisbufMaterialTable::_set_material_feedback(uint32_t p_id) {
	materials[p_id].feedback_index = UINT32_MAX;
	RID feedback;
#ifdef MODULE_TEXTURE_STREAMING_ENABLED
	const MaterialStorage::MaterialData *data = MaterialStorage::get_singleton()->material_get_data(material_rids[p_id], MaterialStorage::SHADER_TYPE_3D);
	if (data != nullptr && data->material_feedback_rid.is_valid()) {
		feedback = data->material_feedback_rid;
		materials[p_id].feedback_index = TextureStreaming::get_singleton()->feedback_buffer_material_index(feedback);
	}
#endif
	streamed_materials += uint32_t(feedback.is_valid()) - uint32_t(material_feedback[p_id].is_valid());
	material_feedback[p_id] = feedback;
}

void VisbufMaterialTable::_refresh_material_feedback(uint32_t p_id) {
	const uint32_t last_index = materials[p_id].feedback_index;
	_set_material_feedback(p_id);
	if (materials[p_id].feedback_index != last_index) {
		_mark_material_dirty(p_id);
	}
}

void VisbufMaterialTable::_sweep_materials() {
	RID current_buffer;
#ifdef MODULE_TEXTURE_STREAMING_ENABLED
	if (streamed_materials > 0) {
		current_buffer = TextureStreaming::get_singleton()->feedback_buffer_get_uniform_rid();
	}
#endif
	const bool looks_at_all = current_buffer.is_valid() != feedback_buffer.is_valid();
	feedback_buffer = current_buffer;
	MaterialStorage::get_singleton()->visbuf_take_feedback_changes(feedback_changes);
	for (const RID &material : feedback_changes) {
		for (const KnownMaterials &known : known_materials) {
			if (const uint32_t *id = known.ids.getptr(material)) {
				_refresh_material_feedback(*id);
			}
		}
	}
	const uint32_t count = materials.size();
	if (count == 0u) {
		return;
	}
	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	const uint64_t passed_usec = looks_at_all ? MATERIAL_SWEEP_USEC : MIN(now - material_sweep_usec, MATERIAL_SWEEP_USEC);
	const uint32_t rows = MIN(uint32_t(uint64_t(count) * passed_usec / MATERIAL_SWEEP_USEC) + 1u, count);
	material_sweep_usec = now;
	const MaterialStorage *ms = MaterialStorage::get_singleton();
	for (uint32_t i = 0; i < rows; i++) {
		const uint32_t id = material_sweep_at < count ? material_sweep_at : 0u;
		material_sweep_at = id + 1u;
		if (material_rids[id].is_null()) {
			continue;
		}
		if (ms->material_get_visbuf_version(material_rids[id]) == 0u) {
			KnownMaterials &known = known_materials[material_traits[id].depth_only];
			known.ids.erase(material_rids[id]);
			known.rejected.erase(material_rids[id]);
			streamed_materials -= uint32_t(material_feedback[id].is_valid());
			material_rids[id] = RID();
			material_feedback[id] = RID();
			material_versions[id] = 0;
			materials[id].albedo_tex_index = INVALID_TEX_INDEX;
			materials[id].normal_tex_index = INVALID_TEX_INDEX;
			materials[id].orm_tex_index = INVALID_TEX_INDEX;
			materials[id].spec_tex_index = INVALID_TEX_INDEX;
			materials[id].emission_tex_index = INVALID_TEX_INDEX;
			materials[id].base_weight_tex_index = INVALID_TEX_INDEX;
			materials[id].feedback_index = UINT32_MAX;
			free_material_ids.push_back(id);
			continue;
		}
		_refresh_material_feedback(id);
	}
}

uint32_t VisbufMaterialTable::get_or_register_material(RID p_material_rid, bool p_uses_vertex, bool p_alpha_clip, bool p_depth_only) {
	if (p_material_rid.is_null()) {
		return UINT32_MAX;
	}
	MaterialStorage *ms = MaterialStorage::get_singleton();
	if (!ms) {
		return UINT32_MAX;
	}
	const uint32_t cur_ver = ms->material_get_visbuf_version(p_material_rid);
	if (cur_ver == 0u) {
		return UINT32_MAX;
	}
	const ShaderTraits traits = { p_uses_vertex, p_alpha_clip, p_depth_only };
	KnownMaterials &known = known_materials[p_depth_only];
	if (const uint32_t *existing = known.ids.getptr(p_material_rid)) {
		const uint32_t id = *existing;
		if (material_versions[id] == cur_ver) {
			return id;
		}
		if (const uint32_t *rej_ver = known.rejected.getptr(p_material_rid)) {
			if (*rej_ver == cur_ver) {
				return UINT32_MAX;
			}
		}
		VisbufMaterialDescGpu desc = {};
		RejectReason reason;
		if (!_extract_material_desc(p_material_rid, desc, traits, reason)) {
			_reject_material(p_material_rid, cur_ver, p_depth_only, reason);
			return UINT32_MAX;
		}
		known.rejected.erase(p_material_rid);
		materials[id] = desc;
		material_versions[id] = cur_ver;
		material_traits[id] = traits;
		_set_material_feedback(id);
		_mark_material_dirty(id);
		return id;
	}
	if (const uint32_t *rej_ver = known.rejected.getptr(p_material_rid)) {
		if (*rej_ver == cur_ver) {
			return UINT32_MAX;
		}
	}
	if (free_material_ids.is_empty() && materials.size() >= MAX_MATERIALS - 1u) {
		texture_retry_materials.push_back(p_material_rid);
		reject_counts[REJECT_TABLE_FULL]++;
		return UINT32_MAX;
	}
	VisbufMaterialDescGpu desc = {};
	RejectReason reason;
	if (!_extract_material_desc(p_material_rid, desc, traits, reason)) {
		_reject_material(p_material_rid, cur_ver, p_depth_only, reason);
		return UINT32_MAX;
	}
	known.rejected.erase(p_material_rid);
	uint32_t id = materials.size();
	if (free_material_ids.is_empty()) {
		materials.push_back(desc);
		material_versions.push_back(cur_ver);
		material_rids.push_back(p_material_rid);
		material_feedback.push_back(RID());
		material_traits.push_back(ShaderTraits());
	} else {
		id = free_material_ids[free_material_ids.size() - 1];
		free_material_ids.resize(free_material_ids.size() - 1);
		materials[id] = desc;
		material_versions[id] = cur_ver;
		material_rids[id] = p_material_rid;
		material_feedback[id] = RID();
	}
	material_traits[id] = traits;
	_set_material_feedback(id);
	_mark_material_dirty(id);
	known.ids.insert(p_material_rid, id);
	return id;
}

uint32_t VisbufMaterialTable::find_material(RID p_material_rid, bool p_depth_only) const {
	const uint32_t *id = known_materials[p_depth_only].ids.getptr(p_material_rid);
	return id ? *id : UINT32_MAX;
}

bool VisbufMaterialTable::refresh_material(uint32_t p_id) {
	if (p_id == blank_material) {
		return true;
	}
	const ShaderTraits traits = material_traits[p_id];
	return get_or_register_material(material_rids[p_id], traits.uses_vertex, traits.alpha_clip, traits.depth_only) == p_id;
}

uint32_t VisbufMaterialTable::get_blank_material() {
	if (blank_material == UINT32_MAX && (!free_material_ids.is_empty() || materials.size() < MAX_MATERIALS)) {
		VisbufMaterialDescGpu desc = {};
		desc.albedo_tex_index = INVALID_TEX_INDEX;
		desc.normal_tex_index = INVALID_TEX_INDEX;
		desc.orm_tex_index = INVALID_TEX_INDEX;
		desc.spec_tex_index = INVALID_TEX_INDEX;
		desc.emission_tex_index = INVALID_TEX_INDEX;
		desc.base_weight_tex_index = INVALID_TEX_INDEX;
		desc.feedback_index = UINT32_MAX;
		if (free_material_ids.is_empty()) {
			blank_material = materials.size();
			materials.push_back(desc);
			material_versions.push_back(0);
			material_rids.push_back(RID());
			material_feedback.push_back(RID());
			material_traits.push_back(ShaderTraits());
		} else {
			blank_material = free_material_ids[free_material_ids.size() - 1];
			free_material_ids.resize(free_material_ids.size() - 1);
			materials[blank_material] = desc;
			material_versions[blank_material] = 0;
			material_rids[blank_material] = RID();
			material_feedback[blank_material] = RID();
			material_traits[blank_material] = ShaderTraits();
		}
		_mark_material_dirty(blank_material);
	}
	return blank_material;
}

uint32_t VisbufMaterialTable::get_material_state(RID p_material_rid, bool p_uses_vertex, bool p_alpha_clip, bool p_depth_only) {
	if (get_or_register_material(p_material_rid, p_uses_vertex, p_alpha_clip, p_depth_only) != UINT32_MAX) {
		return STATE_TAKEN;
	}
	VisbufMaterialDescGpu desc = {};
	RejectReason reason = REJECT_UNSUPPORTED;
	if (_extract_material_desc(p_material_rid, desc, { p_uses_vertex, p_alpha_clip, p_depth_only }, reason)) {
		reason = REJECT_TABLE_FULL;
	} else if (reason == REJECT_TEXTURE_NOT_READY && free_texture_slots.is_empty() && texture_rids.size() >= MAX_BINDLESS_TEXTURES) {
		reason = REJECT_TABLE_FULL;
	}
	return STATE_MATERIAL_REFUSED + reason;
}

static bool _clear_dead_tex_ref(uint32_t &r_index, uint32_t &r_flags, uint32_t p_flag_bit, const bool *p_dead, uint32_t p_live_count) {
	if (r_index < p_live_count && p_dead[r_index]) {
		r_index = VisbufMaterialTable::INVALID_TEX_INDEX;
		r_flags &= ~p_flag_bit;
		return true;
	}
	return false;
}

void VisbufMaterialTable::_collect_lost_textures() {
	RD *rd = RD::get_singleton();
	TextureStorage *ts = TextureStorage::get_singleton();
	if (!rd || !ts) {
		return;
	}
	thread_local LocalVector<RID> lost;
	lost.clear();
	const bool can_update = rd->uniform_sets_can_update_textures();
	bool lists_whole = true;
	for (TextureList *list : { &resolve_list, &hw_list }) {
		for (const TextureListCopy &copy : list->copies) {
			if (rd->uniform_set_has_lost_textures(copy.set)) {
				rd->uniform_set_take_lost_textures(copy.set, lost);
			}
			lists_whole = lists_whole && (can_update || rd->uniform_set_is_valid(copy.set));
		}
	}
	if (can_update && !resolve_list.copies.is_empty()) {
		for (const uint32_t slot : changed_texture_slots) {
			if (texture_rids[slot].is_valid() && !rd->texture_is_valid(texture_rids[slot])) {
				lost.push_back(texture_rids[slot]);
			}
		}
	} else if (can_update || !lists_whole || !changed_texture_slots.is_empty()) {
		for (const RID &texture : texture_rids) {
			if (texture.is_valid() && !rd->texture_is_valid(texture)) {
				lost.push_back(texture);
			}
		}
	}
	if (lost.is_empty()) {
		return;
	}
	static bool dead[MAX_BINDLESS_TEXTURES];
	memset(dead, 0, sizeof(dead));
	bool any_dead = false;
	thread_local LocalVector<uint32_t> slots_with_other_alpha;
	slots_with_other_alpha.clear();
	const auto refresh_slot = [&](uint32_t p_slot) {
		TextureSource &source = texture_sources[p_slot];
		const RID replacement = _get_rd_texture(source.texture, source.srgb);
		if (replacement == texture_rids[p_slot]) {
			return;
		}
		changed_texture_slots.push_back(p_slot);
		if (replacement.is_valid() && rd->texture_is_valid(replacement)) {
			texture_rids[p_slot] = replacement;
			const bool has_alpha = _texture_has_alpha(source.texture);
			if (source.has_alpha != has_alpha) {
				source.has_alpha = has_alpha;
				slots_with_other_alpha.push_back(p_slot);
			}
			if (texture_to_slot.has(replacement)) {
				doubled_texture_slots.push_back(p_slot);
			} else {
				texture_to_slot.insert(replacement, p_slot);
			}
			return;
		}
		texture_rids[p_slot] = RID();
		texture_sources[p_slot] = TextureSource();
		free_texture_slots.push_back(p_slot);
		dead[p_slot] = true;
		any_dead = true;
	};
	const auto has_new_contents = [&](RID p_texture, uint32_t p_slot) {
		if (!rd->texture_is_valid(p_texture) || _get_rd_texture(texture_sources[p_slot].texture, texture_sources[p_slot].srgb) != p_texture) {
			return false;
		}
		if (!changed_texture_slots.has(p_slot)) {
			changed_texture_slots.push_back(p_slot);
		}
		return true;
	};
	for (const RID &texture : lost) {
		HashMap<RID, uint32_t>::Iterator E = texture_to_slot.find(texture);
		if (E && !has_new_contents(texture, E->value)) {
			const uint32_t slot = E->value;
			texture_to_slot.remove(E);
			refresh_slot(slot);
		}
		for (uint32_t i = 0; i < doubled_texture_slots.size();) {
			const uint32_t slot = doubled_texture_slots[i];
			if (texture_rids[slot] != texture || has_new_contents(texture, slot)) {
				i++;
				continue;
			}
			doubled_texture_slots.remove_at_unordered(i);
			refresh_slot(slot);
		}
	}
	if (!slots_with_other_alpha.is_empty()) {
		for (uint32_t mi = 0; mi < materials.size(); mi++) {
			if ((materials[mi].flags & MAT_FLAG_HAS_ALBEDO_TEX) != 0u && slots_with_other_alpha.has(materials[mi].albedo_tex_index)) {
				MaterialStorage::get_singleton()->visbuf_look_up_again(material_rids[mi]);
			}
		}
	}
	if (!any_dead) {
		return;
	}
	for (uint32_t mi = 0; mi < materials.size(); mi++) {
		VisbufMaterialDescGpu &m = materials[mi];
		bool changed = _clear_dead_tex_ref(m.albedo_tex_index, m.flags, MAT_FLAG_HAS_ALBEDO_TEX, dead, MAX_BINDLESS_TEXTURES);
		changed |= _clear_dead_tex_ref(m.normal_tex_index, m.flags, MAT_FLAG_HAS_NORMAL_TEX, dead, MAX_BINDLESS_TEXTURES);
		changed |= _clear_dead_tex_ref(m.orm_tex_index, m.flags, MAT_FLAG_HAS_ORM_TEX, dead, MAX_BINDLESS_TEXTURES);
		changed |= _clear_dead_tex_ref(m.spec_tex_index, m.extra_flags, MAT_EXTRA_HAS_SPEC_TEX, dead, MAX_BINDLESS_TEXTURES);
		changed |= _clear_dead_tex_ref(m.emission_tex_index, m.extra_flags, MAT_EXTRA_HAS_EMISSION_TEX, dead, MAX_BINDLESS_TEXTURES);
		changed |= _clear_dead_tex_ref(m.base_weight_tex_index, m.extra_flags, MAT_EXTRA_HAS_BASE_WEIGHT_TEX, dead, MAX_BINDLESS_TEXTURES);
		if (changed) {
			material_versions[mi] = 0;
			_mark_material_dirty(mi);
			MaterialStorage::get_singleton()->visbuf_look_up_again(material_rids[mi]);
		}
	}
}

void VisbufMaterialTable::_free_texture_list(TextureList &r_list) {
	RD *rd = RD::get_singleton();
	for (const TextureListCopy &copy : r_list.copies) {
		if (rd->uniform_set_is_valid(copy.set)) {
			rd->free_rid(copy.set);
		}
	}
	r_list.copies.clear();
	r_list.current = 0;
}

bool VisbufMaterialTable::_write_texture_slots(TextureListCopy &r_copy, bool p_all) {
	const RID default_white = TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	thread_local LocalVector<uint32_t> slots;
	thread_local LocalVector<RID> textures;
	slots.clear();
	textures.clear();
	const uint32_t count = p_all ? texture_rids.size() : r_copy.pending.size();
	for (uint32_t i = 0; i < count; i++) {
		const uint32_t slot = p_all ? i : r_copy.pending[i];
		slots.push_back(slot);
		textures.push_back(texture_rids[slot].is_valid() ? texture_rids[slot] : default_white);
	}
	if (count > 0 && !RD::get_singleton()->uniform_set_update_textures(r_copy.set, 1, slots, textures)) {
		return false;
	}
	r_copy.pending.clear();
	return true;
}

bool VisbufMaterialTable::_create_texture_list_copy(TextureList &r_list) {
	RD *rd = RD::get_singleton();
	const RID default_white = TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	static const bool can_update = rd->uniform_sets_can_update_textures();
	Vector<RID> textures;
	textures.resize(MAX_BINDLESS_TEXTURES);
	RID *textures_ptr = textures.ptrw();
	for (uint32_t i = 0; i < MAX_BINDLESS_TEXTURES; i++) {
		textures_ptr[i] = !can_update && i < texture_rids.size() && texture_rids[i].is_valid() ? texture_rids[i] : default_white;
	}
	Vector<RD::Uniform> uniforms;
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 0, linear_sampler));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, textures));
	TextureListCopy copy;
	copy.set = rd->uniform_set_create(uniforms, r_list.shader, 1);
	if (copy.set.is_null()) {
		return false;
	}
	if (can_update && (!rd->uniform_set_keep_without_textures(copy.set) || !_write_texture_slots(copy, true))) {
		rd->free_rid(copy.set);
		return false;
	}
	r_list.current = r_list.copies.size();
	r_list.copies.push_back(copy);
	return true;
}

bool VisbufMaterialTable::_prepare_texture_list(TextureList &r_list, RID p_shader) {
	RD *rd = RD::get_singleton();
	bool stale = r_list.shader != p_shader;
	for (const TextureListCopy &copy : r_list.copies) {
		stale = stale || !rd->uniform_set_is_valid(copy.set);
	}
	if (stale || (!r_list.copies.is_empty() && !r_list.copies[r_list.current].pending.is_empty() && !rd->uniform_sets_can_update_textures())) {
		_free_texture_list(r_list);
		r_list.shader = p_shader;
	}
	const uint64_t now = rd->get_frames_drawn();
	if (r_list.copies.is_empty()) {
		if (!_create_texture_list_copy(r_list)) {
			return false;
		}
	} else if (!r_list.copies[r_list.current].pending.is_empty()) {
		uint32_t oldest = 0;
		for (uint32_t i = 1; i < r_list.copies.size(); i++) {
			if (r_list.copies[i].last_frame < r_list.copies[oldest].last_frame) {
				oldest = i;
			}
		}
		if (r_list.copies[oldest].last_frame + rd->get_frame_delay() <= now) {
			if (!_write_texture_slots(r_list.copies[oldest], false)) {
				_free_texture_list(r_list);
				return false;
			}
			r_list.current = oldest;
		} else if (!_create_texture_list_copy(r_list)) {
			return false;
		}
	}
	r_list.copies[r_list.current].last_frame = now;
	return true;
}

bool VisbufMaterialTable::flush_and_prepare(RID p_resolve_shader, RID p_hw_shader) {
	if (materials.is_empty() || p_resolve_shader.is_null()) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (!rd || !TextureStorage::get_singleton()) {
		return false;
	}
	_collect_lost_textures();

	if (material_buffer.is_null()) {
		material_buffer = rd->storage_buffer_create(MAX_MATERIALS * sizeof(VisbufMaterialDescGpu));
		uploaded_materials = 0;
	}
	const uint32_t upload_from = MIN(uploaded_materials, dirty_material_min);
	const uint32_t upload_to = uploaded_materials < materials.size() ? materials.size() : dirty_material_max;
	if (upload_from < upload_to) {
		rd->buffer_update(material_buffer, uint64_t(upload_from) * sizeof(VisbufMaterialDescGpu), uint64_t(upload_to - upload_from) * sizeof(VisbufMaterialDescGpu), materials.ptr() + upload_from);
		uploaded_materials = materials.size();
		dirty_material_min = UINT32_MAX;
		dirty_material_max = 0;
	}

	if (linear_sampler.is_null()) {
		RD::SamplerState ss;
		ss.mag_filter = RD::SAMPLER_FILTER_LINEAR;
		ss.min_filter = RD::SAMPLER_FILTER_LINEAR;
		ss.mip_filter = RD::SAMPLER_FILTER_LINEAR;
		ss.repeat_u = RD::SAMPLER_REPEAT_MODE_REPEAT;
		ss.repeat_v = RD::SAMPLER_REPEAT_MODE_REPEAT;
		ss.repeat_w = RD::SAMPLER_REPEAT_MODE_REPEAT;
		ss.lod_bias = sampler_bias;
		ss.use_anisotropy = sampler_anisotropy > 0u;
		ss.anisotropy_max = float(1u << sampler_anisotropy);
		linear_sampler = rd->sampler_create(ss);
	}

	for (TextureList *list : { &resolve_list, &hw_list }) {
		for (TextureListCopy &copy : list->copies) {
			for (const uint32_t slot : changed_texture_slots) {
				copy.pending.push_back(slot);
			}
		}
	}
	changed_texture_slots.clear();
	return _prepare_texture_list(resolve_list, p_resolve_shader) && (p_hw_shader.is_null() || _prepare_texture_list(hw_list, p_hw_shader));
}
