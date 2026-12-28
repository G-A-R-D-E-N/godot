/**************************************************************************/
/*  gpak_writer.h                                                         */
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
#include "core/io/resource.h"
#include "core/object/ref_counted.h"
#include "core/os/mutex.h"
#include "core/templates/hash_map.h"
#include "core/variant/binder_common.h"
#include "core/variant/variant.h"

#include <vector>

class FileAccess;

class GpakWriter : public RefCounted {
	GDCLASS(GpakWriter, RefCounted);

public:
	enum CompressionMode {
		COMPRESSION_RAW = 0,
		COMPRESSION_ZSTD = 1,
	};

	struct PreparedBlob {
		String virtual_path;
		CharString path_utf8;
		uint64_t path_hash = 0;
		uint8_t sha256[32] = {};
		uint64_t uncompressed_size = 0;
		std::vector<uint8_t> store_bytes;
		uint8_t codec = GPAK_CODEC_RAW;
		uint32_t payload_crc32 = 0;
	};

private:
	struct BlobKey {
		uint8_t sha256[32] = {};
		uint64_t uncompressed_size = 0;

		bool operator==(const BlobKey &p_other) const {
			return uncompressed_size == p_other.uncompressed_size && memcmp(sha256, p_other.sha256, 32) == 0;
		}
	};

	struct BlobKeyHasher {
		static uint32_t hash(const BlobKey &p_key) {
			uint64_t h = decode_uint64(p_key.sha256) ^ decode_uint64(p_key.sha256 + 8) ^ p_key.uncompressed_size;
			return static_cast<uint32_t>(h ^ (h >> 32));
		}
	};

	struct PendingEntry {
		String path;
		CharString path_utf8;
		uint64_t path_hash = 0;
		uint32_t blob_index = GPAK_INVALID_INDEX;
		uint32_t entry_flags = 0;
	};

	mutable Mutex mutex;
	bool opened = false;
	uint64_t session_id = 0;
	Error sticky_error = OK;
	String base_path;
	String mount_prefix;
	CharString mount_prefix_utf8;
	uint64_t max_chunk_bytes = GPAK_DEFAULT_CHUNK_BYTES;
	bool is_delta = false;
	int zstd_level = 3;

	uint32_t chunk_index = 0;
	String current_chunk_path;
	String current_tmp_path;
	Ref<FileAccess> chunk_file;
	uint64_t current_data_pos = 0;

	Vector<GpakBlobRecord> chunk_blobs;
	Vector<PendingEntry> chunk_entries;
	HashMap<String, uint32_t> chunk_path_to_entry;
	HashMap<BlobKey, uint32_t, BlobKeyHasher> chunk_dedup;
	uint64_t chunk_string_bytes = 0;

	PackedStringArray written_chunks;
	uint64_t total_entries = 0;
	uint64_t total_unique_blobs = 0;
	uint64_t total_dedup_bytes_saved = 0;
	uint64_t total_uncompressed_bytes = 0;
	uint64_t total_compressed_bytes = 0;

	static void _bind_methods();

	String _make_chunk_path(uint32_t p_index) const;
	String _make_unique_tmp_path(const String &p_chunk_path) const;
	uint64_t _estimate_toc_bytes(uint64_t p_extra_blobs, uint64_t p_extra_entries, uint64_t p_extra_string_bytes) const;
	Error _fail_chunk_locked(Error p_err);
	Error _open_chunk_locked();
	Error _build_toc_locked(Vector<uint8_t> &r_string_table, Vector<GpakEntryRecord> &r_entries, Vector<GpakHashBucket> &r_buckets) const;
	Error _write_toc_and_footer_locked(uint64_t p_blob_table_offset, const Vector<uint8_t> &p_string_table, const Vector<GpakEntryRecord> &p_entries, const Vector<GpakHashBucket> &p_buckets, uint64_t &r_footer_offset);
	Error _commit_chunk_locked();
	void _reset_chunk_state_locked();
	void _abort_locked();
	void _record_entry_locked(const String &p_virtual_path, const CharString &p_path_utf8, uint64_t p_path_hash, uint32_t p_blob_index);
	bool _try_dedup_locked(const BlobKey &p_key, const String &p_virtual_path, const CharString &p_path_utf8, uint64_t p_path_hash);
	struct PreparedBlobWrite {
		BlobKey key;
		const uint8_t *store_data = nullptr;
		uint64_t store_size = 0;
		uint64_t uncompressed_size = 0;
		uint8_t codec = GPAK_CODEC_RAW;
		uint32_t payload_crc = 0;
		size_t path_len = 0;
	};

	Error _ensure_active_chunk_locked(bool p_check_session, uint64_t p_expected_session_id);
	Error _write_prepared_blob_locked(const PreparedBlobWrite &p_write, uint32_t &r_blob_index);
	Error _add_raw_bytes(const String &p_virtual_path, const uint8_t *p_data, uint64_t p_size, CompressionMode p_mode, bool p_has_expected_session = false, uint64_t p_expected_session_id = 0);

public:
	Error open(const String &p_base_path,
			int64_t p_max_chunk_bytes = static_cast<int64_t>(GPAK_DEFAULT_CHUNK_BYTES),
			const String &p_mount_prefix = String(),
			bool p_is_delta = false,
			int p_zstd_level = 3);

	Error add_bytes(const String &p_virtual_path,
			const PackedByteArray &p_data,
			CompressionMode p_mode = COMPRESSION_ZSTD);

	Error add_bytes_for_session(const String &p_virtual_path,
			const PackedByteArray &p_data,
			CompressionMode p_mode,
			uint64_t p_expected_session_id);

	static Error prepare_blob_bytes(const String &p_virtual_path,
			std::vector<uint8_t> &&p_data,
			CompressionMode p_mode,
			int p_zstd_level,
			PreparedBlob &r_out);

	Error add_prepared_blob(const PreparedBlob &p_blob, bool p_has_expected_session = false, uint64_t p_expected_session_id = 0);
	uint64_t get_session_id() const;
	int get_zstd_level() const;
	String get_mount_prefix() const;
	bool is_opened() const;

	Error add_file(const String &p_virtual_path,
			const String &p_source_file_path,
			CompressionMode p_mode = COMPRESSION_ZSTD);

	Error add_resource(const String &p_virtual_path,
			const Ref<Resource> &p_resource,
			CompressionMode p_mode = COMPRESSION_ZSTD,
			uint32_t p_saver_flags = 0);

	PackedByteArray serialize_resource_bytes(const String &p_virtual_path,
			const Ref<Resource> &p_resource,
			uint32_t p_saver_flags = 0) const;

	Error add_stex_v2(const String &p_virtual_path,
			int p_godot_format,
			int p_width,
			int p_height,
			const PackedByteArray &p_raw_mip_chain,
			const Vector2i &p_streaming_bounds = Vector2i(),
			int p_zstd_level = 3);

	static PackedByteArray pack_stex_v2(int p_godot_format,
			int p_width,
			int p_height,
			const PackedByteArray &p_raw_mip_chain,
			const Vector2i &p_streaming_bounds = Vector2i(),
			int p_zstd_level = 3);

	Error add_tombstone(const String &p_virtual_path);

	Error flush_chunk();
	Error finish();
	void abort();

	PackedStringArray get_written_chunks() const;
	uint64_t get_entry_count() const;
	uint64_t get_unique_blob_count() const;
	uint64_t get_dedup_bytes_saved() const;
	uint64_t get_total_uncompressed_bytes() const;
	uint64_t get_total_compressed_bytes() const;

	virtual ~GpakWriter();
};

VARIANT_ENUM_CAST(GpakWriter::CompressionMode);
