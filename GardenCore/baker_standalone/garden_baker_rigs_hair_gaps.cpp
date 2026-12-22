/**************************************************************************/
/*  garden_baker_rigs_hair_gaps.cpp                                       */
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

#include "garden_baker_rigs_hair_gaps.h"
#include "garden_baker_rigs_hair_gaps_pack.h"

#include "baker_cloth_batch.h"
#include "baker_hair_scalp_cap.h"
#include "baker_hair_skin.h"
#include "baker_material_utils_internal.h"
#include "garden_baker_json.h"
#include "garden_baker_rigs_hair_json.h"

#include <cmath>
#include <cstdint>
#include <exception>
#include <string>
#include <vector>

namespace {

using namespace GardenBakerGaps;

bool parse_json_object(const char *p_json, Dictionary &r_out, std::string &r_err) {
	Variant root;
	if (!GardenBakerCApi::parse_json_value(p_json, root, r_err)) {
		return false;
	}
	if (root.get_type() != Variant::DICTIONARY) {
		r_err = "Request JSON must be an object";
		return false;
	}
	r_out = root;
	return true;
}

bool copy_opt_f32_arr(const Dictionary &p_src, Dictionary &r_dst, const char *p_key, std::string &r_err) {
	if (!p_src.has(p_key)) {
		return true;
	}
	PackedFloat32Array arr;
	if (!GardenBakerCApi::read_f32_array(p_src[p_key], 1, arr, { p_key, &r_err })) {
		return false;
	}
	r_dst[p_key] = arr;
	return true;
}

bool copy_opt_vec3_arr(const Dictionary &p_src, Dictionary &r_dst, const char *p_key, std::string &r_err) {
	if (!p_src.has(p_key)) {
		return true;
	}
	PackedVector3Array arr;
	if (!GardenBakerCApi::read_vec3_array(p_src[p_key], arr, { p_key, &r_err })) {
		return false;
	}
	r_dst[p_key] = arr;
	return true;
}

bool copy_opt_i32_arr(const Dictionary &p_src, Dictionary &r_dst, const char *p_key, std::string &r_err) {
	if (!p_src.has(p_key)) {
		return true;
	}
	PackedInt32Array arr;
	if (!GardenBakerCApi::read_i32_array(p_src[p_key], arr, { p_key, &r_err })) {
		return false;
	}
	r_dst[p_key] = arr;
	return true;
}

bool copy_opt_vec3_scalar(const Dictionary &p_src, Dictionary &r_dst, const char *p_key, std::string &r_err) {
	if (!p_src.has(p_key)) {
		return true;
	}
	PackedFloat32Array f;
	if (!GardenBakerCApi::read_f32_array(p_src[p_key], 3, f, { p_key, &r_err }) || f.size() != 3) {
		r_err = std::string(p_key) + " must have 3 finite numbers";
		return false;
	}
	r_dst[p_key] = Vector3(f[0], f[1], f[2]);
	return true;
}

bool normalize_scatter_settings(const Dictionary &p_src, Dictionary &r_dst, std::string &r_err) {
	if (!p_src.has("settings")) {
		return true;
	}
	if (p_src["settings"].get_type() != Variant::DICTIONARY) {
		r_err = "settings must be a JSON object";
		return false;
	}
	Dictionary sd = p_src["settings"];
	if (!copy_dict_f64(sd, sd, "reference_albedo", r_err) || !copy_dict_f64(sd, sd, "reference_variance_mm2", r_err)) {
		return false;
	}
	r_dst["settings"] = sd;
	return true;
}

bool parse_scatter_spec(const Dictionary &p_src, Dictionary &r_dst, std::string &r_err) {
	r_dst = p_src;
	if (p_src.has("rgba8_base64")) {
		PackedByteArray px;
		if (!GardenBakerCApi::read_b64_bytes(p_src["rgba8_base64"], px, { "rgba8_base64", &r_err })) {
			return false;
		}
		r_dst["rgba8"] = px;
	}
	return copy_opt_f32_arr(p_src, r_dst, "srgb_rgba", r_err) &&
			copy_dict_f64(p_src, r_dst, "uvs", r_err) &&
			copy_dict_f64(p_src, r_dst, "positions", r_err) &&
			copy_opt_i32_arr(p_src, r_dst, "tris", r_err) &&
			copy_dict_f64(p_src, r_dst, "coverage", r_err) &&
			copy_dict_f64(p_src, r_dst, "rim_distance", r_err) &&
			normalize_scatter_settings(p_src, r_dst, r_err);
}

void append_weld_stats(std::string &r_out, const Dictionary &p_res) {
	append_bool_field(r_out, "weld_applied", bool(p_res.get("weld_applied", false)));
	append_i64_field(r_out, "weld_pairs", int64_t(p_res.get("weld_pairs", 0)));
	append_i64_field(r_out, "weld_side_edges", int64_t(p_res.get("weld_side_edges", 0)));
	append_i64_field(r_out, "weld_constraints", int64_t(p_res.get("weld_constraints", 0)));
	append_i64_field(r_out, "weld_band_texels", int64_t(p_res.get("weld_band_texels", 0)));
	append_f64_field(r_out, "weld_error_before", double(p_res.get("weld_error_before", 0.0)));
	append_f64_field(r_out, "weld_error_after", double(p_res.get("weld_error_after", 0.0)));
}

bool parse_weld_settings_obj(const Dictionary &p_src, GardenBaker::mat_utils::WeldSettings &r_ws, std::string &r_err) {
	if (!p_src.has("weld_settings")) {
		return true;
	}
	if (p_src["weld_settings"].get_type() != Variant::DICTIONARY) {
		r_err = "weld_settings must be a JSON object";
		return false;
	}
	const Dictionary wd = p_src["weld_settings"];
	r_ws.band_mm = double(wd.get("band_mm", r_ws.band_mm));
	r_ws.band_floor_texels = double(wd.get("band_floor_texels", r_ws.band_floor_texels));
	r_ws.spacing = double(wd.get("spacing", r_ws.spacing));
	r_ws.iterations = int(wd.get("iterations", r_ws.iterations));
	r_ws.cap_k = double(wd.get("cap_k", r_ws.cap_k));
	r_ws.pad_rings = int(wd.get("pad_rings", r_ws.pad_rings));
	const bool ok_f = std::isfinite(r_ws.band_mm) && std::isfinite(r_ws.band_floor_texels) &&
			std::isfinite(r_ws.spacing) && std::isfinite(r_ws.cap_k);
	if (!ok_f || r_ws.band_mm < 0.0 || r_ws.band_floor_texels < 0.0 ||
			r_ws.spacing <= 0.0 || r_ws.cap_k < 0.0 || r_ws.iterations < 0 || r_ws.pad_rings < 0) {
		r_err = "invalid weld_settings (require spacing > 0, finite non-negative band/cap_k/iterations/pad_rings)";
		return false;
	}
	return true;
}

bool normalize_cloth_chain(const Variant &p_raw, Dictionary &r_dst, std::string &r_err) {
	if (p_raw.get_type() != Variant::DICTIONARY) {
		r_err = "chains elements must be JSON objects";
		return false;
	}
	const Dictionary src = p_raw;
	r_dst = src;
	return copy_opt_vec3_arr(src, r_dst, "positions", r_err) &&
			copy_opt_vec3_arr(src, r_dst, "velocities", r_err) &&
			copy_opt_vec3_arr(src, r_dst, "animated_positions", r_err) &&
			copy_opt_vec3_arr(src, r_dst, "parent_velocities", r_err) &&
			copy_opt_f32_arr(src, r_dst, "rest_lengths", r_err) &&
			copy_opt_f32_arr(src, r_dst, "max_swings", r_err) &&
			copy_opt_f32_arr(src, r_dst, "blend_weights", r_err) &&
			copy_opt_vec3_arr(src, r_dst, "capsules_a", r_err) &&
			copy_opt_vec3_arr(src, r_dst, "capsules_b", r_err) &&
			copy_opt_f32_arr(src, r_dst, "capsules_radius", r_err) &&
			copy_opt_f32_arr(src, r_dst, "capsules_friction", r_err) &&
			copy_opt_vec3_scalar(src, r_dst, "gravity", r_err) &&
			copy_opt_vec3_scalar(src, r_dst, "wind_velocity", r_err);
}

std::string build_scalp_cap_json(const Dictionary &p_res) {
	const bool ok = bool(p_res.get("ok", false));
	std::string out = ok ? "{\"ok\":true" : "{\"ok\":false";
	out.append(",\"error\":");
	GardenBakerCApi::append_json_string(out, String(p_res.get("error", "")).std_string());
	append_i64_field(out, "vertex_count", int64_t(p_res.get("vertex_count", 0)));
	append_i64_field(out, "points_projected", int64_t(p_res.get("points_projected", 0)));
	append_i64_field(out, "beyond_reach", int64_t(p_res.get("beyond_reach", 0)));
	append_i64_field(out, "off_scalp", int64_t(p_res.get("off_scalp", 0)));
	append_i64_field(out, "roots_off_skin", int64_t(p_res.get("roots_off_skin", 0)));
	append_i64_field(out, "unbound_count", int64_t(p_res.get("unbound_count", 0)));
	const PackedFloat32Array pos = p_res.get("positions", PackedFloat32Array());
	const PackedFloat32Array nrm = p_res.get("normals", PackedFloat32Array());
	const PackedFloat32Array uvs = p_res.get("uvs", PackedFloat32Array());
	const PackedFloat32Array dns = p_res.get("density", PackedFloat32Array());
	const PackedInt32Array tri = p_res.get("skin_triangle", PackedInt32Array());
	const PackedFloat32Array bar = p_res.get("skin_bary", PackedFloat32Array());
	append_b64_field(out, "positions_base64", pos.ptr(), static_cast<size_t>(pos.size()) * sizeof(float));
	append_b64_field(out, "normals_base64", nrm.ptr(), static_cast<size_t>(nrm.size()) * sizeof(float));
	append_b64_field(out, "uvs_base64", uvs.ptr(), static_cast<size_t>(uvs.size()) * sizeof(float));
	append_b64_field(out, "density_base64", dns.ptr(), static_cast<size_t>(dns.size()) * sizeof(float));
	append_b64_field(out, "skin_triangle_base64", tri.ptr(), static_cast<size_t>(tri.size()) * sizeof(int32_t));
	append_b64_field(out, "skin_bary_base64", bar.ptr(), static_cast<size_t>(bar.size()) * sizeof(float));
	out.push_back('}');
	return out;
}

std::string build_hair_skin_json(const Dictionary &p_res) {
	if (!bool(p_res.get("ok", false))) {
		return GardenBakerCApi::make_error_json("Hair skin projection failed: invalid or missing positions, indices, or queries");
	}
	std::string out = "{\"ok\":true";
	append_i64_field(out, "hit_count", int64_t(p_res.get("hit_count", 0)));
	const PackedInt32Array tri = p_res.get("tri_indices", PackedInt32Array());
	const PackedFloat32Array npos = p_res.get("nearest_positions", PackedFloat32Array());
	const PackedFloat32Array dist = p_res.get("distances", PackedFloat32Array());
	const PackedFloat32Array bary = p_res.get("barycentrics", PackedFloat32Array());
	append_b64_field(out, "tri_indices_base64", tri.ptr(), static_cast<size_t>(tri.size()) * sizeof(int32_t));
	append_b64_field(out, "nearest_positions_base64", npos.ptr(), static_cast<size_t>(npos.size()) * sizeof(float));
	append_b64_field(out, "distances_base64", dist.ptr(), static_cast<size_t>(dist.size()) * sizeof(float));
	append_b64_field(out, "barycentrics_base64", bary.ptr(), static_cast<size_t>(bary.size()) * sizeof(float));
	out.push_back('}');
	return out;
}

std::string build_cloth_json(const Array &p_chains) {
	std::string out = "{\"ok\":true,\"chains\":[";
	for (int64_t i = 0; i < p_chains.size(); i++) {
		if (i > 0) {
			out.push_back(',');
		}
		const Dictionary c = p_chains[i];
		const PackedVector3Array pos = c.get("positions", PackedVector3Array());
		const PackedVector3Array vel = c.get("velocities", PackedVector3Array());
		std::vector<float> pf(static_cast<size_t>(pos.size()) * 3u);
		std::vector<float> vf(static_cast<size_t>(vel.size()) * 3u);
		for (int64_t k = 0; k < pos.size(); k++) {
			pf[static_cast<size_t>(k) * 3u + 0u] = static_cast<float>(pos[k].x);
			pf[static_cast<size_t>(k) * 3u + 1u] = static_cast<float>(pos[k].y);
			pf[static_cast<size_t>(k) * 3u + 2u] = static_cast<float>(pos[k].z);
		}
		for (int64_t k = 0; k < vel.size(); k++) {
			vf[static_cast<size_t>(k) * 3u + 0u] = static_cast<float>(vel[k].x);
			vf[static_cast<size_t>(k) * 3u + 1u] = static_cast<float>(vel[k].y);
			vf[static_cast<size_t>(k) * 3u + 2u] = static_cast<float>(vel[k].z);
		}
		out.append("{\"vertex_count\":");
		out.append(std::to_string(pos.size()));
		append_b64_field(out, "positions_base64", pf.data(), pf.size() * sizeof(float));
		append_b64_field(out, "velocities_base64", vf.data(), vf.size() * sizeof(float));
		out.push_back('}');
	}
	out.append("]}");
	return out;
}

bool parse_weld_inputs(
		const Dictionary &p_src,
		GardenBaker::mat_utils::ScatterField &r_field,
		GardenBaker::mat_utils::WeldMeshInput &r_mesh,
		std::string &r_err) {
	const int w = int(p_src.get("width", 0));
	const int h = int(p_src.get("height", 0));
	const int64_t px = int64_t(w) * int64_t(h);
	PackedFloat64Array uvs, pos, lin, wt, sig;
	PackedInt32Array tris;
	if (w <= 0 || h <= 0 ||
			!read_f64_array(p_src.get("uvs", Variant()), 2, uvs, r_err) ||
			!read_f64_array(p_src.get("positions", Variant()), 3, pos, r_err) ||
			!GardenBakerCApi::read_i32_array(p_src.get("tris", Variant()), tris, { "tris", &r_err }) ||
			!read_f64_array(p_src.get("linear_rgb", Variant()), 3, lin, r_err) ||
			!read_f64_array(p_src.get("weight", Variant()), 1, wt, r_err) ||
			!read_f64_array(p_src.get("sigma", Variant()), 3, sig, r_err)) {
		if (r_err.empty()) {
			r_err = "Invalid skin weld request dimensions or arrays";
		}
		return false;
	}
	if (lin.size() != px * 3 || wt.size() != px || sig.size() != px * 3 || uvs.size() / 2 != pos.size() / 3 || tris.size() % 3 != 0) {
		r_err = "Skin weld array sizes do not match width x height or mesh vertex count";
		return false;
	}
	const int verts = static_cast<int>(uvs.size() / 2);
	for (int64_t i = 0; i < tris.size(); i++) {
		if (tris[i] < 0 || tris[i] >= verts) {
			r_err = "Skin weld triangle index out of range";
			return false;
		}
	}
	r_field.linear.assign(lin.ptr(), lin.ptr() + lin.size());
	r_field.weight.assign(wt.ptr(), wt.ptr() + wt.size());
	r_field.sigma.assign(sig.ptr(), sig.ptr() + sig.size());
	r_mesh.uvs.assign(uvs.ptr(), uvs.ptr() + uvs.size());
	r_mesh.positions.assign(pos.ptr(), pos.ptr() + pos.size());
	r_mesh.tris.assign(tris.ptr(), tris.ptr() + tris.size());
	r_mesh.vert_count = verts;
	r_mesh.valid = !r_mesh.tris.empty();
	return true;
}

std::string build_scatter_json(const Dictionary &p_res) {
	const bool ok = bool(p_res.get("ok", false));
	std::string out = ok ? "{\"ok\":true" : "{\"ok\":false";
	out.append(",\"error\":");
	GardenBakerCApi::append_json_string(out, String(p_res.get("error", "")).std_string());
	if (!ok) {
		out.push_back('}');
		return out;
	}
	append_i64_field(out, "width", int64_t(p_res.get("width", 0)));
	append_i64_field(out, "height", int64_t(p_res.get("height", 0)));
	append_i64_field(out, "factor", int64_t(p_res.get("factor", 1)));
	append_i64_field(out, "islands", int64_t(p_res.get("islands", 0)));
	append_f64_field(out, "density_per_mm", double(p_res.get("density_per_mm", 0.0)));
	append_f64_field(out, "radius_range_mm", double(p_res.get("radius_range_mm", 0.0)));
	append_f64_field(out, "skin_share", double(p_res.get("skin_share", 0.0)));
	append_weld_stats(out, p_res);
	const PackedFloat32Array cw = p_res.get("color_weight", PackedFloat32Array());
	const PackedFloat32Array rr = p_res.get("radius_scale_radius", PackedFloat32Array());
	append_b64_field(out, "color_weight_base64", cw.ptr(), static_cast<size_t>(cw.size()) * sizeof(float));
	append_b64_field(out, "radius_scale_radius_base64", rr.ptr(), static_cast<size_t>(rr.size()) * sizeof(float));
	out.push_back('}');
	return out;
}

int32_t fail_param(char **r_out, const std::string &p_msg) {
	write_json_out(r_out, GardenBakerCApi::make_error_json(p_msg));
	return static_cast<int32_t>(ERR_INVALID_PARAMETER);
}

int32_t run_cloth_bake(const char *p_request_json, char **r_result_json) {
	Dictionary src;
	std::string err;
	if (!parse_json_object(p_request_json, src, err) || !src.has("chains") || src["chains"].get_type() != Variant::ARRAY) {
		return fail_param(r_result_json, err.empty() ? "Requires chains array" : err);
	}
	const Array raw_chains = src["chains"];
	Array chains;
	for (int64_t i = 0; i < raw_chains.size(); i++) {
		Dictionary norm;
		if (!normalize_cloth_chain(raw_chains[i], norm, err)) {
			return fail_param(r_result_json, err);
		}
		chains.push_back(norm);
	}
	const Array res = GardenBaker::step_cloth_chains_batch(chains, int(src.get("max_threads", 0)));
	if (res.size() != chains.size()) {
		return fail_param(r_result_json, "Cloth bake returned unexpected chain count");
	}
	for (int64_t i = 0; i < res.size(); i++) {
		const PackedVector3Array out_pos = Dictionary(res[i]).get("positions", PackedVector3Array());
		if (out_pos.is_empty()) {
			return fail_param(r_result_json, "Cloth chain " + std::to_string(i) + " was skipped due to invalid inputs");
		}
	}
	return write_json_out(r_result_json, build_cloth_json(res)) ? 0 : static_cast<int32_t>(ERR_OUT_OF_MEMORY);
}

template <typename Fn>
int32_t run_guarded(char **r_result_json, const char *p_label, Fn &&p_fn) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		return p_fn();
	} catch (const std::exception &e) {
		write_gap_error(r_result_json, e.what());
		return 1;
	} catch (...) {
		write_gap_error(r_result_json, p_label);
		return 1;
	}
}

