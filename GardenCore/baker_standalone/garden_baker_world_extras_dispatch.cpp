/**************************************************************************/
/*  garden_baker_world_extras_dispatch.cpp                                */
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

#include "garden_baker_world_extras_dispatch.h"

#include "baker_far_shadow_raster.h"
#include "baker_impostor_trace.h"
#include "baker_proxy_bake.h"
#include "baker_proxy_input.h"
#include "garden_baker_world_extras_parse.h"
#include "garden_baker_world_json.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace GardenBakerWorldExtras {

namespace {

constexpr int64_t MAX_IMPOSTOR_SIZE = 8192;
constexpr int64_t MAX_IMPOSTOR_RAYS = 64;

bool convert_far_shadow_tests(const Dictionary &p_in, Dictionary &r_out, std::string &r_err) {
	if (p_in.is_empty()) {
		return true;
	}
	r_out = Dictionary();
	const bool ok = read_dict_f32_opt(p_in, "uvs", r_out, r_err) &&
			read_dict_f32_opt(p_in, "alphas", r_out, r_err) &&
			read_dict_i32_opt(p_in, "tri_test", r_out, r_err) &&
			read_dict_i32_opt(p_in, "test_mask", r_out, r_err) &&
			read_dict_i32_opt(p_in, "test_channel", r_out, r_err) &&
			read_dict_f32_opt(p_in, "test_threshold", r_out, r_err) &&
			read_dict_bytes_opt(p_in, "test_dither", r_out, r_err) &&
			read_dict_i32_opt(p_in, "mask_size", r_out, r_err) &&
			read_dict_i32_opt(p_in, "mask_channels", r_out, r_err);
	if (!ok || !p_in.has("masks")) {
		return ok;
	}
	if (p_in["masks"].get_type() != Variant::ARRAY) {
		r_err = "tests.masks must be an array";
		return false;
	}
	const Array raw_masks = Array(p_in["masks"]);
	Array masks;
	for (int64_t i = 0; i < raw_masks.size(); i++) {
		PackedByteArray bytes;
		if (!GardenBakerWorldApi::json_to_byte_array(raw_masks[i], bytes, r_err)) {
			return false;
		}
		masks.push_back(bytes);
	}
	r_out["masks"] = masks;
	return true;
}

bool read_far_shadow_request(const Dictionary &p_spec, GardenBaker::FarShadowRasterRequest &r_req, std::string &r_err) {
	const bool arrays_ok = read_f32_field(p_spec, "positions", r_req.positions, r_err) &&
			read_i32_field(p_spec, "mesh_triangle_counts", r_req.mesh_triangle_counts, r_err) &&
			read_i32_field(p_spec, "placement_meshes", r_req.placement_meshes, r_err) &&
			read_f64_field(p_spec, "matrices", r_req.matrices, r_err);
	if (!arrays_ok) {
		return false;
	}
	r_req.min_cell_x = int(p_spec.get("min_cell_x", 0));
	r_req.min_cell_y = int(p_spec.get("min_cell_y", 0));
	r_req.max_cell_x = int(p_spec.get("max_cell_x", 0));
	r_req.max_cell_y = int(p_spec.get("max_cell_y", 0));
	r_req.cell_metres = double(p_spec.get("cell_metres", 0.0));
	r_req.texel_metres = double(p_spec.get("texel_metres", 0.0));
	r_req.texels_per_cell = int(p_spec.get("texels_per_cell", 0));
	r_req.sub_samples = int(p_spec.get("sub_samples", 0));
	r_req.spacing = double(p_spec.get("spacing", 0.0));
	if (p_spec.has("tests") && p_spec["tests"].get_type() == Variant::DICTIONARY) {
		return convert_far_shadow_tests(Dictionary(p_spec["tests"]), r_req.tests, r_err);
	}
	return true;
}

struct ImpostorJobData {
	std::vector<GardenBaker::ImpostorView> views;
	std::vector<PackedFloat64Array> jitter;
	PackedFloat64Array plane_points;
	PackedFloat64Array plane_normals;
	GardenBaker::ImpostorJob job;
};

const char *read_impostor_view(const Dictionary &p_view, ImpostorJobData &r_data) {
	const int64_t size = r_data.job.size;
	const int64_t x = int64_t(p_view.get("x", 0));
	const int64_t y = int64_t(p_view.get("y", 0));
	const int64_t width = int64_t(p_view.get("width", 0));
	const int64_t height = int64_t(p_view.get("height", 0));
	if (x < 0 || y < 0 || width < 0 || height < 0 || width > size || height > size || x > size - width || y > size - height) {
		return "an impostor view leaves the atlas";
	}
	const PackedFloat64Array basis = PackedFloat64Array(p_view.get("basis", PackedFloat64Array()));
	const PackedFloat64Array jitter = PackedFloat64Array(p_view.get("jitter", PackedFloat64Array()));
	const int64_t n = r_data.job.rays_per_axis;
	if (basis.size() != 12 || jitter.size() != width * height * n * n * 2) {
		return "impostor view basis or jitter length is invalid";
	}
	GardenBaker::ImpostorView view;
	const double *b = basis.ptr();
	view.centre = { b[0], b[1], b[2] };
	view.right = { b[3], b[4], b[5] };
	view.up = { b[6], b[7], b[8] };
	view.toward = { b[9], b[10], b[11] };
	view.half_u = double(p_view.get("half_u", 0.0));
	view.half_v = double(p_view.get("half_v", 0.0));
	view.radius = double(p_view.get("radius", 0.0));
	view.reach = double(p_view.get("reach", 0.0));
	if (!std::isfinite(view.reach) || view.reach < 0.0) {
		return "an impostor view reach is out of range";
	}
	view.owner = static_cast<int32_t>(int64_t(p_view.get("owner", -1)));
	view.x = static_cast<int32_t>(x);
	view.y = static_cast<int32_t>(y);
	view.width = static_cast<int32_t>(width);
	view.height = static_cast<int32_t>(height);
	r_data.jitter.push_back(jitter);
	view.jitter = r_data.jitter.back().ptr();
	r_data.views.push_back(view);
	return nullptr;
}

const char *read_impostor_job(const Array &p_views, const Dictionary &p_settings, ImpostorJobData &r_data) {
	const int64_t size = int64_t(p_settings.get("size", 0));
	const int64_t rays = int64_t(p_settings.get("rays_per_axis", 0));
	if (size < 1 || size > MAX_IMPOSTOR_SIZE || rays < 1 || rays > MAX_IMPOSTOR_RAYS) {
		return "impostor size or ray count is out of range";
	}
	r_data.job.size = static_cast<int32_t>(size);
	r_data.job.rays_per_axis = static_cast<int32_t>(rays);
	r_data.job.framed = bool(p_settings.get("framed", false));
	std::string err;
	if (!read_f64_field(p_settings, "plane_points", r_data.plane_points, err) ||
			!read_f64_field(p_settings, "plane_normals", r_data.plane_normals, err)) {
		return "impostor card planes are malformed";
	}
	if (r_data.plane_points.size() != r_data.plane_normals.size() || (r_data.plane_points.size() % 3) != 0) {
		return "impostor card planes are malformed";
	}
	for (int64_t i = 0; i < p_views.size(); i++) {
		if (p_views[i].get_type() != Variant::DICTIONARY) {
			return "an impostor view is malformed";
		}
		if (const char *problem = read_impostor_view(Dictionary(p_views[i]), r_data)) {
			return problem;
		}
	}
	r_data.job.views = r_data.views.empty() ? nullptr : r_data.views.data();
	r_data.job.view_count = static_cast<int32_t>(r_data.views.size());
	r_data.job.plane_points = r_data.plane_points.ptr();
	r_data.job.plane_normals = r_data.plane_normals.ptr();
	r_data.job.plane_count = static_cast<int32_t>(r_data.plane_points.size() / 3);
	return nullptr;
}

struct ProxyArrays {
	PackedFloat64Array sums;
	PackedInt32Array hits;
	PackedFloat64Array ao_sums;
	PackedInt32Array ao_counts;
	PackedFloat64Array cover;
	PackedInt32Array samples;
	PackedFloat64Array emission;

