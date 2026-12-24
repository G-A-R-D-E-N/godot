/**************************************************************************/
/*  baker_nif_scene_build.h                                               */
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

#include "baker_cluster_trees.h"
#include "baker_nif_batch_types.h"
#include "baker_nif_collision.h"
#include "baker_nif_geom.h"

#if __has_include("baker_scene_emitter.h")
#include "baker_scene_emitter.h"
#define GARDEN_NIF_HAS_SCENE_EMITTER 1
#else
#define GARDEN_NIF_HAS_SCENE_EMITTER 0
#endif

#include "servers/rendering/rendering_server_enums.h"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace GardenBaker {

namespace nif_conv_detail {

constexpr int MAX_SURFACES_PER_MESH = 256;

struct PreparedPart {
	int32_t part_index = -1;
	NifPartSpec spec;
	String name;
	PackedVector3Array verts;
	PackedVector3Array normals;
	PackedFloat32Array tangents;
	PackedVector2Array uvs;
	PackedColorArray colors;
	PackedInt32Array tris;
	PackedByteArray occlusion;
};

struct NifBatchJob {
	String nif_path;
	PackedByteArray nif_bytes;
	String virtual_path;
	String root_name;
	int64_t uid = -1;
	bool compress_resource = false;
	float units_per_metre = NIF_DEFAULT_UNITS_PER_METRE;
	bool apply_skin_rest_pose = true;
	bool bake_vertex_occlusion = true;
	bool detect_sky_cover = true;
	bool read_collision = true;
	float unwrap_texel_size = 0.0f;
	bool unwrap_active = false;
	bool mesh_lods = false;
	NifPickRule pick_rule = NIF_PICK_NONE;
	HavokLayerFilter layer_filter;
	uint32_t pick_only_layer = NIF_DEFAULT_PICK_ONLY_LAYER_BIT;
	std::vector<NifPartSpec> parts;
#if GARDEN_NIF_HAS_SCENE_EMITTER
	std::vector<MaterialSpec> materials;
#endif
	bool ok = false;
	bool fallback = false;
	String error;
	uint64_t bytes_written = 0;
	PackedByteArray out_bytes;
	NifConvertStats stats;
	bool wants_cluster_trees = false;
	std::vector<ClusterTree> cluster_trees;
	String cluster_tree_error;
};

inline bool validate_part_pieces(const PreparedPart &p_part, String &r_error) {
	const int64_t vc = p_part.verts.size();
	for (const NifPartPiece &piece : p_part.spec.pieces) {
		const int64_t source_count = piece.atlas ? static_cast<int64_t>(piece.atlas_vertex.size()) : vc;
		if (piece.tris.size() % 3 != 0) {
			r_error = vformat("palette piece '%s' index count is not a multiple of 3", piece.id);
			return false;
		}
		for (int64_t i = 0; i < piece.tris.size(); i++) {
			if (piece.tris[i] < 0 || piece.tris[i] >= source_count) {
				r_error = vformat("palette piece '%s' index out of range", piece.id);
				return false;
			}
		}
		if (!piece.atlas) {
			continue;
		}
		if (piece.atlas_uv.size() != piece.atlas_vertex.size() * 2) {
			r_error = vformat("palette piece '%s' atlas uv count mismatch", piece.id);
			return false;
		}
		for (int64_t i = 0; i < piece.atlas_vertex.size(); i++) {
			if (piece.atlas_vertex[i] < 0 || piece.atlas_vertex[i] >= vc) {
				r_error = vformat("palette piece '%s' atlas vertex out of range", piece.id);
				return false;
			}
		}
	}
	return true;
}

#if GARDEN_NIF_HAS_SCENE_EMITTER

inline SpecValue make_variant_spec(const Variant &p_v) {
	SpecValue sv;
	sv.kind = SpecValue::VARIANT;
	sv.variant = p_v;
	return sv;
}

inline ShapeSpec to_scene_shape(const PlacedCollisionShape &p_sh) {
	ShapeSpec out;
	if (p_sh.kind == RADICLE_COLLISION_SHAPE_BOX) {
		out.type = "BoxShape3D";
		out.box_size = p_sh.box_size;
	} else if (p_sh.kind == RADICLE_COLLISION_SHAPE_SPHERE) {
		out.type = "SphereShape3D";
		out.radius = p_sh.radius;
	} else if (p_sh.kind == RADICLE_COLLISION_SHAPE_CAPSULE) {
		out.type = "CapsuleShape3D";
		out.radius = p_sh.radius;
		out.height = p_sh.height;
	} else if (p_sh.kind == RADICLE_COLLISION_SHAPE_CONVEX_HULL) {
		out.type = "ConvexPolygonShape3D";
		out.points = p_sh.points;
	} else {
		out.type = "ConcavePolygonShape3D";
		out.points = p_sh.points;
		out.backface_collision = p_sh.backface_collision;
	}
	return out;
}

inline void append_collision_children(
		SceneSpec &r_scene,
		int32_t p_parent_idx,
		const std::vector<PlacedCollisionShape> &p_entries,
		bool p_zero_on_multi) {
	for (size_t i = 0; i < p_entries.size(); i++) {
		const int32_t sidx = static_cast<int32_t>(r_scene.shapes.size());
		r_scene.shapes.push_back(to_scene_shape(p_entries[i]));
		NodeSpec cs;
		cs.type = "CollisionShape3D";
		cs.name = p_zero_on_multi ? (p_entries.size() == 1 ? String("Shape") : vformat("Shape%d", static_cast<int>(i)))
								  : (i == 0 ? String("Shape") : vformat("Shape%d", static_cast<int>(i)));
		cs.parent = p_parent_idx;
		cs.has_transform = true;
		cs.transform = p_entries[i].xform;
		cs.shape_index = sidx;
		r_scene.nodes.push_back(std::move(cs));
	}
}

inline void attach_collision_nodes(SceneSpec &r_scene, const CollisionBuildOutput &p_col, uint32_t p_pick_layer) {
	if (!p_col.solid_shapes.empty()) {
		const int32_t bidx = static_cast<int32_t>(r_scene.nodes.size());
		NodeSpec body;
		body.type = "StaticBody3D";
		body.name = "Collision";
		body.parent = 0;
		if (p_col.dynamic) {
			body.meta.push_back({ "havok_dynamic", make_variant_spec(true) });
			body.meta.push_back({ "havok_mass", make_variant_spec(p_col.mass) });
		}
		r_scene.nodes.push_back(std::move(body));
		append_collision_children(r_scene, bidx, p_col.solid_shapes, true);
	}
	if (!p_col.pick_shapes.empty()) {
		const int32_t pidx = static_cast<int32_t>(r_scene.nodes.size());
		NodeSpec pick;
		pick.type = "StaticBody3D";
		pick.name = "PickCollision";
		pick.parent = 0;
		pick.collision_layer = p_pick_layer;
		pick.collision_mask = 0;
		r_scene.nodes.push_back(std::move(pick));
		append_collision_children(r_scene, pidx, p_col.pick_shapes, false);
	}
}

inline void set_material_meta(MaterialSpec &r_mat, const String &p_key, const Variant &p_val) {
	for (std::pair<String, SpecValue> &kv : r_mat.meta) {
		if (kv.first == p_key) {
			kv.second = make_variant_spec(p_val);
			return;
		}
	}
	r_mat.meta.push_back({ p_key, make_variant_spec(p_val) });
}

inline void set_material_param(MaterialSpec &r_mat, const String &p_key, SpecValue p_val) {
	for (std::pair<String, SpecValue> &kv : r_mat.params) {
		if (kv.first == p_key) {
			kv.second = std::move(p_val);
			return;
		}
	}
	r_mat.params.push_back({ p_key, std::move(p_val) });
}

inline void append_part_glow_env_meta(const NifPartGlowEnvMeta &p_meta, MaterialSpec &r_mat) {
	if (!p_meta.glow_texture_path.is_empty()) {
		set_material_meta(r_mat, "glow_texture_path", p_meta.glow_texture_path);
	}
	if (p_meta.has_emission_color) {
		set_material_meta(r_mat, "emission_color", p_meta.emission_color);
	}
	if (p_meta.has_emission_scale) {
		set_material_meta(r_mat, "emission_scale", p_meta.emission_scale);
	}
	if (p_meta.has_env_map_enabled) {
		set_material_meta(r_mat, "env_map_enabled", p_meta.env_map_enabled);
	}
	if (p_meta.has_env_map_scale) {
		set_material_meta(r_mat, "env_map_scale", p_meta.env_map_scale);
	}
	if (!p_meta.cube_texture_path.is_empty()) {
		set_material_meta(r_mat, "cube_texture_path", p_meta.cube_texture_path);
	}
}

inline int32_t resolve_part_material_index(SceneSpec &r_scene, const PreparedPart &p_part) {
	const int32_t mat_idx = p_part.spec.material_index;
	const bool has_glow_env = !p_part.spec.glow_env.is_empty();
	if (mat_idx < 0) {
		if (!has_glow_env) {
			return mat_idx;
		}
		MaterialSpec mat;
		append_part_glow_env_meta(p_part.spec.glow_env, mat);
		const int32_t new_idx = static_cast<int32_t>(r_scene.materials.size());
		r_scene.materials.push_back(std::move(mat));
		return new_idx;
	}
	if (static_cast<size_t>(mat_idx) >= r_scene.materials.size()) {
		return mat_idx;
	}

	GiAlbedoResult gi;
	if (p_part.spec.gi_hint.present) {
		gi = compute_surface_gi_albedo(p_part.spec.gi_hint, p_part.verts, p_part.tris, p_part.uvs, p_part.colors);
	}
	Vector3 emission;
	const bool has_emission = compute_surface_gi_emission(p_part.spec.gi_emission_hint, p_part.verts, p_part.tris, p_part.uvs, emission);
	if (!gi.valid && !has_glow_env && !has_emission) {
		return mat_idx;
	}

	MaterialSpec copy = r_scene.materials[static_cast<size_t>(mat_idx)];
	if (has_emission) {
		set_material_param(copy, "gi_emission", make_variant_spec(emission));
	}
	if (gi.valid) {
		copy.params.push_back({ "gi_albedo", make_variant_spec(gi.gi_albedo) });
		copy.params.push_back({ "gi_metalness", make_variant_spec(gi.gi_metalness) });
		if (gi.has_coverage) {
			copy.params.push_back({ "gi_coverage", make_variant_spec(gi.gi_coverage) });
		}
	}
	if (has_glow_env) {
		append_part_glow_env_meta(p_part.spec.glow_env, copy);
	}
	const int32_t new_idx = static_cast<int32_t>(r_scene.materials.size());
	r_scene.materials.push_back(std::move(copy));
	return new_idx;
}

inline void build_empty_mesh_scene(
		const NifBatchJob &p_job,
		const CollisionBuildOutput &p_col,
		SceneSpec &r_scene,
		NifConvertStats &r_stats) {
	if (!p_col.any()) {
		r_stats.has_collision = false;
		r_stats.collision_source = "none";
		r_stats.is_marker = true;
		NodeSpec m;
		m.type = "Marker3D";
		m.name = p_job.root_name;
		m.parent = -1;
		r_scene.nodes.push_back(std::move(m));
		return;
	}
	r_stats.is_collision_only = true;
	const bool pick_only_root = p_col.solid_shapes.empty();
	NodeSpec body;
	body.type = "StaticBody3D";
	body.name = p_job.root_name;
	body.parent = -1;
	body.meta.push_back({ "oc_collision", make_variant_spec(String(p_col.source_name())) });
	if (pick_only_root) {
		body.collision_layer = p_job.pick_only_layer;
		body.collision_mask = 0;
	} else if (p_col.dynamic) {
		body.meta.push_back({ "havok_dynamic", make_variant_spec(true) });
		body.meta.push_back({ "havok_mass", make_variant_spec(p_col.mass) });
	}
	r_scene.nodes.push_back(std::move(body));
	if (pick_only_root) {
		append_collision_children(r_scene, 0, p_col.pick_shapes, false);
		return;
	}
	append_collision_children(r_scene, 0, p_col.solid_shapes, true);
	if (!p_col.pick_shapes.empty()) {
		const int32_t pidx = static_cast<int32_t>(r_scene.nodes.size());
		NodeSpec pick;
		pick.type = "StaticBody3D";
		pick.name = "PickCollision";
		pick.parent = 0;
		pick.collision_layer = p_job.pick_only_layer;
		pick.collision_mask = 0;
		r_scene.nodes.push_back(std::move(pick));
		append_collision_children(r_scene, pidx, p_col.pick_shapes, false);
	}
}

struct ChunkAcc {
	bool casts_shadow = true;
	bool is_sky_cover = false;
	bool any_single_sided = false;
	bool has_lightmap_hint = false;
	Vector2i lightmap_hint;
	std::vector<MeshSurfaceSpec> surfaces;
};

struct ChunkLists {
	std::vector<ChunkAcc> chunks = std::vector<ChunkAcc>(1);
	std::vector<ChunkAcc> shadowless;
	std::vector<ChunkAcc> atlas_chunks;
	std::vector<ChunkAcc> sky_chunks;
};

inline ChunkAcc &chunk_for_part(ChunkLists &r_lists, bool p_is_sky, bool p_casts, bool p_atlas = false) {
	std::vector<ChunkAcc> &list = p_is_sky ? r_lists.sky_chunks : (p_atlas ? r_lists.atlas_chunks : (p_casts ? r_lists.chunks : r_lists.shadowless));
	if (list.empty() || static_cast<int>(list.back().surfaces.size()) >= MAX_SURFACES_PER_MESH || (p_atlas && list.back().casts_shadow != p_casts)) {
		list.emplace_back();
		list.back().casts_shadow = p_casts;
		list.back().is_sky_cover = p_is_sky;
	}
	return list.back();
}

inline MeshSurfaceSpec make_part_surface(SceneSpec &r_scene, PreparedPart &r_part) {
	MeshSurfaceSpec surf;
	surf.primitive = 3;
	surf.material_index = resolve_part_material_index(r_scene, r_part);
	surf.vertices = std::move(r_part.verts);
	surf.normals = std::move(r_part.normals);
	surf.tangents = std::move(r_part.tangents);
	surf.uvs = std::move(r_part.uvs);
	surf.colors = std::move(r_part.colors);
	surf.indices = std::move(r_part.tris);
	if (!r_part.occlusion.is_empty()) {
		surf.custom[1].present = true;
		surf.custom[1].format = 0;
		surf.custom[1].bytes = std::move(r_part.occlusion);
	}
	surf.name = r_part.name;
	return surf;
}

template <typename TArr>
inline TArr pick_vertices(const TArr &p_src, const std::vector<int32_t> &p_keep, int64_t p_vertex_count) {
	TArr out;
	if (p_src.is_empty() || p_vertex_count <= 0) {
		return out;
	}
	const int64_t stride = p_src.size() / p_vertex_count;
	if (stride <= 0 || stride * p_vertex_count != p_src.size()) {
		return out;
	}
	out.resize(static_cast<int64_t>(p_keep.size()) * stride);
	auto *dst = out.ptrw();
	const auto *src = p_src.ptr();
	for (size_t i = 0; i < p_keep.size(); i++) {
		for (int64_t s = 0; s < stride; s++) {
			dst[static_cast<int64_t>(i) * stride + s] = src[static_cast<int64_t>(p_keep[i]) * stride + s];
		}
	}
	return out;
}

// Same vertex subset and remap as the C# PaletteBake.AddSurface: a plain piece keeps its distinct vertices in
// ascending order, an atlas piece takes its own vertex list.
inline PreparedPart make_piece_part(const PreparedPart &p_src, const NifPartPiece &p_piece) {
	PreparedPart out;
	out.part_index = p_src.part_index;
	out.spec = p_src.spec;
	out.spec.pieces.clear();
	out.spec.material_index = p_piece.material_index;
	out.spec.gi_hint = p_piece.gi_hint;
	out.spec.casts_shadow = p_piece.casts_shadow;
	out.spec.double_sided_material = p_piece.double_sided_material;
	out.name = p_piece.id.is_empty() ? p_src.name : p_src.name + "#" + p_piece.id;

	if (!p_piece.atlas && p_piece.tris.size() == p_src.tris.size()) {
		out.verts = p_src.verts;
		out.normals = p_src.normals;
		out.tangents = p_src.tangents;
		out.uvs = p_src.uvs;
		out.colors = p_src.colors;
		out.occlusion = p_src.occlusion;
		out.tris = p_piece.tris;
		return out;
	}

	std::vector<int32_t> keep;
	if (p_piece.atlas) {
		keep.assign(p_piece.atlas_vertex.ptr(), p_piece.atlas_vertex.ptr() + p_piece.atlas_vertex.size());
		out.tris = p_piece.tris;
	} else {
		keep.assign(p_piece.tris.ptr(), p_piece.tris.ptr() + p_piece.tris.size());
		std::sort(keep.begin(), keep.end());
		keep.erase(std::unique(keep.begin(), keep.end()), keep.end());
		out.tris.resize(p_piece.tris.size());
		int32_t *dst = out.tris.ptrw();
		for (int64_t i = 0; i < p_piece.tris.size(); i++) {
			dst[i] = static_cast<int32_t>(std::lower_bound(keep.begin(), keep.end(), p_piece.tris[i]) - keep.begin());
		}
	}
	const int64_t vc = p_src.verts.size();
	out.verts = pick_vertices(p_src.verts, keep, vc);
	out.normals = pick_vertices(p_src.normals, keep, vc);
	out.tangents = pick_vertices(p_src.tangents, keep, vc);
	out.uvs = pick_vertices(p_src.uvs, keep, vc);
	out.colors = pick_vertices(p_src.colors, keep, vc);
	out.occlusion = pick_vertices(p_src.occlusion, keep, vc);
	return out;
}

inline void add_part_pieces(SceneSpec &r_scene, ChunkLists &r_lists, const PreparedPart &p_part, bool p_is_sky) {
	for (const NifPartPiece &piece : p_part.spec.pieces) {
		if (piece.tris.size() < 3) {
			continue;
		}
		PreparedPart sub = make_piece_part(p_part, piece);
		ChunkAcc &acc = chunk_for_part(r_lists, p_is_sky, p_is_sky || piece.casts_shadow, piece.atlas);
		acc.any_single_sided |= !piece.double_sided_material;
		MeshSurfaceSpec surf = make_part_surface(r_scene, sub);
		if (piece.atlas) {
			surf.custom[0].present = true;
			surf.custom[0].format = RSE::ARRAY_CUSTOM_RG_FLOAT;
			surf.custom[0].floats = piece.atlas_uv;
		}
		acc.surfaces.push_back(std::move(surf));
	}
}

inline std::vector<ChunkAcc> merge_chunk_lists(ChunkLists &r_lists) {
	std::vector<ChunkAcc> &chunks = r_lists.chunks;
	if ((!r_lists.shadowless.empty() || !r_lists.atlas_chunks.empty() || !r_lists.sky_chunks.empty()) && chunks[0].surfaces.empty()) {
		chunks.clear();
	}
	for (ChunkAcc &c : r_lists.shadowless) {
		chunks.push_back(std::move(c));
	}
	for (ChunkAcc &c : r_lists.atlas_chunks) {
		chunks.push_back(std::move(c));
	}
	for (ChunkAcc &c : r_lists.sky_chunks) {
		chunks.push_back(std::move(c));
	}
	return std::move(chunks);
}

inline void apply_geometry_passes(const NifBatchJob &p_job, std::vector<ChunkAcc> &r_chunks) {
	for (ChunkAcc &c : r_chunks) {
		if (p_job.mesh_lods) {
			for (MeshSurfaceSpec &s : c.surfaces) {
				nif_generate_surface_lods(s);
			}
		}
		if (p_job.unwrap_active && !c.surfaces.empty()) {
			c.has_lightmap_hint = nif_unwrap_surfaces(c.surfaces, p_job.unwrap_texel_size, c.lightmap_hint);
		}
	}
}

inline void emit_chunk_mesh(
		SceneSpec &r_scene,
		ChunkAcc &r_chunk,
		size_t p_index,
		const String &p_root_name,
		const CollisionBuildOutput &p_col) {
	MeshSpec ms;
	ms.surfaces = std::move(r_chunk.surfaces);
	ms.has_lightmap_size_hint = r_chunk.has_lightmap_hint;
	ms.lightmap_size_hint = r_chunk.lightmap_hint;
	if (!r_chunk.casts_shadow) {
		ms.meta.push_back({ "fo4_cast_shadows", make_variant_spec(false) });
	}
	r_scene.meshes.push_back(std::move(ms));

	NodeSpec ns;
	ns.type = "MeshInstance3D";
	ns.name = (p_index == 0) ? p_root_name : (r_chunk.is_sky_cover ? vformat("SkyCover%d", static_cast<int>(p_index)) : vformat("Overflow%d", static_cast<int>(p_index)));
	ns.parent = (p_index == 0) ? -1 : 0;
	ns.mesh_index = static_cast<int32_t>(p_index);
	ns.cast_shadow = !r_chunk.casts_shadow ? 0 : (r_chunk.any_single_sided ? 2 : 1);
	if (p_index == 0) {
		ns.meta.push_back({ "oc_collision", make_variant_spec(String(p_col.source_name())) });
	}
	if (r_chunk.is_sky_cover) {
		ns.meta.push_back({ "oc_sky_cover", make_variant_spec(true) });
	}
	r_scene.nodes.push_back(std::move(ns));
}

inline void build_scene_spec_from_parts(
		const NifBatchJob &p_job,
		std::vector<PreparedPart> &r_parts,
		const std::vector<uint8_t> &p_sky_flags,
		const CollisionBuildOutput &p_col,
		SceneSpec &r_scene,
		NifConvertStats &r_stats) {
	r_scene.virtual_path = p_job.virtual_path;
	r_scene.uid = p_job.uid;
	r_scene.compress_resource = p_job.compress_resource;
	r_scene.materials = p_job.materials;

	if (r_parts.empty()) {
		build_empty_mesh_scene(p_job, p_col, r_scene, r_stats);
		return;
	}

	ChunkLists lists;
	for (size_t i = 0; i < r_parts.size(); i++) {
		PreparedPart &p = r_parts[i];
		const bool is_sky = (i < p_sky_flags.size() && p_sky_flags[i] != 0);
		if (!p.spec.pieces.empty()) {
			add_part_pieces(r_scene, lists, p, is_sky);
			continue;
		}
		const bool casts = is_sky || p.spec.casts_shadow;
		ChunkAcc &acc = chunk_for_part(lists, is_sky, casts);
		acc.any_single_sided |= !p.spec.double_sided_material;
		acc.surfaces.push_back(make_part_surface(r_scene, p));
	}

	std::vector<ChunkAcc> chunks = merge_chunk_lists(lists);
	apply_geometry_passes(p_job, chunks);
	for (size_t c = 0; c < chunks.size(); c++) {
		emit_chunk_mesh(r_scene, chunks[c], c, p_job.root_name, p_col);
	}
	attach_collision_nodes(r_scene, p_col, p_job.pick_only_layer);
}

#endif

} // namespace nif_conv_detail

} // namespace GardenBaker
