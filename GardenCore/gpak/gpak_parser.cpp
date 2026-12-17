/**************************************************************************/
/*  gpak_parser.cpp                                                       */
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

#include "gpak_parser.h"

namespace {

static bool _read_and_verify_header_footer(const Ref<FileAccess> &p_f, uint64_t p_offset, ParsedGpakArchive &r_out) {
	const uint64_t file_size = p_f->get_length();
	if (p_offset > file_size) {
		return false;
	}
	const uint64_t archive_size = file_size - p_offset;
	if (archive_size < static_cast<uint64_t>(GPAK_HEADER_SIZE) + static_cast<uint64_t>(GPAK_FOOTER_SIZE)) {
		return false;
	}

	uint8_t header_buf[GPAK_HEADER_SIZE];
	p_f->seek(p_offset);
	if (!gpak_read_exact(p_f, header_buf, GPAK_HEADER_SIZE)) {
		return false;
	}
	gpak_decode_header(header_buf, r_out.header);
	if (r_out.header.magic != GPAK_HEADER_MAGIC || gpak_crc32(header_buf, 60) != r_out.header.header_crc32) {
		return false;
	}

	uint64_t abs_footer_offset = 0;
	if (!gpak_checked_add(p_offset, archive_size - GPAK_FOOTER_SIZE, abs_footer_offset)) {
		return false;
	}
	uint8_t footer_buf[GPAK_FOOTER_SIZE];
	p_f->seek(abs_footer_offset);
	if (!gpak_read_exact(p_f, footer_buf, GPAK_FOOTER_SIZE)) {
		return false;
	}
	gpak_decode_footer(footer_buf, r_out.footer);
	if (r_out.footer.magic != GPAK_FOOTER_MAGIC || gpak_crc32(footer_buf, 60) != r_out.footer.footer_crc32) {
		return false;
	}

	return gpak_validate_layout_bounds(archive_size, r_out.header, r_out.footer);
}

static bool _read_and_verify_toc(const Ref<FileAccess> &p_f, uint64_t p_offset, const ParsedGpakArchive &p_arch, Vector<uint8_t> &r_toc_buf) {
	const uint64_t toc_size = p_arch.header.footer_offset - p_arch.header.toc_offset;
	uint64_t abs_toc_offset = 0;
	if (!gpak_checked_add(p_offset, p_arch.header.toc_offset, abs_toc_offset) || toc_size > static_cast<uint64_t>(INT64_MAX)) {
		return false;
	}

	if (toc_size > 0) {
		if (r_toc_buf.resize(static_cast<int64_t>(toc_size)) != OK) {
			return false;
		}
		p_f->seek(abs_toc_offset);
		if (!gpak_read_exact(p_f, r_toc_buf.ptrw(), toc_size)) {
			return false;
		}
	}

	return gpak_crc32(r_toc_buf.ptr(), static_cast<size_t>(toc_size)) == p_arch.footer.toc_crc32;
}

static bool _validate_single_blob(const GpakBlobRecord &p_blob, uint64_t p_toc_offset) {
	if (p_blob.codec > GPAK_CODEC_ZSTD || p_blob.blob_flags != 0 || p_blob.reserved != 0) {
		return false;
	}
	if (p_blob.data_offset < GPAK_HEADER_SIZE) {
		return false;
	}
	uint64_t blob_end = 0;
	if (!gpak_checked_add(p_blob.data_offset, p_blob.compressed_size, blob_end) || blob_end > p_toc_offset) {
		return false;
	}
	if (p_blob.codec == GPAK_CODEC_RAW && p_blob.compressed_size != p_blob.uncompressed_size) {
		return false;
	}
	return p_blob.uncompressed_size != 0 || (p_blob.compressed_size == 0 && p_blob.codec == GPAK_CODEC_RAW);
}

static bool _decode_and_validate_blobs(const uint8_t *p_toc_ptr, ParsedGpakArchive &r_out) {
	const uint64_t blob_count = r_out.header.blob_count;
	if (r_out.blobs.resize(static_cast<int64_t>(blob_count)) != OK) {
		return false;
	}
	const uint64_t blob_rel = r_out.footer.blob_table_offset - r_out.header.toc_offset;
	for (uint64_t i = 0; i < blob_count; i++) {
		GpakBlobRecord blob;
		gpak_decode_blob(p_toc_ptr + blob_rel + i * 64ULL, blob);
		if (!_validate_single_blob(blob, r_out.header.toc_offset)) {
			return false;
		}
		r_out.blobs.write[static_cast<int64_t>(i)] = blob;
	}
	return true;
}

static bool _extract_string_table_and_prefix(const uint8_t *p_toc_ptr, ParsedGpakArchive &r_out) {
	const uint64_t str_rel = r_out.footer.string_table_offset - r_out.header.toc_offset;
	const uint64_t str_size = r_out.footer.string_table_size;
	if (r_out.string_table.resize(static_cast<int64_t>(str_size)) != OK) {
		return false;
	}
	if (str_size > 0) {
		memcpy(r_out.string_table.ptrw(), p_toc_ptr + str_rel, static_cast<size_t>(str_size));
	}

	if (r_out.header.mount_prefix_length == 0) {
		r_out.mount_prefix = String();
		return true;
	}
	const uint8_t *prefix_ptr = r_out.string_table.ptr() + r_out.header.mount_prefix_offset;
	if (!gpak_is_valid_utf8_no_nul(prefix_ptr, r_out.header.mount_prefix_length)) {
		return false;
	}
	r_out.mount_prefix = String::utf8(reinterpret_cast<const char *>(prefix_ptr), static_cast<int>(r_out.header.mount_prefix_length));
	return true;
}

static bool _validate_single_entry(const GpakEntryRecord &p_entry, const ParsedGpakArchive &p_arch, String &r_path) {
	if ((p_entry.entry_flags & ~GPAK_ENTRY_FLAGS_KNOWN_MASK) != 0 || p_entry.reserved != 0) {
		return false;
	}
	if (p_entry.path_length == 0 || p_entry.path_length > GPAK_MAX_PATH_LENGTH) {
		return false;
	}
	uint64_t path_end = 0;
	if (!gpak_checked_add(p_entry.path_offset, static_cast<uint64_t>(p_entry.path_length), path_end) ||
			path_end > p_arch.footer.string_table_size) {
		return false;
	}

	const uint8_t *path_bytes = p_arch.string_table.ptr() + p_entry.path_offset;
	if (!gpak_validate_virtual_path_utf8(path_bytes, p_entry.path_length)) {
		return false;
	}
	if (p_entry.path_hash != gpak_fnv1a_64(path_bytes, p_entry.path_length)) {
		return false;
	}

	const bool is_tombstone = (p_entry.entry_flags & GPAK_ENTRY_FLAG_TOMBSTONE) != 0;
	const bool blob_ok = is_tombstone ? (p_entry.blob_index == GPAK_INVALID_INDEX) : (p_entry.blob_index < p_arch.header.blob_count);
	if (!blob_ok) {
		return false;
	}

	r_path = String::utf8(reinterpret_cast<const char *>(path_bytes), static_cast<int>(p_entry.path_length));
	return true;
}

static bool _decode_and_validate_entries(const uint8_t *p_toc_ptr, ParsedGpakArchive &r_out) {
	const uint64_t entry_count = r_out.header.entry_count;
	if (r_out.entries.resize(static_cast<int64_t>(entry_count)) != OK ||
			r_out.entry_paths.resize(static_cast<int64_t>(entry_count)) != OK) {
		return false;
	}
	const uint64_t entry_rel = r_out.footer.entry_table_offset - r_out.header.toc_offset;
	for (uint64_t i = 0; i < entry_count; i++) {
		GpakEntryRecord entry;
		gpak_decode_entry(p_toc_ptr + entry_rel + i * 32ULL, entry);
		String path;
		if (!_validate_single_entry(entry, r_out, path)) {
			return false;
		}
		r_out.entries.write[static_cast<int64_t>(i)] = entry;
		r_out.entry_paths.write[static_cast<int64_t>(i)] = path;
	}
	return true;
}

static bool _decode_and_validate_hash_table(const uint8_t *p_toc_ptr, ParsedGpakArchive &r_out) {
	const uint64_t bucket_count = r_out.footer.hash_bucket_count;
	const uint64_t entry_count = r_out.header.entry_count;
	if (r_out.hash_buckets.resize(static_cast<int64_t>(bucket_count)) != OK) {
		return false;
	}
	const uint64_t hash_rel = r_out.footer.hash_table_offset - r_out.header.toc_offset;
	for (uint64_t i = 0; i < bucket_count; i++) {
		GpakHashBucket bucket;
		gpak_decode_bucket(p_toc_ptr + hash_rel + i * 16ULL, bucket);
		if (bucket.reserved != 0 || (bucket.entry_index != GPAK_INVALID_INDEX && bucket.entry_index >= entry_count)) {
			return false;
		}
		r_out.hash_buckets.write[static_cast<int64_t>(i)] = bucket;
	}
	return true;
}

static bool _verify_hash_table_probes(const ParsedGpakArchive &p_arch) {
	const uint64_t entry_count = p_arch.header.entry_count;
	const uint64_t bucket_count = p_arch.footer.hash_bucket_count;
	if (entry_count == 0) {
		return true;
	}
	const uint64_t mask = bucket_count - 1ULL;
	for (uint64_t i = 0; i < entry_count; i++) {
		const GpakEntryRecord &e = p_arch.entries[static_cast<int64_t>(i)];
		uint64_t slot = e.path_hash & mask;
		bool found = false;
		for (uint64_t step = 0; step < bucket_count; step++) {
			const GpakHashBucket &b = p_arch.hash_buckets[static_cast<int64_t>(slot)];
			if (b.entry_index == GPAK_INVALID_INDEX) {
				break;
			}
			if (b.path_hash == e.path_hash && b.entry_index == i) {
				found = true;
				break;
			}
			slot = (slot + 1ULL) & mask;
		}
		if (!found) {
			return false;
		}
	}
	return true;
}

} // namespace

bool gpak_read_exact(const Ref<FileAccess> &p_f, uint8_t *p_dst, uint64_t p_len) {
	if (p_len == 0) {
		return true;
	}
	return p_f->get_buffer(p_dst, p_len) == p_len;
}

bool gpak_parse_and_validate(const Ref<FileAccess> &p_f, uint64_t p_offset, ParsedGpakArchive &r_out) {
	if (p_f.is_null()) {
		return false;
	}
	if (!_read_and_verify_header_footer(p_f, p_offset, r_out)) {
		return false;
	}
	Vector<uint8_t> toc_buf;
	if (!_read_and_verify_toc(p_f, p_offset, r_out, toc_buf)) {
		return false;
	}
	const uint8_t *toc_ptr = toc_buf.ptr();
	return _decode_and_validate_blobs(toc_ptr, r_out) &&
			_extract_string_table_and_prefix(toc_ptr, r_out) &&
			_decode_and_validate_entries(toc_ptr, r_out) &&
			_decode_and_validate_hash_table(toc_ptr, r_out) &&
			_verify_hash_table_probes(r_out);
}
