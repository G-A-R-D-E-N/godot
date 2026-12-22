/**************************************************************************/
/*  garden_baker_rigs_hair_gaps.h                                         */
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

// Builds a hair scalp cap vertex/normal/uv/density/binding buffer via GardenBaker::build_scalp_cap_v1.
// Required JSON fields: skin_positions (flat float3), plus strand_rest+strand_point_count or strand_roots.
// Optional: skin_indices, max_strands, max_threads, reach, root_reach, up, lift, radius, step,
// fade_mm, hold_mm, bind_cell, bind_reach.
// Returns 0 on success, non-zero on error. Free *r_result_json with garden_baker_free_string.
GARDEN_BAKER_EXPORT int32_t garden_baker_hair_scalp_cap_v1(
		const char *p_request_json,
		char **r_result_json);

// Projects query points onto a skin triangle mesh via GardenBaker::project_hair_skin_v1.
// Required JSON fields: positions (flat float3), indices (int32), queries (flat float3).
// Optional: reach, cell_size, max_threads.
// Returns 0 on success, non-zero on error. Free *r_result_json with garden_baker_free_string.
GARDEN_BAKER_EXPORT int32_t garden_baker_hair_skin_project_v1(
		const char *p_request_json,
		char **r_result_json);

// Runs CPU skin SSS scatter map baking via GardenBaker::mat_utils::run_skin_scatter_v1.
// Required JSON fields: width, height, and rgba8_base64 or srgb_rgba (flat float4).
// Optional: factor, max_threads, seam_weld, source_texels_per_mm, settings, weld_settings,
// uvs (f64), positions (f64), tris (i32), coverage (f64), rim_distance (f64).
// Returns 0 on success, non-zero on error. Free *r_result_json with garden_baker_free_string.
GARDEN_BAKER_EXPORT int32_t garden_baker_skin_scatter_v1(
		const char *p_request_json,
		char **r_result_json);

// Welds skin scatter field channels across UV seams via GardenBaker::mat_utils::apply_skin_weld.
// Required JSON fields: width, height, uvs (f64), positions (f64), tris (i32),
// linear_rgb (f64 W*H*3), weight (f64 W*H), sigma (f64 W*H*3).
// Optional: texels_per_mm, factor, max_threads, weld_settings.
// Returns 0 on success, non-zero on error. Free *r_result_json with garden_baker_free_string.
GARDEN_BAKER_EXPORT int32_t garden_baker_skin_weld_v1(
		const char *p_request_json,
		char **r_result_json);

// Steps cloth bone chains on CPU via GardenBaker::step_cloth_chains_batch.
// Required JSON fields: chains (array of chain objects). Optional: max_threads.
// Each chain accepts positions, velocities, animated_positions, parent_velocities, rest_lengths,
// max_swings, blend_weights, capsules_a/b/radius/friction, gravity, wind_velocity, wind_gust,
// wind_frequency, wind_time, dt, damping, steps.
// Returns 0 on success, non-zero on error. Free *r_result_json with garden_baker_free_string.
GARDEN_BAKER_EXPORT int32_t garden_baker_cloth_bake_v1(
		const char *p_request_json,
		char **r_result_json);

// Injects or replaces metadata/skin_tint and metadata/hair_tint Color(...) entries on the root
// [node ...] section of emitted NPC rig .tscn text (or file when tscn_path is provided).
// Returns 0 on success, non-zero on error. Free *r_result_json with garden_baker_free_string.
GARDEN_BAKER_EXPORT int32_t garden_baker_inject_rig_tints_tscn_v1(
		const char *p_request_json,
		char **r_result_json);

// Packs emitted rig .tscn files (or inline tscn_text entries) and optional .rig_stamp metadata
// into a GPAK v1 archive via GpakWriter, applying optional per-entry skin_tint/hair_tint injection.
// Returns 0 on success, non-zero on error. Free *r_result_json with garden_baker_free_string.
GARDEN_BAKER_EXPORT int32_t garden_baker_pack_rig_gpak_v1(
		const char *p_request_json,
		char **r_result_json);

#ifdef __cplusplus
}
#endif
