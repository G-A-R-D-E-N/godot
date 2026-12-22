/**************************************************************************/
/*  garden_baker_meshes_api.h                                             */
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

// Bakes a batch of DDS textures into GSTF v2 (.stex) payloads on the deterministic CPU backend.
// Request JSON object:
//   {
//     "specs": [ { "dds_bytes_base64": "...", "virtual_path"?: "...", "srgb"?: false,
//                  "max_dim"?: 0, "streaming_min"?: 0, "streaming_max"?: 0,
//                  "zstd_level"?: 3, "need_thumbnail"?: true } ],
//     "output_gpak_path"?: "...", "max_chunk_bytes"?: 0, "mount_prefix"?: "...",
//     "is_delta"?: false, "zstd_level"?: 3, "vram_budget_mb"?: 512
//   }
// Writes UTF-8 JSON summary/results into *r_result_json (free with garden_baker_free_string).
// Returns 0 when all items succeed, non-zero otherwise.
GARDEN_BAKER_EXPORT int32_t garden_baker_dds_bake_batch_v1(
		const char *p_request_json,
		char **r_result_json);

// Converts a batch of NIF assets via Radicle into PackedScene RSRC payloads on the CPU path.
// Request JSON object:
//   {
//     "radicle_lib_path": "...",
//     "specs": [ { "nif_bytes_base64": "...", "virtual_path"?: "...", "root_name"?: "...",
//                  "uid"?: -1, "compress_resource"?: false, "units_per_metre"?: 69.99125,
//                  "apply_skin_rest_pose"?: true, "bake_vertex_occlusion"?: true,
//                  "detect_sky_cover"?: true, "read_collision"?: true,
//                  "unwrap_texel_size"?: 0.0, "mesh_lods"?: false,
//                  "pick_rule"?: 0, "pick_only_collision_layer"?: 512,
//                  "collides_with_nothing_layers"?: [...], "non_collidable_layer"?: -1,
//                  "parts"?: [...], "materials"?: [...] } ],
//     "output_gpak_path"?: "...", "max_chunk_bytes"?: 0, "mount_prefix"?: "...",
//     "is_delta"?: false, "zstd_level"?: 3
//   }
// Note: mesh_lods=true and unwrap_texel_size>0 are explicitly rejected standalone (ERR_UNAVAILABLE).
// Writes UTF-8 JSON summary/results into *r_result_json (free with garden_baker_free_string).
// Returns 0 when all items succeed, non-zero otherwise.
GARDEN_BAKER_EXPORT int32_t garden_baker_nif_convert_batch_v1(
		const char *p_request_json,
		char **r_result_json);

// Packs OpenPBR derived textures on the deterministic CPU backend.
// Request JSON object:
//   {
//     "mode": "slots" | "haze_retro" | "heights",
//     "specs": [ ... mode-specific spec objects with *_bytes_base64 / normal_rgba8_base64 ... ],
//     "output_gpak_path"?: "...", "max_chunk_bytes"?: 0, "mount_prefix"?: "...",
//     "is_delta"?: false, "zstd_level"?: 3, "vram_budget_mb"?: 512
//   }
// Writes UTF-8 JSON summary/results into *r_result_json (free with garden_baker_free_string).
// Returns 0 when all items succeed, non-zero otherwise.
GARDEN_BAKER_EXPORT int32_t garden_baker_openpbr_pack_v1(
		const char *p_request_json,
		char **r_result_json);

#ifdef __cplusplus
}
#endif
