/**************************************************************************/
/*  garden_baker_world_api.h                                              */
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

// Bakes terrain LOD pages (height/colour/noise/lod_textures) or a single terrain cell ("op": "terrain_cell").
// Input is a UTF-8 JSON object; writes a UTF-8 JSON summary/result or structured error to *r_result_json.
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_terrain_lod_bake_v1(
		const char *p_request_json,
		char **r_result_json);

// Compiles a batch of worldspace cells ({ "cells": [ ... ] }) into .tscn text and optional terrain cell meshes.
// Input is a UTF-8 JSON object; writes a UTF-8 JSON result or structured error to *r_result_json.
// Free *r_result_json using garden_baker_free_string. Returns 0 when all cells succeed, non-zero otherwise.
GARDEN_BAKER_EXPORT int32_t garden_baker_cell_compile_batch_v1(
		const char *p_request_json,
		char **r_result_json);

// Dispatches a pure-C++ worldspace bake operation selected by "op":
//   terrain_cell, terrain_lod, air_pockets, air_pockets_placed, ground_occlusion,
//   vertex_occlusion, exterior_occluder, room_leaks, lod_select, placed_transforms,
//   land_repair, placement_dedupe, emit_tscn.
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_worldspace_bake_v1(
		const char *p_request_json,
		char **r_result_json);

// Dispatches a pure-C++ CPU HLOD bake operation selected by "op":
//   layers (default when "layers" is present), layers_batch, mega_chunks, mips,
//   ao_self, atlas_rebake, select_nodes, decode_dds.
// Free *r_result_json using garden_baker_free_string. Returns 0 on success, non-zero on error.
GARDEN_BAKER_EXPORT int32_t garden_baker_hlod_bake_v1(
		const char *p_request_json,
		char **r_result_json);

#ifdef __cplusplus
}
#endif
