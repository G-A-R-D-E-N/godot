/**************************************************************************/
/*  baker_palette_atlas.cpp                                               */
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

#include "baker_palette_atlas.h"

#include "baker_palette_atlas_internal.h"

#include <algorithm>
#include <atomic>
#include <limits>

namespace GardenBaker {
namespace {

using namespace palette_atlas_detail;

Dictionary make_error(const String &p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = p_msg;
	return out;
}

bool finite3(double p_x, double p_y, double p_z) {
	return std::isfinite(p_x) && std::isfinite(p_y) && std::isfinite(p_z);
}

bool finite2(double p_x, double p_y) {
	return std::isfinite(p_x) && std::isfinite(p_y);
}

bool validate_config_bounds(const PaletteAtlasConfig &p_cfg, String &r_err) {
	if (p_cfg.cap < k_min_cap || p_cfg.cap > k_max_cap || !is_power_of_two_int(p_cfg.cap)) {
		r_err = "Invalid cap (expected power of two in [16, 8192]).";
		return false;
	}
	if (p_cfg.pad < 0 || static_cast<int64_t>(p_cfg.pad) * 2 >= p_cfg.cap) {
		r_err = "Invalid pad.";
		return false;
	}
	if (p_cfg.pack_attempts < 1 || p_cfg.pack_attempts > k_max_pack_attempts) {
		r_err = "Invalid pack_attempts.";
		return false;
	}
	return true;
}

bool parse_config(const Dictionary &p_spec, PaletteAtlasConfig &r_cfg, String &r_err) {
	r_cfg.cap = int(p_spec.get("cap", k_default_cap));
	r_cfg.pad = int(p_spec.get("pad", k_default_pad));
	r_cfg.pack_attempts = int(p_spec.get("pack_attempts", k_default_pack_attempts));
	r_cfg.shrink = double(p_spec.get("shrink", k_default_shrink));
	r_cfg.max_outside_share = double(p_spec.get("max_outside_share", k_default_max_outside_share));
	r_cfg.max_threads = int(p_spec.get("max_threads", 0));
	r_cfg.rasterize_all_levels = bool(p_spec.get("rasterize_all_levels", false));
	if (!validate_config_bounds(r_cfg, r_err)) {
		return false;
	}
	if (!std::isfinite(r_cfg.shrink) || r_cfg.shrink <= 0.0 || r_cfg.shrink >= 1.0) {
		r_err = "Invalid shrink factor.";
		return false;
	}
	if (!std::isfinite(r_cfg.max_outside_share) || r_cfg.max_outside_share < 0.0 || r_cfg.max_outside_share > 1.0) {
		r_err = "Invalid max_outside_share.";
		return false;
	}
	return true;
}

bool alloc_positions(PaletteAtlasSpec &r_s, int p_n, String &r_err) {
	if (p_n <= 0 || r_s.pos_x.resize(p_n) != OK || r_s.pos_y.resize(p_n) != OK || r_s.pos_z.resize(p_n) != OK) {
		r_err = "Invalid positions allocation.";
		return false;
	}
	r_s.vertex_count = p_n;
	return true;
}

bool load_positions_vec3(const PackedVector3Array &p_pv, PaletteAtlasSpec &r_s, String &r_err) {
	if (!alloc_positions(r_s, static_cast<int>(p_pv.size()), r_err)) {
		return false;
	}
	for (int i = 0; i < r_s.vertex_count; i++) {
		const Vector3 p = p_pv[i];
		if (!finite3(p.x, p.y, p.z)) {
			r_err = "Non-finite position.";
			return false;
		}
		r_s.pos_x.write[i] = p.x;
		r_s.pos_y.write[i] = p.y;
		r_s.pos_z.write[i] = p.z;
	}
	return true;
}

bool load_positions_f32(const PackedFloat32Array &p_pf, PaletteAtlasSpec &r_s, String &r_err) {
	if (p_pf.is_empty() || (p_pf.size() % 3) != 0) {
		r_err = "Invalid float positions length.";
		return false;
	}
	if (!alloc_positions(r_s, static_cast<int>(p_pf.size() / 3), r_err)) {
		return false;
	}
	for (int i = 0; i < r_s.vertex_count; i++) {
		const double x = p_pf[i * 3 + 0];
		const double y = p_pf[i * 3 + 1];
		const double z = p_pf[i * 3 + 2];
		if (!finite3(x, y, z)) {
			r_err = "Non-finite position.";
			return false;
		}
		r_s.pos_x.write[i] = x;
		r_s.pos_y.write[i] = y;
		r_s.pos_z.write[i] = z;
	}
	return true;
}

bool parse_positions(const Dictionary &p_spec, PaletteAtlasSpec &r_s, String &r_err) {
	const Variant vpos = p_spec.get("positions", Variant());
	if (vpos.get_type() == Variant::PACKED_VECTOR3_ARRAY) {
		return load_positions_vec3(vpos, r_s, r_err);
	}
	if (vpos.get_type() == Variant::PACKED_FLOAT32_ARRAY) {
		return load_positions_f32(vpos, r_s, r_err);
	}
	r_err = "Missing positions array.";
	return false;
}

bool load_tex_uvs_f64(const PackedFloat64Array &p_uvs, PaletteAtlasSpec &r_s, String &r_err) {
	if (p_uvs.size() != static_cast<int64_t>(r_s.vertex_count) * 2) {
		r_err = "tex_uvs length mismatch.";
		return false;
	}
	for (int i = 0; i < r_s.vertex_count; i++) {
		const double u = p_uvs[i * 2 + 0];
		const double v = p_uvs[i * 2 + 1];
		if (!finite2(u, v)) {
			r_err = "Non-finite tex_uvs.";
			return false;
		}
		r_s.tex_u.write[i] = u;
		r_s.tex_v.write[i] = v;
	}
	return true;
}

bool load_uvs_f32(const Dictionary &p_spec, PaletteAtlasSpec &r_s, String &r_err) {
	const PackedFloat32Array uvs = p_spec.get("uvs", PackedFloat32Array());
	const Vector2 sc = p_spec.get("uv_scale", Vector2(1.0f, 1.0f));
	const Vector2 off = p_spec.get("uv_offset", Vector2(0.0f, 0.0f));
	if (uvs.size() != static_cast<int64_t>(r_s.vertex_count) * 2 || !finite2(sc.x, sc.y) || !finite2(off.x, off.y)) {
		r_err = "Invalid uvs/uv_scale/uv_offset.";
		return false;
	}
	for (int i = 0; i < r_s.vertex_count; i++) {
		const double u = static_cast<double>(uvs[i * 2 + 0]) * sc.x + off.x;
		const double v = static_cast<double>(uvs[i * 2 + 1]) * sc.y + off.y;
		if (!finite2(u, v)) {
			r_err = "Non-finite uv.";
			return false;
		}
		r_s.tex_u.write[i] = u;
		r_s.tex_v.write[i] = v;
	}
	return true;
}

bool parse_uvs(const Dictionary &p_spec, PaletteAtlasSpec &r_s, String &r_err) {
	if (r_s.tex_u.resize(r_s.vertex_count) != OK || r_s.tex_v.resize(r_s.vertex_count) != OK) {
		r_err = "Out of memory for UVs.";
		return false;
	}
	const PackedFloat64Array tex_uvs = p_spec.get("tex_uvs", PackedFloat64Array());
	if (!tex_uvs.is_empty()) {
		return load_tex_uvs_f64(tex_uvs, r_s, r_err);
	}
	return load_uvs_f32(p_spec, r_s, r_err);
}

bool validate_float_array(const PackedFloat32Array &p_arr, int64_t p_expected, const char *p_label, String &r_err) {
	if (p_arr.size() != p_expected) {
		r_err = String(p_label) + " length mismatch.";
		return false;
	}
	const float *ptr = p_arr.ptr();
	for (int64_t i = 0; i < p_expected; i++) {
		if (!std::isfinite(ptr[i])) {
			r_err = String("Non-finite value in ") + p_label + ".";
			return false;
		}
	}
	return true;
}

bool parse_tris_and_levels(const Dictionary &p_spec, PaletteAtlasSpec &r_s, String &r_err) {
	r_s.tris = p_spec.get("tris", PackedInt32Array());
	if (r_s.tris.is_empty() || (r_s.tris.size() % 3) != 0) {
		r_err = "Invalid tris array.";
		return false;
	}
	const int32_t *tris = r_s.tris.ptr();
	for (int64_t i = 0; i < r_s.tris.size(); i++) {
		if (tris[i] < 0 || tris[i] >= r_s.vertex_count) {
			r_err = "Triangle index out of range.";
			return false;
		}
	}
	r_s.levels = p_spec.get("levels", PackedInt32Array());
	for (int64_t i = 0; i < r_s.levels.size(); i++) {
		if (r_s.levels[i] < 0 || r_s.levels[i] > k_max_level) {
			r_err = "Requested level out of range.";
			return false;
		}
	}
	return true;
}

bool parse_spec(const Dictionary &p_spec, PaletteAtlasSpec &r_s, String &r_err) {
	if (!parse_config(p_spec, r_s.cfg, r_err)) {
		return false;
	}
	r_s.diffuse_w = int(p_spec.get("diffuse_width", 0));
	r_s.diffuse_h = int(p_spec.get("diffuse_height", 0));
	if (r_s.diffuse_w <= 0 || r_s.diffuse_h <= 0) {
		r_err = "Invalid diffuse dimensions.";
		return false;
	}
	if (!parse_positions(p_spec, r_s, r_err) || !parse_uvs(p_spec, r_s, r_err)) {
		return false;
	}
	if (!parse_tris_and_levels(p_spec, r_s, r_err)) {
		return false;
	}
	r_s.rows = p_spec.get("rows", PackedFloat32Array());
	r_s.alpha_rows = p_spec.get("alpha_rows", PackedFloat32Array());
	r_s.has_alpha_rows = !r_s.alpha_rows.is_empty();
	return validate_float_array(r_s.rows, r_s.vertex_count, "rows", r_err) &&
			(!r_s.has_alpha_rows || validate_float_array(r_s.alpha_rows, r_s.vertex_count, "alpha_rows", r_err));
}

bool compute_scaled_uvs(const PaletteAtlasSpec &p_s, Vector<double> &r_x, Vector<double> &r_y, int &r_threads_used) {
	const int n = p_s.vertex_count;
	if (r_x.resize(n) != OK || r_y.resize(n) != OK) {
		return false;
	}
	const double *tu = p_s.tex_u.ptr();
	const double *tv = p_s.tex_v.ptr();
	double *dx = r_x.ptrw();
	double *dy = r_y.ptrw();
	std::atomic<bool> ok{ true };
	auto body = [&](int p_v) {
		const double xv = tu[p_v] * p_s.diffuse_w;
		const double yv = tv[p_v] * p_s.diffuse_h;
		if (!finite2(xv, yv)) {
			ok.store(false, std::memory_order_relaxed);
			return;
		}
		dx[p_v] = xv;
		dy[p_v] = yv;
	};
	r_threads_used = parallel_for_range(n, p_s.cfg.max_threads, "GardenPaletteAtlasUvScale", body);
	return ok.load(std::memory_order_relaxed);
}

double compute_total_area(const PackedInt32Array &p_tris, const Vector<double> &p_x, const Vector<double> &p_y) {
	double area = 0.0;
	const int32_t *t = p_tris.ptr();
	for (int64_t i = 0; i + 2 < p_tris.size(); i += 3) {
		const int a = t[i];
		const int b = t[i + 1];
		const int c = t[i + 2];
		area += std::fabs((p_x[b] - p_x[a]) * (p_y[c] - p_y[a]) - (p_x[c] - p_x[a]) * (p_y[b] - p_y[a])) * 0.5;
	}
	return area;
}

double tri_surface_len(const PaletteAtlasSpec &p_s, int p_a, int p_b, int p_c) {
	const double abx = p_s.pos_x[p_b] - p_s.pos_x[p_a];
	const double aby = p_s.pos_y[p_b] - p_s.pos_y[p_a];
	const double abz = p_s.pos_z[p_b] - p_s.pos_z[p_a];
	const double acx = p_s.pos_x[p_c] - p_s.pos_x[p_a];
	const double acy = p_s.pos_y[p_c] - p_s.pos_y[p_a];
	const double acz = p_s.pos_z[p_c] - p_s.pos_z[p_a];
	const double cx = aby * acz - abz * acy;
	const double cy = abz * acx - abx * acz;
	const double cz = abx * acy - aby * acx;
	return std::sqrt(cx * cx + cy * cy + cz * cz);
}

bool tri_exceeds_limit(const int32_t *p_tri, const Vector<double> &p_x, const Vector<double> &p_y, double p_limit) {
	const int a = p_tri[0];
	const int b = p_tri[1];
	const int c = p_tri[2];
	const double dx = max3(p_x[a], p_x[b], p_x[c]) - min3(p_x[a], p_x[b], p_x[c]);
	const double dy = max3(p_y[a], p_y[b], p_y[c]) - min3(p_y[a], p_y[b], p_y[c]);
	return dx > p_limit || dy > p_limit;
}

bool collect_kept_tris(const PackedInt32Array &p_tris, const PackedByteArray &p_outside, PackedInt32Array &r_kept) {
	const int32_t *t = p_tris.ptr();
	const uint8_t *out = p_outside.ptr();
	for (int64_t i = 0; i < p_outside.size(); i++) {
		if (out[i] != 0) {
			continue;
		}
		r_kept.push_back(t[i * 3 + 0]);
		r_kept.push_back(t[i * 3 + 1]);
		r_kept.push_back(t[i * 3 + 2]);
	}
	return !r_kept.is_empty();
}

bool mark_and_filter_tris(const PaletteAtlasSpec &p_s, const Vector<double> &p_x, const Vector<double> &p_y, double p_limit, PackedByteArray &r_outside, PackedInt32Array &r_kept) {
	const int64_t tri_count = p_s.tris.size() / 3;
	if (r_outside.resize(tri_count) != OK) {
		return false;
	}
	const int32_t *t = p_s.tris.ptr();
	uint8_t *out = r_outside.ptrw();
	double surface = 0.0;
	double out_surface = 0.0;
	for (int64_t i = 0; i < tri_count; i++) {
		const bool is_out = tri_exceeds_limit(t + i * 3, p_x, p_y, p_limit);
		out[i] = is_out ? 1 : 0;
		const double patch = tri_surface_len(p_s, t[i * 3], t[i * 3 + 1], t[i * 3 + 2]);
		surface += patch;
		out_surface += is_out ? patch : 0.0;
	}
	if (out_surface > surface * p_s.cfg.max_outside_share) {
		for (int64_t i = 0; i < tri_count; i++) {
			out[i] = 0;
		}
	}
	return collect_kept_tris(p_s.tris, r_outside, r_kept);
}

double compute_span(const PackedInt32Array &p_kept, const Vector<double> &p_x, const Vector<double> &p_y, double p_limit) {
	const double inf = std::numeric_limits<double>::infinity();
	double x0 = inf;
	double x1 = -inf;
	double y0 = inf;
	double y1 = -inf;
	const int32_t *t = p_kept.ptr();
	for (int64_t i = 0; i < p_kept.size(); i++) {
		const int v = t[i];
		x0 = std::min(x0, p_x[v]);
		x1 = std::max(x1, p_x[v]);
		y0 = std::min(y0, p_y[v]);
		y1 = std::max(y1, p_y[v]);
	}
	return std::min(p_limit, std::max(x1 - x0, y1 - y0));
}

PackedInt32Array resolve_levels(const PaletteAtlasSpec &p_s, const BuiltAtlas &p_atlas) {
	if (!p_s.levels.is_empty() || !p_s.cfg.rasterize_all_levels) {
		return p_s.levels;
	}
	PackedInt32Array all;
	const int max_dim = std::max(p_atlas.width, p_atlas.height);
	for (int lv = 0, d = max_dim; d >= 1 && lv <= k_max_level; lv++, d >>= 1) {
		all.push_back(lv);
	}
	return all;
}

Array build_levels_array(const Vector<LevelOutput> &p_levels) {
	Array lv_arr;
	for (int i = 0; i < p_levels.size(); i++) {
		Dictionary d;
		d["level"] = p_levels[i].level;
		d["width"] = p_levels[i].width;
		d["height"] = p_levels[i].height;
		d["source"] = p_levels[i].source;
		d["rows"] = p_levels[i].rows;
		d["alpha_rows"] = p_levels[i].alpha_rows;
		lv_arr.push_back(d);
	}
	return lv_arr;
}

Dictionary make_ok_result(const BuiltAtlas &p_atlas, const Vector<LevelOutput> &p_levels, int p_threads_used) {
	Dictionary out;
	out["ok"] = true;
	out["error"] = String();
	out["width"] = p_atlas.width;
	out["height"] = p_atlas.height;
	out["scale"] = p_atlas.scale;
	out["chart_count"] = p_atlas.chart_count;
	out["has_alpha_rows"] = p_atlas.has_alpha_rows;
	out["vertex"] = p_atlas.vertex;
	out["uv"] = p_atlas.uv;
	out["tris"] = p_atlas.tris;
	out["rows"] = p_atlas.rows;
	out["alpha_rows"] = p_atlas.alpha_rows;
	out["tri_chart"] = p_atlas.tri_chart;
	out["affine"] = p_atlas.affine;
	out["outside"] = p_atlas.outside;
	out["thread_count_used"] = p_threads_used;
	out["levels"] = build_levels_array(p_levels);
	return out;
}

Dictionary run_pack_pipeline(const PaletteAtlasSpec &p_spec, const Vector<double> &p_x, const Vector<double> &p_y, double p_area, int &r_threads_used) {
	const double density = std::min(1.0, p_spec.cfg.cap / std::sqrt(p_area));
	const double limit = 2.0 * p_spec.cfg.cap / density;
	PackedByteArray outside;
	PackedInt32Array kept;
	if (!mark_and_filter_tris(p_spec, p_x, p_y, limit, outside, kept)) {
		return make_error("No triangles remain after outside filtering.");
	}
	const double span = compute_span(kept, p_x, p_y, limit);
	const double cell = std::min(density, (p_spec.cfg.cap - 2.0) / std::max(1.0, span));
	const int grid = round_up_pow2_i64(static_cast<int64_t>(std::ceil(span * cell + 2.0)), k_max_cap);
	if (grid <= 0) {
		return make_error("Grid dimension overflow.");
	}
	ChartResult charts;
	if (!extract_charts({ kept, p_x, p_y, cell, grid, limit }, charts)) {
		return make_error("Chart extraction failed.");
	}
	BuiltAtlas atlas;
	if (!build_packed_atlas({ p_spec, p_x, p_y, kept, charts, outside }, atlas, r_threads_used)) {
		return make_error("Shelf packing failed.");
	}
	Vector<LevelOutput> levels;
	if (!rasterize_atlas_levels(atlas, resolve_levels(p_spec, atlas), p_spec.cfg, levels, r_threads_used)) {
		return make_error("Level rasterization failed.");
	}
	return make_ok_result(atlas, levels, r_threads_used);
}

} // namespace

Dictionary pack_palette_atlas_v1(const Dictionary &p_spec) {
	PaletteAtlasSpec spec;
	String err;
	if (!parse_spec(p_spec, spec, err)) {
		return make_error(err);
	}
	Vector<double> x;
	Vector<double> y;
	int threads_used = 1;
	if (!compute_scaled_uvs(spec, x, y, threads_used)) {
		return make_error("Scaled UV overflow or allocation failure.");
	}
	const double area = compute_total_area(spec.tris, x, y);
	if (!(area > 0.0) || !std::isfinite(area)) {
		return make_error("Degenerate UV area.");
	}
	return run_pack_pipeline(spec, x, y, area, threads_used);
}

} // namespace GardenBaker
