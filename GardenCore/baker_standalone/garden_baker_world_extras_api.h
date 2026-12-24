/**************************************************************************/
/*  garden_baker_world_extras_api.h                                       */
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

#include "garden_baker_c_api.h"

#ifdef __cplusplus
extern "C" {
#endif

// Rasterizes placed triangle meshes into a far-shadow region canvas (top, bottom, mask, samples).
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_far_shadow_raster_v1(
		const char *p_request_json,
		char **r_result_json);

// Traces impostor atlas views over a proxy source BVH into albedo/normal/smooth_spec float maps.
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_impostor_bake_v1(
		const char *p_request_json,
		char **r_result_json);

// Bakes a proxy mesh texture atlas (sums, hits, ao, cover, samples, optional emission) from a proxy source BVH.
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_proxy_bake_v1(
		const char *p_request_json,
		char **r_result_json);

// Samples pure-C++ ambient occlusion over an occluder BVH, optional receiver slots, and optional ground lattice.
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_ambient_occlusion_v1(
		const char *p_request_json,
		char **r_result_json);

// Runs pure-CPU FFT operations:
//   "op": "normal_to_height" (default when "normal_pixels" present) -> Poisson normal-to-height solver.
//   "op": "hex_fft2" -> 2D power-of-two complex radix-2 FFT.
//   "op": "water_wave" -> returns structured error (GPU RenderingDevice backend required).
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_water_fft_cpu_v1(
		const char *p_request_json,
		char **r_result_json);

// Bakes a cell detail mask byte grid from heights and placed footprints/meshes.
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_detail_mask_bake_v1(
		const char *p_request_json,
		char **r_result_json);

// Dispatches cubemap layer, cubemap atlas layer, or sun cookie baking selected by "op":
//   "cubemap_layer", "cubemap_atlas_layer", "sun_cookie".
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_cubemap_sun_bake_v1(
		const char *p_request_json,
		char **r_result_json);

// Reads exterior cell references via the loaded Radicle C ABI cell-view exports.
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_exterior_cell_refs_v1(
		const char *p_request_json,
		char **r_result_json);

// Multi-threaded atomic .tscn writer for worldspace cell batches (supports overwrite=false skip and failure markers).
// Free *r_result_json using garden_baker_free_string. Returns 0 when failed == 0, non-zero otherwise.
GARDEN_BAKER_EXPORT int32_t garden_baker_worldspace_batch_v1(
		const char *p_request_json,
		char **r_result_json);

// Dispatches pure-C++ scenery geometry operations selected by "op":
//   "decimate", "surface_error", "lost_error", "roofline_error", "raster_mask".
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_scenery_geometry_v1(
		const char *p_request_json,
		char **r_result_json);

// Emits pure-text .tscn content for navmesh regions, links, and cover markers matching baker_navmesh_scene.
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_navmesh_tscn_v1(
		const char *p_request_json,
		char **r_result_json);

// Classifies exterior static reference records and emits pure-text .tscn node sections and skip stats.
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_exterior_static_tscn_v1(
		const char *p_request_json,
		char **r_result_json);

#ifdef __cplusplus
}
#endif
