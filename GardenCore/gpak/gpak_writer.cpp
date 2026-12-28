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
#include "GardenCore/gpak/gpak_resource_saver.h"
#include "GardenCore/gpak/gpak_stex_packer.h"
#include "GardenCore/gpak/gpak_writer_toc.h"
#include "core/io/resource_saver.h"
#include "core/object/class_db.h"
#include "core/os/os.h"

#include <zstd.h>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

static constexpr size_t GPAK_TLS_MAX_RETAINED_SCRATCH = 4ULL * 1024ULL * 1024ULL;
static constexpr size_t GPAK_TLS_MAX_RETAINED_CCTX = 4ULL * 1024ULL * 1024ULL;
static constexpr uint32_t GPAK_UNSUPPORTED_SAVER_FLAGS =
		ResourceSaver::FLAG_BUNDLE_RESOURCES | ResourceSaver::FLAG_REPLACE_SUBRESOURCE_PATHS | ResourceSaver::FLAG_CHANGE_PATH;

static std::atomic<uint64_t> g_gpak_staging_seq{ 0 };

struct ThreadZstdState {
	ZSTD_CCtx *cctx = nullptr;
	uint8_t *scratch = nullptr;
	size_t scratch_capacity = 0;

	~ThreadZstdState() {
		if (cctx != nullptr) {
			ZSTD_freeCCtx(cctx);
			cctx = nullptr;
		}
		if (scratch != nullptr) {
			std::free(scratch);
			scratch = nullptr;
			scratch_capacity = 0;
		}
	}

	ZSTD_CCtx *ensure_cctx() {
		if (cctx == nullptr) {
			cctx = ZSTD_createCCtx();
		}
		return cctx;
	}

	uint8_t *ensure_scratch(size_t p_needed) {
		if (p_needed > scratch_capacity) {
			uint8_t *new_buf = static_cast<uint8_t *>(std::realloc(scratch, p_needed));
			if (new_buf == nullptr) {
				return nullptr;
			}
			scratch = new_buf;
			scratch_capacity = p_needed;
		}
		return scratch;
	}

	void trim_if_oversized() {
		if (scratch_capacity > GPAK_TLS_MAX_RETAINED_SCRATCH) {
			std::free(scratch);
			scratch = nullptr;
			scratch_capacity = 0;
		}
		if (cctx != nullptr && ZSTD_sizeof_CCtx(cctx) > GPAK_TLS_MAX_RETAINED_CCTX) {
			ZSTD_freeCCtx(cctx);
			cctx = nullptr;
		}
	}
};

struct ThreadZstdScratchTrimmer {
	ThreadZstdState &state;

	~ThreadZstdScratchTrimmer() {
		state.trim_if_oversized();
	}
};

static bool _try_compress_zstd_tls(ThreadZstdState &r_tls, const uint8_t *p_data, uint64_t p_size, int p_level, const uint8_t *&r_out_ptr, uint64_t &r_out_size) {
	if (p_size > static_cast<uint64_t>(SIZE_MAX)) {
		return false;
	}
	ZSTD_CCtx *local_cctx = r_tls.ensure_cctx();
	if (local_cctx == nullptr) {
		return false;
	}
	const size_t bound = ZSTD_compressBound(static_cast<size_t>(p_size));
	if (ZSTD_isError(bound)) {
		return false;
	}
	uint8_t *scratch_ptr = r_tls.ensure_scratch(bound);
	if (scratch_ptr == nullptr) {
		return false;
	}
	const size_t csize = ZSTD_compressCCtx(local_cctx, scratch_ptr, bound, p_data, static_cast<size_t>(p_size), p_level);
	if (ZSTD_isError(csize) || static_cast<uint64_t>(csize) >= p_size) {
		return false;
	}
	r_out_ptr = scratch_ptr;
	r_out_size = static_cast<uint64_t>(csize);
	return true;
}

