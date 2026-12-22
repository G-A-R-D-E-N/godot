/**************************************************************************/
/*  compat_gpak_writer.cpp                                                */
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

#include "GardenCore/gpak/gpak_writer.h"
#include "GardenCore/gpak/gpak_writer_core.h"
#include "core/crypto/crypto_core.h"
#include "core/io/dir_access.h"
#include "core/os/os.h"

#include <zstd.h>

#include <atomic>
#include <cstring>
#include <iomanip>
#include <new>
#include <sstream>
#include <vector>

namespace {

std::atomic<uint64_t> g_gpak_staging_seq{ 0 };

bool file_access_write_cb(void *p_ctx, const uint8_t *p_data, uint64_t p_size) {
	return static_cast<FileAccess *>(p_ctx)->store_buffer(p_data, p_size);
}

} // namespace

String GpakWriter::_make_chunk_path(uint32_t p_index) const {
	if (max_chunk_bytes == 0 && p_index == 0) {
		return base_path;
	}
	String stem = base_path;
	if (stem.ends_with(".gpak")) {
		stem = stem.substr(0, stem.length() - 5);
	}
	std::ostringstream oss;
	oss << stem.std_string() << "_" << std::setw(2) << std::setfill('0') << (p_index + 1U) << ".gpak";
	return String(oss.str());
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
	provisional.chunk_index = chunk_index;

	uint8_t header_buf[GPAK_HEADER_SIZE];
	gpak_encode_header(provisional, header_buf);
	if (!chunk_file->store_buffer(header_buf, GPAK_HEADER_SIZE)) {
		return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
	}

	current_data_pos = GPAK_HEADER_SIZE;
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
	opened = false;
	session_id++;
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

	const Error err = _open_chunk_locked();
	if (err != OK) {
		_abort_locked();
		return err;
	}
	session_id++;
	opened = true;
	return OK;
}

