/**************************************************************************/
/*  baker_gpak_writer_internal.h                                          */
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
#include "core/string/ustring.h"
#include "core/variant/array.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace GardenBaker {
namespace GpakBatchInternal {

struct PackOptions {
	std::string mount_prefix_utf8;
	bool is_delta = false;
	int zstd_level = 3;
	int max_threads = 0;
};

struct PackInputItem {
	std::string path_utf8;
	PackedByteArray raw_bytes;
	bool compress = true;
};

struct PreparedItem {
	uint64_t path_hash = 0;
	uint8_t sha256[32] = {};
	uint64_t uncompressed_size = 0;
	std::vector<uint8_t> compressed_bytes;
	uint8_t codec = GPAK_CODEC_RAW;
	uint32_t payload_crc32 = 0;
	Error status = OK;
	String error;
};

struct PlannedBlob {
	GpakBlobRecord record;
	const uint8_t *payload_ptr = nullptr;
	uint64_t payload_size = 0;
	uint64_t pad_before = 0;
};

struct PackStats {
	uint64_t entry_count = 0;
	uint64_t blob_count = 0;
	uint64_t dedup_bytes_saved = 0;
	uint64_t uncompressed_bytes = 0;
	uint64_t compressed_bytes = 0;
	uint64_t archive_bytes = 0;
	int thread_count_used = 1;
};

struct PackLayout {
	std::vector<PlannedBlob> blobs;
	std::vector<GpakEntryRecord> entries;
	std::vector<uint8_t> string_table;
	std::vector<GpakHashBucket> buckets;
	uint64_t toc_pad = 0;
	uint64_t toc_offset = GPAK_HEADER_SIZE;
	uint64_t entry_table_offset = GPAK_HEADER_SIZE;
	uint64_t string_table_offset = GPAK_HEADER_SIZE;
	uint64_t hash_table_offset = GPAK_HEADER_SIZE;
	uint64_t footer_offset = GPAK_HEADER_SIZE;
	uint64_t total_size = GPAK_HEADER_SIZE + GPAK_FOOTER_SIZE;
	GpakHeader header;
	PackStats stats;
};

struct ByteSink {
	virtual ~ByteSink() = default;
	virtual bool write_bytes(const uint8_t *p_data, uint64_t p_size) = 0;
	virtual Error get_error() const = 0;
};

Error build_layout(
		const std::vector<PackInputItem> &p_inputs,
		const std::vector<PreparedItem> &p_preps,
		const PackOptions &p_opt,
		int p_threads_used,
		PackLayout &r_layout);

Error emit_archive(const PackLayout &p_layout, ByteSink &r_sink);

Error write_archive_to_file_atomic(
		const PackLayout &p_layout,
		const String &p_output_path,
		String &r_err);

} // namespace GpakBatchInternal
} // namespace GardenBaker
