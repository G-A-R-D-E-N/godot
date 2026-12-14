/**************************************************************************/
/*  gpak_writer.cpp                                                       */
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

#include "gpak_writer.h"

#include "core/crypto/crypto_core.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/object/class_db.h"
#include "core/os/os.h"

#include <zstd.h>

#include <atomic>

namespace {

static std::atomic<uint64_t> g_gpak_staging_seq{ 0 };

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

static bool _write_zero_padding(const Ref<FileAccess> &p_f, uint64_t p_pad_bytes) {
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

} // namespace

void GpakWriter::_bind_methods() {
	ClassDB::bind_method(
			D_METHOD("open", "base_path", "max_chunk_bytes", "mount_prefix", "is_delta", "zstd_level"),
			&GpakWriter::open,
			DEFVAL(static_cast<int64_t>(GPAK_DEFAULT_CHUNK_BYTES)),
			DEFVAL(String()),
			DEFVAL(false),
			DEFVAL(3));
	ClassDB::bind_method(D_METHOD("add_bytes", "virtual_path", "data", "mode"), &GpakWriter::add_bytes, DEFVAL(COMPRESSION_ZSTD));
	ClassDB::bind_method(D_METHOD("add_file", "virtual_path", "source_file_path", "mode"), &GpakWriter::add_file, DEFVAL(COMPRESSION_ZSTD));
	ClassDB::bind_method(D_METHOD("add_tombstone", "virtual_path"), &GpakWriter::add_tombstone);
	ClassDB::bind_method(D_METHOD("flush_chunk"), &GpakWriter::flush_chunk);
	ClassDB::bind_method(D_METHOD("finish"), &GpakWriter::finish);
	ClassDB::bind_method(D_METHOD("abort"), &GpakWriter::abort);

	ClassDB::bind_method(D_METHOD("get_written_chunks"), &GpakWriter::get_written_chunks);
	ClassDB::bind_method(D_METHOD("get_entry_count"), &GpakWriter::get_entry_count);
	ClassDB::bind_method(D_METHOD("get_unique_blob_count"), &GpakWriter::get_unique_blob_count);
	ClassDB::bind_method(D_METHOD("get_dedup_bytes_saved"), &GpakWriter::get_dedup_bytes_saved);
	ClassDB::bind_method(D_METHOD("get_total_uncompressed_bytes"), &GpakWriter::get_total_uncompressed_bytes);
	ClassDB::bind_method(D_METHOD("get_total_compressed_bytes"), &GpakWriter::get_total_compressed_bytes);

	BIND_ENUM_CONSTANT(COMPRESSION_RAW);
	BIND_ENUM_CONSTANT(COMPRESSION_ZSTD);
}

String GpakWriter::_make_chunk_path(uint32_t p_index) const {
	if (max_chunk_bytes == 0 && p_index == 0) {
		return base_path;
	}
	String stem = base_path;
	String ext = ".gpak";
	if (stem.ends_with(".gpak")) {
		stem = stem.substr(0, stem.length() - 5);
	}
	return vformat("%s_%02d%s", stem, p_index + 1U, ext);
}

String GpakWriter::_make_unique_tmp_path(const String &p_chunk_path) const {
	const int64_t pid = OS::get_singleton() ? static_cast<int64_t>(OS::get_singleton()->get_process_id()) : 0;
	const uint64_t ticks = OS::get_singleton() ? OS::get_singleton()->get_ticks_usec() : 0;
	String candidate;
	do {
		const uint64_t seq = g_gpak_staging_seq.fetch_add(1ULL, std::memory_order_relaxed) + 1ULL;
		candidate = p_chunk_path + "." + itos(pid) + "." + itos(static_cast<int64_t>(ticks)) + "." + itos(static_cast<int64_t>(seq)) + ".tmp";
	} while (FileAccess::exists(candidate));
	return candidate;
}

uint64_t GpakWriter::_estimate_toc_bytes(uint64_t p_extra_blobs, uint64_t p_extra_entries, uint64_t p_extra_string_bytes) const {
	const uint64_t blobs = static_cast<uint64_t>(chunk_blobs.size()) + p_extra_blobs;
	const uint64_t entries = static_cast<uint64_t>(chunk_entries.size()) + p_extra_entries;
	const uint64_t strings = chunk_string_bytes + p_extra_string_bytes;
	const uint64_t buckets = _compute_hash_bucket_count(entries);
	return blobs * 64ULL + entries * 32ULL + strings + buckets * 16ULL + GPAK_FOOTER_SIZE;
}

void GpakWriter::_reset_chunk_state_locked() {
	chunk_file = Ref<FileAccess>();
	current_chunk_path = String();
	current_tmp_path = String();
	current_data_pos = 0;
	chunk_blobs.clear();
	chunk_entries.clear();
	chunk_path_to_entry.clear();
	chunk_dedup.clear();
	chunk_string_bytes = static_cast<uint64_t>(mount_prefix_utf8.length());
}

Error GpakWriter::_fail_chunk_locked(Error p_err) {
	if (sticky_error == OK) {
		sticky_error = p_err;
	}
	if (chunk_file.is_valid()) {
		chunk_file->close();
		chunk_file = Ref<FileAccess>();
	}
	if (!current_tmp_path.is_empty() && FileAccess::exists(current_tmp_path)) {
		DirAccess::remove_absolute(current_tmp_path);
	}
	_reset_chunk_state_locked();
	return sticky_error;
}

Error GpakWriter::_open_chunk_locked() {
	_reset_chunk_state_locked();

	current_chunk_path = _make_chunk_path(chunk_index);
	current_tmp_path = _make_unique_tmp_path(current_chunk_path);

	const String parent_dir = current_chunk_path.get_base_dir();
	if (!parent_dir.is_empty() && !DirAccess::dir_exists_absolute(parent_dir)) {
		const Error mk_err = DirAccess::make_dir_recursive_absolute(parent_dir);
		if (mk_err != OK && mk_err != ERR_ALREADY_EXISTS) {
			return _fail_chunk_locked(mk_err);
		}
	}

	Error err = OK;
	chunk_file = FileAccess::open(current_tmp_path, FileAccess::WRITE | FileAccess::SKIP_PACK, &err);
	if (err != OK || chunk_file.is_null()) {
		return _fail_chunk_locked(err != OK ? err : ERR_CANT_CREATE);
	}

	GpakHeader provisional;
	provisional.magic = GPAK_HEADER_MAGIC;
	provisional.version = GPAK_FORMAT_VERSION_V1;
	provisional.header_size = GPAK_HEADER_SIZE;
	provisional.flags = 0;
	provisional.chunk_index = chunk_index;

	uint8_t header_buf[GPAK_HEADER_SIZE];
	gpak_encode_header(provisional, header_buf);
	if (!chunk_file->store_buffer(header_buf, GPAK_HEADER_SIZE)) {
		return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
	}

	current_data_pos = GPAK_HEADER_SIZE;
	return OK;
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
	if (hash_bucket_count > 0) {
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
	if (!_write_zero_padding(chunk_file, aligned_toc - current_data_pos)) {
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
	chunk_file = Ref<FileAccess>();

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

void GpakWriter::_abort_locked() {
	if (chunk_file.is_valid()) {
		chunk_file->close();
		chunk_file = Ref<FileAccess>();
	}
	if (!current_tmp_path.is_empty() && FileAccess::exists(current_tmp_path)) {
		DirAccess::remove_absolute(current_tmp_path);
	}
	_reset_chunk_state_locked();
	if (cctx != nullptr) {
		ZSTD_freeCCtx(cctx);
		cctx = nullptr;
	}
	opened = false;
}

Error GpakWriter::open(const String &p_base_path, int64_t p_max_chunk_bytes, const String &p_mount_prefix, bool p_is_delta, int p_zstd_level) {
	MutexLock lock(mutex);

	if (opened) {
		_abort_locked();
	}

	if (p_base_path.is_empty() || p_max_chunk_bytes < 0) {
		return ERR_INVALID_PARAMETER;
	}
	const uint64_t chunk_limit = static_cast<uint64_t>(p_max_chunk_bytes);
	if (chunk_limit != 0 && chunk_limit < GPAK_MIN_CHUNK_BYTES) {
		return ERR_INVALID_PARAMETER;
	}

	const CharString prefix_utf8 = p_mount_prefix.utf8();
	if (prefix_utf8.length() > 0 && !gpak_is_valid_utf8_no_nul(reinterpret_cast<const uint8_t *>(prefix_utf8.get_data()), static_cast<size_t>(prefix_utf8.length()))) {
		return ERR_INVALID_PARAMETER;
	}

	base_path = p_base_path;
	max_chunk_bytes = chunk_limit;
	mount_prefix = p_mount_prefix;
	mount_prefix_utf8 = prefix_utf8;
	is_delta = p_is_delta;
	zstd_level = p_zstd_level;
	sticky_error = OK;

	chunk_index = 0;
	written_chunks.clear();
	total_entries = 0;
	total_unique_blobs = 0;
	total_dedup_bytes_saved = 0;
	total_uncompressed_bytes = 0;
	total_compressed_bytes = 0;

	if (cctx == nullptr) {
		cctx = ZSTD_createCCtx();
		if (cctx == nullptr) {
			return ERR_OUT_OF_MEMORY;
		}
	}

	const Error err = _open_chunk_locked();
	if (err != OK) {
		_abort_locked();
		return err;
	}

	opened = true;
	return OK;
}

Error GpakWriter::_write_new_blob_locked(const BlobKey &p_key, const uint8_t *p_data, uint64_t p_size, CompressionMode p_mode, size_t p_path_len, uint32_t &r_blob_index) {
	Vector<uint8_t> compressed_buf;
	const uint8_t *store_ptr = p_data;
	uint64_t store_size = p_size;
	uint8_t codec = GPAK_CODEC_RAW;

	if (p_mode == COMPRESSION_ZSTD && p_size >= GPAK_ZSTD_MIN_COMPRESS_SIZE) {
		const size_t bound = ZSTD_compressBound(static_cast<size_t>(p_size));
		if (!ZSTD_isError(bound) && compressed_buf.resize(static_cast<int64_t>(bound)) == OK) {
			const size_t csize = ZSTD_compressCCtx(cctx, compressed_buf.ptrw(), bound, p_data, static_cast<size_t>(p_size), zstd_level);
			if (!ZSTD_isError(csize) && static_cast<uint64_t>(csize) < p_size) {
				store_ptr = compressed_buf.ptr();
				store_size = static_cast<uint64_t>(csize);
				codec = GPAK_CODEC_ZSTD;
			}
		}
	}

	const uint64_t aligned_pos = gpak_align_up_8(current_data_pos);
	const uint64_t projected_toc = _estimate_toc_bytes(1ULL, 1ULL, p_path_len);
	uint64_t projected_total = 0;
	const bool overflowed = !gpak_checked_add(aligned_pos, store_size, projected_total) ||
			!gpak_checked_add(projected_total, projected_toc, projected_total);

	if (max_chunk_bytes > 0 && !chunk_entries.is_empty() && (overflowed || projected_total > max_chunk_bytes)) {
		const Error commit_err = _commit_chunk_locked();
		if (commit_err != OK) {
			return commit_err;
		}
		const Error open_err = _open_chunk_locked();
		if (open_err != OK) {
			return open_err;
		}
	}

	uint64_t data_offset = GPAK_HEADER_SIZE;
	uint32_t payload_crc = 0;
	if (p_size > 0) {
		const uint64_t aligned = gpak_align_up_8(current_data_pos);
		if (!_write_zero_padding(chunk_file, aligned - current_data_pos)) {
			return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
		}
		current_data_pos = aligned;
		data_offset = current_data_pos;

		if (!chunk_file->store_buffer(store_ptr, store_size)) {
			return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
		}
		current_data_pos += store_size;
		payload_crc = gpak_crc32(store_ptr, static_cast<size_t>(store_size));
	}

	GpakBlobRecord blob;
	memcpy(blob.content_sha256, p_key.sha256, 32);
	blob.data_offset = data_offset;
	blob.compressed_size = store_size;
	blob.uncompressed_size = p_size;
	blob.codec = codec;
	blob.blob_flags = 0;
	blob.reserved = 0;
	blob.payload_crc32 = payload_crc;

	r_blob_index = static_cast<uint32_t>(chunk_blobs.size());
	chunk_blobs.push_back(blob);
	chunk_dedup[p_key] = r_blob_index;

	total_unique_blobs++;
	total_uncompressed_bytes += p_size;
	total_compressed_bytes += store_size;
	return OK;
}

Error GpakWriter::_add_raw_bytes_locked(const String &p_virtual_path, const uint8_t *p_data, uint64_t p_size, CompressionMode p_mode) {
	if (!opened) {
		return ERR_UNCONFIGURED;
	}
	if (sticky_error != OK) {
		return sticky_error;
	}
	if (p_mode != COMPRESSION_RAW && p_mode != COMPRESSION_ZSTD) {
		return ERR_INVALID_PARAMETER;
	}

	const CharString path_utf8 = p_virtual_path.utf8();
	const uint8_t *path_bytes = reinterpret_cast<const uint8_t *>(path_utf8.get_data());
	const size_t path_len = static_cast<size_t>(path_utf8.length());
	if (!gpak_validate_virtual_path_utf8(path_bytes, path_len)) {
		return ERR_INVALID_PARAMETER;
	}

	if (chunk_file.is_null()) {
		const Error open_err = _open_chunk_locked();
		if (open_err != OK) {
			return open_err;
		}
	}

	BlobKey key;
	key.uncompressed_size = p_size;
	CryptoCore::SHA256Context sha;
	if (sha.start() != OK || (p_size > 0 && sha.update(p_data, static_cast<size_t>(p_size)) != OK) || sha.finish(key.sha256) != OK) {
		return FAILED;
	}

	uint32_t blob_index = GPAK_INVALID_INDEX;
	const HashMap<BlobKey, uint32_t, BlobKeyHasher>::ConstIterator dedup_it = chunk_dedup.find(key);
	if (dedup_it) {
		blob_index = dedup_it->value;
		total_dedup_bytes_saved += p_size;
		total_uncompressed_bytes += p_size;
	} else {
		const Error blob_err = _write_new_blob_locked(key, p_data, p_size, p_mode, path_len, blob_index);
		if (blob_err != OK) {
			return blob_err;
		}
	}

	const uint64_t path_hash = gpak_fnv1a_64(path_bytes, path_len);
	HashMap<String, uint32_t>::Iterator existing = chunk_path_to_entry.find(p_virtual_path);
	if (existing) {
		PendingEntry &pe = chunk_entries.write[static_cast<int64_t>(existing->value)];
		pe.blob_index = blob_index;
		pe.entry_flags = 0;
	} else {
		PendingEntry pe;
		pe.path = p_virtual_path;
		pe.path_utf8 = path_utf8;
		pe.path_hash = path_hash;
		pe.blob_index = blob_index;
		pe.entry_flags = 0;

		const uint32_t entry_idx = static_cast<uint32_t>(chunk_entries.size());
		chunk_entries.push_back(pe);
		chunk_path_to_entry[p_virtual_path] = entry_idx;
		chunk_string_bytes += path_len;
		total_entries++;
	}
	return OK;
}

Error GpakWriter::add_bytes(const String &p_virtual_path, const PackedByteArray &p_data, CompressionMode p_mode) {
	MutexLock lock(mutex);
	return _add_raw_bytes_locked(p_virtual_path, p_data.ptr(), static_cast<uint64_t>(p_data.size()), p_mode);
}

Error GpakWriter::add_file(const String &p_virtual_path, const String &p_source_file_path, CompressionMode p_mode) {
	Error err = OK;
	Ref<FileAccess> src = FileAccess::open(p_source_file_path, FileAccess::READ | FileAccess::SKIP_PACK, &err);
	if (err != OK || src.is_null()) {
		return err != OK ? err : ERR_FILE_NOT_FOUND;
	}

	const uint64_t len = src->get_length();
	Vector<uint8_t> data;
	if (len > 0) {
		if (data.resize(static_cast<int64_t>(len)) != OK) {
			return ERR_OUT_OF_MEMORY;
		}
		if (src->get_buffer(data.ptrw(), len) != len) {
			return ERR_FILE_CANT_READ;
		}
	}
	src->close();

	MutexLock lock(mutex);
	return _add_raw_bytes_locked(p_virtual_path, data.ptr(), len, p_mode);
}

Error GpakWriter::add_tombstone(const String &p_virtual_path) {
	MutexLock lock(mutex);
	if (!opened) {
		return ERR_UNCONFIGURED;
	}
	if (sticky_error != OK) {
		return sticky_error;
	}
	if (!is_delta) {
		return ERR_INVALID_PARAMETER;
	}

	const CharString path_utf8 = p_virtual_path.utf8();
	const uint8_t *path_bytes = reinterpret_cast<const uint8_t *>(path_utf8.get_data());
	const size_t path_len = static_cast<size_t>(path_utf8.length());
	if (!gpak_validate_virtual_path_utf8(path_bytes, path_len)) {
		return ERR_INVALID_PARAMETER;
	}

	if (chunk_file.is_null()) {
		const Error open_err = _open_chunk_locked();
		if (open_err != OK) {
			return open_err;
		}
	}

	const uint64_t path_hash = gpak_fnv1a_64(path_bytes, path_len);
	HashMap<String, uint32_t>::Iterator existing = chunk_path_to_entry.find(p_virtual_path);
	if (existing) {
		PendingEntry &pe = chunk_entries.write[static_cast<int64_t>(existing->value)];
		pe.blob_index = GPAK_INVALID_INDEX;
		pe.entry_flags = GPAK_ENTRY_FLAG_TOMBSTONE;
	} else {
		PendingEntry pe;
		pe.path = p_virtual_path;
		pe.path_utf8 = path_utf8;
		pe.path_hash = path_hash;
		pe.blob_index = GPAK_INVALID_INDEX;
		pe.entry_flags = GPAK_ENTRY_FLAG_TOMBSTONE;

		const uint32_t entry_idx = static_cast<uint32_t>(chunk_entries.size());
		chunk_entries.push_back(pe);
		chunk_path_to_entry[p_virtual_path] = entry_idx;
		chunk_string_bytes += path_len;
		total_entries++;
	}
	return OK;
}

Error GpakWriter::flush_chunk() {
	MutexLock lock(mutex);
	if (!opened) {
		return ERR_UNCONFIGURED;
	}
	if (sticky_error != OK) {
		return sticky_error;
	}
	if (chunk_file.is_null() || chunk_entries.is_empty()) {
		return OK;
	}
	return _commit_chunk_locked();
}

Error GpakWriter::finish() {
	MutexLock lock(mutex);
	if (!opened) {
		return ERR_UNCONFIGURED;
	}

	Error err = sticky_error;
	if (err == OK && chunk_file.is_valid() && (!chunk_entries.is_empty() || written_chunks.is_empty())) {
		err = _commit_chunk_locked();
	} else if (chunk_file.is_valid()) {
		chunk_file->close();
		chunk_file = Ref<FileAccess>();
		if (!current_tmp_path.is_empty() && FileAccess::exists(current_tmp_path)) {
			DirAccess::remove_absolute(current_tmp_path);
		}
		_reset_chunk_state_locked();
	}

	if (cctx != nullptr) {
		ZSTD_freeCCtx(cctx);
		cctx = nullptr;
	}
	opened = false;
	return err != OK ? err : sticky_error;
}

void GpakWriter::abort() {
	MutexLock lock(mutex);
	_abort_locked();
}

PackedStringArray GpakWriter::get_written_chunks() const {
	MutexLock lock(mutex);
	return written_chunks;
}

uint64_t GpakWriter::get_entry_count() const {
	MutexLock lock(mutex);
	return total_entries;
}

uint64_t GpakWriter::get_unique_blob_count() const {
	MutexLock lock(mutex);
	return total_unique_blobs;
}

uint64_t GpakWriter::get_dedup_bytes_saved() const {
	MutexLock lock(mutex);
	return total_dedup_bytes_saved;
}

uint64_t GpakWriter::get_total_uncompressed_bytes() const {
	MutexLock lock(mutex);
	return total_uncompressed_bytes;
}

uint64_t GpakWriter::get_total_compressed_bytes() const {
	MutexLock lock(mutex);
	return total_compressed_bytes;
}

GpakWriter::~GpakWriter() {
	abort();
}