static String _normalize_effective_resource_path(const String &p_mount_prefix, const String &p_virtual_path) {
	String base_prefix = p_mount_prefix;
	if (base_prefix.is_empty()) {
		base_prefix = "res://";
	} else if (!base_prefix.contains("://")) {
		base_prefix = "res://" + base_prefix.trim_prefix("/");
	}
	return base_prefix.ends_with("/") ? (base_prefix + p_virtual_path) : (base_prefix + "/" + p_virtual_path);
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
	ClassDB::bind_method(D_METHOD("add_resource", "virtual_path", "resource", "mode", "saver_flags"), &GpakWriter::add_resource, DEFVAL(COMPRESSION_ZSTD), DEFVAL(0));
	ClassDB::bind_method(D_METHOD("serialize_resource_bytes", "virtual_path", "resource", "saver_flags"), &GpakWriter::serialize_resource_bytes, DEFVAL(0));
	ClassDB::bind_method(
			D_METHOD("add_stex_v2", "virtual_path", "godot_format", "width", "height", "raw_mip_chain", "streaming_bounds", "zstd_level"),
			&GpakWriter::add_stex_v2,
			DEFVAL(Vector2i()),
			DEFVAL(3));
	ClassDB::bind_static_method(
			"GpakWriter",
			D_METHOD("pack_stex_v2", "godot_format", "width", "height", "raw_mip_chain", "streaming_bounds", "zstd_level"),
			&GpakWriter::pack_stex_v2,
			DEFVAL(Vector2i()),
			DEFVAL(3));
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

void GpakWriter::_record_entry_locked(const String &p_virtual_path, const CharString &p_path_utf8, uint64_t p_path_hash, uint32_t p_blob_index) {
	HashMap<String, uint32_t>::Iterator existing = chunk_path_to_entry.find(p_virtual_path);
	if (existing) {
		PendingEntry &pe = chunk_entries.write[static_cast<int64_t>(existing->value)];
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
		chunk_entries.push_back(pe);
		chunk_path_to_entry[p_virtual_path] = entry_idx;
		chunk_string_bytes += static_cast<uint64_t>(p_path_utf8.length());
		total_entries++;
	}
}

Error GpakWriter::_write_prepared_blob_locked(const PreparedBlobWrite &p_write, uint32_t &r_blob_index) {
	const uint64_t aligned_pos = gpak_align_up_8(current_data_pos);
	const uint64_t projected_toc = _estimate_toc_bytes(1ULL, 1ULL, p_write.path_len);
	uint64_t blob_end = 0;
	uint64_t projected_total = 0;
	const bool overflowed = !gpak_checked_add(aligned_pos, p_write.store_size, blob_end) ||
			blob_end > UINT64_MAX - 7ULL ||
			!gpak_checked_add(gpak_align_up_8(blob_end), projected_toc, projected_total);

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
	if (p_write.uncompressed_size > 0) {
		const uint64_t aligned = gpak_align_up_8(current_data_pos);
		if (!gpak_write_zero_padding(chunk_file, aligned - current_data_pos)) {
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
	memcpy(blob.content_sha256, p_write.key.sha256, 32);
	blob.data_offset = data_offset;
	blob.compressed_size = p_write.store_size;
	blob.uncompressed_size = p_write.uncompressed_size;
	blob.codec = p_write.codec;
	blob.blob_flags = 0;
	blob.reserved = 0;
	blob.payload_crc32 = p_write.uncompressed_size > 0 ? p_write.payload_crc : 0;

	r_blob_index = static_cast<uint32_t>(chunk_blobs.size());
	chunk_blobs.push_back(blob);
	chunk_dedup[p_write.key] = r_blob_index;

	total_unique_blobs++;
	total_uncompressed_bytes += p_write.uncompressed_size;
	total_compressed_bytes += p_write.store_size;
	return OK;
}

bool GpakWriter::_try_dedup_locked(const BlobKey &p_key, const String &p_virtual_path, const CharString &p_path_utf8, uint64_t p_path_hash) {
	const HashMap<BlobKey, uint32_t, BlobKeyHasher>::ConstIterator dedup_it = chunk_dedup.find(p_key);
	if (!dedup_it) {
		return false;
	}
	if (max_chunk_bytes > 0 && !chunk_entries.is_empty() && !chunk_path_to_entry.find(p_virtual_path)) {
		const uint64_t aligned_pos = gpak_align_up_8(current_data_pos);
		const uint64_t projected_toc = _estimate_toc_bytes(0ULL, 1ULL, static_cast<uint64_t>(p_path_utf8.length()));
		uint64_t projected_total = 0;
		if (!gpak_checked_add(aligned_pos, projected_toc, projected_total) || projected_total > max_chunk_bytes) {
			// Fall through so _write_prepared_blob_locked commits and opens a new chunk before recording this entry.
			return false;
		}
	}
	total_dedup_bytes_saved += p_key.uncompressed_size;
	total_uncompressed_bytes += p_key.uncompressed_size;
	_record_entry_locked(p_virtual_path, p_path_utf8, p_path_hash, dedup_it->value);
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

Error GpakWriter::_add_raw_bytes(const String &p_virtual_path, const uint8_t *p_data, uint64_t p_size, CompressionMode p_mode, bool p_has_expected_session, uint64_t p_expected_session_id) {
	if (p_mode != COMPRESSION_RAW && p_mode != COMPRESSION_ZSTD) {
		return ERR_INVALID_PARAMETER;
	}
	if (p_size > 0 && p_data == nullptr) {
		return ERR_INVALID_PARAMETER;
	}

	const CharString path_utf8 = p_virtual_path.utf8();
	const uint8_t *path_bytes = reinterpret_cast<const uint8_t *>(path_utf8.get_data());
	const size_t path_len = static_cast<size_t>(path_utf8.length());
	if (!gpak_validate_virtual_path_utf8(path_bytes, path_len)) {
		return ERR_INVALID_PARAMETER;
	}

	// Lock-free path hash and SHA-256 computation before acquiring the writer mutex.
	const uint64_t path_hash = gpak_fnv1a_64(path_bytes, path_len);

	BlobKey key;
	key.uncompressed_size = p_size;
	CryptoCore::SHA256Context sha;
	if (sha.start() != OK || (p_size > 0 && sha.update(p_data, static_cast<size_t>(p_size)) != OK) || sha.finish(key.sha256) != OK) {
		return FAILED;
	}

	int level = 3;
	uint64_t active_session = 0;
	{
		MutexLock lock(mutex);
		const Error state_err = _ensure_active_chunk_locked(p_has_expected_session, p_expected_session_id);
		if (state_err != OK) {
			return state_err;
		}
		// Dedup-before-compress: skip Zstd/CRC entirely when the blob already exists in the current chunk.
		if (_try_dedup_locked(key, p_virtual_path, path_utf8, path_hash)) {
			return OK;
		}
		// Tiny payloads (<= 64 bytes) never use Zstd and CRC in nanoseconds; commit directly without a second lock.
		if (p_size < GPAK_ZSTD_MIN_COMPRESS_SIZE) {
			const uint32_t payload_crc = p_size > 0 ? gpak_crc32(p_data, static_cast<size_t>(p_size)) : 0;
			uint32_t blob_index = GPAK_INVALID_INDEX;
			const PreparedBlobWrite write_req{ key, p_data, p_size, p_size, GPAK_CODEC_RAW, payload_crc, path_len };
			const Error blob_err = _write_prepared_blob_locked(write_req, blob_index);
			if (blob_err != OK) {
				return blob_err;
			}
			_record_entry_locked(p_virtual_path, path_utf8, path_hash, blob_index);
			return OK;
		}
		level = zstd_level;
		active_session = session_id;
	}

	// Lock-free Zstd compression and payload CRC32 outside the writer mutex.
	thread_local ThreadZstdState tls_zstd;
	ThreadZstdScratchTrimmer scratch_trimmer{ tls_zstd };

	const uint8_t *store_ptr = p_data;
	uint64_t store_size = p_size;
	uint8_t codec = GPAK_CODEC_RAW;

	if (p_mode == COMPRESSION_ZSTD && _try_compress_zstd_tls(tls_zstd, p_data, p_size, level, store_ptr, store_size)) {
		codec = GPAK_CODEC_ZSTD;
	}

	const uint32_t payload_crc = store_size > 0 ? gpak_crc32(store_ptr, static_cast<size_t>(store_size)) : 0;

	// Re-acquire mutex to check session identity, concurrent dedup, handle rollover, and write sequentially.
	MutexLock lock(mutex);
	const Error state_err = _ensure_active_chunk_locked(true, active_session);
	if (state_err != OK) {
		return state_err;
	}
	if (_try_dedup_locked(key, p_virtual_path, path_utf8, path_hash)) {
		return OK;
	}

	uint32_t blob_index = GPAK_INVALID_INDEX;
	const PreparedBlobWrite write_req{ key, store_ptr, store_size, p_size, codec, payload_crc, path_len };
	const Error blob_err = _write_prepared_blob_locked(write_req, blob_index);
	if (blob_err != OK) {
		return blob_err;
	}

	_record_entry_locked(p_virtual_path, path_utf8, path_hash, blob_index);
	return OK;
}

Error GpakWriter::add_bytes(const String &p_virtual_path, const PackedByteArray &p_data, CompressionMode p_mode) {
	return _add_raw_bytes(p_virtual_path, p_data.ptr(), static_cast<uint64_t>(p_data.size()), p_mode);
}

Error GpakWriter::add_bytes_for_session(const String &p_virtual_path, const PackedByteArray &p_data, CompressionMode p_mode, uint64_t p_expected_session_id) {
	return _add_raw_bytes(p_virtual_path, p_data.ptr(), static_cast<uint64_t>(p_data.size()), p_mode, true, p_expected_session_id);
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

	return _add_raw_bytes(p_virtual_path, data.ptr(), len, p_mode);
}

Error GpakWriter::add_resource(const String &p_virtual_path, const Ref<Resource> &p_resource, CompressionMode p_mode, uint32_t p_saver_flags) {
	if (p_resource.is_null()) {
		return ERR_INVALID_PARAMETER;
	}
	if (p_mode != COMPRESSION_RAW && p_mode != COMPRESSION_ZSTD) {
		return ERR_INVALID_PARAMETER;
	}
	if ((p_saver_flags & GPAK_UNSUPPORTED_SAVER_FLAGS) != 0) {
		return ERR_UNAVAILABLE;
	}

	const String ext = p_virtual_path.get_extension().to_lower();
	if (ext == "tres" || ext == "tscn") {
		return ERR_INVALID_PARAMETER;
	}

	const CharString path_utf8 = p_virtual_path.utf8();
	const uint8_t *path_bytes = reinterpret_cast<const uint8_t *>(path_utf8.get_data());
	const size_t path_len = static_cast<size_t>(path_utf8.length());
	if (!gpak_validate_virtual_path_utf8(path_bytes, path_len)) {
		return ERR_INVALID_PARAMETER;
	}

	String prefix_snapshot;
	uint64_t expected_session = 0;
	{
		MutexLock lock(mutex);
		if (!opened) {
			return ERR_UNCONFIGURED;
		}
		if (sticky_error != OK) {
			return sticky_error;
		}
		prefix_snapshot = mount_prefix;
		expected_session = session_id;
	}

	const String effective_path = _normalize_effective_resource_path(prefix_snapshot, p_virtual_path);
	std::vector<uint8_t> serialized;
	const Error save_err = gpak_serialize_resource_binary_to_memory(effective_path, p_resource, p_saver_flags, serialized);
	if (save_err != OK) {
		return save_err;
	}

	return _add_raw_bytes(p_virtual_path, serialized.data(), static_cast<uint64_t>(serialized.size()), p_mode, true, expected_session);
}

PackedByteArray GpakWriter::serialize_resource_bytes(const String &p_virtual_path, const Ref<Resource> &p_resource, uint32_t p_saver_flags) const {
	if (p_resource.is_null() || (p_saver_flags & GPAK_UNSUPPORTED_SAVER_FLAGS) != 0) {
		return PackedByteArray();
	}
	const String ext = p_virtual_path.get_extension().to_lower();
	const CharString path_utf8 = p_virtual_path.utf8();
	if (ext == "tres" || ext == "tscn" || !gpak_validate_virtual_path_utf8(reinterpret_cast<const uint8_t *>(path_utf8.get_data()), static_cast<size_t>(path_utf8.length()))) {
		return PackedByteArray();
	}
	String prefix_snapshot;
	{
		MutexLock lock(mutex);
		if (!opened || sticky_error != OK) {
			return PackedByteArray();
		}
		prefix_snapshot = mount_prefix;
	}
	std::vector<uint8_t> serialized;
	if (gpak_serialize_resource_binary_to_memory(_normalize_effective_resource_path(prefix_snapshot, p_virtual_path), p_resource, p_saver_flags, serialized) != OK || serialized.empty()) {
		return PackedByteArray();
	}
	PackedByteArray out;
	if (out.resize(static_cast<int64_t>(serialized.size())) != OK) {
		return PackedByteArray();
	}
	std::memcpy(out.ptrw(), serialized.data(), serialized.size());
	return out;
}

PackedByteArray GpakWriter::pack_stex_v2(int p_godot_format, int p_width, int p_height, const PackedByteArray &p_raw_mip_chain, const Vector2i &p_streaming_bounds, int p_zstd_level) {
	const uint32_t smin = p_streaming_bounds.x > 0 ? static_cast<uint32_t>(p_streaming_bounds.x) : 0u;
	const uint32_t smax = p_streaming_bounds.y > 0 ? static_cast<uint32_t>(p_streaming_bounds.y) : 0u;
	GpakStexPackRequest req{ p_godot_format, p_width, p_height, p_raw_mip_chain.ptr(), static_cast<uint64_t>(p_raw_mip_chain.size()), smin, smax, p_zstd_level };
	std::vector<uint8_t> packed;
	if (gpak_pack_stex_v2(req, packed) != OK) {
		return PackedByteArray();
	}
	PackedByteArray out;
	if (out.resize(static_cast<int64_t>(packed.size())) != OK) {
		return PackedByteArray();
	}
	std::memcpy(out.ptrw(), packed.data(), packed.size());
	return out;
}

Error GpakWriter::add_stex_v2(const String &p_virtual_path, int p_godot_format, int p_width, int p_height, const PackedByteArray &p_raw_mip_chain, const Vector2i &p_streaming_bounds, int p_zstd_level) {
	const uint32_t smin = p_streaming_bounds.x > 0 ? static_cast<uint32_t>(p_streaming_bounds.x) : 0u;
	const uint32_t smax = p_streaming_bounds.y > 0 ? static_cast<uint32_t>(p_streaming_bounds.y) : 0u;
	GpakStexPackRequest req{ p_godot_format, p_width, p_height, p_raw_mip_chain.ptr(), static_cast<uint64_t>(p_raw_mip_chain.size()), smin, smax, p_zstd_level };
	std::vector<uint8_t> packed;
	const Error err = gpak_pack_stex_v2(req, packed);
	return err != OK ? err : _add_raw_bytes(p_virtual_path, packed.data(), static_cast<uint64_t>(packed.size()), COMPRESSION_RAW);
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
