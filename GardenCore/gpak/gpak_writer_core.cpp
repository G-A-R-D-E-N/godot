/**************************************************************************/
/*  gpak_writer_core.cpp                                                  */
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

#include "GardenCore/gpak/gpak_writer_core.h"

#include <cstring>

namespace {

uint64_t next_pow2_u64(uint64_t p_v) {
	if (p_v <= 1ULL) {
		return 1ULL;
	}
	p_v--;
	p_v |= p_v >> 1;
	p_v |= p_v >> 2;
	p_v |= p_v >> 4;
	p_v |= p_v >> 8;
	p_v |= p_v >> 16;
	p_v |= p_v >> 32;
	return p_v + 1ULL;
}

bool validate_toc_buffers(const GpakTocInput &p_input, const GpakTocBuffers &p_out, uint64_t &r_bucket_count) {
	if (p_input.entry_count >= GPAK_INVALID_INDEX || p_input.entry_count != p_out.entry_record_count) {
		return false;
	}
	if (p_input.mount_prefix_len > 0 && p_input.mount_prefix == nullptr) {
		return false;
	}
	if (p_input.entry_count > 0 && (p_input.entries == nullptr || p_out.entries == nullptr)) {
		return false;
	}
	uint64_t total_str_size = 0;
	if (!gpak_compute_toc_string_size(p_input.mount_prefix_len, p_input.entries, p_input.entry_count, total_str_size) ||
			total_str_size != static_cast<uint64_t>(p_out.string_table_size)) {
		return false;
	}
	if (p_out.string_table_size > 0 && p_out.string_table == nullptr) {
		return false;
	}
	r_bucket_count = gpak_compute_hash_bucket_count(static_cast<uint64_t>(p_input.entry_count));
	if ((p_input.entry_count > 0 && r_bucket_count == 0) || r_bucket_count != static_cast<uint64_t>(p_out.bucket_count)) {
		return false;
	}
	if (p_out.bucket_count > 0 && p_out.buckets == nullptr) {
		return false;
	}
	return true;
}

void fill_toc_buckets(const GpakTocBuffers &p_out, uint64_t p_hash_bucket_count) {
	if (p_hash_bucket_count == 0) {
		return;
	}
	for (size_t i = 0; i < p_out.bucket_count; i++) {
		p_out.buckets[i] = GpakHashBucket{};
	}

	const uint64_t mask = p_hash_bucket_count - 1ULL;
	for (size_t i = 0; i < p_out.entry_record_count; i++) {
		const uint64_t h = p_out.entries[i].path_hash;
		uint64_t slot = h & mask;
		while (p_out.buckets[static_cast<size_t>(slot)].entry_index != GPAK_INVALID_INDEX) {
			slot = (slot + 1ULL) & mask;
		}
		p_out.buckets[static_cast<size_t>(slot)].path_hash = h;
		p_out.buckets[static_cast<size_t>(slot)].entry_index = static_cast<uint32_t>(i);
		p_out.buckets[static_cast<size_t>(slot)].reserved = 0;
	}
}

} // namespace

uint64_t gpak_compute_hash_bucket_count(uint64_t p_entry_count) {
	if (p_entry_count == 0) {
		return 0;
	}
	uint64_t doubled = 0;
	if (!gpak_checked_mul(p_entry_count, 2ULL, doubled) || doubled > (1ULL << 63)) {
		return 0;
	}
	return next_pow2_u64(MAX(16ULL, doubled));
}

uint64_t gpak_estimate_toc_bytes(uint64_t p_blob_count, uint64_t p_entry_count, uint64_t p_string_bytes) {
	const uint64_t buckets = gpak_compute_hash_bucket_count(p_entry_count);
	return p_blob_count * 64ULL + p_entry_count * 32ULL + p_string_bytes + buckets * 16ULL + GPAK_FOOTER_SIZE;
}

