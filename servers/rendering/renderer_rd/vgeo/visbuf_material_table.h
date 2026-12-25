/**************************************************************************/
/*  visbuf_material_table.h                                               */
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

#pragma once

#include "core/math/color.h"
#include "core/math/vector2.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"

#include <cstdint>

namespace RendererRD {

struct VisbufMaterialDescGpu {
	float base_color_factor[4];
	float metallic_roughness_emissive[4];
	float uv_scale_offset[4];
	uint32_t albedo_tex_index;
	uint32_t normal_tex_index;
	uint32_t orm_tex_index;
	uint32_t flags;
	float specular_color_ior[4];
	float specular_weight_range[2];
	uint32_t spec_tex_index;
	uint32_t extra_flags;
	uint32_t feedback_index;
	float specular_ior_min;
	float metalness_min;
	uint32_t emission_tex_index;
	float emission_color[3];
	float emission_min;
	float emission_max;
	uint32_t instance_params;
	uint32_t base_weight_tex_index;
	uint32_t base_weight_range;
};

static_assert(sizeof(VisbufMaterialDescGpu) == 144, "VisbufMaterialDescGpu must be 144 bytes for std430.");

class VisbufMaterialTable {
public:
	static constexpr uint32_t MAX_BINDLESS_TEXTURES = 16384u;
	static constexpr uint32_t MAX_MATERIALS = 16384u;
	static constexpr uint32_t INVALID_TEX_INDEX = 0xFFFFFFFFu;
	static constexpr uint64_t TEXTURE_RETRY_INTERVAL_USEC = 100000u;
	static constexpr uint64_t MATERIAL_SWEEP_USEC = 500000u;

	static constexpr uint32_t MAT_FLAG_HAS_ALBEDO_TEX = 1u << 0;
	static constexpr uint32_t MAT_FLAG_HAS_NORMAL_TEX = 1u << 1;
	static constexpr uint32_t MAT_FLAG_HAS_ORM_TEX = 1u << 2;
	static constexpr uint32_t MAT_FLAG_USE_VERTEX_COLOR = 1u << 5;
	static constexpr uint32_t MAT_FLAG_VCOL_SRGB = 1u << 7;
	static constexpr uint32_t MAT_EXTRA_HAS_SPEC_TEX = 1u << 0;
	static constexpr uint32_t MAT_EXTRA_SPEC_PACKING_2 = 1u << 1;
	static constexpr uint32_t MAT_EXTRA_USE_SPEC_WEIGHT_RANGE = 1u << 2;
	static constexpr uint32_t MAT_EXTRA_GLOWS = 1u << 3;
	static constexpr uint32_t MAT_EXTRA_ISOTROPIC_ALPHA = 1u << 4;
	static constexpr uint32_t MAT_EXTRA_NO_SKY_MIRROR = 1u << 5;
	static constexpr uint32_t MAT_EXTRA_SPECULAR_ADDS = 1u << 6;
	static constexpr uint32_t MAT_EXTRA_ENGINE_SKY = 1u << 7;
	static constexpr uint32_t MAT_EXTRA_BURLEY = 1u << 8;
	static constexpr uint32_t MAT_EXTRA_VERTEX_ALPHA = 1u << 9;
	static constexpr uint32_t MAT_EXTRA_HAS_EMISSION_TEX = 1u << 10;
	static constexpr uint32_t MAT_EXTRA_HAS_BASE_WEIGHT_TEX = 1u << 11;
	static constexpr uint32_t MAT_EXTRA_WEATHER = 1u << 12;
	static constexpr uint32_t MAT_EXTRA_NO_PUDDLES = 1u << 13;
	static constexpr uint32_t MAT_EXTRA_FULL_WEATHER = 1u << 14;
	static constexpr uint32_t MAT_EXTRA_COATED = 1u << 15;
	static constexpr uint32_t MAT_EXTRA_NORMAL_SCALE_SHIFT = 16u;

	static constexpr uint32_t LIGHT_PART_GLOW = 16u;
	static constexpr uint32_t LIGHT_PART_WET = 32u;

	enum RejectReason {
		REJECT_UNSUPPORTED,
		REJECT_TEXTURE_NOT_READY,
		REJECT_OPACITY_RANGE,
		REJECT_BASE_WEIGHT_TEXTURE,
		REJECT_NEXT_PASS,
		REJECT_TABLE_FULL,
		REJECT_MAX,
	};

	enum SurfaceState {
		STATE_TAKEN,
		STATE_TREE_NOT_READY,
		STATE_PATH_OFF,
		STATE_MESH_REFUSED,
		STATE_SHADER_REFUSED,
		STATE_MATERIAL_REFUSED,
	};
	float get_sampler_bias() const { return sampler_bias; }

private:
	LocalVector<VisbufMaterialDescGpu> materials;
	LocalVector<uint32_t> material_versions;
	LocalVector<RID> material_rids;
	LocalVector<RID> material_feedback;
	struct ShaderTraits {
		bool uses_vertex = false;
		bool alpha_clip = false;
		bool depth_only = false;
	};
	LocalVector<ShaderTraits> material_traits;
	LocalVector<uint32_t> free_material_ids;
	uint32_t blank_material = UINT32_MAX;
	uint32_t streamed_materials = 0;
	uint64_t material_sweep_usec = 0;
	LocalVector<RID> feedback_changes;
	uint32_t material_sweep_at = 0;
	RID feedback_buffer;
	struct KnownMaterials {
		HashMap<RID, uint32_t> ids;
		HashMap<RID, uint32_t> rejected;
	};
	KnownMaterials known_materials[2];
	LocalVector<RID> texture_retry_materials;
	uint64_t texture_retry_usec = 0;
	uint32_t reject_counts[REJECT_MAX] = {};
	static inline uint64_t tables_made = 0;
	const uint64_t epoch = ++tables_made;
	uint32_t light_parts = 0;
	bool water_shown = false;
	struct ShaderCode {
		String code;
		bool full = false;
	};
	HashMap<const char32_t *, ShaderCode> known_code;

