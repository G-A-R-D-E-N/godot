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

#include "core/os/os.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_device.h"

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

} // namespace

VisbufMaterialTable::~VisbufMaterialTable() {
	cleanup();
}

void VisbufMaterialTable::cleanup() {
	RD *rd = RD::get_singleton();
	if (rd) {
		if (bindless_uniform_set.is_valid() && rd->uniform_set_is_valid(bindless_uniform_set)) {
			rd->free_rid(bindless_uniform_set);
		}
		if (hw_bindless_uniform_set.is_valid() && rd->uniform_set_is_valid(hw_bindless_uniform_set)) {
			rd->free_rid(hw_bindless_uniform_set);
		}
		if (linear_sampler.is_valid()) {
			rd->free_rid(linear_sampler);
		}
		if (material_buffer.is_valid()) {
			rd->free_rid(material_buffer);
		}
	}
	bindless_uniform_set = RID();
	bindless_shader = RID();
	hw_bindless_uniform_set = RID();
	hw_bindless_shader = RID();
	linear_sampler = RID();
	material_buffer = RID();
	materials.clear();
	material_versions.clear();
	material_to_id.clear();
	rejected_materials.clear();
	texture_retry_materials.clear();
	last_material_epoch = 0;
	reclaim_epoch = 0;
	material_epoch_changed = true;
	texture_rids.clear();
	texture_sources.clear();
	texture_resolve_uploaded.clear();
	texture_hw_alpha.clear();
	free_texture_slots.clear();
	texture_to_slot.clear();
	uploaded_materials = 0;
	dirty_material_min = UINT32_MAX;
	resolve_uploaded_textures = 0;
	hw_uploaded_textures = 0;
	last_bindless_rebuild_usec = 0;
	bindless_slot_reused = false;
	bindless_dirty = true;
	hw_bindless_dirty = true;
}

uint32_t VisbufMaterialTable::_register_texture(RID p_tex_rid, bool p_srgb) {
	if (p_tex_rid.is_null()) {
		return INVALID_TEX_INDEX;
	}
	TextureStorage *ts = TextureStorage::get_singleton();
	if (!ts) {
		return INVALID_TEX_INDEX;
	}
	const RID rd_tex = ts->texture_get_rd_texture(p_tex_rid, p_srgb);
	RD *rd = RD::get_singleton();
	if (rd_tex.is_null() || !rd || !rd->texture_is_valid(rd_tex)) {
		return INVALID_TEX_INDEX;
	}
	if (const uint32_t *existing = texture_to_slot.getptr(rd_tex)) {
		return *existing;
	}
	uint32_t slot = INVALID_TEX_INDEX;
	if (texture_rids.size() < MAX_BINDLESS_TEXTURES) {
		slot = texture_rids.size();
		texture_rids.push_back(rd_tex);
		texture_sources.push_back({ p_tex_rid, p_srgb });
		texture_resolve_uploaded.push_back(0);
		texture_hw_alpha.push_back(0);
	} else if (!free_texture_slots.is_empty()) {
		slot = free_texture_slots[free_texture_slots.size() - 1];
		free_texture_slots.resize(free_texture_slots.size() - 1);
		texture_rids[slot] = rd_tex;
		texture_sources[slot] = { p_tex_rid, p_srgb };
		texture_resolve_uploaded[slot] = 0;
		texture_hw_alpha[slot] = 0;
		bindless_slot_reused = true;
	} else {
		return INVALID_TEX_INDEX;
	}
	texture_to_slot.insert(rd_tex, slot);
	bindless_dirty = true;
	if (slot < hw_uploaded_textures) {
		hw_bindless_dirty = true;
	}
	return slot;
}

