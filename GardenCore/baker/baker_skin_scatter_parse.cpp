/**************************************************************************/
/*  baker_skin_scatter_parse.cpp                                          */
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

#include "baker_material_utils_internal.h"

#include "core/variant/variant.h"

namespace GardenBaker {
namespace mat_utils {
namespace {

constexpr int k_min_map_size = 256;

double texels_per_mm_1024(const String &p_path) {
	const String p = p_path.replace("/", "\\").to_lower();
	if (p.contains("\\facecustomization\\") || p.ends_with("head_d.dds")) {
		return 3.0;
	}
	return p.contains("hands") ? 1.9 : 0.55;
}

bool all_finite_f64(const double *p_ptr, int64_t p_n) {
	for (int64_t i = 0; i < p_n; i++) {
		if (!std::isfinite(p_ptr[i])) {
			return false;
		}
	}
	return true;
}

bool read_finite_f64_vec3(const Dictionary &p_d, const char *p_key, std::array<double, 3> &r_out) {
	if (!p_d.has(p_key)) {
		return true;
	}
	const PackedFloat64Array a = p_d.get(p_key, PackedFloat64Array());
	if (a.size() != 3 || !all_finite_f64(a.ptr(), 3)) {
		return false;
	}
	r_out = { a[0], a[1], a[2] };
	return true;
}

bool parse_scatter_settings(const Dictionary &p_spec, ScatterSettings &r_s, String &r_err) {
	r_s.mark_low = std::log(1.05);
	r_s.mark_high = std::log(1.3);
	if (!p_spec.has("settings")) {
		return true;
	}
	const Dictionary sd = p_spec.get("settings", Dictionary());
	r_s.weight = double(sd.get("weight", r_s.weight));
	r_s.ior = double(sd.get("ior", r_s.ior));
	r_s.mark_scale = double(sd.get("mark_scale", r_s.mark_scale));
	r_s.mark_low = double(sd.get("mark_low", r_s.mark_low));
	r_s.mark_high = double(sd.get("mark_high", r_s.mark_high));
	r_s.skin_chroma_low = double(sd.get("skin_chroma_low", r_s.skin_chroma_low));
	r_s.skin_chroma_high = double(sd.get("skin_chroma_high", r_s.skin_chroma_high));
	if (!read_finite_f64_vec3(sd, "reference_albedo", r_s.ref_albedo) || !read_finite_f64_vec3(sd, "reference_variance_mm2", r_s.ref_var_mm2)) {
		r_err = "invalid reference_albedo/reference_variance_mm2";
		return false;
	}
	return true;
}

bool scalars_finite(const ScatterSettings &p_s) {
	const double vals[7] = {
		p_s.weight, p_s.ior, p_s.mark_scale, p_s.mark_low,
		p_s.mark_high, p_s.skin_chroma_low, p_s.skin_chroma_high,
	};
	return all_finite_f64(vals, 7);
}

bool validate_scatter_refs(const ScatterSettings &p_s, String &r_err) {
	const double denom = 1.0 - fdr(p_s.ior);
	if (!std::isfinite(denom) || std::fabs(denom) <= 1e-12) {
		r_err = "invalid ior for boundary factor";
		return false;
	}
	for (int c = 0; c < 3; c++) {
		if (p_s.ref_var_mm2[size_t(c)] <= 0.0 || p_s.ref_albedo[size_t(c)] < 0.0) {
			r_err = "reference variance must be > 0 and albedo >= 0";
			return false;
		}
	}
	return true;
}

bool validate_scatter_settings(const ScatterSettings &p_s, String &r_err) {
	if (!scalars_finite(p_s) || p_s.weight <= 0.0 || p_s.ior <= 0.0) {
		r_err = "scatter settings must be finite with weight/ior > 0";
		return false;
	}
	if (p_s.mark_high <= p_s.mark_low || p_s.skin_chroma_high <= p_s.skin_chroma_low) {
		r_err = "scatter high thresholds must exceed low thresholds";
		return false;
	}
	return validate_scatter_refs(p_s, r_err);
}

bool parse_weld_settings(const Dictionary &p_spec, WeldSettings &r_w, String &r_err) {
	if (!p_spec.has("weld_settings")) {
		return true;
	}
	const Dictionary wd = p_spec.get("weld_settings", Dictionary());
	r_w.band_mm = double(wd.get("band_mm", r_w.band_mm));
	r_w.band_floor_texels = double(wd.get("band_floor_texels", r_w.band_floor_texels));
	r_w.spacing = double(wd.get("spacing", r_w.spacing));
	r_w.iterations = int(wd.get("iterations", r_w.iterations));
	r_w.cap_k = double(wd.get("cap_k", r_w.cap_k));
	r_w.pad_rings = int(wd.get("pad_rings", r_w.pad_rings));
	const double vals[4] = { r_w.band_mm, r_w.band_floor_texels, r_w.spacing, r_w.cap_k };
	if (!all_finite_f64(vals, 4) || r_w.spacing <= 0.0 || r_w.iterations < 0 || r_w.pad_rings < 0) {
		r_err = "invalid weld_settings";
		return false;
	}
	return true;
}

bool parse_image_buffer(const Dictionary &p_spec, int64_t p_need, std::vector<float> &r_srgb, String &r_err) {
	const Variant b_v = p_spec.get("rgba8", Variant());
	if (b_v.get_type() == Variant::PACKED_BYTE_ARRAY) {
		const PackedByteArray b = b_v;
		if (b.size() != p_need) {
			r_err = "rgba8 size mismatch";
			return false;
		}
		r_srgb.resize(static_cast<size_t>(p_need));
		for (int64_t i = 0; i < p_need; i++) {
			r_srgb[size_t(i)] = static_cast<float>(b[i]) / 255.0f;
		}
		return true;
	}
	const PackedFloat32Array f = p_spec.get("srgb_rgba", PackedFloat32Array());
	if (f.size() != p_need) {
		r_err = "requires rgba8 or srgb_rgba matching width x height x 4";
		return false;
	}
	r_srgb.resize(static_cast<size_t>(p_need));
	for (int64_t i = 0; i < p_need; i++) {
		if (!std::isfinite(f[i])) {
			r_err = "srgb_rgba contains non-finite float";
			return false;
		}
		r_srgb[size_t(i)] = f[i];
	}
	return true;
}

bool mesh_lengths_ok(const PackedFloat64Array &p_uvs, const PackedFloat64Array &p_pos, const PackedInt32Array &p_tris) {
	return p_uvs.size() % 2 == 0 && p_pos.size() % 3 == 0 && p_tris.size() % 3 == 0 && p_uvs.size() / 2 == p_pos.size() / 3;
}

bool mesh_indices_in_range(const PackedInt32Array &p_tris, int p_verts) {
	for (int64_t i = 0; i < p_tris.size(); i++) {
		if (p_tris[i] < 0 || p_tris[i] >= p_verts) {
			return false;
		}
	}
	return true;
}

bool parse_mesh_input(const Dictionary &p_spec, WeldMeshInput &r_m, String &r_err) {
	const PackedFloat64Array uvs = p_spec.get("uvs", PackedFloat64Array());
	const PackedFloat64Array pos = p_spec.get("positions", PackedFloat64Array());
	const PackedInt32Array tris = p_spec.get("tris", PackedInt32Array());
	if (uvs.is_empty() && pos.is_empty() && tris.is_empty()) {
		return true;
	}
	if (!mesh_lengths_ok(uvs, pos, tris)) {
		r_err = "mesh arrays uvs/positions/tris have inconsistent lengths";
		return false;
	}
	const int verts = static_cast<int>(uvs.size() / 2);
	if (!all_finite_f64(uvs.ptr(), uvs.size()) || !all_finite_f64(pos.ptr(), pos.size()) || !mesh_indices_in_range(tris, verts)) {
		r_err = "mesh contains non-finite values or out-of-range indices";
		return false;
	}
	r_m.uvs.assign(uvs.ptr(), uvs.ptr() + uvs.size());
	r_m.positions.assign(pos.ptr(), pos.ptr() + pos.size());
	r_m.tris.assign(tris.ptr(), tris.ptr() + tris.size());
	r_m.vert_count = verts;
	r_m.valid = !r_m.tris.empty();
	return true;
}

bool parse_optional_f64_map(const Dictionary &p_spec, const char *p_key, int64_t p_px, std::vector<double> &r_out, String &r_err) {
	if (!p_spec.has(p_key)) {
		return true;
	}
	const PackedFloat64Array a = p_spec.get(p_key, PackedFloat64Array());
	if (a.is_empty()) {
		return true;
	}
	if (a.size() != p_px || !all_finite_f64(a.ptr(), a.size())) {
		r_err = String(p_key) + " size mismatch or non-finite values";
		return false;
	}
	r_out.assign(a.ptr(), a.ptr() + a.size());
	return true;
}

int default_factor(int p_w, int p_h) {
	return (p_w >= 2 * k_min_map_size && p_h >= 2 * k_min_map_size && p_w % 2 == 0 && p_h % 2 == 0) ? 2 : 1;
}

bool parse_scatter_header(const Dictionary &p_spec, ScatterArgs &r_a, int64_t &r_px, int64_t &r_need, String &r_err) {
	r_a.src_w = int(p_spec.get("width", 0));
	r_a.src_h = int(p_spec.get("height", 0));
	if (!valid_dims(r_a.src_w, r_a.src_h, r_px) || !safe_mul_i64(r_px, 4, r_need)) {
		r_err = "invalid width/height";
		return false;
	}
	r_a.factor = int(p_spec.get("factor", default_factor(r_a.src_w, r_a.src_h)));
	if (r_a.factor < 1 || r_a.src_w % r_a.factor != 0 || r_a.src_h % r_a.factor != 0) {
		r_err = "factor must be >= 1 and divide width and height";
		return false;
	}
	r_a.max_threads = int(p_spec.get("max_threads", 0));
	r_a.seam_weld = bool(p_spec.get("seam_weld", true));
	const double def_dens = texels_per_mm_1024(String(p_spec.get("albedo_path", String()))) * static_cast<double>(r_a.src_w) / 1024.0;
	r_a.density = double(p_spec.get("source_texels_per_mm", def_dens));
	if (!std::isfinite(r_a.density) || r_a.density <= 0.0) {
		r_err = "source_texels_per_mm must be finite and > 0";
		return false;
	}
	return true;
}

bool validate_blur_sigma(const ScatterArgs &p_a, String &r_err) {
	const double blur_sigma = p_a.settings.mark_scale * std::sqrt(p_a.settings.ref_var_mm2[0] / p_a.settings.weight) * (p_a.density / p_a.factor);
	if (!std::isfinite(blur_sigma) || blur_sigma < 0.0 || 3.0 * blur_sigma > static_cast<double>(k_max_image_dim)) {
		r_err = "derived Gaussian blur sigma is non-finite, negative, or exceeds limit";
		return false;
	}
	return true;
}

} // namespace

bool parse_scatter_args(const Dictionary &p_spec, ScatterArgs &r_a, String &r_err) {
	int64_t px = 0;
	int64_t need = 0;
	if (!parse_scatter_header(p_spec, r_a, px, need, r_err) || !parse_image_buffer(p_spec, need, r_a.srgb_rgba, r_err)) {
		return false;
	}
	if (!parse_scatter_settings(p_spec, r_a.settings, r_err) || !validate_scatter_settings(r_a.settings, r_err) || !validate_blur_sigma(r_a, r_err)) {
		return false;
	}
	return parse_weld_settings(p_spec, r_a.weld_settings, r_err) && parse_mesh_input(p_spec, r_a.mesh, r_err) &&
			parse_optional_f64_map(p_spec, "coverage", px, r_a.coverage, r_err) &&
			parse_optional_f64_map(p_spec, "rim_distance", px, r_a.rim_distance, r_err);
}

} // namespace mat_utils
} // namespace GardenBaker
