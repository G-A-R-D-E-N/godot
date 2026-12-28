/**************************************************************************/
/*  media_renderer_settings.cpp                                           */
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

#include "core/config/project_settings.h"

#include "GardenCore/media/media_renderer_rd.h"

#include <cstring>

static uint64_t _fnv1a_bytes(uint64_t p_hash, const void *p_data, size_t p_size) {
	const uint8_t *bytes = static_cast<const uint8_t *>(p_data);
	uint64_t h = p_hash;
	for (size_t i = 0; i < p_size; i++) {
		h ^= uint64_t(bytes[i]);
		h *= 1099511628211ull;
	}
	return h;
}

uint64_t MediaRendererRD::compute_static_resolve_hash(const InstanceGPU &p_instance) {
	uint64_t h = 14695981039346656037ull;
	h = _fnv1a_bytes(h, &p_instance.origin_voxel[3], sizeof(float));
	h = _fnv1a_bytes(h, p_instance.size_step, sizeof(float) * 3);
	h = _fnv1a_bytes(h, p_instance.shape, sizeof(p_instance.shape));
	h = _fnv1a_bytes(h, p_instance.noise_offset, sizeof(p_instance.noise_offset));
	h = _fnv1a_bytes(h, p_instance.bricks, sizeof(p_instance.bricks));
	h = _fnv1a_bytes(h, p_instance.lattice, sizeof(uint32_t) * 3);
	h = _fnv1a_bytes(h, &p_instance.info[0], sizeof(uint32_t));
	h = _fnv1a_bytes(h, &p_instance.info[2], sizeof(uint32_t) * 2);
	return h;
}

void MediaRendererRD::register_settings() {
	GLOBAL_DEF(GARDEN_MEDIA_SETTING("enabled"), true);
	GLOBAL_DEF_RST(GARDEN_MEDIA_SETTING("atlas_bricks"), Vector3i(28, 28, 14));
	GLOBAL_DEF_RST(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("splat_capacity"), PROPERTY_HINT_RANGE, "65536,67108864,1,or_greater"), 1 << 22);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("step_scale"), PROPERTY_HINT_RANGE, "0.25,4,0.01"), 1.0);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("max_steps_per_segment"), PROPERTY_HINT_RANGE, "4,512,1"), 96);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("shadow_steps"), PROPERTY_HINT_RANGE, "1,64,1"), 8);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("transmittance_cutoff"), PROPERTY_HINT_RANGE, "0,0.1,0.0001"), 0.003);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("ambient_scale"), PROPERTY_HINT_RANGE, "0,4,0.01"), 1.0);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("sun_scale"), PROPERTY_HINT_RANGE, "0,4,0.01"), 1.0);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("area_scale"), PROPERTY_HINT_RANGE, "0,4,0.01"), 1.0);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("max_view_instances"), PROPERTY_HINT_RANGE, "1,256,1"), 64);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("lamp_rays"), PROPERTY_HINT_RANGE, "0,8,1"), 8);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("lamp_ray_samples"), PROPERTY_HINT_RANGE, "1,16,1"), 4);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("lamp_ray_budget"), PROPERTY_HINT_RANGE, "1024,4194304,1,or_greater"), 65536);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("lamp_ray_refresh"), PROPERTY_HINT_RANGE, "0,600,1"), 60);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("lamp_ray_bias"), PROPERTY_HINT_RANGE, "0,0.5,0.001"), 0.01);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("multi_scatter_octaves"), PROPERTY_HINT_RANGE, "1,4,1"), 3);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("multi_scatter_contribution"), PROPERTY_HINT_RANGE, "0,1,0.01"), 0.5);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("multi_scatter_occlusion"), PROPERTY_HINT_RANGE, "0,1,0.01"), 0.5);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("multi_scatter_eccentricity"), PROPERTY_HINT_RANGE, "0,1,0.01"), 0.5);
	GLOBAL_DEF(GARDEN_MEDIA_SETTING("multi_scatter_grid"), true);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("multi_scatter_grid_cells"), PROPERTY_HINT_RANGE, "4,16,1"), 12);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("multi_scatter_grid_iterations"), PROPERTY_HINT_RANGE, "1,128,1"), 32);
	GLOBAL_DEF_RST(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("multi_scatter_grid_threads"), PROPERTY_HINT_RANGE, "64,1024,64"), 1024);
	GLOBAL_DEF(GARDEN_MEDIA_SETTING("multi_scatter_grid_split"), true);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("march_downscale"), PROPERTY_HINT_RANGE, "1,4,1"), 2);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("march_depth_sharpness"), PROPERTY_HINT_RANGE, "0,256,0.5"), 32.0);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("march_edge_similarity"), PROPERTY_HINT_RANGE, "0,1,0.01"), 0.25);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("lamp_cull"), PROPERTY_HINT_RANGE, "0,0.05,0.001"), 0.004);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("lamp_min_radius"), PROPERTY_HINT_RANGE, "0,1,0.01,suffix:m"), 0.1);
	GLOBAL_DEF(GARDEN_MEDIA_SETTING("lamp_segment_integral"), true);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("lamp_segment_phase_nodes"), PROPERTY_HINT_RANGE, "1,5,1"), 5);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("detail_samples"), PROPERTY_HINT_RANGE, "1,8,1"), 4);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("detail_octaves"), PROPERTY_HINT_RANGE, "1,3,1"), 2);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("reactive_strength"), PROPERTY_HINT_RANGE, "0,1,0.01"), 1.0);
	GLOBAL_DEF(GARDEN_MEDIA_SETTING("surfel_ambient"), true);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("surfel_ambient_range"), PROPERTY_HINT_RANGE, "0.5,16,0.1,suffix:m"), 4.0);
}