int32_t run_scalp_cap(const char *p_request_json, char **r_result_json) {
	Dictionary src, spec;
	std::string err;
	if (!parse_json_object(p_request_json, src, err)) {
		return fail_param(r_result_json, err);
	}
	spec = src;
	if (!copy_opt_f32_arr(src, spec, "skin_positions", err) || !copy_opt_i32_arr(src, spec, "skin_indices", err) ||
			!copy_opt_f32_arr(src, spec, "strand_rest", err) || !copy_opt_f32_arr(src, spec, "strand_roots", err)) {
		return fail_param(r_result_json, err);
	}
	const Dictionary res = GardenBaker::build_scalp_cap_v1(spec);
	return write_json_out(r_result_json, build_scalp_cap_json(res)) ? (bool(res.get("ok", false)) ? 0 : 1) : static_cast<int32_t>(ERR_OUT_OF_MEMORY);
}

int32_t run_hair_skin_project(const char *p_request_json, char **r_result_json) {
	Dictionary src, spec;
	std::string err;
	if (!parse_json_object(p_request_json, src, err)) {
		return fail_param(r_result_json, err);
	}
	spec = src;
	if (!copy_opt_f32_arr(src, spec, "positions", err) || !copy_opt_i32_arr(src, spec, "indices", err) ||
			!copy_opt_f32_arr(src, spec, "queries", err)) {
		return fail_param(r_result_json, err);
	}
	const Dictionary res = GardenBaker::project_hair_skin_v1(spec);
	return write_json_out(r_result_json, build_hair_skin_json(res)) ? (bool(res.get("ok", false)) ? 0 : 1) : static_cast<int32_t>(ERR_OUT_OF_MEMORY);
}