	bool allocate(int64_t p_count, bool p_emits) {
		return sums.resize(p_count * GardenScenery::PROXY_CHANNELS) == OK && hits.resize(p_count) == OK &&
				ao_sums.resize(p_count) == OK && ao_counts.resize(p_count) == OK && cover.resize(p_count * 2) == OK &&
				samples.resize(p_count) == OK && emission.resize(p_emits ? p_count * 3 : 0) == OK;
	}

	GardenScenery::ProxyOutput view() {
		GardenScenery::ProxyOutput out;
		out.sums = sums.ptrw();
		out.hits = hits.ptrw();
		out.ao_sums = ao_sums.ptrw();
		out.ao_counts = ao_counts.ptrw();
		out.cover = cover.ptrw();
		out.samples = samples.ptrw();
		out.emission = emission.is_empty() ? nullptr : emission.ptrw();
		return out;
	}
};

} // namespace

Dictionary dispatch_far_shadow_raster(const Dictionary &p_root) {
	const Dictionary spec = (p_root.has("spec") && p_root["spec"].get_type() == Variant::DICTIONARY) ? Dictionary(p_root["spec"]) : p_root;
	GardenBaker::FarShadowRasterRequest req;
	std::string err;
	if (!read_far_shadow_request(spec, req, err)) {
		return make_extras_error(err);
	}
	Dictionary out = GardenBaker::far_shadow_raster_region(req);
	if (out.is_empty()) {
		return make_extras_error("far_shadow_raster_region rejected parameters or mesh/test layout");
	}
	out["ok"] = true;
	return out;
}

