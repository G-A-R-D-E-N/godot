/**************************************************************************/
/*  gpak_writer_core.h                                                    */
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

#include "GardenCore/gpak/gpak_format.h"

#include <cstddef>
#include <cstdint>

using GpakStreamWriteFn = bool (*)(void *p_ctx, const uint8_t *p_data, uint64_t p_size);

struct GpakTocEntryInput {
	const uint8_t *path_utf8 = nullptr;
	uint32_t path_len = 0;
	uint64_t path_hash = 0;
	uint32_t blob_index = GPAK_INVALID_INDEX;
	uint32_t entry_flags = 0;
};

struct GpakTocInput {
	const uint8_t *mount_prefix = nullptr;
	uint32_t mount_prefix_len = 0;
	const GpakTocEntryInput *entries = nullptr;
	size_t entry_count = 0;
};

struct GpakTocBuffers {
	uint8_t *string_table = nullptr;
	size_t string_table_size = 0;
	GpakEntryRecord *entries = nullptr;
	size_t entry_record_count = 0;
	GpakHashBucket *buckets = nullptr;
	size_t bucket_count = 0;
};

struct GpakTocTables {
	const GpakBlobRecord *blobs = nullptr;
	size_t blob_count = 0;
	const GpakEntryRecord *entries = nullptr;
	size_t entry_count = 0;
	const uint8_t *string_table = nullptr;
	size_t string_size = 0;
	const GpakHashBucket *buckets = nullptr;
	size_t bucket_count = 0;
};

struct GpakFinalizedHeaderParams {
	uint32_t chunk_index = 0;
	bool is_delta = false;
	uint64_t toc_offset = 0;
	uint64_t footer_offset = 0;
	uint64_t blob_count = 0;
	uint64_t entry_count = 0;
	uint32_t mount_prefix_length = 0;
};

uint64_t gpak_compute_hash_bucket_count(uint64_t p_entry_count);

uint64_t gpak_estimate_toc_bytes(uint64_t p_blob_count, uint64_t p_entry_count, uint64_t p_string_bytes);

bool gpak_write_zero_padding_stream(GpakStreamWriteFn p_write, void *p_ctx, uint64_t p_pad_bytes);

bool gpak_compute_toc_string_size(
		uint32_t p_mount_prefix_len,
		const GpakTocEntryInput *p_entries,
		size_t p_entry_count,
		uint64_t &r_string_size);

bool gpak_build_toc_tables(const GpakTocInput &p_input, const GpakTocBuffers &p_out);

bool gpak_write_toc_and_footer(
		GpakStreamWriteFn p_write,
		void *p_ctx,
		uint64_t p_blob_table_offset,
		const GpakTocTables &p_tables,
		uint64_t &r_footer_offset);

GpakHeader gpak_make_finalized_header(const GpakFinalizedHeaderParams &p_params);