bool gpak_write_zero_padding_stream(GpakStreamWriteFn p_write, void *p_ctx, uint64_t p_pad_bytes) {
	static const uint8_t zeros[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	while (p_pad_bytes > 0) {
		const uint64_t n = MIN(p_pad_bytes, 8ULL);
		if (!p_write(p_ctx, zeros, n)) {
			return false;
		}
		p_pad_bytes -= n;
	}
	return true;
}

bool gpak_compute_toc_string_size(
		uint32_t p_mount_prefix_len,
		const GpakTocEntryInput *p_entries,
		size_t p_entry_count,
		uint64_t &r_string_size) {
	if (p_entry_count > 0 && p_entries == nullptr) {
		return false;
	}
	uint64_t total_str_size = static_cast<uint64_t>(p_mount_prefix_len);
	for (size_t i = 0; i < p_entry_count; i++) {
		if (!gpak_checked_add(total_str_size, static_cast<uint64_t>(p_entries[i].path_len), total_str_size)) {
			return false;
		}
	}
	r_string_size = total_str_size;
	return true;
}

bool gpak_build_toc_tables(const GpakTocInput &p_input, const GpakTocBuffers &p_out) {
	uint64_t hash_bucket_count = 0;
	if (!validate_toc_buffers(p_input, p_out, hash_bucket_count)) {
		return false;
	}

	uint64_t str_cursor = 0;
	if (p_input.mount_prefix_len > 0) {
		std::memcpy(p_out.string_table, p_input.mount_prefix, p_input.mount_prefix_len);
		str_cursor += p_input.mount_prefix_len;
	}

	for (size_t i = 0; i < p_input.entry_count; i++) {
		const GpakTocEntryInput &pe = p_input.entries[i];
		if (pe.path_len > 0 && pe.path_utf8 != nullptr) {
			std::memcpy(p_out.string_table + str_cursor, pe.path_utf8, pe.path_len);
		}
		GpakEntryRecord rec;
		rec.path_hash = pe.path_hash;
		rec.path_offset = str_cursor;
		rec.path_length = pe.path_len;
		rec.blob_index = pe.blob_index;
		rec.entry_flags = pe.entry_flags;
		rec.reserved = 0;
		p_out.entries[i] = rec;
		str_cursor += pe.path_len;
	}

	fill_toc_buckets(p_out, hash_bucket_count);
	return true;
}

bool gpak_write_toc_and_footer(
		GpakStreamWriteFn p_write,
		void *p_ctx,
		uint64_t p_blob_table_offset,
		const GpakTocTables &p_tables,
		uint64_t &r_footer_offset) {
	uint32_t toc_crc = 0;
	uint8_t buf[64];

	for (size_t i = 0; i < p_tables.blob_count; i++) {
		gpak_encode_blob(p_tables.blobs[i], buf);
		if (!p_write(p_ctx, buf, 64)) {
			return false;
		}
		toc_crc = gpak_crc32_update(toc_crc, buf, 64);
	}
	for (size_t i = 0; i < p_tables.entry_count; i++) {
		gpak_encode_entry(p_tables.entries[i], buf);
		if (!p_write(p_ctx, buf, 32)) {
			return false;
		}
		toc_crc = gpak_crc32_update(toc_crc, buf, 32);
	}
	const uint64_t str_size = static_cast<uint64_t>(p_tables.string_size);
	if (str_size > 0) {
		if (!p_write(p_ctx, p_tables.string_table, str_size)) {
			return false;
		}
		toc_crc = gpak_crc32_update(toc_crc, p_tables.string_table, p_tables.string_size);
	}
	for (size_t i = 0; i < p_tables.bucket_count; i++) {
		gpak_encode_bucket(p_tables.buckets[i], buf);
		if (!p_write(p_ctx, buf, 16)) {
			return false;
		}
		toc_crc = gpak_crc32_update(toc_crc, buf, 16);
	}

	const uint64_t entry_table_offset = p_blob_table_offset + static_cast<uint64_t>(p_tables.blob_count) * 64ULL;
	const uint64_t string_table_offset = entry_table_offset + static_cast<uint64_t>(p_tables.entry_count) * 32ULL;
	const uint64_t hash_table_offset = string_table_offset + str_size;
	const uint64_t hash_bucket_count = static_cast<uint64_t>(p_tables.bucket_count);
	r_footer_offset = hash_table_offset + hash_bucket_count * 16ULL;

	GpakFooter footer;
	footer.blob_table_offset = p_blob_table_offset;
	footer.entry_table_offset = entry_table_offset;
	footer.string_table_offset = string_table_offset;
	footer.string_table_size = str_size;
	footer.hash_table_offset = hash_table_offset;
	footer.hash_bucket_count = hash_bucket_count;
	footer.toc_crc32 = toc_crc;
	footer.version = GPAK_FORMAT_VERSION_V1;
	footer.magic = GPAK_FOOTER_MAGIC;

	uint8_t footer_buf[GPAK_FOOTER_SIZE];
	gpak_encode_footer(footer, footer_buf);
	return p_write(p_ctx, footer_buf, GPAK_FOOTER_SIZE);
}

GpakHeader gpak_make_finalized_header(const GpakFinalizedHeaderParams &p_params) {
	GpakHeader header;
	header.magic = GPAK_HEADER_MAGIC;
	header.version = GPAK_FORMAT_VERSION_V1;
	header.header_size = GPAK_HEADER_SIZE;
	header.flags = GPAK_HEADER_FLAG_FINALIZED | (p_params.is_delta ? GPAK_HEADER_FLAG_DELTA : 0U);
	header.chunk_index = p_params.chunk_index;
	header.footer_offset = p_params.footer_offset;
	header.toc_offset = p_params.toc_offset;
	header.blob_count = p_params.blob_count;
	header.entry_count = p_params.entry_count;
	header.mount_prefix_offset = 0;
	header.mount_prefix_length = p_params.mount_prefix_length;
	header.reserved = 0;
	return header;
}