bool VisbufMaterialTable::_extract_material_desc(RID p_material_rid, VisbufMaterialDescGpu &r_desc, bool p_uses_vertex, bool p_alpha_clip, RejectReason &r_reason) {
	r_reason = REJECT_UNSUPPORTED;
	MaterialStorage *ms = MaterialStorage::get_singleton();
	if (!ms) {
		return false;
	}
	const uint32_t normal_scale = uint32_t(Math::make_half_float(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("normal_scale")), 1.0f))) << MAT_EXTRA_NORMAL_SCALE_SHIFT;
	const Variant has_albedo_v = ms->material_get_declared_param(p_material_rid, SNAME("use_base_color_opacity_texture"));
	const Variant rough_v = ms->material_get_declared_param(p_material_rid, SNAME("specular_roughness"));
	if (has_albedo_v.get_type() != Variant::BOOL || (rough_v.get_type() != Variant::FLOAT && rough_v.get_type() != Variant::INT)) {
		if (p_uses_vertex) {
			return false;
		}
		const Variant std_albedo_v = ms->material_get_declared_param(p_material_rid, SNAME("albedo"));
		const Variant std_rough_v = ms->material_get_declared_param(p_material_rid, SNAME("roughness"));
		if (std_albedo_v.get_type() != Variant::COLOR || (std_rough_v.get_type() != Variant::FLOAT && std_rough_v.get_type() != Variant::INT)) {
			return false;
		}
		if (_read_float(ms->material_get_declared_param(p_material_rid, SNAME("emission_energy")), 0.0f) > 0.001f ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_roughness")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_metallic")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_orm")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_ambient_occlusion")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_heightmap")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_emission")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_detail_albedo")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_detail_mask")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("texture_detail_normal")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("rim")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("clearcoat")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("anisotropy_ratio")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("backlight")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("subsurface_scattering_strength")).get_type() != Variant::NIL ||
				ms->material_get_declared_param(p_material_rid, SNAME("grow")).get_type() != Variant::NIL) {
			return false;
		}
		VisbufMaterialDescGpu sdesc = {};
		Color col(1.0f, 1.0f, 1.0f, 1.0f);
		_read_color(std_albedo_v, col);
		const Color lin = col.srgb_to_linear();
		sdesc.base_color_factor[0] = lin.r;
		sdesc.base_color_factor[1] = lin.g;
		sdesc.base_color_factor[2] = lin.b;
		sdesc.base_color_factor[3] = 1.0f;
		sdesc.metallic_roughness_emissive[0] = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("metallic")), 0.0f), 0.0f, 1.0f);
		sdesc.metallic_roughness_emissive[1] = CLAMP(_read_float(std_rough_v, 0.5f), 0.04f, 1.0f);
		sdesc.metallic_roughness_emissive[2] = 1.0f;
		sdesc.metallic_roughness_emissive[3] = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("specular")), 0.5f) * 2.0f, 0.0f, 1.0f);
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
		sdesc.specular_weight_range[0] = 0.0f;
		sdesc.specular_weight_range[1] = 1.0f;
		sdesc.spec_tex_index = INVALID_TEX_INDEX;
		sdesc.extra_flags = normal_scale;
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
		if (nrm_tex.is_valid()) {
			const uint32_t slot = _register_texture(nrm_tex, false);
			if (slot != INVALID_TEX_INDEX) {
				sdesc.normal_tex_index = slot;
				sdesc.flags |= MAT_FLAG_HAS_NORMAL_TEX;
			} else {
				r_reason = REJECT_TEXTURE_NOT_READY;
				return false;
			}
		}
		r_desc = sdesc;
		return true;
	}
	if (ms->material_get_declared_param(p_material_rid, SNAME("use_diffuse_roughness_anisotropy_base_weight_coat_weight_texture")).booleanize()) {
		r_reason = REJECT_BASE_WEIGHT_TEXTURE;
		return false;
	}
	if (p_uses_vertex && ms->material_get_declared_param(p_material_rid, SNAME("depth_offset")).get_type() == Variant::NIL) {
		return false;
	}
	const float depth_off = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("depth_offset")), 0.0f), 0.0f, 1.0f);
	if (_read_float(ms->material_get_declared_param(p_material_rid, SNAME("emission_luminance")), 0.0f) > 0.001f ||
			_read_float(ms->material_get_declared_param(p_material_rid, SNAME("transmission_weight")), 0.0f) > 0.001f ||
			_read_float(ms->material_get_declared_param(p_material_rid, SNAME("subsurface_weight")), 0.0f) > 0.001f ||
			depth_off > 0.0255f ||
			ms->material_get_declared_param(p_material_rid, SNAME("use_emission_mask_texture")).booleanize() ||
			ms->material_get_declared_param(p_material_rid, SNAME("use_vertex_alpha")).booleanize() ||
			ms->material_get_declared_param(p_material_rid, SNAME("base_color_opacity_custom0")).booleanize() ||
			ms->material_get_declared_param(p_material_rid, SNAME("use_coat_color_roughness_texture")).booleanize() ||
			ms->material_get_declared_param(p_material_rid, SNAME("use_fuzz_color_weight_texture")).booleanize() ||
			ms->material_get_declared_param(p_material_rid, SNAME("use_thin_film_weight_thickness_ior_thin_walled_texture")).booleanize() ||
			ms->material_get_declared_param(p_material_rid, SNAME("use_flakes")).booleanize() ||
			ms->material_get_declared_param(p_material_rid, SNAME("hex_lattice")).get_type() != Variant::NIL ||
			ms->material_get_declared_param(p_material_rid, SNAME("use_coat_normal_texture")).get_type() != Variant::NIL ||
			ms->material_get_declared_param(p_material_rid, SNAME("layer_count")).get_type() != Variant::NIL ||
			ms->material_get_declared_param(p_material_rid, SNAME("flora_top")).get_type() != Variant::NIL ||
			ms->material_get_declared_param(p_material_rid, SNAME("strand_count")).get_type() != Variant::NIL ||
			ms->material_get_declared_param(p_material_rid, SNAME("cloth_positions")).get_type() != Variant::NIL) {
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
	desc.extra_flags = normal_scale | MAT_EXTRA_ISOTROPIC_ALPHA;

	const bool has_albedo_tex = has_albedo_v.booleanize();
	const bool use_tex_ranges = ms->material_get_declared_param(p_material_rid, SNAME("use_texture_ranges")).booleanize();
	const float base_w = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("base_weight")), 1.0f), 0.0f, 1.0f);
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
	desc.metallic_roughness_emissive[1] = CLAMP(_read_float(rough_v, 0.3f), 0.04f, 1.0f);
	desc.metallic_roughness_emissive[2] = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("ambient_occlusion_strength")), 1.0f), 0.0f, 1.0f);
	desc.metallic_roughness_emissive[3] = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("specular_weight")), 1.0f), 0.0f, 2.0f);
	const float spec_ior = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("specular_ior")), 1.5f), 0.0f, 3.0f);
	desc.specular_color_ior[3] = spec_ior;
	if (spec_ior <= 0.001f) {
		desc.extra_flags |= MAT_EXTRA_COMPAT_F0;
	}
	const bool has_spec_tex = ms->material_get_declared_param(p_material_rid, SNAME("use_specular_color_ior_texture")).booleanize();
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
			const Vector2 ir = ior_range_v;
			if (ir.x <= 0.001f && ir.y <= 0.001f) {
				desc.specular_color_ior[3] = 0.0f;
				desc.extra_flags |= MAT_EXTRA_COMPAT_F0;
			}
		}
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
			desc.specular_weight_range[0] = CLAMP(float(swr.x), 0.0f, 2.0f);
			desc.specular_weight_range[1] = CLAMP(float(swr.y), 0.0f, 2.0f);
			desc.extra_flags |= MAT_EXTRA_USE_SPEC_WEIGHT_RANGE;
		}
	}
	desc.base_color_factor[3] = 0.0f;
	if (use_tex_ranges) {
		desc.flags |= (1u << 6);
		const Variant r_range_v = ms->material_get_declared_param(p_material_rid, SNAME("specular_roughness_texture_range"));
		if (r_range_v.get_type() == Variant::VECTOR2) {
			const Vector2 rr = r_range_v;
			desc.base_color_factor[3] = CLAMP(float(rr.x), 0.04f, 1.0f);
			desc.metallic_roughness_emissive[1] = CLAMP(float(rr.y), 0.04f, 1.0f);
		} else {
			desc.base_color_factor[3] = 0.04f;
			desc.metallic_roughness_emissive[1] = 1.0f;
		}
		const Variant m_range_v = ms->material_get_declared_param(p_material_rid, SNAME("base_metalness_texture_range"));
		if (m_range_v.get_type() == Variant::VECTOR2) {
			const Vector2 mr = m_range_v;
			desc.metallic_roughness_emissive[0] = CLAMP(float(mr.y), 0.0f, 1.0f);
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
	const float opbr_thresh = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("alpha_scissor_threshold")), 0.5f), 0.0f, 1.0f);
	float opbr_alpha = CLAMP(_read_float(ms->material_get_declared_param(p_material_rid, SNAME("geometry_opacity")), 1.0f), 0.0f, 1.0f);
	if (p_alpha_clip && has_albedo_tex && use_tex_ranges) {
		const Variant opacity_range_v = ms->material_get_declared_param(p_material_rid, SNAME("geometry_opacity_texture_range"));
		const Vector2 opacity_range = opacity_range_v.get_type() == Variant::VECTOR2 ? Vector2(opacity_range_v) : Vector2(0.0f, 1.0f);
		if (Math::abs(opacity_range.x) > 0.001f || opacity_range.y < 0.0f || opacity_range.y > 1.0f) {
			r_reason = REJECT_OPACITY_RANGE;
			return false;
		}
		opbr_alpha = float(opacity_range.y);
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
	if (ms->material_get_declared_param(p_material_rid, SNAME("use_normal_texture")).booleanize()) {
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
	if (ms->material_get_declared_param(p_material_rid, SNAME("use_roughness_metalness_occlusion_specular_weight_texture")).booleanize()) {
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

	r_desc = desc;
	return true;
}

void VisbufMaterialTable::_reject_material(RID p_material_rid, uint32_t p_version, RejectReason p_reason) {
	rejected_materials.insert(p_material_rid, p_version);
	if (p_reason == REJECT_TEXTURE_NOT_READY) {
		texture_retry_materials.push_back(p_material_rid);
	}
	reject_counts[p_reason]++;
	static const bool log = !OS::get_singleton()->get_environment("OPENCW_VISBUF_REJECTS").is_empty();
	if (unlikely(log)) {
		static const char *names[REJECT_MAX] = { "unsupported", "texture not ready", "opacity range", "base weight texture" };
		const RID tex = _read_rid(MaterialStorage::get_singleton()->material_get_declared_param(p_material_rid, SNAME("base_color_opacity_texture")));
		print_line(vformat("[GARDEN_VISBUF_REJECT] %s | %s", names[p_reason], tex.is_valid() ? TextureStorage::get_singleton()->texture_get_path(tex) : String("no colour texture")));
	}
}

bool VisbufMaterialTable::needs_flush() const {
	return bindless_dirty || hw_bindless_dirty || bindless_slot_reused || (bindless_uniform_set.is_valid() && !RD::get_singleton()->uniform_set_is_valid(bindless_uniform_set));
}

void VisbufMaterialTable::begin_frame() {
	if (!texture_retry_materials.is_empty()) {
		const uint64_t now = OS::get_singleton()->get_ticks_usec();
		if (now - texture_retry_usec > TEXTURE_RETRY_INTERVAL_USEC) {
			texture_retry_usec = now;
			for (const RID &material : texture_retry_materials) {
				rejected_materials.erase(material);
			}
			texture_retry_materials.clear();
			reclaim_epoch++;
		}
	}
	RD *rd = RD::get_singleton();
	if (rd && bindless_uniform_set.is_valid() && !rd->uniform_set_is_valid(bindless_uniform_set)) {
		bindless_uniform_set = RID();
		if (_reclaim_dead_textures()) {
			bindless_dirty = true;
			hw_bindless_dirty = true;
		}
	}
	const uint64_t cur_epoch = 1u + reclaim_epoch;
	material_epoch_changed = (cur_epoch != last_material_epoch);
	last_material_epoch = cur_epoch;
}

bool VisbufMaterialTable::is_material_bindless_ready(uint32_t p_mat_id, bool p_alpha_clip) const {
	if (!bindless_dirty && !hw_bindless_dirty && !bindless_slot_reused) {
		return true;
	}
	if (p_mat_id >= materials.size()) {
		return false;
	}
	if (bindless_uniform_set.is_null()) {
		return true;
	}
	if (bindless_slot_reused) {
		return false;
	}
	const VisbufMaterialDescGpu &m = materials[p_mat_id];
	if ((m.flags & MAT_FLAG_HAS_ALBEDO_TEX) != 0u && (m.albedo_tex_index >= texture_resolve_uploaded.size() || texture_resolve_uploaded[m.albedo_tex_index] != 1)) {
		return false;
	}
	if ((m.flags & MAT_FLAG_HAS_NORMAL_TEX) != 0u && (m.normal_tex_index >= texture_resolve_uploaded.size() || texture_resolve_uploaded[m.normal_tex_index] != 1)) {
		return false;
	}
	if ((m.flags & MAT_FLAG_HAS_ORM_TEX) != 0u && (m.orm_tex_index >= texture_resolve_uploaded.size() || texture_resolve_uploaded[m.orm_tex_index] != 1)) {
		return false;
	}
	if ((m.extra_flags & MAT_EXTRA_HAS_SPEC_TEX) != 0u && (m.spec_tex_index >= texture_resolve_uploaded.size() || texture_resolve_uploaded[m.spec_tex_index] != 1)) {
		return false;
	}
	if (p_alpha_clip && (m.flags & MAT_FLAG_HAS_ALBEDO_TEX) != 0u && (m.albedo_tex_index >= texture_hw_alpha.size() || texture_hw_alpha[m.albedo_tex_index] != 2)) {
		return false;
	}
	return true;
}

void VisbufMaterialTable::_mark_hw_bindless_if_needed(const VisbufMaterialDescGpu &p_desc, bool p_alpha_clip) {
	if (p_alpha_clip && (p_desc.flags & MAT_FLAG_HAS_ALBEDO_TEX) != 0u && p_desc.albedo_tex_index < texture_hw_alpha.size()) {
		if (texture_hw_alpha[p_desc.albedo_tex_index] == 0) {
			texture_hw_alpha[p_desc.albedo_tex_index] = 1;
			hw_bindless_dirty = true;
		} else if (texture_hw_alpha[p_desc.albedo_tex_index] == 1) {
			hw_bindless_dirty = true;
		}
	}
}

uint32_t VisbufMaterialTable::get_or_register_material(RID p_material_rid, bool p_uses_vertex, bool p_alpha_clip) {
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
	if (const uint32_t *existing = material_to_id.getptr(p_material_rid)) {
		const uint32_t id = *existing;
		if (material_versions[id] == cur_ver) {
			_mark_hw_bindless_if_needed(materials[id], p_alpha_clip);
			return id;
		}
		if (const uint32_t *rej_ver = rejected_materials.getptr(p_material_rid)) {
			if (*rej_ver == cur_ver) {
				return UINT32_MAX;
			}
		}
		VisbufMaterialDescGpu desc = {};
		RejectReason reason;
		if (!_extract_material_desc(p_material_rid, desc, p_uses_vertex, p_alpha_clip, reason)) {
			_reject_material(p_material_rid, cur_ver, reason);
			return UINT32_MAX;
		}
		rejected_materials.erase(p_material_rid);
		materials[id] = desc;
		material_versions[id] = cur_ver;
		dirty_material_min = MIN(dirty_material_min, id);
		_mark_hw_bindless_if_needed(desc, p_alpha_clip);
		return id;
	}
	if (const uint32_t *rej_ver = rejected_materials.getptr(p_material_rid)) {
		if (*rej_ver == cur_ver) {
			return UINT32_MAX;
		}
	}
	if (materials.size() >= MAX_MATERIALS) {
		return UINT32_MAX;
	}
	VisbufMaterialDescGpu desc = {};
	RejectReason reason;
	if (!_extract_material_desc(p_material_rid, desc, p_uses_vertex, p_alpha_clip, reason)) {
		_reject_material(p_material_rid, cur_ver, reason);
		return UINT32_MAX;
	}
	rejected_materials.erase(p_material_rid);
	const uint32_t id = materials.size();
	materials.push_back(desc);
	material_versions.push_back(cur_ver);
	material_to_id.insert(p_material_rid, id);
	_mark_hw_bindless_if_needed(desc, p_alpha_clip);
	return id;
}

static void _rebuild_bindless_set(RD *p_rd, RID &r_set, RID &r_shader, const Vector<RD::Uniform> &p_uniforms, RID p_target_shader) {
	if (r_set.is_valid() && p_rd->uniform_set_is_valid(r_set)) {
		p_rd->free_rid(r_set);
	}
	r_set = p_rd->uniform_set_create(p_uniforms, p_target_shader, 1);
	r_shader = p_target_shader;
}

static bool _clear_dead_tex_ref(uint32_t &r_index, uint32_t &r_flags, uint32_t p_flag_bit, const bool *p_dead, uint32_t p_live_count) {
	if (r_index < p_live_count && p_dead[r_index]) {
		r_index = VisbufMaterialTable::INVALID_TEX_INDEX;
		r_flags &= ~p_flag_bit;
		return true;
	}
	return false;
}

bool VisbufMaterialTable::_reclaim_dead_textures() {
	RD *rd = RD::get_singleton();
	TextureStorage *ts = TextureStorage::get_singleton();
	if (!rd || !ts) {
		return false;
	}
	const uint32_t live_count = MIN(texture_rids.size(), MAX_BINDLESS_TEXTURES);
	bool dead[MAX_BINDLESS_TEXTURES] = {};
	bool any_dead = false;
	for (uint32_t i = 0; i < live_count; i++) {
		if (texture_rids[i].is_valid() && !rd->texture_is_valid(texture_rids[i])) {
			texture_to_slot.erase(texture_rids[i]);
			const RID replacement = ts->owns_texture(texture_sources[i].texture) ? ts->texture_get_rd_texture(texture_sources[i].texture, texture_sources[i].srgb) : RID();
			if (replacement.is_valid() && rd->texture_is_valid(replacement)) {
				texture_rids[i] = replacement;
				if (!texture_to_slot.has(replacement)) {
					texture_to_slot.insert(replacement, i);
				}
				continue;
			}
			texture_rids[i] = RID();
			texture_resolve_uploaded[i] = 0;
			texture_hw_alpha[i] = 0;
			free_texture_slots.push_back(i);
			dead[i] = true;
			any_dead = true;
		}
	}
	if (!any_dead) {
		return false;
	}
	bool any_material_changed = false;
	for (uint32_t mi = 0; mi < materials.size(); mi++) {
		VisbufMaterialDescGpu &m = materials[mi];
		bool changed = _clear_dead_tex_ref(m.albedo_tex_index, m.flags, MAT_FLAG_HAS_ALBEDO_TEX, dead, live_count);
		changed |= _clear_dead_tex_ref(m.normal_tex_index, m.flags, MAT_FLAG_HAS_NORMAL_TEX, dead, live_count);
		changed |= _clear_dead_tex_ref(m.orm_tex_index, m.flags, MAT_FLAG_HAS_ORM_TEX, dead, live_count);
		changed |= _clear_dead_tex_ref(m.spec_tex_index, m.extra_flags, MAT_EXTRA_HAS_SPEC_TEX, dead, live_count);
		if (changed) {
			material_versions[mi] = 0;
			dirty_material_min = MIN(dirty_material_min, mi);
			any_material_changed = true;
		}
	}
	if (any_material_changed) {
		reclaim_epoch++;
	}
	return true;
}

bool VisbufMaterialTable::flush_and_prepare(RID p_resolve_shader, RID p_hw_shader) {
	if (materials.is_empty() || p_resolve_shader.is_null()) {
		return false;
	}
	RD *rd = RD::get_singleton();
	TextureStorage *ts = TextureStorage::get_singleton();
	if (!rd || !ts) {
		return false;
	}

	const bool resolve_set_valid = bindless_uniform_set.is_valid() && rd->uniform_set_is_valid(bindless_uniform_set);
	const bool hw_set_valid = hw_bindless_uniform_set.is_valid() && rd->uniform_set_is_valid(hw_bindless_uniform_set);
	if (!resolve_set_valid) {
		bindless_uniform_set = RID();
	}
	if (!hw_set_valid) {
		hw_bindless_uniform_set = RID();
	}
	const uint32_t cur_live_count = MIN(texture_rids.size(), MAX_BINDLESS_TEXTURES);
	const uint32_t pending_tex = cur_live_count > resolve_uploaded_textures ? (cur_live_count - resolve_uploaded_textures) : 0u;
	const uint64_t now_usec = OS::get_singleton() ? OS::get_singleton()->get_ticks_usec() : 0u;
	const bool coalesce_ready = (now_usec - last_bindless_rebuild_usec) >= 500000u || pending_tex >= 512u || bindless_slot_reused;
	const bool must_resolve = !resolve_set_valid || bindless_shader != p_resolve_shader || bindless_slot_reused;
	const bool must_hw = p_hw_shader.is_valid() && (!hw_set_valid || hw_bindless_shader != p_hw_shader);
	bool need_resolve = must_resolve || (bindless_dirty && coalesce_ready);
	bool need_hw = p_hw_shader.is_valid() && (must_hw || (hw_bindless_dirty && coalesce_ready));
	if (need_resolve || need_hw) {
		if (_reclaim_dead_textures()) {
			need_resolve = true;
			if (p_hw_shader.is_valid()) {
				need_hw = true;
			}
		}
	}

	if (material_buffer.is_null()) {
		material_buffer = rd->storage_buffer_create(MAX_MATERIALS * sizeof(VisbufMaterialDescGpu));
		uploaded_materials = 0;
	}
	const uint32_t upload_from = MIN(uploaded_materials, dirty_material_min);
	if (upload_from < materials.size()) {
		const uint32_t count = materials.size() - upload_from;
		rd->buffer_update(material_buffer, uint64_t(upload_from) * sizeof(VisbufMaterialDescGpu), uint64_t(count) * sizeof(VisbufMaterialDescGpu), materials.ptr() + upload_from);
		uploaded_materials = materials.size();
		dirty_material_min = UINT32_MAX;
	}

	if (linear_sampler.is_null()) {
		RD::SamplerState ss;
		ss.mag_filter = RD::SAMPLER_FILTER_LINEAR;
		ss.min_filter = RD::SAMPLER_FILTER_LINEAR;
		ss.mip_filter = RD::SAMPLER_FILTER_LINEAR;
		ss.repeat_u = RD::SAMPLER_REPEAT_MODE_REPEAT;
		ss.repeat_v = RD::SAMPLER_REPEAT_MODE_REPEAT;
		ss.repeat_w = RD::SAMPLER_REPEAT_MODE_REPEAT;
		ss.use_anisotropy = true;
		ss.anisotropy_max = 16.0f;
		linear_sampler = rd->sampler_create(ss);
	}

	if (need_resolve || need_hw) {
		const RID default_white = ts->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
		const uint32_t live_count = MIN(texture_rids.size(), MAX_BINDLESS_TEXTURES);
		Vector<RID> tex_ids;
		tex_ids.resize(MAX_BINDLESS_TEXTURES);
		RID *dst = tex_ids.ptrw();

		if (need_resolve) {
			for (uint32_t i = 0; i < live_count; i++) {
				if (texture_rids[i].is_valid()) {
					dst[i] = texture_rids[i];
					texture_resolve_uploaded[i] = 1;
				} else {
					dst[i] = default_white;
					texture_resolve_uploaded[i] = 0;
				}
			}
			for (uint32_t i = live_count; i < MAX_BINDLESS_TEXTURES; i++) {
				dst[i] = default_white;
			}
			Vector<RD::Uniform> uniforms;
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 0, linear_sampler));
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, tex_ids));
			_rebuild_bindless_set(rd, bindless_uniform_set, bindless_shader, uniforms, p_resolve_shader);
			resolve_uploaded_textures = live_count;
			bindless_dirty = false;
			bindless_slot_reused = false;
		}
		if (need_hw) {
			for (uint32_t i = 0; i < live_count; i++) {
				if (texture_hw_alpha[i] != 0 && texture_rids[i].is_valid()) {
					dst[i] = texture_rids[i];
					texture_hw_alpha[i] = 2;
				} else {
					dst[i] = default_white;
				}
			}
			for (uint32_t i = live_count; i < MAX_BINDLESS_TEXTURES; i++) {
				dst[i] = default_white;
			}
			Vector<RD::Uniform> hw_uniforms;
			hw_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 0, linear_sampler));
			hw_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, tex_ids));
			_rebuild_bindless_set(rd, hw_bindless_uniform_set, hw_bindless_shader, hw_uniforms, p_hw_shader);
			hw_uploaded_textures = live_count;
			hw_bindless_dirty = false;
		}
		if (need_resolve || need_hw) {
			last_bindless_rebuild_usec = now_usec;
		}
	}

	return bindless_uniform_set.is_valid() && rd->uniform_set_is_valid(bindless_uniform_set) && (p_hw_shader.is_null() || (hw_bindless_uniform_set.is_valid() && rd->uniform_set_is_valid(hw_bindless_uniform_set)));
}
