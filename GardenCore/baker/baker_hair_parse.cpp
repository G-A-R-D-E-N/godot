/**************************************************************************/
/*  baker_hair_parse.cpp                                                  */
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

#include "baker_hair_parse_internal.h"

#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/variant/variant.h"

#include <limits>
#include <numeric>

namespace GardenBaker::HairInternal {
namespace {

bool is_finite_vec3(const Vec3d &v) {
	return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool is_finite_vec2(const Vec2d &v) {
	return std::isfinite(v.x) && std::isfinite(v.y);
}

double read_double(const Dictionary &p_spec, const char *p_key, double p_default) {
	return p_spec.has(p_key) ? double(p_spec[p_key]) : p_default;
}

int read_int(const Dictionary &p_spec, const char *p_key, int p_default) {
	return p_spec.has(p_key) ? int(p_spec[p_key]) : p_default;
}

bool read_vec3_packed(const PackedVector3Array &p_arr, std::vector<Vec3d> &r_out, String &r_err, const char *p_name) {
	r_out.resize(size_t(p_arr.size()));
	for (int i = 0; i < p_arr.size(); i++) {
		const Vector3 p = p_arr[i];
		r_out[size_t(i)] = { double(p.x), double(p.y), double(p.z) };
		if (!is_finite_vec3(r_out[size_t(i)])) {
			r_err = String(p_name) + " contains non-finite value";
			return false;
		}
	}
	return true;
}

bool read_vec3_floats(const PackedFloat32Array &p_arr, std::vector<Vec3d> &r_out, String &r_err, const char *p_name) {
	if (p_arr.size() % 3 != 0) {
		r_err = String(p_name) + " float length must be a multiple of 3";
		return false;
	}
	const int n = p_arr.size() / 3;
	r_out.resize(size_t(n));
	for (int i = 0; i < n; i++) {
		r_out[size_t(i)] = { double(p_arr[i * 3]), double(p_arr[i * 3 + 1]), double(p_arr[i * 3 + 2]) };
		if (!is_finite_vec3(r_out[size_t(i)])) {
			r_err = String(p_name) + " contains non-finite value";
			return false;
		}
	}
	return true;
}

bool read_vec3_list(const Variant &p_v, std::vector<Vec3d> &r_out, String &r_err, const char *p_name) {
	r_out.clear();
	if (p_v.get_type() == Variant::PACKED_VECTOR3_ARRAY) {
		return read_vec3_packed(PackedVector3Array(p_v), r_out, r_err, p_name);
	}
	if (p_v.get_type() == Variant::PACKED_FLOAT32_ARRAY) {
		return read_vec3_floats(PackedFloat32Array(p_v), r_out, r_err, p_name);
	}
	r_err = String(p_name) + " must be PackedVector3Array or PackedFloat32Array";
	return false;
}

bool read_vec2_packed(const PackedVector2Array &p_arr, std::vector<Vec2d> &r_out, String &r_err, const char *p_name) {
	r_out.resize(size_t(p_arr.size()));
	for (int i = 0; i < p_arr.size(); i++) {
		const Vector2 p = p_arr[i];
		r_out[size_t(i)] = { double(p.x), double(p.y) };
		if (!is_finite_vec2(r_out[size_t(i)])) {
			r_err = String(p_name) + " contains non-finite value";
			return false;
		}
	}
	return true;
}

bool read_vec2_floats(const PackedFloat32Array &p_arr, std::vector<Vec2d> &r_out, String &r_err, const char *p_name) {
	if (p_arr.size() % 2 != 0) {
		r_err = String(p_name) + " float length must be a multiple of 2";
		return false;
	}
	const int n = p_arr.size() / 2;
	r_out.resize(size_t(n));
	for (int i = 0; i < n; i++) {
		r_out[size_t(i)] = { double(p_arr[i * 2]), double(p_arr[i * 2 + 1]) };
		if (!is_finite_vec2(r_out[size_t(i)])) {
			r_err = String(p_name) + " contains non-finite value";
			return false;
		}
	}
	return true;
}

bool read_vec2_list(const Variant &p_v, std::vector<Vec2d> &r_out, String &r_err, const char *p_name) {
	r_out.clear();
	if (p_v.get_type() == Variant::PACKED_VECTOR2_ARRAY) {
		return read_vec2_packed(PackedVector2Array(p_v), r_out, r_err, p_name);
	}
	if (p_v.get_type() == Variant::PACKED_FLOAT32_ARRAY) {
		return read_vec2_floats(PackedFloat32Array(p_v), r_out, r_err, p_name);
	}
	r_err = String(p_name) + " must be PackedVector2Array or PackedFloat32Array";
	return false;
}

bool read_packed_tangents4(const PackedFloat32Array &p_arr, size_t p_n, std::vector<Vec3d> &r_tan, std::vector<float> &r_sign, String &r_err) {
	for (size_t i = 0; i < p_n; i++) {
		r_tan[i] = { double(p_arr[int(i * 4)]), double(p_arr[int(i * 4 + 1)]), double(p_arr[int(i * 4 + 2)]) };
		const float w = p_arr[int(i * 4 + 3)];
		if (!is_finite_vec3(r_tan[i]) || !std::isfinite(w)) {
			r_err = "tangents contains non-finite value";
			return false;
		}
		r_sign[i] = w < 0.0f ? -1.0f : 1.0f;
	}
	return true;
}

bool read_tangent_signs(const Dictionary &p_spec, size_t p_n, std::vector<float> &r_sign, String &r_err) {
	if (!p_spec.has("tangent_sign")) {
		return true;
	}
	const PackedFloat32Array sarr = p_spec["tangent_sign"];
	if (!sarr.is_empty() && size_t(sarr.size()) != p_n) {
		r_err = "tangent_sign length mismatch";
		return false;
	}
	for (int i = 0; i < sarr.size(); i++) {
		if (!std::isfinite(sarr[i])) {
			r_err = "tangent_sign contains non-finite value";
			return false;
		}
		r_sign[size_t(i)] = sarr[i] < 0.0f ? -1.0f : 1.0f;
	}
	return true;
}

bool read_tangents(const Dictionary &p_spec, size_t p_n, std::vector<Vec3d> &r_tan, std::vector<float> &r_sign, String &r_err) {
	r_tan.assign(p_n, Vec3d{});
	r_sign.assign(p_n, 1.0f);
	if (p_spec.has("tangents")) {
		const Variant tv = p_spec["tangents"];
		const bool is_f4 = tv.get_type() == Variant::PACKED_FLOAT32_ARRAY && size_t(PackedFloat32Array(tv).size()) == p_n * 4;
		if (is_f4 && !read_packed_tangents4(PackedFloat32Array(tv), p_n, r_tan, r_sign, r_err)) {
			return false;
		}
		if (!is_f4 && !read_vec3_list(tv, r_tan, r_err, "tangents")) {
			return false;
		}
		if (!r_tan.empty() && r_tan.size() != p_n) {
			r_err = "tangents length mismatch";
			return false;
		}
		if (r_tan.empty()) {
			r_tan.assign(p_n, Vec3d{});
		}
	}
	return read_tangent_signs(p_spec, p_n, r_sign, r_err);
}

bool read_indices(const PackedInt32Array &p_arr, size_t p_vert_count, std::vector<int32_t> &r_out, String &r_err, const char *p_name) {
	r_out.clear();
	if (p_arr.is_empty()) {
		const size_t tri_verts = p_vert_count - (p_vert_count % 3);
		r_out.resize(tri_verts);
		std::iota(r_out.begin(), r_out.end(), 0);
		return tri_verts >= 3;
	}
	const int usable = p_arr.size() - (p_arr.size() % 3);
	if (usable < 3) {
		r_err = String(p_name) + " has fewer than 3 indices";
		return false;
	}
	r_out.resize(size_t(usable));
	for (int i = 0; i < usable; i++) {
		const int32_t idx = p_arr[i];
		if (idx < 0 || size_t(idx) >= p_vert_count) {
			r_err = String(p_name) + " index out of range";
			return false;
		}
		r_out[size_t(i)] = idx;
	}
	return true;
}

bool read_optional_vec2(const Dictionary &p_spec, const char *p_key, size_t p_n, const std::vector<Vec2d> &p_fallback, std::vector<Vec2d> &r_out, String &r_err) {
	if (!p_spec.has(p_key)) {
		r_out = p_fallback;
		return true;
	}
	if (!read_vec2_list(p_spec[p_key], r_out, r_err, p_key)) {
		return false;
	}
	if (r_out.empty()) {
		r_out = p_fallback;
		return true;
	}
	if (r_out.size() != p_n) {
		r_err = String(p_key) + " length mismatch";
		return false;
	}
	return true;
}

void read_option_values(const Dictionary &p_spec, HairOptions &r_opt) {
	r_opt.coverage = read_double(p_spec, "coverage", r_opt.coverage);
	r_opt.budget = read_int(p_spec, "budget", r_opt.budget);
	r_opt.guide_points = read_int(p_spec, "guide_points", r_opt.guide_points);
	r_opt.strand_points = read_int(p_spec, "strand_points", r_opt.strand_points);
	r_opt.guide_spacing = read_double(p_spec, "guide_spacing", r_opt.guide_spacing);
	r_opt.max_guides = read_int(p_spec, "max_guides", r_opt.max_guides);
	r_opt.alpha_cut = read_double(p_spec, "alpha_cut", r_opt.alpha_cut);
	r_opt.min_length = read_double(p_spec, "min_length", r_opt.min_length);
	r_opt.lift = read_double(p_spec, "lift", r_opt.lift);
	r_opt.root_width = read_double(p_spec, "root_width", r_opt.root_width);
	r_opt.tip_width = read_double(p_spec, "tip_width", r_opt.tip_width);
	r_opt.snap_max = read_double(p_spec, "snap_max", r_opt.snap_max);
	r_opt.snap_fade = read_double(p_spec, "snap_fade", r_opt.snap_fade);
	r_opt.snap_lift = read_double(p_spec, "snap_lift", r_opt.snap_lift);
	r_opt.seed = uint32_t(read_int(p_spec, "seed", int(r_opt.seed)));
	r_opt.bind_cell = read_double(p_spec, "bind_cell", r_opt.bind_cell);
	r_opt.bind_reach = read_double(p_spec, "bind_reach", r_opt.bind_reach);
	r_opt.guide_root_radius = read_double(p_spec, "guide_root_radius", r_opt.guide_root_radius);
	r_opt.guide_tip_radius = read_double(p_spec, "guide_tip_radius", r_opt.guide_tip_radius);
	r_opt.stiff_segments = read_int(p_spec, "stiff_segments", r_opt.stiff_segments);
	r_opt.stiff_strength = uint8_t(std::clamp(read_int(p_spec, "stiff_strength", r_opt.stiff_strength), 0, 255));
	r_opt.soft_strength = uint8_t(std::clamp(read_int(p_spec, "soft_strength", r_opt.soft_strength), 0, 255));
}

bool all_finite_4(double a, double b, double c, double d) {
	return std::isfinite(a) && std::isfinite(b) && std::isfinite(c) && std::isfinite(d);
}

bool in_range_i(int p_v, int p_lo, int p_hi) {
	return p_v >= p_lo && p_v <= p_hi;
}

bool validate_sampling_opts(const HairOptions &p_opt, String &r_err) {
	if (!in_range_i(p_opt.guide_points, k_min_points, k_max_points) || !in_range_i(p_opt.strand_points, k_min_points, k_max_points)) {
		r_err = "guide_points and strand_points must be in 2..64";
		return false;
	}
	if (!in_range_i(p_opt.budget, 0, k_max_strands) || p_opt.max_guides < 1) {
		r_err = "budget or max_guides out of range";
		return false;
	}
	if (!all_finite_4(p_opt.coverage, p_opt.guide_spacing, p_opt.alpha_cut, p_opt.min_length) || p_opt.coverage < 0.0 || !(p_opt.guide_spacing > 0.0) || p_opt.min_length < 0.0) {
		r_err = "invalid numeric sampling option";
		return false;
	}
	return true;
}

bool validate_bind_opts(const HairOptions &p_opt, String &r_err) {
	if (!all_finite_4(p_opt.root_width, p_opt.tip_width, p_opt.lift, p_opt.snap_lift) || p_opt.root_width < 0.0 || p_opt.tip_width < 0.0 || !(p_opt.root_width + p_opt.tip_width > 0.0)) {
		r_err = "invalid strand width or lift option";
		return false;
	}
	if (!all_finite_4(p_opt.snap_max, p_opt.snap_fade, p_opt.bind_cell, p_opt.bind_reach)) {
		r_err = "non-finite snap or bind option";
		return false;
	}
	if (p_opt.snap_max < 0.0 || !(p_opt.snap_fade > 0.0) || !(p_opt.bind_cell > 0.0) || p_opt.bind_reach < 0.0) {
		r_err = "invalid snap or bind option";
		return false;
	}
	return true;
}

bool parse_card_vertex_alpha(const Dictionary &p_spec, size_t p_n, std::vector<float> &r_out, String &r_err) {
	if (!p_spec.has("vertex_alpha")) {
		return true;
	}
	const PackedFloat32Array va = p_spec["vertex_alpha"];
	if (!va.is_empty() && size_t(va.size()) != p_n) {
		r_err = "vertex_alpha length mismatch";
		return false;
	}
	r_out.resize(size_t(va.size()));
	for (int i = 0; i < va.size(); i++) {
		if (!std::isfinite(va[i])) {
			r_err = "vertex_alpha contains non-finite value";
			return false;
		}
		r_out[size_t(i)] = va[i];
	}
	return true;
}

bool parse_card_normals(const Dictionary &p_spec, size_t p_n, std::vector<Vec3d> &r_nrm, String &r_err) {
	if (p_spec.has("normals") && !read_vec3_list(p_spec["normals"], r_nrm, r_err, "normals")) {
		return false;
	}
	if (!r_nrm.empty() && r_nrm.size() != p_n) {
		r_err = "normals length mismatch";
		return false;
	}
	if (r_nrm.empty()) {
		r_nrm.assign(p_n, Vec3d{});
	}
	return true;
}

bool parse_card_atlas(const Dictionary &p_spec, CardSurface &r_s, PackedByteArray &r_rgba_keep, String &r_err) {
	r_s.width = read_int(p_spec, "width", 0);
	r_s.height = read_int(p_spec, "height", 0);
	if (r_s.width <= 0 || r_s.height <= 0 || int64_t(r_s.width) > (std::numeric_limits<int64_t>::max() / 4) / int64_t(r_s.height)) {
		r_err = "invalid atlas dimensions";
		return false;
	}
	const int64_t needed = int64_t(r_s.width) * int64_t(r_s.height) * 4;
	r_rgba_keep = p_spec["rgba"];
	if (int64_t(r_rgba_keep.size()) < needed) {
		r_err = "rgba buffer smaller than atlas dimensions";
		return false;
	}
	r_s.rgba = r_rgba_keep.ptr();
	return true;
}

} // namespace

Dictionary make_hair_fail(const String &p_error, const String &p_outcome) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = p_error;
	out["outcome"] = p_outcome;
	out["cards"] = 0;
	out["kept"] = 0;
	out["too_big"] = 0;
	out["no_hair"] = 0;
	out["short"] = 0;
	out["guides"] = 0;
	out["snapped"] = 0;
	out["drawn"] = 0;
	out["natural"] = 0;
	out["mean_color"] = Vector3(1.0f, 1.0f, 1.0f);
	return out;
}

Dictionary make_hair_axis_fail(const String &p_outcome, const AxisStats &p_st, int p_kept, int p_guides, int p_snapped, const PackedVector3Array &p_guide_roots) {
	Dictionary out = make_hair_fail(p_outcome, p_outcome);
	out["cards"] = p_st.cards;
	out["kept"] = p_kept;
	out["too_big"] = p_st.too_big;
	out["no_hair"] = p_st.no_hair;
	out["short"] = p_st.short_cards;
	out["guides"] = p_guides;
	out["snapped"] = p_snapped;
	out["guide_roots"] = p_guide_roots;
	return out;
}

bool parse_hair_options(const Dictionary &p_spec, HairOptions &r_opt, String &r_err) {
	read_option_values(p_spec, r_opt);
	return validate_sampling_opts(r_opt, r_err) && validate_bind_opts(r_opt, r_err);
}

bool parse_surface_attrs(const Dictionary &p_spec, size_t p_n, CardSurface &r_s, String &r_err) {
	const std::vector<Vec2d> zero_uv(p_n, Vec2d{});
	if (!parse_card_normals(p_spec, p_n, r_s.nrm, r_err) || !read_tangents(p_spec, p_n, r_s.tan, r_s.tan_sign, r_err)) {
		return false;
	}
	if (!read_optional_vec2(p_spec, "uvs", p_n, zero_uv, r_s.uv, r_err) || !read_optional_vec2(p_spec, "c0", p_n, r_s.uv, r_s.c0, r_err)) {
		return false;
	}
	if (!read_vec2_list(p_spec["texels"], r_s.tex, r_err, "texels")) {
		return false;
	}
	if (r_s.tex.size() != p_n) {
		r_err = "texels length mismatch";
		return false;
	}
	return parse_card_vertex_alpha(p_spec, p_n, r_s.vertex_alpha, r_err);
}

bool parse_surface_indices(const Dictionary &p_spec, size_t p_n, std::vector<int32_t> &r_tri, String &r_err) {
	const PackedInt32Array idx = p_spec.has("indices") ? PackedInt32Array(p_spec["indices"]) : PackedInt32Array();
	if (!read_indices(idx, p_n, r_tri, r_err, "indices")) {
		r_err = r_err.is_empty() ? String("invalid indices") : r_err;
		return false;
	}
	return true;
}

bool parse_hair_surface(const Dictionary &p_spec, CardSurface &r_s, PackedByteArray &r_rgba_keep, String &r_err) {
	if (!p_spec.has("positions") || !p_spec.has("texels") || !p_spec.has("rgba")) {
		r_err = "missing required positions, texels, or rgba";
		return false;
	}
	if (!read_vec3_list(p_spec["positions"], r_s.pos, r_err, "positions") || r_s.pos.size() < 3) {
		r_err = r_err.is_empty() ? String("positions must have at least 3 vertices") : r_err;
		return false;
	}
	return parse_surface_attrs(p_spec, r_s.pos.size(), r_s, r_err) &&
			parse_surface_indices(p_spec, r_s.pos.size(), r_s.tri, r_err) &&
			parse_card_atlas(p_spec, r_s, r_rgba_keep, r_err);
}

bool parse_hair_skin(const Dictionary &p_spec, SkinSurface &r_skin, bool &r_has_skin, String &r_err) {
	r_has_skin = false;
	if (!p_spec.has("skin_positions")) {
		return true;
	}
	std::vector<Vec3d> spos;
	if (!read_vec3_list(p_spec["skin_positions"], spos, r_err, "skin_positions")) {
		return false;
	}
	if (spos.size() < 3) {
		return true;
	}
	const PackedInt32Array sidx_arr = p_spec.has("skin_indices") ? PackedInt32Array(p_spec["skin_indices"]) : PackedInt32Array();
	std::vector<int32_t> sidx;
	if (!read_indices(sidx_arr, spos.size(), sidx, r_err, "skin_indices")) {
		return false;
	}
	r_has_skin = r_skin.build(spos, sidx);
	return true;
}

} // namespace GardenBaker::HairInternal