int32_t run_skin_scatter(const char *p_request_json, char **r_result_json) {
	Dictionary src, spec;
	std::string err;
	if (!parse_json_object(p_request_json, src, err) || !parse_scatter_spec(src, spec, err)) {
		return fail_param(r_result_json, err);
	}
	const Dictionary res = GardenBaker::mat_utils::run_skin_scatter_v1(spec);
	return write_json_out(r_result_json, build_scatter_json(res)) ? (bool(res.get("ok", false)) ? 0 : 1) : static_cast<int32_t>(ERR_OUT_OF_MEMORY);
}

int32_t run_skin_weld(const char *p_request_json, char **r_result_json) {
	Dictionary src;
	std::string err;
	GardenBaker::mat_utils::ScatterField field;
	GardenBaker::mat_utils::WeldMeshInput mesh;
	GardenBaker::mat_utils::WeldSettings ws;
	if (!parse_json_object(p_request_json, src, err) || !parse_weld_inputs(src, field, mesh, err) || !parse_weld_settings_obj(src, ws, err)) {
		return fail_param(r_result_json, err);
	}
	const double tpm = double(src.get("texels_per_mm", 0.55));
	if (!std::isfinite(tpm) || tpm < 0.0) {
		return fail_param(r_result_json, "texels_per_mm must be finite and >= 0");
	}
	const GardenBaker::mat_utils::ScatterGrid grid{ int(src.get("width", 0)), int(src.get("height", 0)), int(src.get("factor", 1)), int(src.get("max_threads", 0)), tpm };
	const GardenBaker::mat_utils::WeldStats st = GardenBaker::mat_utils::apply_skin_weld(field, grid, mesh, ws);
	std::string out = "{\"ok\":true";
	append_bool_field(out, "weld_applied", st.applied);
	append_i64_field(out, "weld_pairs", st.pairs);
	append_i64_field(out, "weld_side_edges", st.side_edges);
	append_i64_field(out, "weld_constraints", st.constraints);
	append_i64_field(out, "weld_band_texels", st.band_texels);
	append_f64_field(out, "weld_error_before", st.error_before);
	append_f64_field(out, "weld_error_after", st.error_after);
	append_b64_field(out, "linear_rgb_base64", field.linear.data(), field.linear.size() * sizeof(double));
	append_b64_field(out, "weight_base64", field.weight.data(), field.weight.size() * sizeof(double));
	append_b64_field(out, "sigma_base64", field.sigma.data(), field.sigma.size() * sizeof(double));
	out.push_back('}');
	return write_json_out(r_result_json, out) ? 0 : static_cast<int32_t>(ERR_OUT_OF_MEMORY);
}

} // namespace

