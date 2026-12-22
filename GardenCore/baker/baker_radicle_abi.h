/**************************************************************************/
/*  baker_radicle_abi.h                                                   */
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

#include "core/string/ustring.h"
#include "core/variant/variant.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace GardenBaker {

constexpr uint32_t RADICLE_EXPECTED_ABI_MAJOR = 7u;

enum RadicleStatus : int32_t {
	RADICLE_STATUS_OK = 0,
	RADICLE_STATUS_INVALID_ARGUMENT = 1,
	RADICLE_STATUS_IO_ERROR = 2,
	RADICLE_STATUS_PARSE_ERROR = 3,
	RADICLE_STATUS_NOT_FOUND = 4,
	RADICLE_STATUS_OUT_OF_MEMORY = 5,
	RADICLE_STATUS_INTERNAL_ERROR = 255,
};

enum RadicleMeshFlag : uint32_t {
	RADICLE_MESH_FLIP_WINDING = 1u,
};

enum RadicleCollisionShapeKind : uint32_t {
	RADICLE_COLLISION_SHAPE_BOX = 1u,
	RADICLE_COLLISION_SHAPE_SPHERE = 2u,
	RADICLE_COLLISION_SHAPE_CAPSULE = 3u,
	RADICLE_COLLISION_SHAPE_CONVEX_HULL = 4u,
	RADICLE_COLLISION_SHAPE_TRIANGLE_MESH = 5u,
};

struct radicle_nif;
struct radicle_collision_plain;

struct radicle_mesh_options {
	float units_per_metre = 0.0f;
	uint32_t flags = 0;
};

struct radicle_mesh_transform {
	float basis[9];
	float origin[3];
};

struct radicle_mesh_skin {
	size_t bone_count;
	const char *const *bone_names;
	const radicle_mesh_transform *inverse_binds;
	const uint16_t *bone_indices;
	const float *bone_weights;
};

struct radicle_mesh_part {
	const char *name;
	uint32_t block;
	size_t vertex_count;
	size_t index_count;
	const float *positions;
	const float *normals;
	const float *tangents;
	const float *uv0;
	const float *uv1;
	const float *colors;
	const uint32_t *indices;
	float bounds_min[3];
	float bounds_max[3];
	float bounds_center[3];
	float bounds_radius;
	int32_t material;
	const radicle_mesh_skin *skin;
	const char *warning;
};

struct radicle_mesh_material {
	const char *key;
	const char *shader_kind;
	uint8_t kind;
	uint8_t alpha_mode;
	float alpha_cutoff;
	const char *diffuse;
	const char *normal;
	const char *glow;
	const char *greyscale;
	const char *cubemap;
	const char *env_mask;
	const char *smooth_spec;
	float uv_offset[2];
	float uv_scale[2];
	uint8_t has_skin_tint;
	float skin_tint[3];
	uint8_t two_sided;
	uint8_t vertex_colors;
	uint8_t vertex_alpha;
	uint8_t z_write;
	uint8_t cast_shadows;
	uint8_t model_space_normals;
	uint8_t decal;
	uint8_t specular;
	uint8_t environment_mapping;
	uint8_t own_emit;
	uint8_t glow_map;
	uint8_t palette_color;
	uint8_t hair;
	const char *root_material;
	uint32_t shader_type;
	uint32_t shader_flags1;
	uint32_t shader_flags2;
	uint32_t texture_clamp;
	float emissive_color[3];
	float emissive_multiple;
	float env_map_scale;
	float glossiness;
	float specular_color[3];
	float specular_strength;
	float alpha;
	float fresnel_power;
	float subsurface_rolloff;
	float rimlight_power;
	float backlight_power;
	float grayscale_to_palette_scale;
	float effect_base_color[4];
	float effect_base_color_scale;
	float effect_falloff_start_angle;
	float effect_falloff_stop_angle;
	float effect_falloff_start_opacity;
	float effect_falloff_stop_opacity;
	float effect_soft_falloff_depth;
	uint8_t has_alpha_property;
	uint8_t alpha_source_blend;
	uint8_t alpha_destination_blend;
	uint8_t alpha_threshold;
	uint8_t has_env_map;
	uint8_t has_backlight;
	uint8_t has_grayscale_to_palette_scale;
};

struct radicle_mesh {
	const radicle_mesh_part *parts;
	size_t part_count;
	const radicle_mesh_material *materials;
	size_t material_count;
	void *internal;
};

