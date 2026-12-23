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
};

static_assert(sizeof(VisbufMaterialDescGpu) == 96, "VisbufMaterialDescGpu must be 96 bytes for std430.");

class VisbufMaterialTable {
public:
	static constexpr uint32_t MAX_BINDLESS_TEXTURES = 8192u;
	static constexpr uint32_t MAX_MATERIALS = 16384u;
	static constexpr uint32_t INVALID_TEX_INDEX = 0xFFFFFFFFu;
	static constexpr uint64_t TEXTURE_RETRY_INTERVAL_USEC = 2000000u;

	static constexpr uint32_t MAT_FLAG_HAS_ALBEDO_TEX = 1u << 0;
	static constexpr uint32_t MAT_FLAG_HAS_NORMAL_TEX = 1u << 1;
	static constexpr uint32_t MAT_FLAG_HAS_ORM_TEX = 1u << 2;
	static constexpr uint32_t MAT_FLAG_USE_VERTEX_COLOR = 1u << 5;
	static constexpr uint32_t MAT_FLAG_VCOL_SRGB = 1u << 7;
	static constexpr uint32_t MAT_EXTRA_HAS_SPEC_TEX = 1u << 0;
	static constexpr uint32_t MAT_EXTRA_SPEC_PACKING_2 = 1u << 1;
	static constexpr uint32_t MAT_EXTRA_USE_SPEC_WEIGHT_RANGE = 1u << 2;
	static constexpr uint32_t MAT_EXTRA_COMPAT_F0 = 1u << 3;
	static constexpr uint32_t MAT_EXTRA_ISOTROPIC_ALPHA = 1u << 4;
	static constexpr uint32_t MAT_EXTRA_NORMAL_SCALE_SHIFT = 16u;

	enum RejectReason {
		REJECT_UNSUPPORTED,
		REJECT_TEXTURE_NOT_READY,
		REJECT_OPACITY_RANGE,
		REJECT_BASE_WEIGHT_TEXTURE,
		REJECT_MAX,
	};

private:
	LocalVector<VisbufMaterialDescGpu> materials;
	LocalVector<uint32_t> material_versions;
	HashMap<RID, uint32_t> material_to_id;
	HashMap<RID, uint32_t> rejected_materials;
	LocalVector<RID> texture_retry_materials;
	uint64_t texture_retry_usec = 0;
	uint32_t reject_counts[REJECT_MAX] = {};
	uint64_t last_material_epoch = 0;
	uint64_t reclaim_epoch = 0;
	bool material_epoch_changed = true;

	struct TextureSource {
		RID texture;
		bool srgb = false;
	};

	LocalVector<RID> texture_rids;
	LocalVector<TextureSource> texture_sources;
	LocalVector<uint8_t> texture_resolve_uploaded;
	LocalVector<uint8_t> texture_hw_alpha;
	LocalVector<uint32_t> free_texture_slots;
	HashMap<RID, uint32_t> texture_to_slot;

	uint32_t uploaded_materials = 0;
	uint32_t dirty_material_min = UINT32_MAX;
	uint32_t resolve_uploaded_textures = 0;
	uint32_t hw_uploaded_textures = 0;
	uint64_t last_bindless_rebuild_usec = 0;
	bool bindless_slot_reused = false;
	bool bindless_dirty = true;
	bool hw_bindless_dirty = true;

	RID material_buffer;
	RID linear_sampler;
	RID bindless_uniform_set;
	RID bindless_shader;
	RID hw_bindless_uniform_set;
	RID hw_bindless_shader;

	uint32_t _register_texture(RID p_tex_rid, bool p_srgb);
	bool _extract_material_desc(RID p_material_rid, VisbufMaterialDescGpu &r_desc, bool p_uses_vertex, bool p_alpha_clip, RejectReason &r_reason);
	void _reject_material(RID p_material_rid, uint32_t p_version, RejectReason p_reason);
	void _mark_hw_bindless_if_needed(const VisbufMaterialDescGpu &p_desc, bool p_alpha_clip);
	bool _reclaim_dead_textures();

public:
	~VisbufMaterialTable();

	void begin_frame();
	bool needs_flush() const;
	uint32_t get_or_register_material(RID p_material_rid, bool p_uses_vertex = false, bool p_alpha_clip = false);
	bool flush_and_prepare(RID p_resolve_shader, RID p_hw_shader = RID());
	void cleanup();

	RID get_material_buffer() const { return material_buffer; }
	RID get_bindless_uniform_set() const { return bindless_uniform_set; }
	RID get_hw_bindless_uniform_set() const { return hw_bindless_uniform_set.is_valid() ? hw_bindless_uniform_set : bindless_uniform_set; }
	uint32_t get_material_count() const { return materials.size(); }
	uint32_t get_reject_count(RejectReason p_reason) const { return reject_counts[p_reason]; }
	bool is_material_bindless_ready(uint32_t p_mat_id, bool p_alpha_clip) const;
	bool material_has_depth_offset(uint32_t p_mat_id) const { return p_mat_id < materials.size() && (materials[p_mat_id].flags >> 24u) != 0u; }
	uint64_t get_current_epoch() const { return last_material_epoch; }
};

} // namespace RendererRD
