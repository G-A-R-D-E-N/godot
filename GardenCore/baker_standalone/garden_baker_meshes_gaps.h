/**************************************************************************/
/*  garden_baker_meshes_gaps.h                                            */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/**************************************************************************/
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

// Detects periodic hex-tiling lattices on a batch of normal (+ optional albedo) maps.
// Request JSON object:
//   {
//     "specs": [ { "normal_dds_bytes_base64"?: "...", "albedo_dds_bytes_base64"?: "...",
//                  "normal_rgba8_base64"?: "...", "normal_width"?: 0, "normal_height"?: 0,
//                  "albedo_rgba8_base64"?: "...", "albedo_width"?: 0, "albedo_height"?: 0,
//                  "max_side"?: 256, "min_lattice_correlation"?: 0.5, ... } ]
//   }
// Writes UTF-8 JSON results into *r_result_json (free with garden_baker_free_string).
// Returns 0 when all specs succeed, non-zero otherwise.
GARDEN_BAKER_EXPORT int32_t garden_baker_detect_hex_lattice_batch_v1(
		const char *p_request_json,
		char **r_result_json);

// Emits a batch of PackedScene RSRC payloads (and optionally writes them into a GPAK).
// Request JSON object:
//   {
//     "specs": [ { "virtual_path"?: "...", "uid"?: -1, "compress_resource"?: false,
//                  "materials"?: [...], "meshes"?: [...], "shapes"?: [...], "nodes"?: [...] } ],
//     "output_gpak_path"?: "...", "max_chunk_bytes"?: 0, "mount_prefix"?: "...",
//     "is_delta"?: false, "zstd_level"?: 3
//   }
// Writes UTF-8 JSON summary/results into *r_result_json (free with garden_baker_free_string).
// Returns 0 when all items succeed, non-zero otherwise.
GARDEN_BAKER_EXPORT int32_t garden_baker_bake_mesh_scenes_batch_v1(
		const char *p_request_json,
		char **r_result_json);

// Bakes per-vertex ambient occlusion / openness for a batch of triangle meshes on CPU.
// Request JSON object:
//   {
//     "specs": [ { "positions": [...] | [[x,y,z],...], "normals"?: [...], "indices": [...],
//                  "shapes"?: [...], "occluder_corners"?: [...], "output_rgba8"?: false, ... } ]
//   }
// Writes UTF-8 JSON results into *r_result_json (free with garden_baker_free_string).
// Returns 0 on success, non-zero otherwise.
GARDEN_BAKER_EXPORT int32_t garden_baker_bake_vertex_occlusion_batch_v1(
		const char *p_request_json,
		char **r_result_json);

// Reports standalone Wave 2 NIF/mesh geometry capabilities from live linked function pointers.
// p_request_json may be null or an empty object.
// Writes UTF-8 JSON capability object into *r_result_json (free with garden_baker_free_string).
// Returns 0 on success, non-zero otherwise.
GARDEN_BAKER_EXPORT int32_t garden_baker_nif_batch_capabilities_v1(
		const char *p_request_json,
		char **r_result_json);

#ifdef __cplusplus
}
#endif