	struct TextureSource {
		RID texture;
		bool srgb = false;
		bool has_alpha = true;
	};

	LocalVector<RID> texture_rids;
	LocalVector<TextureSource> texture_sources;
	LocalVector<uint32_t> free_texture_slots;
	LocalVector<uint32_t> changed_texture_slots;
	LocalVector<uint32_t> doubled_texture_slots;
	HashMap<RID, uint32_t> texture_to_slot;

	uint32_t uploaded_materials = 0;
	uint32_t dirty_material_min = UINT32_MAX;
	uint32_t largest_depth_offset = 0;
	uint32_t dirty_material_max = 0;
	struct TextureListCopy {
		RID set;
		uint64_t last_frame = 0;
		LocalVector<uint32_t> pending;
	};
	struct TextureList {
		LocalVector<TextureListCopy> copies;
		uint32_t current = 0;
		RID shader;
		RID get_set() const { return copies.is_empty() ? RID() : copies[current].set; }
	};
	TextureList resolve_list;
	TextureList hw_list;

	RID material_buffer;
	RID linear_sampler;
	float sampler_bias = 0.0f;
	uint32_t sampler_anisotropy = 4;
	uint64_t sampler_change_frame = 0;
	static RID _get_rd_texture(RID p_texture, bool p_srgb);
	uint32_t _register_texture(RID p_tex_rid, bool p_srgb);
	bool _is_full_shader(RID p_material_rid);
	bool _set_emission(VisbufMaterialDescGpu &r_desc, const Color &p_color, const Vector2 &p_strength, RID p_texture, RejectReason &r_reason);
	bool _extract_material_desc(RID p_material_rid, VisbufMaterialDescGpu &r_desc, const ShaderTraits &p_traits, RejectReason &r_reason);
	void _reject_material(RID p_material_rid, uint32_t p_version, bool p_depth_only, RejectReason p_reason);
	void _mark_material_dirty(uint32_t p_id);
	void _set_material_feedback(uint32_t p_id);
	void _refresh_material_feedback(uint32_t p_id);
	void _sweep_materials();
	void _read_material_again(uint32_t p_id);
	void _look_up_refused_again();
	static bool _texture_has_alpha(RID p_texture);
	void _collect_lost_textures();
	bool _write_texture_slots(TextureListCopy &r_copy, bool p_all);
	bool _create_texture_list_copy(TextureList &r_list);
	bool _prepare_texture_list(TextureList &r_list, RID p_shader);
	static void _free_texture_list(TextureList &r_list);

public:
	~VisbufMaterialTable();

	void begin_frame();
	void set_texture_filter(float p_mipmap_bias, uint32_t p_anisotropy_level);
	uint32_t get_texture_count() const { return texture_rids.size() - free_texture_slots.size(); }
	uint32_t get_or_register_material(RID p_material_rid, bool p_uses_vertex = false, bool p_alpha_clip = false, bool p_depth_only = false);
	uint32_t get_material_state(RID p_material_rid, bool p_uses_vertex, bool p_alpha_clip, bool p_depth_only = false);
	uint32_t get_blank_material();
	uint32_t find_material(RID p_material_rid, bool p_depth_only) const;
	bool refresh_material(uint32_t p_id);
	bool flush_and_prepare(RID p_resolve_shader, RID p_hw_shader = RID());
	void cleanup();

	RID get_material_buffer() const { return material_buffer; }
	RID get_material_rid(uint32_t p_mat_id) const { return p_mat_id < material_rids.size() ? material_rids[p_mat_id] : RID(); }
	RID get_feedback_buffer() const { return feedback_buffer; }
	RID get_bindless_uniform_set() const { return resolve_list.get_set(); }
	RID get_hw_bindless_uniform_set() const { return hw_list.get_set(); }
	uint32_t get_material_count() const { return materials.size(); }
	uint32_t get_free_material_count() const { return free_material_ids.size(); }
	uint32_t get_reject_count(RejectReason p_reason) const { return reject_counts[p_reason]; }
	bool is_material_on_card(uint32_t p_mat_id) const { return p_mat_id < uploaded_materials && (p_mat_id < dirty_material_min || p_mat_id >= dirty_material_max); }
	bool material_may_have_holes(uint32_t p_mat_id) const;
	bool material_is_cut_out(uint32_t p_mat_id) const { return p_mat_id < materials.size() && material_traits[p_mat_id].alpha_clip && material_may_have_holes(p_mat_id); }
	bool material_has_depth_offset(uint32_t p_mat_id) const { return p_mat_id < materials.size() && (materials[p_mat_id].flags >> 24u) != 0u; }
	uint32_t get_largest_depth_offset() const { return largest_depth_offset; }
	uint64_t get_current_epoch() const { return epoch; }
};

} // namespace RendererRD