extern "C" {

int32_t garden_baker_hair_scalp_cap_v1(const char *p_req, char **r_out) {
	return run_guarded(r_out, "Unhandled exception in garden_baker_hair_scalp_cap_v1", [&]() { return run_scalp_cap(p_req, r_out); });
}

int32_t garden_baker_hair_skin_project_v1(const char *p_req, char **r_out) {
	return run_guarded(r_out, "Unhandled exception in garden_baker_hair_skin_project_v1", [&]() { return run_hair_skin_project(p_req, r_out); });
}

int32_t garden_baker_skin_scatter_v1(const char *p_req, char **r_out) {
	return run_guarded(r_out, "Unhandled exception in garden_baker_skin_scatter_v1", [&]() { return run_skin_scatter(p_req, r_out); });
}

int32_t garden_baker_skin_weld_v1(const char *p_req, char **r_out) {
	return run_guarded(r_out, "Unhandled exception in garden_baker_skin_weld_v1", [&]() { return run_skin_weld(p_req, r_out); });
}

int32_t garden_baker_cloth_bake_v1(const char *p_req, char **r_out) {
	return run_guarded(r_out, "Unhandled exception in garden_baker_cloth_bake_v1", [&]() { return run_cloth_bake(p_req, r_out); });
}

} // extern "C"
