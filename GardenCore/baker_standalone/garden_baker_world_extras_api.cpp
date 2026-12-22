/**************************************************************************/
/*  garden_baker_world_extras_api.cpp                                     */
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

#include "garden_baker_world_extras_api.h"

#include "garden_baker_json.h"
#include "garden_baker_scene_tscn_emit.h"
#include "garden_baker_scenery_dispatch.h"
#include "garden_baker_world_batch_writer.h"
#include "garden_baker_world_extras_dispatch.h"
#include "garden_baker_world_json.h"
#include "garden_baker_world_media_dispatch.h"

#include <exception>
#include <string>

namespace {

int32_t run_json_api(const char *p_json, char **r_out, Dictionary (*p_fn)(const Dictionary &), const char *p_tag) {
	if (r_out != nullptr) {
		*r_out = nullptr;
	}
	try {
		Dictionary root;
		std::string err;
		if (!GardenBakerWorldApi::parse_request_object(p_json, root, err)) {
			GardenBakerWorldApi::set_world_result_json(r_out, GardenBakerCApi::make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		const Dictionary res = p_fn(root);
		std::string json;
		GardenBakerWorldApi::append_world_dict_json(json, res);
		if (!GardenBakerWorldApi::set_world_result_json(r_out, json)) {
			return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
		}
		return bool(res.get("ok", false)) ? 0 : 1;
	} catch (const std::exception &e) {
		GardenBakerWorldApi::set_world_error_json_noexcept(r_out, e.what());
		return 1;
	} catch (...) {
		GardenBakerWorldApi::set_world_error_json_noexcept(r_out, p_tag);
		return 1;
	}
}

} // namespace

extern "C" {

int32_t garden_baker_far_shadow_raster_v1(const char *p_request_json, char **r_result_json) {
	return run_json_api(p_request_json, r_result_json, GardenBakerWorldExtras::dispatch_far_shadow_raster, "Unhandled exception in garden_baker_far_shadow_raster_v1");
}

int32_t garden_baker_impostor_bake_v1(const char *p_request_json, char **r_result_json) {
	return run_json_api(p_request_json, r_result_json, GardenBakerWorldExtras::dispatch_impostor_bake, "Unhandled exception in garden_baker_impostor_bake_v1");
}

int32_t garden_baker_proxy_bake_v1(const char *p_request_json, char **r_result_json) {
	return run_json_api(p_request_json, r_result_json, GardenBakerWorldExtras::dispatch_proxy_bake, "Unhandled exception in garden_baker_proxy_bake_v1");
}

int32_t garden_baker_ambient_occlusion_v1(const char *p_request_json, char **r_result_json) {
	return run_json_api(p_request_json, r_result_json, GardenBakerWorldExtras::dispatch_ambient_occlusion, "Unhandled exception in garden_baker_ambient_occlusion_v1");
}

int32_t garden_baker_water_fft_cpu_v1(const char *p_request_json, char **r_result_json) {
	return run_json_api(p_request_json, r_result_json, GardenBakerWorldExtras::dispatch_water_fft_cpu, "Unhandled exception in garden_baker_water_fft_cpu_v1");
}

int32_t garden_baker_detail_mask_bake_v1(const char *p_request_json, char **r_result_json) {
	return run_json_api(p_request_json, r_result_json, GardenBakerWorldExtras::dispatch_detail_mask_bake, "Unhandled exception in garden_baker_detail_mask_bake_v1");
}

int32_t garden_baker_cubemap_sun_bake_v1(const char *p_request_json, char **r_result_json) {
	return run_json_api(p_request_json, r_result_json, GardenBakerWorldExtras::dispatch_cubemap_sun_bake, "Unhandled exception in garden_baker_cubemap_sun_bake_v1");
}

int32_t garden_baker_exterior_cell_refs_v1(const char *p_request_json, char **r_result_json) {
	return run_json_api(p_request_json, r_result_json, GardenBakerWorldExtras::dispatch_exterior_cell_refs, "Unhandled exception in garden_baker_exterior_cell_refs_v1");
}

int32_t garden_baker_worldspace_batch_v1(const char *p_request_json, char **r_result_json) {
	return run_json_api(p_request_json, r_result_json, GardenBakerWorldExtras::dispatch_worldspace_batch, "Unhandled exception in garden_baker_worldspace_batch_v1");
}

int32_t garden_baker_scenery_geometry_v1(const char *p_request_json, char **r_result_json) {
	return run_json_api(p_request_json, r_result_json, GardenBakerWorldExtras::dispatch_scenery_geometry, "Unhandled exception in garden_baker_scenery_geometry_v1");
}

int32_t garden_baker_navmesh_tscn_v1(const char *p_request_json, char **r_result_json) {
	return run_json_api(p_request_json, r_result_json, GardenBakerWorldExtras::dispatch_navmesh_tscn, "Unhandled exception in garden_baker_navmesh_tscn_v1");
}

int32_t garden_baker_exterior_static_tscn_v1(const char *p_request_json, char **r_result_json) {
	return run_json_api(p_request_json, r_result_json, GardenBakerWorldExtras::dispatch_exterior_static_tscn, "Unhandled exception in garden_baker_exterior_static_tscn_v1");
}

} // extern "C"
