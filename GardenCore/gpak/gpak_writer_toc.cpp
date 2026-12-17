/**************************************************************************/
/*  gpak_writer_toc.cpp                                                   */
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

#include "gpak_writer_toc.h"

#include "core/crypto/crypto_core.h"
#include "core/io/dir_access.h"
#include "GardenCore/gpak/gpak_writer.h"

#include <zstd.h>

#include <cstring>
#include <utility>

namespace {

static uint64_t _next_pow2_u64(uint64_t p_v) {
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

static uint64_t _compute_hash_bucket_count(uint64_t p_entry_count) {
	if (p_entry_count == 0) {
		return 0;
	}
	uint64_t doubled = 0;
	if (!gpak_checked_mul(p_entry_count, 2ULL, doubled)) {
		return 0;
	}
	return _next_pow2_u64(MAX(16ULL, doubled));
}

} // namespace

bool gpak_write_zero_padding(const Ref<FileAccess> &p_f, uint64_t p_pad_bytes) {
	static const uint8_t zeros[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	while (p_pad_bytes > 0) {
		const uint64_t n = MIN(p_pad_bytes, 8ULL);
		if (!p_f->store_buffer(zeros, n)) {
			return false;
		}
		p_pad_bytes -= n;
	}
	return true;
}

uint64_t GpakWriter::_estimate_toc_bytes(uint64_t p_extra_blobs, uint64_t p_extra_entries, uint64_t p_extra_string_bytes) const {
	const uint64_t blobs = static_cast<uint64_t>(chunk_blobs.size()) + p_extra_blobs;
	const uint64_t entries = static_cast<uint64_t>(chunk_entries.size()) + p_extra_entries;
	const uint64_t strings = chunk_string_bytes + p_extra_string_bytes;
	const uint64_t buckets = _compute_hash_bucket_count(entries);
	return blobs * 64ULL + entries * 32ULL + strings + buckets * 16ULL + GPAK_FOOTER_SIZE;
}

Error GpakWriter::_build_toc_locked(Vector<uint8_t> &r_string_table, Vector<GpakEntryRecord> &r_entries, Vector<GpakHashBucket> &r_buckets) const {
	const uint64_t entry_count = static_cast<uint64_t>(chunk_entries.size());
	const uint32_t mount_prefix_length = static_cast<uint32_t>(mount_prefix_utf8.length());

	uint64_t total_str_size = mount_prefix_length;
	for (int64_t i = 0; i < chunk_entries.size(); i++) {
		total_str_size += static_cast<uint64_t>(chunk_entries[i].path_utf8.length());
	}
	if (r_string_table.resize(static_cast<int64_t>(total_str_size)) != OK ||
			r_entries.resize(chunk_entries.size()) != OK) {
		return ERR_OUT_OF_MEMORY;
	}

	uint64_t str_cursor = 0;
	if (mount_prefix_length > 0) {
		memcpy(r_string_table.ptrw(), mount_prefix_utf8.get_data(), mount_prefix_length);
		str_cursor += mount_prefix_length;
	}

	for (int64_t i = 0; i < chunk_entries.size(); i++) {
		const PendingEntry &pe = chunk_entries[i];
		const uint32_t plen = static_cast<uint32_t>(pe.path_utf8.length());
		memcpy(r_string_table.ptrw() + str_cursor, pe.path_utf8.get_data(), plen);

		GpakEntryRecord rec;
		rec.path_hash = pe.path_hash;
		rec.path_offset = str_cursor;
		rec.path_length = plen;
		rec.blob_index = pe.blob_index;
		rec.entry_flags = pe.entry_flags;
		rec.reserved = 0;
		r_entries.write[i] = rec;
		str_cursor += plen;
	}

	const uint64_t hash_bucket_count = _compute_hash_bucket_count(entry_count);
	if (r_buckets.resize(static_cast<int64_t>(hash_bucket_count)) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	if (hash_bucket_count == 0) {
		return OK;
	}

	const uint64_t mask = hash_bucket_count - 1ULL;
	for (uint64_t i = 0; i < entry_count; i++) {
		const uint64_t h = r_entries[static_cast<int64_t>(i)].path_hash;
		uint64_t slot = h & mask;
		while (r_buckets[static_cast<int64_t>(slot)].entry_index != GPAK_INVALID_INDEX) {
			slot = (slot + 1ULL) & mask;
		}
		r_buckets.write[static_cast<int64_t>(slot)].path_hash = h;
		r_buckets.write[static_cast<int64_t>(slot)].entry_index = static_cast<uint32_t>(i);
		r_buckets.write[static_cast<int64_t>(slot)].reserved = 0;
	}
	return OK;
}

Error GpakWriter::_write_toc_and_footer_locked(uint64_t p_blob_table_offset, const Vector<uint8_t> &p_string_table, const Vector<GpakEntryRecord> &p_entries, const Vector<GpakHashBucket> &p_buckets, uint64_t &r_footer_offset) {
	uint32_t toc_crc = 0;
	uint8_t blob_buf[64];
	for (int64_t i = 0; i < chunk_blobs.size(); i++) {
		gpak_encode_blob(chunk_blobs[i], blob_buf);
		if (!chunk_file->store_buffer(blob_buf, 64)) {
			return ERR_FILE_CANT_WRITE;
		}
		toc_crc = gpak_crc32_update(toc_crc, blob_buf, 64);
	}

	uint8_t entry_buf[32];
	for (int64_t i = 0; i < p_entries.size(); i++) {
		gpak_encode_entry(p_entries[i], entry_buf);
		if (!chunk_file->store_buffer(entry_buf, 32)) {
			return ERR_FILE_CANT_WRITE;
		}
		toc_crc = gpak_crc32_update(toc_crc, entry_buf, 32);
	}

	const uint64_t str_size = static_cast<uint64_t>(p_string_table.size());
	if (str_size > 0) {
		if (!chunk_file->store_buffer(p_string_table.ptr(), str_size)) {
			return ERR_FILE_CANT_WRITE;
		}
		toc_crc = gpak_crc32_update(toc_crc, p_string_table.ptr(), static_cast<size_t>(str_size));
	}

	uint8_t bucket_buf[16];
	for (int64_t i = 0; i < p_buckets.size(); i++) {
		gpak_encode_bucket(p_buckets[i], bucket_buf);
		if (!chunk_file->store_buffer(bucket_buf, 16)) {
			return ERR_FILE_CANT_WRITE;
		}
		toc_crc = gpak_crc32_update(toc_crc, bucket_buf, 16);
	}

	const uint64_t entry_table_offset = p_blob_table_offset + static_cast<uint64_t>(chunk_blobs.size()) * 64ULL;
	const uint64_t string_table_offset = entry_table_offset + static_cast<uint64_t>(p_entries.size()) * 32ULL;
	const uint64_t hash_table_offset = string_table_offset + str_size;
	const uint64_t hash_bucket_count = static_cast<uint64_t>(p_buckets.size());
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
	return chunk_file->store_buffer(footer_buf, GPAK_FOOTER_SIZE) ? OK : ERR_FILE_CANT_WRITE;
}

Error GpakWriter::_commit_chunk_locked() {
	if (chunk_file.is_null()) {
		return ERR_UNCONFIGURED;
	}

	const uint64_t aligned_toc = gpak_align_up_8(current_data_pos);
	if (!gpak_write_zero_padding(chunk_file, aligned_toc - current_data_pos)) {
		return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
	}
	current_data_pos = aligned_toc;

	const uint64_t blob_count = static_cast<uint64_t>(chunk_blobs.size());
	const uint64_t entry_count = static_cast<uint64_t>(chunk_entries.size());
	if (blob_count >= GPAK_INVALID_INDEX || entry_count >= GPAK_INVALID_INDEX) {
		return _fail_chunk_locked(ERR_OUT_OF_MEMORY);
	}

	Vector<uint8_t> string_table;
	Vector<GpakEntryRecord> entry_records;
	Vector<GpakHashBucket> buckets;
	const Error build_err = _build_toc_locked(string_table, entry_records, buckets);
	if (build_err != OK) {
		return _fail_chunk_locked(build_err);
	}

	uint64_t footer_offset = 0;
	const Error write_err = _write_toc_and_footer_locked(current_data_pos, string_table, entry_records, buckets, footer_offset);
	if (write_err != OK) {
		return _fail_chunk_locked(write_err);
	}
	if (chunk_file->get_error() != OK) {
		return _fail_chunk_locked(chunk_file->get_error());
	}

	GpakHeader header;
	header.magic = GPAK_HEADER_MAGIC;
	header.version = GPAK_FORMAT_VERSION_V1;
	header.header_size = GPAK_HEADER_SIZE;
	header.flags = GPAK_HEADER_FLAG_FINALIZED | (is_delta ? GPAK_HEADER_FLAG_DELTA : 0U);
	header.chunk_index = chunk_index;
	header.footer_offset = footer_offset;
	header.toc_offset = current_data_pos;
	header.blob_count = blob_count;
	header.entry_count = entry_count;
	header.mount_prefix_offset = 0;
	header.mount_prefix_length = static_cast<uint32_t>(mount_prefix_utf8.length());
	header.reserved = 0;

	uint8_t header_buf[GPAK_HEADER_SIZE];
	gpak_encode_header(header, header_buf);
	chunk_file->seek(0);
	if (!chunk_file->store_buffer(header_buf, GPAK_HEADER_SIZE) || chunk_file->get_error() != OK) {
		return _fail_chunk_locked(chunk_file->get_error() != OK ? chunk_file->get_error() : ERR_FILE_CANT_WRITE);
	}

	chunk_file->flush();
	const Error flush_err = chunk_file->get_error();
	if (flush_err != OK) {
		return _fail_chunk_locked(flush_err);
	}

	chunk_file->close();
	const Error close_err = chunk_file->get_error();
	chunk_file = Ref<FileAccess>();
	if (close_err != OK) {
		return _fail_chunk_locked(close_err);
	}

	const uint64_t expected_size = footer_offset + GPAK_FOOTER_SIZE;
	const int64_t actual_size = FileAccess::get_size(current_tmp_path);
	if (actual_size < 0 || static_cast<uint64_t>(actual_size) != expected_size) {
		return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
	}

	const String tmp_path = current_tmp_path;
	const String final_path = current_chunk_path;
	const Error rename_err = DirAccess::rename_absolute(tmp_path, final_path);
	if (rename_err != OK) {
		return _fail_chunk_locked(rename_err);
	}

	written_chunks.push_back(final_path);
	chunk_index++;
	_reset_chunk_state_locked();
	return OK;
}

Error GpakWriter::prepare_blob_bytes(const String &p_virtual_path, std::vector<uint8_t> &&p_data, CompressionMode p_mode, int p_zstd_level, PreparedBlob &r_out) {
	if (p_mode != COMPRESSION_RAW && p_mode != COMPRESSION_ZSTD) {
		return ERR_INVALID_PARAMETER;
	}
	const CharString path_utf8 = p_virtual_path.utf8();
	const uint8_t *path_bytes = reinterpret_cast<const uint8_t *>(path_utf8.get_data());
	const size_t path_len = static_cast<size_t>(path_utf8.length());
	if (!gpak_validate_virtual_path_utf8(path_bytes, path_len)) {
		return ERR_INVALID_PARAMETER;
	}

	const uint64_t p_size = static_cast<uint64_t>(p_data.size());
	const uint8_t *raw_ptr = p_data.empty() ? nullptr : p_data.data();

	r_out.virtual_path = p_virtual_path;
	r_out.path_utf8 = path_utf8;
	r_out.path_hash = gpak_fnv1a_64(path_bytes, path_len);
	r_out.uncompressed_size = p_size;
	r_out.codec = GPAK_CODEC_RAW;
	r_out.store_bytes.clear();

	CryptoCore::SHA256Context sha;
	if (sha.start() != OK || (p_size > 0 && sha.update(raw_ptr, static_cast<size_t>(p_size)) != OK) || sha.finish(r_out.sha256) != OK) {
		return FAILED;
	}
	if (p_size == 0) {
		r_out.payload_crc32 = 0;
		return OK;
	}

	bool compressed = false;
	if (p_mode == COMPRESSION_ZSTD && p_size >= GPAK_ZSTD_MIN_COMPRESS_SIZE) {
		thread_local struct BatchZstdCtx {
			ZSTD_CCtx *cctx = nullptr;
			~BatchZstdCtx() {
				if (cctx != nullptr) {
					ZSTD_freeCCtx(cctx);
				}
			}
		} tls_ctx;
		if (tls_ctx.cctx == nullptr) {
			tls_ctx.cctx = ZSTD_createCCtx();
		}
		const size_t bound = ZSTD_compressBound(static_cast<size_t>(p_size));
		if (tls_ctx.cctx != nullptr && !ZSTD_isError(bound)) {
			r_out.store_bytes.resize(bound);
			const size_t csize = ZSTD_compressCCtx(tls_ctx.cctx, r_out.store_bytes.data(), bound, raw_ptr, static_cast<size_t>(p_size), p_zstd_level);
			if (!ZSTD_isError(csize) && static_cast<uint64_t>(csize) < p_size) {
				r_out.store_bytes.resize(csize);
				r_out.codec = GPAK_CODEC_ZSTD;
				compressed = true;
			}
		}
	}
	if (!compressed) {
		r_out.store_bytes = std::move(p_data);
		r_out.codec = GPAK_CODEC_RAW;
	}
	r_out.payload_crc32 = gpak_crc32(r_out.store_bytes.data(), r_out.store_bytes.size());
	return OK;
}

Error GpakWriter::add_prepared_blob(const PreparedBlob &p_blob, bool p_has_expected_session, uint64_t p_expected_session_id) {
	MutexLock lock(mutex);
	const Error state_err = _ensure_active_chunk_locked(p_has_expected_session, p_expected_session_id);
	if (state_err != OK) {
		return state_err;
	}
	BlobKey key;
	memcpy(key.sha256, p_blob.sha256, 32);
	key.uncompressed_size = p_blob.uncompressed_size;
	if (_try_dedup_locked(key, p_blob.virtual_path, p_blob.path_utf8, p_blob.path_hash)) {
		return OK;
	}
	uint32_t blob_index = GPAK_INVALID_INDEX;
	const uint8_t *store_ptr = p_blob.store_bytes.empty() ? nullptr : p_blob.store_bytes.data();
	const Error blob_err = _write_prepared_blob_locked(
			key,
			store_ptr,
			static_cast<uint64_t>(p_blob.store_bytes.size()),
			p_blob.uncompressed_size,
			p_blob.codec,
			p_blob.payload_crc32,
			static_cast<size_t>(p_blob.path_utf8.length()),
			blob_index);
	if (blob_err != OK) {
		return blob_err;
	}
	_record_entry_locked(p_blob.virtual_path, p_blob.path_utf8, p_blob.path_hash, blob_index);
	return OK;
}

uint64_t GpakWriter::get_session_id() const {
	MutexLock lock(mutex);
	return session_id;
}

int GpakWriter::get_zstd_level() const {
	MutexLock lock(mutex);
	return zstd_level;
}

String GpakWriter::get_mount_prefix() const {
	MutexLock lock(mutex);
	return mount_prefix;
}

bool GpakWriter::is_opened() const {
	MutexLock lock(mutex);
	return opened && sticky_error == OK;
}
