/**************************************************************************/
/*  baker_nif_spec_parse.h                                                */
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

#include "baker_nif_scene_build.h"

#include "core/variant/array.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <cmath>

namespace GardenBaker {

namespace nif_conv_detail {

inline String default_root_name(const String &p_virtual_path, const String &p_nif_path) {
	const String src = !p_virtual_path.is_empty() ? p_virtual_path : p_nif_path;
	const String base = src.get_file().get_basename();
	return base.is_empty() ? String("Scene") : base;
}

inline GiAlbedoHint parse_gi_hint(const Dictionary &p_d) {
	GiAlbedoHint h;
	if (p_d.is_empty()) {
		return h;
	}
	h.width = int(p_d.get("width", 0));
	h.height = int(p_d.get("height", 0));
	h.rgba8 = p_d.get("rgba8", PackedByteArray());
	h.present = h.width > 0 && h.height > 0 && static_cast<int64_t>(h.width) * h.height <= h.rgba8.size() / 4;
	h.opacity_range = p_d.get("opacity_range", Vector2(0.0f, 1.0f));
	h.alpha_scissor = float(p_d.get("alpha_scissor", 0.5f));
	h.opacity_mode = int32_t(int(p_d.get("opacity_mode", 0)));
	h.tint_linear = p_d.get("tint_linear", Color(1, 1, 1, 1));
	h.base_weight = float(p_d.get("base_weight", 1.0f));
	h.base_metalness = float(p_d.get("base_metalness", 0.0f));
	h.uv_offset = p_d.get("uv_offset", Vector2(0, 0));
	h.uv_scale = p_d.get("uv_scale", Vector2(1, 1));
	h.use_vertex_color = bool(p_d.get("use_vertex_color", false));
	h.vertex_color_is_srgb = bool(p_d.get("vertex_color_is_srgb", false));
	h.use_vertex_alpha = bool(p_d.get("use_vertex_alpha", false));
	return h;
}

inline GiEmissionHint parse_gi_emission_hint(const Dictionary &p_d) {
	GiEmissionHint h;
	h.width = int(p_d.get("width", 0));
	h.height = int(p_d.get("height", 0));
	h.rgba8 = p_d.get("rgba8", PackedByteArray());
	h.present = h.width > 0 && h.height > 0 && static_cast<int64_t>(h.width) * h.height <= h.rgba8.size() / 4;
	h.uv_scale = p_d.get("uv_scale", Vector2(1, 1));
	h.uv_offset = p_d.get("uv_offset", Vector2(0, 0));
	h.tint_linear = p_d.get("tint_linear", Vector3(1, 1, 1));
	h.range_low = float(p_d.get("range_low", 0.0f));
	h.range_high = float(p_d.get("range_high", 1000.0f));
	return h;
}

inline String parse_optional_string(const Dictionary &p_d, const char *p_key) {
	if (!p_d.has(p_key)) {
		return String();
	}
	const Variant v = p_d[p_key];
	if (v.get_type() == Variant::STRING || v.get_type() == Variant::STRING_NAME) {
		return String(v);
	}
	return String();
}

inline void parse_optional_finite_float(const Dictionary &p_d, const char *p_key, bool &r_has, float &r_val) {
	if (!p_d.has(p_key)) {
		return;
	}
	const Variant v = p_d[p_key];
	if (v.get_type() != Variant::FLOAT && v.get_type() != Variant::INT) {
		return;
	}
	const double val = double(v);
	if (std::isfinite(val)) {
		r_has = true;
		r_val = static_cast<float>(val);
	}
}

inline void parse_optional_color(const Dictionary &p_d, const char *p_key, bool &r_has, Color &r_val) {
	if (!p_d.has(p_key)) {
		return;
	}
	const Variant v = p_d[p_key];
	if (v.get_type() == Variant::COLOR) {
		const Color c(v);
		if (std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b) && std::isfinite(c.a)) {
			r_has = true;
			r_val = c;
		}
	} else if (v.get_type() == Variant::VECTOR3) {
		const Vector3 vec(v);
		if (std::isfinite(vec.x) && std::isfinite(vec.y) && std::isfinite(vec.z)) {
			r_has = true;
			r_val = Color(static_cast<float>(vec.x), static_cast<float>(vec.y), static_cast<float>(vec.z), 1.0f);
		}
	}
}

inline NifPartGlowEnvMeta parse_glow_env_meta(const Dictionary &p_d) {
	NifPartGlowEnvMeta m;
	m.glow_texture_path = parse_optional_string(p_d, "glow_texture_path");
	parse_optional_color(p_d, "emission_color", m.has_emission_color, m.emission_color);
	parse_optional_finite_float(p_d, "emission_scale", m.has_emission_scale, m.emission_scale);
	if (p_d.has("env_map_enabled") && p_d["env_map_enabled"].get_type() == Variant::BOOL) {
		m.has_env_map_enabled = true;
		m.env_map_enabled = bool(p_d["env_map_enabled"]);
	}
	parse_optional_finite_float(p_d, "env_map_scale", m.has_env_map_scale, m.env_map_scale);
	m.cube_texture_path = parse_optional_string(p_d, "cube_texture_path");
	return m;
}

inline NifPartPiece parse_part_piece(const Dictionary &p_d) {
	NifPartPiece piece;
	piece.id = String(p_d.get("id", String()));
	piece.material_index = int32_t(int(p_d.get("material_index", -1)));
	piece.tris = p_d.get("tris", PackedInt32Array());
	piece.casts_shadow = bool(p_d.get("casts_shadow", true));
	piece.double_sided_material = bool(p_d.get("double_sided_material", false));
	if (p_d.has("atlas_vertex")) {
		piece.atlas = true;
		piece.atlas_vertex = p_d.get("atlas_vertex", PackedInt32Array());
		piece.atlas_uv = p_d.get("atlas_uv", PackedFloat32Array());
	}
	if (p_d.has("gi_albedo_hint") && p_d["gi_albedo_hint"].get_type() == Variant::DICTIONARY) {
		piece.gi_hint = parse_gi_hint(Dictionary(p_d["gi_albedo_hint"]));
	}
	return piece;
}

inline NifPartSpec parse_part_spec(const Dictionary &p_d, int32_t p_default_idx) {
	NifPartSpec p;
	p.part_index = int32_t(int(p_d.get("part_index", p_default_idx)));
	p.hidden = bool(p_d.get("hidden", false));
	p.material_index = int32_t(int(p_d.get("material_index", -1)));
	p.is_effect = bool(p_d.get("is_effect", false));
	p.alpha_mode = int32_t(int(p_d.get("alpha_mode", NIF_ALPHA_OPAQUE)));
	p.two_sided = bool(p_d.get("two_sided", false));
	p.decal = bool(p_d.get("decal", false));
	p.casts_shadow = bool(p_d.get("casts_shadow", true));
	p.double_sided_material = bool(p_d.get("double_sided_material", p.two_sided));
	p.is_glass_texture = bool(p_d.get("is_glass_texture", false));
	p.surface_name = String(p_d.get("surface_name", String()));
	if (p_d.has("gi_albedo_hint") && p_d["gi_albedo_hint"].get_type() == Variant::DICTIONARY) {
		p.gi_hint = parse_gi_hint(Dictionary(p_d["gi_albedo_hint"]));
	}
	if (p_d.has("gi_emission_hint") && p_d["gi_emission_hint"].get_type() == Variant::DICTIONARY) {
		p.gi_emission_hint = parse_gi_emission_hint(Dictionary(p_d["gi_emission_hint"]));
	}
	p.glow_env = parse_glow_env_meta(p_d);
	if (p_d.has("pieces") && p_d["pieces"].get_type() == Variant::ARRAY) {
		const Array pieces = p_d["pieces"];
		for (int i = 0; i < pieces.size(); i++) {
			if (pieces[i].get_type() == Variant::DICTIONARY) {
				p.pieces.push_back(parse_part_piece(Dictionary(pieces[i])));
			}
		}
	}
	return p;
}

inline void parse_layer_filter(const Dictionary &p_d, HavokLayerFilter &r_filter) {
	r_filter.collides_with_nothing.clear();
	if (p_d.has("collides_with_nothing_layers")) {
		const PackedInt32Array layers = p_d.get("collides_with_nothing_layers", PackedInt32Array());
		for (int64_t i = 0; i < layers.size(); i++) {
			if (layers[i] >= 0) {
				r_filter.collides_with_nothing.insert(static_cast<uint32_t>(layers[i]));
			}
		}
	}
	const int non_collidable = int(p_d.get("non_collidable_layer", -1));
	r_filter.non_collidable = non_collidable >= 0 ? static_cast<uint32_t>(non_collidable) : NIF_NO_LAYER;
}

inline void parse_nif_job(const Dictionary &p_d, NifBatchJob &r_job) {
	r_job.nif_path = String(p_d.get("nif_path", String()));
	if (p_d.has("nif_bytes")) {
		r_job.nif_bytes = p_d.get("nif_bytes", PackedByteArray());
	}
	r_job.virtual_path = String(p_d.get("virtual_path", String()));
	r_job.root_name = String(p_d.get("root_name", String()));
	if (r_job.root_name.is_empty()) {
		r_job.root_name = default_root_name(r_job.virtual_path, r_job.nif_path);
	}
	r_job.uid = int64_t(p_d.get("uid", int64_t(-1)));
	r_job.compress_resource = bool(p_d.get("compress_resource", false));
	r_job.units_per_metre = float(p_d.get("units_per_metre", NIF_DEFAULT_UNITS_PER_METRE));
	if (!(r_job.units_per_metre > 0.0f) || !std::isfinite(r_job.units_per_metre)) {
		r_job.units_per_metre = NIF_DEFAULT_UNITS_PER_METRE;
	}
	r_job.apply_skin_rest_pose = bool(p_d.get("apply_skin_rest_pose", true));
	r_job.bake_vertex_occlusion = bool(p_d.get("bake_vertex_occlusion", true));
	r_job.detect_sky_cover = bool(p_d.get("detect_sky_cover", true));
	r_job.read_collision = bool(p_d.get("read_collision", true));
	r_job.unwrap_texel_size = float(p_d.get("unwrap_texel_size", 0.0f));
	r_job.mesh_lods = bool(p_d.get("mesh_lods", false));
	r_job.pick_rule = static_cast<NifPickRule>(std::clamp(int(p_d.get("pick_rule", 0)), 0, 2));
	r_job.pick_only_layer = static_cast<uint32_t>(int64_t(p_d.get("pick_only_collision_layer", int64_t(NIF_DEFAULT_PICK_ONLY_LAYER_BIT))));
	parse_layer_filter(p_d, r_job.layer_filter);

	if (bool(p_d.get("force_fallback", false))) {
		r_job.fallback = true;
		r_job.error = "caller requested fallback";
		return;
	}
	if (p_d.has("parts") && p_d["parts"].get_type() == Variant::ARRAY) {
		const Array arr = p_d["parts"];
		r_job.parts.reserve(static_cast<size_t>(arr.size()));
		for (int i = 0; i < arr.size(); i++) {
			if (arr[i].get_type() != Variant::DICTIONARY) {
				r_job.fallback = true;
				r_job.error = "part spec must be a Dictionary";
				return;
			}
			r_job.parts.push_back(parse_part_spec(Dictionary(arr[i]), i));
		}
	}
#if GARDEN_NIF_HAS_SCENE_EMITTER
	if (p_d.has("materials") && p_d["materials"].get_type() == Variant::ARRAY) {
		Dictionary wrap;
		wrap["materials"] = p_d["materials"];
		Dictionary root_d;
		root_d["type"] = "Node3D";
		root_d["name"] = "R";
		Array nodes;
		nodes.push_back(root_d);
		wrap["nodes"] = nodes;
		SceneEmitJob parsed;
		if (!parse_scene_spec(wrap, parsed)) {
			r_job.fallback = parsed.fallback;
			r_job.error = parsed.error;
			return;
		}
		r_job.materials = std::move(parsed.materials);
	}
#endif
}

inline Dictionary make_result_dict(const NifBatchJob &p_j, bool p_return_bytes) {
	Dictionary d;
	d["ok"] = p_j.ok;
	d["fallback"] = p_j.fallback;
	d["error"] = p_j.error;
	d["virtual_path"] = p_j.virtual_path;
	d["bytes_written"] = static_cast<int64_t>(p_j.bytes_written);
	d["is_marker"] = p_j.stats.is_marker;
	d["is_collision_only"] = p_j.stats.is_collision_only;
	d["has_collision"] = p_j.stats.has_collision;
	d["collision_source"] = p_j.stats.collision_source;
	d["collision_skipped_shapes"] = static_cast<int64_t>(p_j.stats.collision_skipped_shapes);
	d["collision_undecodable_systems"] = static_cast<int64_t>(p_j.stats.collision_undecodable_systems);
	d["shape_count"] = p_j.stats.shape_count;
	d["vertex_count"] = p_j.stats.vertex_count;
	d["occlusion_vertices"] = p_j.stats.occlusion_vertices;
	d["skinned_shapes"] = p_j.stats.skinned_shapes;
	d["skin_vertices_moved"] = p_j.stats.skin_vertices_moved;
	d["skin_complete"] = p_j.stats.skin_complete;
	if (p_j.wants_cluster_trees) {
		d["cluster_trees"] = static_cast<int64_t>(p_j.cluster_trees.size());
		d["cluster_tree_error"] = p_j.cluster_tree_error;
	}
	if (p_return_bytes) {
		d["scn_bytes"] = p_j.out_bytes;
	}
	return d;
}

} // namespace nif_conv_detail

} // namespace GardenBaker