void MediaRendererRD::_read_settings() {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (ps != nullptr) {
		const uint64_t version = ps->get_version();
		if (settings_version == version) {
			return;
		}
		settings_version = version;
	}
	settings.enabled = GLOBAL_GET_CACHED(bool, GARDEN_MEDIA_SETTING("enabled"));
	settings.step_scale = CLAMP(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("step_scale")), 0.25f, 4.0f);
	settings.max_steps = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("max_steps_per_segment")), 4, 512));
	settings.shadow_steps = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("shadow_steps")), 1, 64));
	settings.transmittance_cutoff = CLAMP(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("transmittance_cutoff")), 0.0f, 0.1f);
	settings.ambient_scale = MAX(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("ambient_scale")), 0.0f);
	settings.sun_scale = MAX(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("sun_scale")), 0.0f);
	settings.area_scale = MAX(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("area_scale")), 0.0f);
	settings.max_view_instances = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("max_view_instances")), 1, int(MAX_VIEW_INSTANCES)));
	settings.lamp_rays = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("lamp_rays")), 0, int(LAMP_SLOTS)));
	settings.lamp_ray_samples = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("lamp_ray_samples")), 1, 16));
	settings.lamp_ray_budget = uint32_t(MAX(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("lamp_ray_budget")), 1024));
	settings.lamp_ray_refresh = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("lamp_ray_refresh")), 0, 600));
	settings.lamp_ray_bias = CLAMP(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("lamp_ray_bias")), 0.0f, 0.5f);
	settings.multi_scatter_octaves = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("multi_scatter_octaves")), 1, 4));
	settings.multi_scatter_contribution = CLAMP(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("multi_scatter_contribution")), 0.0f, 1.0f);
	settings.multi_scatter_occlusion = CLAMP(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("multi_scatter_occlusion")), 0.0f, 1.0f);
	settings.multi_scatter_eccentricity = CLAMP(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("multi_scatter_eccentricity")), 0.0f, 1.0f);
	settings.multi_scatter_grid = GLOBAL_GET_CACHED(bool, GARDEN_MEDIA_SETTING("multi_scatter_grid"));
	settings.multi_scatter_grid_cells = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("multi_scatter_grid_cells")), 4, 16));
	settings.multi_scatter_grid_iterations = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("multi_scatter_grid_iterations")), 1, 128));
	settings.multi_scatter_grid_split = GLOBAL_GET_CACHED(bool, GARDEN_MEDIA_SETTING("multi_scatter_grid_split"));
	settings.march_downscale = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("march_downscale")), 1, 4));
	settings.march_depth_sharpness = CLAMP(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("march_depth_sharpness")), 0.0f, 256.0f);
	settings.march_edge_similarity = CLAMP(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("march_edge_similarity")), 0.0f, 1.0f);
	settings.lamp_cull = CLAMP(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("lamp_cull")), 0.0f, 0.05f);
	settings.lamp_min_radius = CLAMP(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("lamp_min_radius")), 0.0f, 1.0f);
	settings.lamp_segment_integral = GLOBAL_GET_CACHED(bool, GARDEN_MEDIA_SETTING("lamp_segment_integral"));
	settings.lamp_segment_phase_nodes = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("lamp_segment_phase_nodes")), 1, 5));
	settings.detail_samples = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("detail_samples")), 1, 8));
	settings.detail_octaves = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, GARDEN_MEDIA_SETTING("detail_octaves")), 1, 3));
	settings.reactive_strength = CLAMP(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("reactive_strength")), 0.0f, 1.0f);
	settings.surfel_ambient = GLOBAL_GET_CACHED(bool, GARDEN_MEDIA_SETTING("surfel_ambient"));
	settings.surfel_ambient_range = CLAMP(GLOBAL_GET_CACHED(float, GARDEN_MEDIA_SETTING("surfel_ambient_range")), 0.5f, 16.0f);
}
