/**************************************************************************/
/*  baker_proxy_api.cpp                                                   */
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

#include "baker_proxy_api.h"

#include "baker_proxy_input.h"

namespace {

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

Dictionary proxy_failure(const char *p_problem) {
	Dictionary result;
	result["error"] = p_problem;
	return result;
}

} // namespace

Dictionary GardenSceneryBaker::bake_proxy(const Dictionary &p_source, const Dictionary &p_mesh, const Dictionary &p_settings) {
	GardenScenery::ProxyRequest request;
	if (const char *problem = GardenScenery::read_proxy_request(p_source, p_mesh, p_settings, request)) {
		return proxy_failure(problem);
	}
	ProxyArrays arrays;
	if (!arrays.allocate(static_cast<int64_t>(request.params.size) * request.params.size, request.emits)) {
		return proxy_failure("proxy bake output could not be allocated");
	}
	GardenScenery::ProxyOutput out = arrays.view();
	GardenScenery::bake_proxy(request.source.view(), request.mesh.view(), request.params, out);

	Dictionary result;
	result["sums"] = arrays.sums;
	result["hits"] = arrays.hits;
	result["ao_sums"] = arrays.ao_sums;
	result["ao_counts"] = arrays.ao_counts;
	result["cover"] = arrays.cover;
	result["samples"] = arrays.samples;
	result["emission"] = arrays.emission;
	result["rays"] = out.rays;
	result["ao_rays"] = out.ao_rays;
	result["decal_hits"] = out.decal_hits;
	result["texels"] = out.texels;
	result["hit_texels"] = out.hit_texels;
	result["ao_invalid"] = out.ao_invalid;
	return result;
}

void GardenSceneryBaker::_bind_methods() {
	ClassDB::bind_static_method("GardenSceneryBaker", D_METHOD("bake_proxy", "source", "mesh", "settings"), &GardenSceneryBaker::bake_proxy);

	BIND_BITFIELD_FLAG(MATERIAL_ALPHA_TEST);
	BIND_BITFIELD_FLAG(MATERIAL_DECAL);
	BIND_BITFIELD_FLAG(MATERIAL_SMOOTHNESS_IN_G);
	BIND_BITFIELD_FLAG(MATERIAL_PACKED_SMOOTH_SPEC);
	BIND_BITFIELD_FLAG(MATERIAL_OVERLAY);
	BIND_BITFIELD_FLAG(MATERIAL_CULL_BACK);
	BIND_BITFIELD_FLAG(MATERIAL_EMISSION_SCALED);
	BIND_BITFIELD_FLAG(MATERIAL_SPECULAR_FROM_DIFFUSE);
	BIND_BITFIELD_FLAG(MATERIAL_SPECULAR_COLOR_FROM_WEIGHT);

	BIND_BITFIELD_FLAG(BAKE_FROM_OUTSIDE);
	BIND_BITFIELD_FLAG(BAKE_COVERAGE);
	BIND_BITFIELD_FLAG(BAKE_FAR_VIEW);
}
