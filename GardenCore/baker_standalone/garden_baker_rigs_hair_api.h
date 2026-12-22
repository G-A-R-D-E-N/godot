/**************************************************************************/
/*  garden_baker_rigs_hair_api.h                                          */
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

// Bakes card-UV hair strands and guide curves from a UTF-8 JSON request object.
// Required JSON fields: positions (flat float3), texels (flat float2), rgba_base64, width, height.
// Optional fields match GardenBaker::bake_hair_strands_v1 (indices, normals, tangents, uvs, c0,
// tangent_sign, vertex_alpha, skin_positions, skin_indices, and numeric options).
// Binary output buffers are returned as base64 strings.
// Returns 0 on success, non-zero on error. Free *r_result_json with garden_baker_free_string.
GARDEN_BAKER_EXPORT int32_t garden_baker_hair_bake_v1(
		const char *p_request_json,
		char **r_result_json);

// Composites and optionally BC-compresses / GSTF-packs skin, hair, and palette tint batches
// on the CPU backend from a UTF-8 JSON request object:
//   { "items": [ ... ], "output_gpak_path"?: "...", "mount_prefix"?: "...",
//     "is_delta"?: bool, "zstd_level"?: int }
// Each item accepts base64 source_dds_base64 or source_rgba8_base64 (+ source_width/height),
// optional tint array, palette_* fields, layers array, return_rgba8, and GSTF pack options.
// Returns 0 when all items succeed (and optional GPAK finishes cleanly), non-zero otherwise.
// Free *r_result_json with garden_baker_free_string.
GARDEN_BAKER_EXPORT int32_t garden_baker_skin_tint_batch_v1(
		const char *p_request_json,
		char **r_result_json);

// Emits NPC rig .tscn scenes atomically from a UTF-8 JSON request object:
//   { "radicle_lib_path"?: "...", "max_threads"?: int, "specs": [ ... ] }
// Each spec accepts npc_key, output_path, skeleton_path, race, female, scale, overwrite,
// node_metadata, skeleton_bones, and parts (inline mesh arrays or nif_bytes_base64).
// Returns 0 when unbakeable == 0 and errors is empty, non-zero otherwise.
// Free *r_result_json with garden_baker_free_string.
GARDEN_BAKER_EXPORT int32_t garden_baker_npc_rig_batch_v1(
		const char *p_request_json,
		char **r_result_json);

#ifdef __cplusplus
}
#endif
