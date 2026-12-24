/**************************************************************************/
/*  garden_baker_c_api.h                                                  */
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

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) || defined(__CYGWIN__)
#ifdef GARDEN_BAKER_BUILD_SHARED
#define GARDEN_BAKER_EXPORT __declspec(dllexport)
#else
#define GARDEN_BAKER_EXPORT __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define GARDEN_BAKER_EXPORT __attribute__((visibility("default")))
#else
#define GARDEN_BAKER_EXPORT
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define GARDEN_BAKER_ABI_VERSION 1U

typedef void (*garden_baker_audio_progress_fn)(
		int64_t p_done,
		int64_t p_total,
		int64_t p_failed,
		int64_t p_bytes_written,
		void *p_userdata);

typedef struct garden_baker_audio_batch_options {
	int32_t codec; // 1 = lossless delta brotli, 2 = ima adpcm, 3 = native xwm (default 3)
	int32_t wav_compression_mode; // 0 = raw, 1 = zstd (default 1)
	int32_t wave_size; // 1..4096 (default 512)
	int32_t skip_non_gnrl; // non-zero to skip DX10 texture BA2 archives (default 1)
	int64_t limit; // -1 for unlimited
	const char *filter_utf8; // optional substring filter (nullable)
	const char *const *loose_roots; // optional array of loose root paths (nullable)
	size_t loose_root_count;
	int64_t max_chunk_bytes; // 0 = single file, >= 1 MiB for chunked archives
	const char *mount_prefix_utf8; // optional GPAK mount prefix (nullable)
	int32_t is_delta; // non-zero for delta archive
	int32_t zstd_level; // zstd compression level (e.g. 3)
	garden_baker_audio_progress_fn progress_cb; // optional
	void *progress_userdata;
} garden_baker_audio_batch_options;

typedef struct garden_baker_gpak_entry {
	const char *virtual_path_utf8;
	const uint8_t *bytes;
	size_t byte_count;
	int32_t compress; // non-zero to zstd-compress when beneficial
} garden_baker_gpak_entry;

typedef struct garden_baker_gpak_batch_options {
	const char *mount_prefix_utf8; // nullable
	int32_t is_delta;
	int32_t zstd_level;
	int32_t max_threads; // 0 = auto
} garden_baker_gpak_batch_options;

// Returns GARDEN_BAKER_ABI_VERSION (1).
GARDEN_BAKER_EXPORT uint32_t garden_baker_abi_version(void);

// Frees any heap string returned via *r_result_json.
GARDEN_BAKER_EXPORT void garden_baker_free_string(char *p_str);

// Frees any heap buffer returned via *r_out_bytes.
GARDEN_BAKER_EXPORT void garden_baker_free_bytes(uint8_t *p_bytes);

// Lists/reads audio through Radicle, encodes to GFUZ, and writes a GPAK v1 archive to p_output_gpak_path.
// Returns 0 on success, non-zero on error. Writes a UTF-8 JSON summary/error into *r_result_json when non-null.
GARDEN_BAKER_EXPORT int32_t garden_baker_pack_audio_batch(
		const char *p_radicle_lib_path,
		const char *const *p_ba2_paths,
		size_t p_ba2_count,
		const char *p_output_gpak_path,
		const garden_baker_audio_batch_options *p_options,
		char **r_result_json);

// Packs in-memory resource/raw byte entries into a deterministic GPAK v1 archive.
// If p_output_path is non-empty, writes atomically to disk; otherwise returns archive bytes in *r_out_bytes/*r_out_size.
// Returns 0 on success, non-zero on error. Writes a UTF-8 JSON summary/error into *r_result_json when non-null.
GARDEN_BAKER_EXPORT int32_t garden_baker_pack_resources_batch(
		const garden_baker_gpak_entry *p_entries,
		size_t p_entry_count,
		const char *p_output_path,
		const garden_baker_gpak_batch_options *p_options,
		uint8_t **r_out_bytes,
		size_t *r_out_size,
		char **r_result_json);

// Compiles animation clip specs / raw buffers described by a UTF-8 JSON array into a GPAK v1 archive.
// Each JSON element accepts:
//   { "path": "...", "compress"?: true, "bytes_base64": "..." }
//   or { "path": "...", "compress"?: true, "clip": { length, key_count, loop_mode?, track_paths, translations, rotations, scales, meta? } }
//   or inline clip keys on the element object.
// translations/scales are flat number arrays [x,y,z,...] (3 * tracks * key_count);
// rotations are flat number arrays [x,y,z,w,...] (4 * tracks * key_count).
// If p_output_path is non-empty, writes atomically to disk; otherwise returns archive bytes in *r_out_bytes/*r_out_size.
// Returns 0 on success, non-zero on error. Writes a UTF-8 JSON summary/error into *r_result_json when non-null.
GARDEN_BAKER_EXPORT int32_t garden_baker_pack_animations_v1(
		const char *p_entries_json_utf8,
		const char *p_output_path,
		const garden_baker_gpak_batch_options *p_options,
		uint8_t **r_out_bytes,
		size_t *r_out_size,
		char **r_result_json);

// Compiles animation clip specs from a UTF-8 JSON array into individual RSRC v6 Animation payloads.
// Writes a UTF-8 JSON object { ok, thread_count_used, results: [ { ok, path, bytes_base64, error } ] } into *r_result_json.
// Returns 0 when all clips compile successfully, non-zero otherwise.
GARDEN_BAKER_EXPORT int32_t garden_baker_compile_animations_v1(
		const char *p_entries_json_utf8,
		int32_t p_max_threads,
		int32_t p_compress_resource,
		char **r_result_json);

#ifdef __cplusplus
}
#endif