struct radicle_collision_plain_body {
	uint32_t collision_index;
	uint32_t body;
	uint32_t layer;
	uint8_t dynamic;
	uint8_t trigger_type;
	uint8_t has_mass;
	float mass;
	uint8_t has_center_of_mass;
	float center_of_mass[3];
	float origin[3];
	float basis[9];
	size_t first_shape;
	size_t shape_count;
	uint32_t skipped_shapes;
};

struct radicle_collision_plain_shape {
	uint32_t collision_index;
	uint32_t body;
	uint32_t kind;
	uint32_t material;
	float origin[3];
	float basis[9];
	float half_extents[3];
	float radius;
	float point_a[3];
	float point_b[3];
	float margin;
	size_t point_count;
	size_t triangle_count;
};

enum RadicleBa2Kind : int32_t {
	RADICLE_BA2_KIND_GENERAL = 0,
	RADICLE_BA2_KIND_TEXTURE = 1,
};

enum RadicleAssetOrigin : int32_t {
	RADICLE_ASSET_ORIGIN_LOOSE = 0,
	RADICLE_ASSET_ORIGIN_ARCHIVE = 1,
};

struct radicle_ba2;
struct radicle_assets;
struct radicle_asset_list;

struct radicle_ba2_info {
	int32_t kind;
	uint32_t version;
	int32_t has_name_table;
	size_t entry_count;
};

struct radicle_asset_location {
	int32_t origin;
	size_t archive_index;
	size_t entry_index;
};

struct radicle_asset_list_entry {
	const char *path;
	radicle_asset_location location;
	uint64_t size;
	int32_t shadowed;
};

struct radicle_env;
struct radicle_cell_view;

struct radicle_form_key {
	const char *plugin;
	uint32_t local_id;
};

struct radicle_static_placement {
	float position[3];
	float rotation[3];
	float scale;
};

struct radicle_scol_part {
	const char *model_path;
	const radicle_static_placement *placements;
	size_t placement_count;
};

struct radicle_base_object_info {
	radicle_form_key key;
	char signature[5];
	const char *editor_id;
	const char *type_name;
	const char *model_path;
	int32_t editor_marker;
	int32_t has_decal;
	const char *decal_diffuse;
	int32_t has_decal_width;
	float decal_width;
	int32_t has_decal_height;
	float decal_height;
	const radicle_scol_part *scol_parts;
	size_t scol_part_count;
	void *internal;
};

struct radicle_cell_reference {
	radicle_form_key key;
	const char *record_type;
	const char *editor_id;
	int32_t has_base;
	radicle_form_key base;
	const radicle_base_object_info *base_info;
	float position[3];
	float rotation[3];
	float scale;
	int32_t persistent;
	int32_t initially_disabled;
	size_t winning_plugin;
};

struct RadicleAbi {
	uint32_t abi_major = 0;
	uint32_t abi_minor = 0;
	uint32_t abi_version = 0;

	uint32_t (*fn_abi_version)() = nullptr;
	uint32_t (*fn_abi_major)() = nullptr;
	uint32_t (*fn_abi_minor)() = nullptr;
	const char *(*fn_last_error)() = nullptr;
	void (*fn_free_bytes)(uint8_t *) = nullptr;
	void (*fn_free_floats)(float *) = nullptr;
	void (*fn_free_triangles)(uint16_t *) = nullptr;
	void (*fn_free_node_refs)(uint32_t *) = nullptr;

	RadicleStatus (*fn_nif_read)(const uint8_t *, size_t, radicle_nif **) = nullptr;
	void (*fn_nif_destroy)(radicle_nif *) = nullptr;
	RadicleStatus (*fn_nif_mesh_read)(const radicle_nif *, const radicle_mesh_options *, radicle_mesh **) = nullptr;
	void (*fn_nif_mesh_free)(radicle_mesh *) = nullptr;

	RadicleStatus (*fn_nif_node_count)(const radicle_nif *, size_t *) = nullptr;
	RadicleStatus (*fn_nif_node_name)(const radicle_nif *, size_t, uint8_t **, size_t *) = nullptr;
	RadicleStatus (*fn_nif_node_parent)(const radicle_nif *, size_t, int32_t *) = nullptr;
	RadicleStatus (*fn_nif_node_transform)(const radicle_nif *, size_t, float *, float *, float *) = nullptr;