Dictionary dispatch_impostor_bake(const Dictionary &p_root) {
	if (!p_root.has("source") || p_root["source"].get_type() != Variant::DICTIONARY ||
			!p_root.has("views") || p_root["views"].get_type() != Variant::ARRAY ||
			!p_root.has("settings") || p_root["settings"].get_type() != Variant::DICTIONARY) {
		return make_extras_error("impostor_bake requires 'source', 'views', and 'settings'");
	}
	std::string err;
	Dictionary source;
	Array views;
	if (!convert_proxy_source(Dictionary(p_root["source"]), source, err) ||
			!convert_impostor_views(Array(p_root["views"]), views, err)) {
		return make_extras_error(err);
	}
	ImpostorJobData data;
	if (const char *problem = read_impostor_job(views, Dictionary(p_root["settings"]), data)) {
		return make_extras_error(problem);
	}
	Dictionary unused_settings;
	unused_settings["size"] = 1;
	unused_settings["samples_per_axis"] = 1;
	GardenScenery::ProxyRequest request;
	if (const char *problem = GardenScenery::read_proxy_request(source, Dictionary(), unused_settings, request)) {
		return make_extras_error(problem);
	}
	const int64_t values = static_cast<int64_t>(data.job.size) * data.job.size * 4;
	PackedFloat32Array albedo;
	PackedFloat32Array normal;
	PackedFloat32Array smooth_spec;
	if (albedo.resize(values) != OK || normal.resize(values) != OK || smooth_spec.resize(values) != OK) {
		return make_extras_error("impostor output could not be allocated");
	}
	GardenBaker::ImpostorPixels out{ albedo.ptrw(), normal.ptrw(), smooth_spec.ptrw(), 0, 0, 0 };
	GardenBaker::bake_impostor(request.source.view(), data.job, out);
	Dictionary res;
	res["ok"] = true;
	res["albedo"] = albedo;
	res["normal"] = normal;
	res["smooth_spec"] = smooth_spec;
	res["rays"] = out.rays;
	res["hits"] = out.hits;
	res["decal_hits"] = out.decal_hits;
	return res;
}

Dictionary dispatch_proxy_bake(const Dictionary &p_root) {
	if (!p_root.has("source") || p_root["source"].get_type() != Variant::DICTIONARY ||
			!p_root.has("mesh") || p_root["mesh"].get_type() != Variant::DICTIONARY ||
			!p_root.has("settings") || p_root["settings"].get_type() != Variant::DICTIONARY) {
		return make_extras_error("proxy_bake requires 'source', 'mesh', and 'settings'");
	}
	std::string err;
	Dictionary source;
	Dictionary mesh;
	if (!convert_proxy_source(Dictionary(p_root["source"]), source, err) ||
			!convert_proxy_mesh(Dictionary(p_root["mesh"]), mesh, err)) {
		return make_extras_error(err);
	}
	GardenScenery::ProxyRequest request;
	if (const char *problem = GardenScenery::read_proxy_request(source, mesh, Dictionary(p_root["settings"]), request)) {
		return make_extras_error(problem);
	}
	ProxyArrays arrays;
	if (!arrays.allocate(static_cast<int64_t>(request.params.size) * request.params.size, request.emits)) {
		return make_extras_error("proxy bake output could not be allocated");
	}
	GardenScenery::ProxyOutput out = arrays.view();
	GardenScenery::bake_proxy(request.source.view(), request.mesh.view(), request.params, out);
	Dictionary res;
	res["ok"] = true;
	res["sums"] = arrays.sums;
	res["hits"] = arrays.hits;
	res["ao_sums"] = arrays.ao_sums;
	res["ao_counts"] = arrays.ao_counts;
	res["cover"] = arrays.cover;
	res["samples"] = arrays.samples;
	res["emission"] = arrays.emission;
	res["rays"] = out.rays;
	res["ao_rays"] = out.ao_rays;
	res["decal_hits"] = out.decal_hits;
	res["texels"] = out.texels;
	res["hit_texels"] = out.hit_texels;
	res["ao_invalid"] = out.ao_invalid;
	return res;
}

} // namespace GardenBakerWorldExtras