Error GpakWriter::_commit_chunk_locked() {
	if (chunk_file.is_null()) {
		return ERR_UNCONFIGURED;
	}
	const uint64_t aligned_toc = gpak_align_up_8(current_data_pos);
	if (!gpak_write_zero_padding_stream(&file_access_write_cb, chunk_file.ptr(), aligned_toc - current_data_pos)) {
		return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
	}
	current_data_pos = aligned_toc;

	const uint64_t blob_count = static_cast<uint64_t>(chunk_blobs.size());
	const uint64_t entry_count = static_cast<uint64_t>(chunk_entries.size());
	if (blob_count >= GPAK_INVALID_INDEX || entry_count >= GPAK_INVALID_INDEX) {
		return _fail_chunk_locked(ERR_OUT_OF_MEMORY);
	}

	std::vector<GpakTocEntryInput> inputs;
	std::vector<uint8_t> string_table;
	std::vector<GpakEntryRecord> entry_records;
	std::vector<GpakHashBucket> buckets;
	const uint32_t prefix_len = static_cast<uint32_t>(mount_prefix_utf8.length());
	uint64_t total_str_size = 0;
	const uint64_t bucket_count = gpak_compute_hash_bucket_count(entry_count);
	try {
		inputs.reserve(chunk_entries.size());
		for (const PendingEntry &pe : chunk_entries) {
			inputs.push_back(GpakTocEntryInput{
					reinterpret_cast<const uint8_t *>(pe.path_utf8.get_data()),
					static_cast<uint32_t>(pe.path_utf8.length()),
					pe.path_hash,
					pe.blob_index,
					pe.entry_flags,
			});
		}
		if (!gpak_compute_toc_string_size(prefix_len, inputs.data(), inputs.size(), total_str_size)) {
			return _fail_chunk_locked(ERR_OUT_OF_MEMORY);
		}
		if (entry_count > 0 && bucket_count == 0) {
			return _fail_chunk_locked(ERR_OUT_OF_MEMORY);
		}
		if (total_str_size > static_cast<uint64_t>(SIZE_MAX) || bucket_count > static_cast<uint64_t>(SIZE_MAX)) {
			return _fail_chunk_locked(ERR_OUT_OF_MEMORY);
		}
		string_table.resize(static_cast<size_t>(total_str_size));
		entry_records.resize(chunk_entries.size());
		buckets.resize(static_cast<size_t>(bucket_count));
	} catch (const std::bad_alloc &) {
		return _fail_chunk_locked(ERR_OUT_OF_MEMORY);
	}
	const GpakTocInput toc_input{
		reinterpret_cast<const uint8_t *>(mount_prefix_utf8.get_data()),
		prefix_len,
		inputs.data(),
		inputs.size(),
	};
	const GpakTocBuffers toc_buffers{
		string_table.empty() ? nullptr : string_table.data(),
		string_table.size(),
		entry_records.empty() ? nullptr : entry_records.data(),
		entry_records.size(),
		buckets.empty() ? nullptr : buckets.data(),
		buckets.size(),
	};
	if (!gpak_build_toc_tables(toc_input, toc_buffers)) {
		return _fail_chunk_locked(ERR_OUT_OF_MEMORY);
	}

	const GpakTocTables tables{
		chunk_blobs.data(),
		chunk_blobs.size(),
		entry_records.data(),
		entry_records.size(),
		string_table.data(),
		string_table.size(),
		buckets.data(),
		buckets.size(),
	};
	uint64_t footer_offset = 0;
	if (!gpak_write_toc_and_footer(&file_access_write_cb, chunk_file.ptr(), current_data_pos, tables, footer_offset)) {
		return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
	}
	if (chunk_file->get_error() != OK) {
		return _fail_chunk_locked(chunk_file->get_error());
	}

	const GpakFinalizedHeaderParams hdr_params{
		chunk_index,
		is_delta,
		current_data_pos,
		footer_offset,
		blob_count,
		entry_count,
		static_cast<uint32_t>(mount_prefix_utf8.length()),
	};
	const GpakHeader header = gpak_make_finalized_header(hdr_params);

	uint8_t header_buf[GPAK_HEADER_SIZE];
	gpak_encode_header(header, header_buf);
	chunk_file->seek(0);
	if (!chunk_file->store_buffer(header_buf, GPAK_HEADER_SIZE) || chunk_file->get_error() != OK) {
		return _fail_chunk_locked(chunk_file->get_error() != OK ? chunk_file->get_error() : ERR_FILE_CANT_WRITE);
	}
	chunk_file->flush();
	if (chunk_file->get_error() != OK) {
		return _fail_chunk_locked(chunk_file->get_error());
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
	const Error rename_err = DirAccess::rename_absolute(current_tmp_path, current_chunk_path);
	if (rename_err != OK) {
		return _fail_chunk_locked(rename_err);
	}
	written_chunks.push_back(current_chunk_path);
	chunk_index++;
	_reset_chunk_state_locked();
	return OK;
}

void GpakWriter::_record_entry_locked(const String &p_virtual_path, const CharString &p_path_utf8, uint64_t p_path_hash, uint32_t p_blob_index) {
	auto existing = chunk_path_to_entry.find(p_virtual_path);
	if (existing != chunk_path_to_entry.end()) {
		PendingEntry &pe = chunk_entries[static_cast<size_t>(existing->second)];
		pe.blob_index = p_blob_index;
		pe.entry_flags = 0;
	} else {
		PendingEntry pe;
		pe.path = p_virtual_path;
		pe.path_utf8 = p_path_utf8;
		pe.path_hash = p_path_hash;
		pe.blob_index = p_blob_index;
		pe.entry_flags = 0;
		const uint32_t entry_idx = static_cast<uint32_t>(chunk_entries.size());
		chunk_entries.push_back(std::move(pe));
		chunk_path_to_entry.emplace(p_virtual_path, entry_idx);
		chunk_string_bytes += static_cast<uint64_t>(p_path_utf8.length());
		total_entries++;
	}
}

bool GpakWriter::_try_dedup_locked(const BlobKey &p_key, const String &p_virtual_path, const CharString &p_path_utf8, uint64_t p_path_hash) {
	auto it = chunk_dedup.find(p_key);
	if (it == chunk_dedup.end()) {
		return false;
	}
	if (max_chunk_bytes > 0 && !chunk_entries.empty() && chunk_path_to_entry.find(p_virtual_path) == chunk_path_to_entry.end()) {
		const uint64_t aligned_pos = gpak_align_up_8(current_data_pos);
		const uint64_t projected_toc = gpak_estimate_toc_bytes(
				static_cast<uint64_t>(chunk_blobs.size()),
				static_cast<uint64_t>(chunk_entries.size()) + 1ULL,
				chunk_string_bytes + static_cast<uint64_t>(p_path_utf8.length()));
		uint64_t projected_total = 0;
		if (!gpak_checked_add(aligned_pos, projected_toc, projected_total) || projected_total > max_chunk_bytes) {
			// Fall through so _write_prepared_blob_locked commits and opens a new chunk before recording this entry.
			return false;
		}
	}
	total_dedup_bytes_saved += p_key.uncompressed_size;
	total_uncompressed_bytes += p_key.uncompressed_size;
	_record_entry_locked(p_virtual_path, p_path_utf8, p_path_hash, it->second);
	return true;
}

Error GpakWriter::_ensure_active_chunk_locked(bool p_check_session, uint64_t p_expected_session_id) {
	if (!opened || (p_check_session && session_id != p_expected_session_id)) {
		return ERR_UNCONFIGURED;
	}
	if (sticky_error != OK) {
		return sticky_error;
	}
	if (chunk_file.is_null()) {
		return _open_chunk_locked();
	}
	return OK;
}

Error GpakWriter::_write_prepared_blob_locked(const PreparedBlobWrite &p_write, uint32_t &r_blob_index) {
	const uint64_t aligned_pos = gpak_align_up_8(current_data_pos);
	const uint64_t projected_toc = gpak_estimate_toc_bytes(
			static_cast<uint64_t>(chunk_blobs.size()) + 1ULL,
			static_cast<uint64_t>(chunk_entries.size()) + 1ULL,
			chunk_string_bytes + p_write.path_len);
	uint64_t blob_end = 0;
	uint64_t projected_total = 0;
	const bool overflowed = !gpak_checked_add(aligned_pos, p_write.store_size, blob_end) ||
			blob_end > UINT64_MAX - 7ULL ||
			!gpak_checked_add(gpak_align_up_8(blob_end), projected_toc, projected_total);

	if (max_chunk_bytes > 0 && !chunk_entries.empty() && (overflowed || projected_total > max_chunk_bytes)) {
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
	if (p_write.uncompressed_size > 0) {
		const uint64_t aligned = gpak_align_up_8(current_data_pos);
		if (!gpak_write_zero_padding_stream(&file_access_write_cb, chunk_file.ptr(), aligned - current_data_pos)) {
			return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
		}
		current_data_pos = aligned;
		data_offset = current_data_pos;
		if (!chunk_file->store_buffer(p_write.store_data, p_write.store_size)) {
			return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
		}
		current_data_pos += p_write.store_size;
	}

	GpakBlobRecord blob;
	std::memcpy(blob.content_sha256, p_write.key.sha256, 32);
	blob.data_offset = data_offset;
	blob.compressed_size = p_write.store_size;
	blob.uncompressed_size = p_write.uncompressed_size;
	blob.codec = p_write.codec;
	blob.blob_flags = 0;
	blob.reserved = 0;
	blob.payload_crc32 = p_write.uncompressed_size > 0 ? p_write.payload_crc : 0;

	r_blob_index = static_cast<uint32_t>(chunk_blobs.size());
	chunk_blobs.push_back(blob);
	chunk_dedup.emplace(p_write.key, r_blob_index);

	total_unique_blobs++;
	total_uncompressed_bytes += p_write.uncompressed_size;
	total_compressed_bytes += p_write.store_size;
	return OK;
}

Error GpakWriter::prepare_blob_bytes(const String &p_virtual_path, std::vector<uint8_t> &&p_data, CompressionMode p_mode, int p_zstd_level, PreparedBlob &r_out) {
	if (p_mode != COMPRESSION_RAW && p_mode != COMPRESSION_ZSTD) {
		return ERR_INVALID_PARAMETER;
	}
	const CharString path_utf8 = p_virtual_path.utf8();
	const auto *path_bytes = reinterpret_cast<const uint8_t *>(path_utf8.get_data());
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

Error GpakWriter::add_bytes(const String &p_virtual_path, const PackedByteArray &p_data, CompressionMode p_mode) {
	std::vector<uint8_t> raw;
	if (!p_data.is_empty()) {
		raw.assign(p_data.ptr(), p_data.ptr() + static_cast<size_t>(p_data.size()));
	}
	PreparedBlob blob;
	const Error prep_err = prepare_blob_bytes(p_virtual_path, std::move(raw), p_mode, get_zstd_level(), blob);
	if (prep_err != OK) {
		return prep_err;
	}
	return add_prepared_blob(blob);
}

Error GpakWriter::add_prepared_blob(const PreparedBlob &p_blob, bool p_has_expected_session, uint64_t p_expected_session_id) {
	MutexLock lock(mutex);
	const Error state_err = _ensure_active_chunk_locked(p_has_expected_session, p_expected_session_id);
	if (state_err != OK) {
		return state_err;
	}
	BlobKey key;
	std::memcpy(key.sha256, p_blob.sha256, 32);
	key.uncompressed_size = p_blob.uncompressed_size;
	if (_try_dedup_locked(key, p_blob.virtual_path, p_blob.path_utf8, p_blob.path_hash)) {
		return OK;
	}
	uint32_t blob_index = GPAK_INVALID_INDEX;
	const uint8_t *store_ptr = p_blob.store_bytes.empty() ? nullptr : p_blob.store_bytes.data();
	const PreparedBlobWrite write_req{
		key,
		store_ptr,
		static_cast<uint64_t>(p_blob.store_bytes.size()),
		p_blob.uncompressed_size,
		p_blob.codec,
		p_blob.payload_crc32,
		static_cast<size_t>(p_blob.path_utf8.length()),
	};
	const Error blob_err = _write_prepared_blob_locked(write_req, blob_index);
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

Error GpakWriter::flush_chunk() {
	MutexLock lock(mutex);
	if (!opened) {
		return ERR_UNCONFIGURED;
	}
	if (sticky_error != OK) {
		return sticky_error;
	}
	if (chunk_file.is_null() || chunk_entries.empty()) {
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
	if (err == OK && chunk_file.is_valid() && (!chunk_entries.empty() || written_chunks.is_empty())) {
		err = _commit_chunk_locked();
	} else if (chunk_file.is_valid()) {
		chunk_file->close();
		chunk_file = Ref<FileAccess>();
		if (!current_tmp_path.is_empty() && FileAccess::exists(current_tmp_path)) {
			DirAccess::remove_absolute(current_tmp_path);
		}
		_reset_chunk_state_locked();
	}
	opened = false;
	session_id++;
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