	RadicleStatus (*fn_nif_shape_count)(const radicle_nif *, size_t *) = nullptr;
	RadicleStatus (*fn_nif_shape_name)(const radicle_nif *, size_t, uint8_t **, size_t *) = nullptr;
	RadicleStatus (*fn_nif_shape_vertex_count)(const radicle_nif *, size_t, size_t *) = nullptr;
	RadicleStatus (*fn_nif_shape_triangles)(const radicle_nif *, size_t, uint16_t **, size_t *) = nullptr;
	RadicleStatus (*fn_nif_shape_weights)(const radicle_nif *, size_t, float **, size_t *) = nullptr;
	RadicleStatus (*fn_nif_shape_bone_indices)(const radicle_nif *, size_t, uint8_t **, size_t *) = nullptr;
	RadicleStatus (*fn_nif_shape_bone_count)(const radicle_nif *, size_t, size_t *) = nullptr;
	RadicleStatus (*fn_nif_shape_bone_name)(const radicle_nif *, size_t, size_t, uint8_t **, size_t *) = nullptr;
	RadicleStatus (*fn_nif_shape_bone_transform)(const radicle_nif *, size_t, size_t, float *, float *, float *, float *, float *) = nullptr;

	RadicleStatus (*fn_nif_collision_plain)(const radicle_nif *, radicle_collision_plain **) = nullptr;
	void (*fn_collision_plain_destroy)(radicle_collision_plain *) = nullptr;
	RadicleStatus (*fn_collision_plain_body_count)(const radicle_collision_plain *, size_t *) = nullptr;
	RadicleStatus (*fn_collision_plain_read_body)(const radicle_collision_plain *, size_t, radicle_collision_plain_body *) = nullptr;
	RadicleStatus (*fn_collision_plain_body_owner)(const radicle_collision_plain *, size_t, int32_t *, int32_t *, float *, float *, float *) = nullptr;
	RadicleStatus (*fn_collision_plain_shape_count)(const radicle_collision_plain *, size_t *) = nullptr;
	RadicleStatus (*fn_collision_plain_read_shape)(const radicle_collision_plain *, size_t, radicle_collision_plain_shape *) = nullptr;
	RadicleStatus (*fn_collision_plain_shape_points)(const radicle_collision_plain *, size_t, float **, size_t *) = nullptr;
	RadicleStatus (*fn_collision_plain_shape_indices)(const radicle_collision_plain *, size_t, uint32_t **, size_t *) = nullptr;
	RadicleStatus (*fn_collision_plain_counts)(const radicle_collision_plain *, uint32_t *, uint32_t *) = nullptr;

	RadicleStatus (*fn_ba2_open)(const char *, radicle_ba2 **) = nullptr;
	void (*fn_ba2_close)(radicle_ba2 *) = nullptr;
	RadicleStatus (*fn_ba2_get_info)(const radicle_ba2 *, radicle_ba2_info *) = nullptr;

	RadicleStatus (*fn_assets_open_roots)(const char *const *, size_t, const char *const *, size_t, radicle_assets **) = nullptr;
	void (*fn_assets_destroy)(radicle_assets *) = nullptr;
	RadicleStatus (*fn_assets_locate_loose)(const radicle_assets *, const char *, uint8_t **, size_t *, uint64_t *, int64_t *) = nullptr;
	RadicleStatus (*fn_assets_list)(const radicle_assets *, const char *, const char *, int32_t, radicle_asset_list **) = nullptr;
	size_t (*fn_asset_list_count)(const radicle_asset_list *) = nullptr;
	RadicleStatus (*fn_asset_list_get)(const radicle_asset_list *, size_t, radicle_asset_list_entry *) = nullptr;
	void (*fn_asset_list_destroy)(radicle_asset_list *) = nullptr;
	RadicleStatus (*fn_asset_list_read)(const radicle_assets *, const radicle_asset_list *, size_t, uint8_t **, size_t *) = nullptr;
	RadicleStatus (*fn_audio_decode_sound)(const uint8_t *, size_t, uint8_t **, size_t *, uint32_t *, uint16_t *, uint16_t *, int32_t *, size_t *) = nullptr;

