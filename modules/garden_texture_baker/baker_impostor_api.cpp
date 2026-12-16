/**************************************************************************/
/*  baker_impostor_api.cpp                                                */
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

#include "baker_impostor_api.h"

#include "baker_impostor_trace.h"
#include "baker_proxy_input.h"

#include <cmath>
#include <vector>

namespace {

constexpr int64_t MAX_SIZE = 8192;
constexpr int64_t MAX_RAYS_PER_AXIS = 64;
constexpr int BASIS_VALUES = 12;

struct JobData {
	std::vector<GardenBaker::ImpostorView> views;
	std::vector<PackedFloat64Array> jitter;
	PackedFloat64Array plane_points;
	PackedFloat64Array plane_normals;
	GardenBaker::ImpostorJob job;
};

Dictionary impostor_failure(const char *p_problem) {
	Dictionary result;
	result["error"] = p_problem;
	return result;
}

const char *read_view(const Dictionary &p_view, JobData &r_data) {
	const int64_t size = r_data.job.size;
	const int64_t x = p_view.get("x", 0);
	const int64_t y = p_view.get("y", 0);
	const int64_t width = p_view.get("width", 0);
	const int64_t height = p_view.get("height", 0);
	if (x < 0 || y < 0 || width < 0 || height < 0 || width > size || height > size || x > size - width || y > size - height) {
		return "an impostor view leaves the atlas";
	}
	const PackedFloat64Array basis = p_view.get("basis", Variant());
	if (basis.size() != BASIS_VALUES) {
		return "an impostor view basis needs twelve values";
	}
	const PackedFloat64Array jitter = p_view.get("jitter", Variant());
	const int64_t n = r_data.job.rays_per_axis;
	if (jitter.size() != width * height * n * n * 2) {
		return "an impostor view needs two jitter values per ray";
	}
	GardenBaker::ImpostorView view;
	const double *b = basis.ptr();
	view.centre = { b[0], b[1], b[2] };
	view.right = { b[3], b[4], b[5] };
	view.up = { b[6], b[7], b[8] };
	view.toward = { b[9], b[10], b[11] };
	view.half_u = p_view.get("half_u", 0.0);
	view.half_v = p_view.get("half_v", 0.0);
	view.radius = p_view.get("radius", 0.0);
	view.reach = p_view.get("reach", 0.0);
	if (!std::isfinite(view.reach) || view.reach < 0) {
		return "an impostor view reach is out of range";
	}
	view.owner = p_view.get("owner", -1);
	view.x = static_cast<int32_t>(x);
	view.y = static_cast<int32_t>(y);
	view.width = static_cast<int32_t>(width);
	view.height = static_cast<int32_t>(height);
	r_data.jitter.push_back(jitter);
	view.jitter = r_data.jitter.back().ptr();
	r_data.views.push_back(view);
	return nullptr;
}

const char *read_job(const Array &p_views, const Dictionary &p_settings, JobData &r_data) {
	const int64_t size = p_settings.get("size", 0);
	const int64_t rays = p_settings.get("rays_per_axis", 0);
	if (size < 1 || size > MAX_SIZE || rays < 1 || rays > MAX_RAYS_PER_AXIS) {
		return "impostor size or ray count is out of range";
	}
	r_data.job.size = static_cast<int32_t>(size);
	r_data.job.rays_per_axis = static_cast<int32_t>(rays);
	r_data.job.framed = p_settings.get("framed", false);
	r_data.plane_points = p_settings.get("plane_points", Variant());
	r_data.plane_normals = p_settings.get("plane_normals", Variant());
	if (r_data.plane_points.size() != r_data.plane_normals.size() || r_data.plane_points.size() % 3 != 0) {
		return "impostor card planes are malformed";
	}
	for (int i = 0; i < p_views.size(); i++) {
		const Variant &entry = p_views[i];
		if (entry.get_type() != Variant::DICTIONARY) {
			return "an impostor view is malformed";
		}
		if (const char *problem = read_view(entry, r_data)) {
			return problem;
		}
	}
	r_data.job.views = r_data.views.data();
	r_data.job.view_count = static_cast<int32_t>(r_data.views.size());
	r_data.job.plane_points = r_data.plane_points.ptr();
	r_data.job.plane_normals = r_data.plane_normals.ptr();
	r_data.job.plane_count = static_cast<int32_t>(r_data.plane_points.size() / 3);
	return nullptr;
}

} // namespace

Dictionary GardenImpostorBaker::bake(const Dictionary &p_source, const Array &p_views, const Dictionary &p_settings) {
	JobData data;
	if (const char *problem = read_job(p_views, p_settings, data)) {
		return impostor_failure(problem);
	}
	// The scenery reader validates the shared source layout; the empty mesh and unit settings only satisfy its signature.
	Dictionary unused_settings;
	unused_settings["size"] = 1;
	unused_settings["samples_per_axis"] = 1;
	GardenScenery::ProxyRequest request;
	if (const char *problem = GardenScenery::read_proxy_request(p_source, Dictionary(), unused_settings, request)) {
		return impostor_failure(problem);
	}
	const int64_t values = static_cast<int64_t>(data.job.size) * data.job.size * 4;
	PackedFloat32Array albedo;
	PackedFloat32Array normal;
	PackedFloat32Array smooth_spec;
	if (albedo.resize(values) != OK || normal.resize(values) != OK || smooth_spec.resize(values) != OK) {
		return impostor_failure("impostor output could not be allocated");
	}
	GardenBaker::ImpostorPixels out;
	out.albedo = albedo.ptrw();
	out.normal = normal.ptrw();
	out.smooth_spec = smooth_spec.ptrw();
	GardenBaker::bake_impostor(request.source.view(), data.job, out);

	Dictionary result;
	result["albedo"] = albedo;
	result["normal"] = normal;
	result["smooth_spec"] = smooth_spec;
	result["rays"] = out.rays;
	result["hits"] = out.hits;
	result["decal_hits"] = out.decal_hits;
	return result;
}

void GardenImpostorBaker::_bind_methods() {
	ClassDB::bind_static_method("GardenImpostorBaker", D_METHOD("bake", "source", "views", "settings"), &GardenImpostorBaker::bake);
}