	// Cell view exports are optional: has_cell_view is false when the loaded Radicle lacks any of them.
	bool has_cell_view = false;
	RadicleStatus (*fn_env_find_cell_at_grid)(const radicle_env *, radicle_form_key, int32_t, int32_t, radicle_form_key *) = nullptr;
	RadicleStatus (*fn_env_cell_view)(const radicle_env *, radicle_form_key, radicle_cell_view **) = nullptr;
	size_t (*fn_cell_view_reference_count)(const radicle_cell_view *) = nullptr;
	RadicleStatus (*fn_cell_view_reference)(const radicle_cell_view *, size_t, radicle_cell_reference *) = nullptr;
	void (*fn_cell_view_free)(radicle_cell_view *) = nullptr;

	String last_error_string(RadicleStatus p_status) const {
		if (fn_last_error != nullptr) {
			const char *msg = fn_last_error();
			if (msg != nullptr && msg[0] != '\0') {
				return String::utf8(msg);
			}
		}
		return vformat("radicle status %d", static_cast<int>(p_status));
	}
};

template <typename T, void (*RadicleAbi::*DestroyFn)(T *)>
struct RadiclePtrGuard {
	const RadicleAbi *abi = nullptr;
	T *ptr = nullptr;

	RadiclePtrGuard() = default;
	explicit RadiclePtrGuard(const RadicleAbi *p_abi, T *p_ptr = nullptr) :
			abi(p_abi), ptr(p_ptr) {}
	~RadiclePtrGuard() { reset(); }
	RadiclePtrGuard(const RadiclePtrGuard &) = delete;
	RadiclePtrGuard &operator=(const RadiclePtrGuard &) = delete;

	void reset(T *p_new = nullptr) {
		if (ptr != nullptr && abi != nullptr && (abi->*DestroyFn) != nullptr) {
			(abi->*DestroyFn)(ptr);
		}
		ptr = p_new;
	}
};

using RadicleNifGuard = RadiclePtrGuard<radicle_nif, &RadicleAbi::fn_nif_destroy>;
using RadicleMeshGuard = RadiclePtrGuard<radicle_mesh, &RadicleAbi::fn_nif_mesh_free>;
using RadicleCollisionGuard = RadiclePtrGuard<radicle_collision_plain, &RadicleAbi::fn_collision_plain_destroy>;
using RadicleBytesGuard = RadiclePtrGuard<uint8_t, &RadicleAbi::fn_free_bytes>;
using RadicleFloatsGuard = RadiclePtrGuard<float, &RadicleAbi::fn_free_floats>;
using RadicleU16Guard = RadiclePtrGuard<uint16_t, &RadicleAbi::fn_free_triangles>;
using RadicleU32Guard = RadiclePtrGuard<uint32_t, &RadicleAbi::fn_free_node_refs>;
using RadicleBa2Guard = RadiclePtrGuard<radicle_ba2, &RadicleAbi::fn_ba2_close>;
using RadicleAssetsGuard = RadiclePtrGuard<radicle_assets, &RadicleAbi::fn_assets_destroy>;
using RadicleCellViewGuard = RadiclePtrGuard<radicle_cell_view, &RadicleAbi::fn_cell_view_free>;
using RadicleAssetListGuard = RadiclePtrGuard<radicle_asset_list, &RadicleAbi::fn_asset_list_destroy>;

// Owns UTF-8 copies of a String array and exposes them as a C `const char *const *`.
class RadicleUtf8Array {
	std::vector<CharString> storage;
	std::vector<const char *> ptrs;

public:
	explicit RadicleUtf8Array(const PackedStringArray &p_strings) {
		storage.reserve(static_cast<size_t>(p_strings.size()));
		ptrs.reserve(static_cast<size_t>(p_strings.size()));
		for (int i = 0; i < p_strings.size(); i++) {
			storage.push_back(p_strings[i].utf8());
		}
		for (const CharString &s : storage) {
			ptrs.push_back(s.get_data());
		}
	}
	const char *const *data() const { return ptrs.data(); }
	size_t size() const { return ptrs.size(); }
};

// Thread-safe dynamic loader + process-lifetime cache for radicle.dll / libradicle.so.
bool acquire_radicle_abi(const String &p_lib_path, const RadicleAbi *&r_abi, String &r_error);
// Shared-ownership overload keeping the RadicleAbi table and loaded library handle alive
// even if static teardown destroys the module cache before a caller's guard releases its handle.
bool acquire_radicle_abi(const String &p_lib_path, std::shared_ptr<const RadicleAbi> &r_abi, String &r_error);

} // namespace GardenBaker
