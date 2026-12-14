/**************************************************************************/
/*  file_access_gpak.cpp                                                  */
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

#include "file_access_gpak.h"

#include "core/crypto/crypto_core.h"
#include "core/object/class_db.h"

#include <zstd.h>

namespace {

static constexpr size_t GPAK_STREAM_BUF_SIZE = 65536;

struct ParsedGpakArchive {
	GpakHeader header;
	GpakFooter footer;
	String mount_prefix;
	Vector<GpakBlobRecord> blobs;
	Vector<GpakEntryRecord> entries;
	Vector<String> entry_paths;
	Vector<uint8_t> string_table;
	Vector<GpakHashBucket> hash_buckets;
};

static bool _read_exact(const Ref<FileAccess> &p_f, uint8_t *p_dst, uint64_t p_len) {
	if (p_len == 0) {
		return true;
	}
	return p_f->get_buffer(p_dst, p_len) == p_len;
}

static bool _parse_and_validate_gpak(const Ref<FileAccess> &p_f, uint64_t p_offset, ParsedGpakArchive &r_out) {
	if (p_f.is_null()) {
		return false;
	}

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
	if (!_read_exact(p_f, header_buf, GPAK_HEADER_SIZE)) {
		return false;
	}
	gpak_decode_header(header_buf, r_out.header);
	if (r_out.header.magic != GPAK_HEADER_MAGIC) {
		return false;
	}
	const uint32_t computed_header_crc = gpak_crc32(header_buf, 60);
	if (computed_header_crc != r_out.header.header_crc32) {
		return false;
	}

	uint64_t abs_footer_offset = 0;
	if (!gpak_checked_add(p_offset, archive_size - GPAK_FOOTER_SIZE, abs_footer_offset)) {
		return false;
	}
	uint8_t footer_buf[GPAK_FOOTER_SIZE];
	p_f->seek(abs_footer_offset);
	if (!_read_exact(p_f, footer_buf, GPAK_FOOTER_SIZE)) {
		return false;
	}
	gpak_decode_footer(footer_buf, r_out.footer);
	if (r_out.footer.magic != GPAK_FOOTER_MAGIC) {
		return false;
	}
	const uint32_t computed_footer_crc = gpak_crc32(footer_buf, 60);
	if (computed_footer_crc != r_out.footer.footer_crc32) {
		return false;
	}

	if (!gpak_validate_layout_bounds(archive_size, r_out.header, r_out.footer)) {
		return false;
	}

	const uint64_t toc_size = r_out.header.footer_offset - r_out.header.toc_offset;
	uint64_t abs_toc_offset = 0;
	if (!gpak_checked_add(p_offset, r_out.header.toc_offset, abs_toc_offset)) {
		return false;
	}

	if (toc_size > static_cast<uint64_t>(INT64_MAX)) {
		return false;
	}

	Vector<uint8_t> toc_buf;
	if (toc_size > 0) {
		if (toc_buf.resize(static_cast<int64_t>(toc_size)) != OK) {
			return false;
		}
		p_f->seek(abs_toc_offset);
		if (!_read_exact(p_f, toc_buf.ptrw(), toc_size)) {
			return false;
		}
	}

	const uint32_t computed_toc_crc = gpak_crc32(toc_buf.ptr(), static_cast<size_t>(toc_size));
	if (computed_toc_crc != r_out.footer.toc_crc32) {
		return false;
	}

	const uint8_t *toc_ptr = toc_buf.ptr();
	const uint64_t toc_base = r_out.header.toc_offset;

	const uint64_t blob_count = r_out.header.blob_count;
	if (r_out.blobs.resize(static_cast<int64_t>(blob_count)) != OK) {
		return false;
	}
	const uint64_t blob_rel = r_out.footer.blob_table_offset - toc_base;
	for (uint64_t i = 0; i < blob_count; i++) {
		GpakBlobRecord blob;
		gpak_decode_blob(toc_ptr + blob_rel + i * 64ULL, blob);

		if (blob.codec > GPAK_CODEC_ZSTD || blob.blob_flags != 0 || blob.reserved != 0) {
			return false;
		}
		if (blob.data_offset < GPAK_HEADER_SIZE) {
			return false;
		}
		uint64_t blob_end = 0;
		if (!gpak_checked_add(blob.data_offset, blob.compressed_size, blob_end) || blob_end > r_out.header.toc_offset) {
			return false;
		}
		if (blob.codec == GPAK_CODEC_RAW && blob.compressed_size != blob.uncompressed_size) {
			return false;
		}
		if (blob.uncompressed_size == 0) {
			if (blob.compressed_size != 0 || blob.codec != GPAK_CODEC_RAW) {
				return false;
			}
		}
		r_out.blobs.write[static_cast<int64_t>(i)] = blob;
	}

	const uint64_t str_rel = r_out.footer.string_table_offset - toc_base;
	const uint64_t str_size = r_out.footer.string_table_size;
	if (r_out.string_table.resize(static_cast<int64_t>(str_size)) != OK) {
		return false;
	}
	if (str_size > 0) {
		memcpy(r_out.string_table.ptrw(), toc_ptr + str_rel, static_cast<size_t>(str_size));
	}

	if (r_out.header.mount_prefix_length > 0) {
		const uint8_t *prefix_ptr = r_out.string_table.ptr() + r_out.header.mount_prefix_offset;
		if (!gpak_is_valid_utf8_no_nul(prefix_ptr, r_out.header.mount_prefix_length)) {
			return false;
		}
		r_out.mount_prefix = String::utf8(reinterpret_cast<const char *>(prefix_ptr), static_cast<int>(r_out.header.mount_prefix_length));
	} else {
		r_out.mount_prefix = String();
	}

	const uint64_t entry_count = r_out.header.entry_count;
	if (r_out.entries.resize(static_cast<int64_t>(entry_count)) != OK ||
			r_out.entry_paths.resize(static_cast<int64_t>(entry_count)) != OK) {
		return false;
	}
	const uint64_t entry_rel = r_out.footer.entry_table_offset - toc_base;
	for (uint64_t i = 0; i < entry_count; i++) {
		GpakEntryRecord entry;
		gpak_decode_entry(toc_ptr + entry_rel + i * 32ULL, entry);

		if ((entry.entry_flags & ~GPAK_ENTRY_FLAGS_KNOWN_MASK) != 0 || entry.reserved != 0) {
			return false;
		}
		if (entry.path_length == 0 || entry.path_length > GPAK_MAX_PATH_LENGTH) {
			return false;
		}
		uint64_t path_end = 0;
		if (!gpak_checked_add(entry.path_offset, static_cast<uint64_t>(entry.path_length), path_end) ||
				path_end > str_size) {
			return false;
		}

		const uint8_t *path_bytes = r_out.string_table.ptr() + entry.path_offset;
		if (!gpak_validate_virtual_path_utf8(path_bytes, entry.path_length)) {
			return false;
		}
		const uint64_t expected_hash = gpak_fnv1a_64(path_bytes, entry.path_length);
		if (entry.path_hash != expected_hash) {
			return false;
		}

		const bool is_tombstone = (entry.entry_flags & GPAK_ENTRY_FLAG_TOMBSTONE) != 0;
		if (is_tombstone) {
			if (entry.blob_index != GPAK_INVALID_INDEX) {
				return false;
			}
		} else {
			if (entry.blob_index >= blob_count) {
				return false;
			}
		}

		r_out.entries.write[static_cast<int64_t>(i)] = entry;
		r_out.entry_paths.write[static_cast<int64_t>(i)] = String::utf8(reinterpret_cast<const char *>(path_bytes), static_cast<int>(entry.path_length));
	}

	const uint64_t bucket_count = r_out.footer.hash_bucket_count;
	if (r_out.hash_buckets.resize(static_cast<int64_t>(bucket_count)) != OK) {
		return false;
	}
	const uint64_t hash_rel = r_out.footer.hash_table_offset - toc_base;
	for (uint64_t i = 0; i < bucket_count; i++) {
		GpakHashBucket bucket;
		gpak_decode_bucket(toc_ptr + hash_rel + i * 16ULL, bucket);
		if (bucket.reserved != 0) {
			return false;
		}
		if (bucket.entry_index != GPAK_INVALID_INDEX && bucket.entry_index >= entry_count) {
			return false;
		}
		r_out.hash_buckets.write[static_cast<int64_t>(i)] = bucket;
	}

	if (entry_count > 0) {
		const uint64_t mask = bucket_count - 1ULL;
		for (uint64_t i = 0; i < entry_count; i++) {
			const GpakEntryRecord &e = r_out.entries[static_cast<int64_t>(i)];
			uint64_t slot = e.path_hash & mask;
			bool found = false;
			for (uint64_t step = 0; step < bucket_count; step++) {
				const GpakHashBucket &b = r_out.hash_buckets[static_cast<int64_t>(slot)];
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
	}

	return true;
}

static String _join_mount_prefix(const String &p_prefix, const String &p_rel_path) {
	if (p_prefix.is_empty()) {
		return p_rel_path;
	}
	if (p_prefix.ends_with("/")) {
		return p_prefix + p_rel_path;
	}
	return p_prefix + "/" + p_rel_path;
}

} // namespace

String GpakPackSource::_simplify_key(const String &p_path) {
	String simplified = p_path;
	if (simplified.begins_with("uid://")) {
		simplified = ResourceUID::uid_to_path(simplified);
	}
	return simplified.simplify_path().trim_prefix("res://");
}

GpakPackSource::GpakPackSource() {
	if (singleton == nullptr) {
		singleton = this;
	}
}

GpakPackSource::~GpakPackSource() {
	if (singleton == this) {
		singleton = nullptr;
	}
}

bool GpakPackSource::try_open_pack(const String &p_path, bool p_replace_files, uint64_t p_offset, const Vector<uint8_t> &p_decryption_key) {
	return try_open_pack_with_prefix(p_path, p_replace_files, p_offset, String());
}

bool GpakPackSource::try_open_pack_with_prefix(const String &p_path, bool p_replace_files, uint64_t p_offset, const String &p_mount_prefix_override) {
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ | FileAccess::SKIP_PACK);
	if (f.is_null()) {
		return false;
	}

	ParsedGpakArchive parsed;
	if (!_parse_and_validate_gpak(f, p_offset, parsed)) {
		return false;
	}

	const String effective_prefix = p_mount_prefix_override.is_empty() ? parsed.mount_prefix : p_mount_prefix_override;
	PackedData *packed_data = PackedData::get_singleton();
	if (packed_data == nullptr) {
		return false;
	}

	MutexLock lock(mutex);

	const int64_t entry_count = parsed.entries.size();
	for (int64_t i = 0; i < entry_count; i++) {
		const GpakEntryRecord &rec = parsed.entries[i];
		const String full_virtual_path = _join_mount_prefix(effective_prefix, parsed.entry_paths[i]);
		const String key = _simplify_key(full_virtual_path);

		if ((rec.entry_flags & GPAK_ENTRY_FLAG_TOMBSTONE) != 0) {
			if (p_replace_files) {
				packed_data->remove_path(full_virtual_path);
				mounted_entries.erase(key);
			}
			continue;
		}

		const GpakBlobRecord &blob = parsed.blobs[static_cast<int64_t>(rec.blob_index)];
		const bool already_exists = packed_data->has_path(full_virtual_path);
		if (!already_exists || p_replace_files) {
			MountedEntry me;
			me.pack_path = p_path;
			me.archive_offset = p_offset;
			me.data_offset = blob.data_offset;
			me.compressed_size = blob.compressed_size;
			me.uncompressed_size = blob.uncompressed_size;
			me.codec = blob.codec;
			me.payload_crc32 = blob.payload_crc32;
			mounted_entries[key] = me;
		}

		packed_data->add_path(
				p_path,
				full_virtual_path,
				blob.data_offset,
				blob.uncompressed_size,
				blob.content_sha256,
				this,
				p_replace_files,
				false,
				false,
				false);
	}

	return true;
}

Ref<FileAccess> GpakPackSource::get_file(const String &p_path, PackedData::PackedFile *p_file, const Vector<uint8_t> &p_decryption_key) {
	if (p_file == nullptr) {
		return Ref<FileAccess>();
	}

	MountedEntry entry;
	{
		MutexLock lock(mutex);
		const String key = _simplify_key(p_path);
		const HashMap<String, MountedEntry>::ConstIterator E = mounted_entries.find(key);
		if (!E) {
			return Ref<FileAccess>();
		}
		entry = E->value;
	}

	Ref<FileAccessGpak> fa = memnew(FileAccessGpak(p_path, entry));
	if (!fa->is_open()) {
		return Ref<FileAccess>();
	}
	return fa;
}

void FileAccessGpak::_cleanup() {
	if (dctx != nullptr) {
		ZSTD_freeDCtx(dctx);
		dctx = nullptr;
	}
	f = Ref<FileAccess>();
	decompressed_buf.clear();
	stream_in_buf.clear();
	stream_out_buf.clear();
	open_ok = false;
}

bool FileAccessGpak::_reset_zstd_stream() const {
	if (dctx == nullptr || f.is_null()) {
		return false;
	}
	const size_t reset_ret = ZSTD_DCtx_reset(dctx, ZSTD_reset_session_only);
	if (ZSTD_isError(reset_ret)) {
		last_error = ERR_FILE_CORRUPT;
		return false;
	}
	f->seek(abs_data_offset);
	stream_in_pos = 0;
	stream_in_size = 0;
	stream_out_pos = 0;
	stream_out_size = 0;
	compressed_consumed = 0;
	stream_frame_done = false;
	pos = 0;
	eof = false;
	return true;
}

uint64_t FileAccessGpak::_read_zstd_stream(uint8_t *p_dst, uint64_t p_length) const {
	if (dctx == nullptr || f.is_null() || last_error == ERR_FILE_CORRUPT) {
		return 0;
	}

	uint64_t total_written = 0;
	while (total_written < p_length) {
		if (stream_out_pos < stream_out_size) {
			const uint64_t avail = static_cast<uint64_t>(stream_out_size - stream_out_pos);
			const uint64_t take = MIN(avail, p_length - total_written);
			if (p_dst != nullptr) {
				memcpy(p_dst + total_written, stream_out_buf.ptr() + stream_out_pos, static_cast<size_t>(take));
			}
			stream_out_pos += static_cast<size_t>(take);
			total_written += take;
			pos += take;
			continue;
		}

		if (pos >= entry.uncompressed_size) {
			break;
		}

		if (stream_in_pos >= stream_in_size) {
			if (compressed_consumed < entry.compressed_size) {
				const uint64_t remaining = entry.compressed_size - compressed_consumed;
				const uint64_t to_read = MIN(remaining, static_cast<uint64_t>(stream_in_buf.size()));
				const uint64_t got = f->get_buffer(stream_in_buf.ptrw(), to_read);
				if (got != to_read) {
					last_error = ERR_FILE_CORRUPT;
					return 0;
				}
				compressed_consumed += got;
				stream_in_pos = 0;
				stream_in_size = static_cast<size_t>(got);
			} else if (stream_frame_done) {
				last_error = ERR_FILE_CORRUPT;
				return 0;
			}
		}

		ZSTD_inBuffer in_b = { stream_in_buf.ptr(), stream_in_size, stream_in_pos };
		ZSTD_outBuffer out_b = { stream_out_buf.ptrw(), static_cast<size_t>(stream_out_buf.size()), 0 };

		const size_t ret = ZSTD_decompressStream(dctx, &out_b, &in_b);
		if (ZSTD_isError(ret)) {
			last_error = ERR_FILE_CORRUPT;
			return 0;
		}

		stream_in_pos = in_b.pos;
		stream_out_pos = 0;
		stream_out_size = out_b.pos;
		if (ret == 0) {
			stream_frame_done = true;
		}

		if (out_b.pos == 0) {
			if (stream_frame_done && pos < entry.uncompressed_size) {
				last_error = ERR_FILE_CORRUPT;
				return 0;
			}
			if (compressed_consumed >= entry.compressed_size && stream_in_pos >= stream_in_size) {
				last_error = ERR_FILE_CORRUPT;
				return 0;
			}
		}
	}

	if (pos > entry.uncompressed_size) {
		last_error = ERR_FILE_CORRUPT;
		return 0;
	}

	return total_written;
}

FileAccessGpak::FileAccessGpak(const String &p_path, const GpakPackSource::MountedEntry &p_entry) {
	path = p_path;
	entry = p_entry;
	pos = 0;
	eof = false;
	last_error = OK;

	if (!gpak_checked_add(entry.archive_offset, entry.data_offset, abs_data_offset)) {
		last_error = ERR_FILE_CORRUPT;
		return;
	}

	if (entry.uncompressed_size == 0) {
		if (entry.compressed_size != 0 || entry.codec != GPAK_CODEC_RAW) {
			last_error = ERR_FILE_CORRUPT;
			return;
		}
		open_ok = true;
		return;
	}

	Error err = OK;
	f = FileAccess::open(entry.pack_path, FileAccess::READ | FileAccess::SKIP_PACK, &err);
	if (err != OK || f.is_null()) {
		last_error = err != OK ? err : ERR_CANT_OPEN;
		return;
	}

	if (entry.codec == GPAK_CODEC_RAW) {
		f->seek(abs_data_offset);
		open_ok = true;
		return;
	}

	if (entry.codec == GPAK_CODEC_ZSTD) {
		if (entry.uncompressed_size <= GPAK_ZSTD_SINGLE_SHOT_MAX) {
			Vector<uint8_t> comp_buf;
			if (comp_buf.resize(static_cast<int64_t>(entry.compressed_size)) != OK) {
				last_error = ERR_OUT_OF_MEMORY;
				_cleanup();
				return;
			}
			f->seek(abs_data_offset);
			if (!_read_exact(f, comp_buf.ptrw(), entry.compressed_size)) {
				last_error = ERR_FILE_CORRUPT;
				_cleanup();
				return;
			}
			f = Ref<FileAccess>();

			if (decompressed_buf.resize(static_cast<int64_t>(entry.uncompressed_size)) != OK) {
				last_error = ERR_OUT_OF_MEMORY;
				_cleanup();
				return;
			}

			ZSTD_DCtx *local_dctx = ZSTD_createDCtx();
			if (local_dctx == nullptr) {
				last_error = ERR_OUT_OF_MEMORY;
				_cleanup();
				return;
			}
			const size_t ret = ZSTD_decompressDCtx(
					local_dctx,
					decompressed_buf.ptrw(),
					static_cast<size_t>(entry.uncompressed_size),
					comp_buf.ptr(),
					static_cast<size_t>(entry.compressed_size));
			ZSTD_freeDCtx(local_dctx);

			if (ZSTD_isError(ret) || static_cast<uint64_t>(ret) != entry.uncompressed_size) {
				last_error = ERR_FILE_CORRUPT;
				_cleanup();
				return;
			}

			open_ok = true;
			return;
		} else {
			dctx = ZSTD_createDCtx();
			if (dctx == nullptr) {
				last_error = ERR_OUT_OF_MEMORY;
				_cleanup();
				return;
			}
			if (stream_in_buf.resize(static_cast<int64_t>(GPAK_STREAM_BUF_SIZE)) != OK ||
					stream_out_buf.resize(static_cast<int64_t>(GPAK_STREAM_BUF_SIZE)) != OK) {
				last_error = ERR_OUT_OF_MEMORY;
				_cleanup();
				return;
			}
			streaming_zstd = true;
			if (!_reset_zstd_stream()) {
				_cleanup();
				return;
			}
			open_ok = true;
			return;
		}
	}

	last_error = ERR_FILE_CORRUPT;
	_cleanup();
}

FileAccessGpak::~FileAccessGpak() {
	_cleanup();
}

Error FileAccessGpak::open_internal(const String &p_path, int p_mode_flags) {
	ERR_PRINT("Can't open gpak-referenced file directly.");
	return ERR_UNAVAILABLE;
}

bool FileAccessGpak::is_open() const {
	return open_ok;
}

void FileAccessGpak::seek(uint64_t p_position) {
	ERR_FAIL_COND_MSG(!open_ok, "File must be opened before use.");

	if (p_position > entry.uncompressed_size) {
		eof = true;
		pos = p_position;
		return;
	}

	eof = false;

	if (entry.uncompressed_size == 0) {
		pos = p_position;
		return;
	}

	if (entry.codec == GPAK_CODEC_RAW) {
		f->seek(abs_data_offset + p_position);
		pos = p_position;
		return;
	}

	if (!streaming_zstd) {
		pos = p_position;
		return;
	}

	if (p_position < pos) {
		if (!_reset_zstd_stream()) {
			return;
		}
	}
	if (p_position > pos) {
		const uint64_t to_skip = p_position - pos;
		const uint64_t skipped = _read_zstd_stream(nullptr, to_skip);
		if (skipped != to_skip) {
			last_error = ERR_FILE_CORRUPT;
		}
	}
}

void FileAccessGpak::seek_end(int64_t p_position) {
	int64_t target = static_cast<int64_t>(entry.uncompressed_size) + p_position;
	if (target < 0) {
		target = 0;
	}
	seek(static_cast<uint64_t>(target));
}

uint64_t FileAccessGpak::get_position() const {
	return pos;
}

uint64_t FileAccessGpak::get_length() const {
	return entry.uncompressed_size;
}

bool FileAccessGpak::eof_reached() const {
	return eof;
}

uint64_t FileAccessGpak::get_buffer(uint8_t *p_dst, uint64_t p_length) const {
	ERR_FAIL_COND_V_MSG(!open_ok, 0, "File must be opened before use.");
	ERR_FAIL_COND_V(!p_dst && p_length > 0, 0);

	if (last_error == ERR_FILE_CORRUPT) {
		return 0;
	}
	if (eof) {
		return 0;
	}
	if (p_length == 0) {
		return 0;
	}

	uint64_t to_read = p_length;
	if (pos >= entry.uncompressed_size) {
		eof = true;
		return 0;
	}
	const uint64_t remaining = entry.uncompressed_size - pos;
	if (to_read > remaining) {
		eof = true;
		to_read = remaining;
	}

	if (to_read == 0) {
		return 0;
	}

	if (entry.codec == GPAK_CODEC_RAW) {
		const uint64_t got = f->get_buffer(p_dst, to_read);
		pos += got;
		if (got != to_read) {
			last_error = ERR_FILE_CORRUPT;
		}
		return got;
	}

	if (!streaming_zstd) {
		memcpy(p_dst, decompressed_buf.ptr() + pos, static_cast<size_t>(to_read));
		pos += to_read;
		return to_read;
	}

	return _read_zstd_stream(p_dst, to_read);
}

void FileAccessGpak::set_big_endian(bool p_big_endian) {
	FileAccess::set_big_endian(p_big_endian);
	if (f.is_valid()) {
		f->set_big_endian(p_big_endian);
	}
}

Error FileAccessGpak::get_error() const {
	if (last_error != OK) {
		return last_error;
	}
	if (eof) {
		return ERR_FILE_EOF;
	}
	return OK;
}

void FileAccessGpak::flush() {
	ERR_FAIL();
}

bool FileAccessGpak::store_buffer(const uint8_t *p_src, uint64_t p_length) {
	ERR_FAIL_V(false);
}

bool FileAccessGpak::file_exists(const String &p_name) {
	return false;
}

void FileAccessGpak::close() {
	_cleanup();
}

void GpakArchive::_bind_methods() {
	ClassDB::bind_static_method("GpakArchive", D_METHOD("mount", "path", "replace_files", "mount_prefix_override"), &GpakArchive::mount, DEFVAL(true), DEFVAL(String()));
	ClassDB::bind_static_method("GpakArchive", D_METHOD("list_entries", "path"), &GpakArchive::list_entries);
	ClassDB::bind_static_method("GpakArchive", D_METHOD("inspect", "path"), &GpakArchive::inspect);
	ClassDB::bind_static_method("GpakArchive", D_METHOD("verify", "path", "verify_blobs"), &GpakArchive::verify, DEFVAL(false));
}

Error GpakArchive::mount(const String &p_path, bool p_replace_files, const String &p_mount_prefix_override) {
	GpakPackSource *src = GpakPackSource::get_singleton();
	ERR_FAIL_NULL_V_MSG(src, ERR_UNCONFIGURED, "GpakPackSource is not registered.");
	if (!src->try_open_pack_with_prefix(p_path, p_replace_files, 0, p_mount_prefix_override)) {
		return ERR_FILE_CANT_OPEN;
	}
	return OK;
}

PackedStringArray GpakArchive::list_entries(const String &p_path) {
	PackedStringArray out;
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ | FileAccess::SKIP_PACK);
	if (f.is_null()) {
		return out;
	}
	ParsedGpakArchive parsed;
	if (!_parse_and_validate_gpak(f, 0, parsed)) {
		return out;
	}
	out.resize(parsed.entry_paths.size());
	for (int64_t i = 0; i < parsed.entry_paths.size(); i++) {
		out.write[i] = parsed.entry_paths[i];
	}
	return out;
}

Dictionary GpakArchive::inspect(const String &p_path) {
	Dictionary info;
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ | FileAccess::SKIP_PACK);
	if (f.is_null()) {
		return info;
	}
	ParsedGpakArchive parsed;
	if (!_parse_and_validate_gpak(f, 0, parsed)) {
		return info;
	}

	uint64_t total_uncompressed = 0;
	uint64_t total_compressed = 0;
	for (int64_t i = 0; i < parsed.blobs.size(); i++) {
		total_uncompressed += parsed.blobs[i].uncompressed_size;
		total_compressed += parsed.blobs[i].compressed_size;
	}

	info["version"] = static_cast<int64_t>(parsed.header.version);
	info["chunk_index"] = static_cast<int64_t>(parsed.header.chunk_index);
	info["is_delta"] = (parsed.header.flags & GPAK_HEADER_FLAG_DELTA) != 0;
	info["mount_prefix"] = parsed.mount_prefix;
	info["entry_count"] = static_cast<int64_t>(parsed.header.entry_count);
	info["blob_count"] = static_cast<int64_t>(parsed.header.blob_count);
	info["total_uncompressed_bytes"] = static_cast<int64_t>(total_uncompressed);
	info["total_compressed_bytes"] = static_cast<int64_t>(total_compressed);
	return info;
}

bool GpakArchive::verify(const String &p_path, bool p_verify_blobs) {
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ | FileAccess::SKIP_PACK);
	if (f.is_null()) {
		return false;
	}
	ParsedGpakArchive parsed;
	if (!_parse_and_validate_gpak(f, 0, parsed)) {
		return false;
	}
	if (!p_verify_blobs) {
		return true;
	}

	Vector<uint8_t> io_buf;
	if (io_buf.resize(static_cast<int64_t>(GPAK_STREAM_BUF_SIZE)) != OK) {
		return false;
	}
	Vector<uint8_t> out_buf;
	if (out_buf.resize(static_cast<int64_t>(GPAK_STREAM_BUF_SIZE)) != OK) {
		return false;
	}

	ZSTD_DCtx *dctx = nullptr;

	for (int64_t i = 0; i < parsed.blobs.size(); i++) {
		const GpakBlobRecord &blob = parsed.blobs[i];
		CryptoCore::SHA256Context sha;
		if (sha.start() != OK) {
			if (dctx != nullptr) {
				ZSTD_freeDCtx(dctx);
			}
			return false;
		}

		uint32_t crc = 0;
		f->seek(blob.data_offset);

		if (blob.codec == GPAK_CODEC_RAW) {
			uint64_t remaining = blob.compressed_size;
			while (remaining > 0) {
				const uint64_t chunk = MIN(remaining, static_cast<uint64_t>(io_buf.size()));
				if (!_read_exact(f, io_buf.ptrw(), chunk)) {
					if (dctx != nullptr) {
						ZSTD_freeDCtx(dctx);
					}
					return false;
				}
				crc = gpak_crc32_update(crc, io_buf.ptr(), static_cast<size_t>(chunk));
				sha.update(io_buf.ptr(), static_cast<size_t>(chunk));
				remaining -= chunk;
			}
		} else if (blob.codec == GPAK_CODEC_ZSTD) {
			if (dctx == nullptr) {
				dctx = ZSTD_createDCtx();
				if (dctx == nullptr) {
					return false;
				}
			} else {
				if (ZSTD_isError(ZSTD_DCtx_reset(dctx, ZSTD_reset_session_only))) {
					ZSTD_freeDCtx(dctx);
					return false;
				}
			}

			uint64_t remaining = blob.compressed_size;
			uint64_t total_out = 0;
			size_t last_ret = 1;
			while (remaining > 0) {
				const uint64_t chunk = MIN(remaining, static_cast<uint64_t>(io_buf.size()));
				if (!_read_exact(f, io_buf.ptrw(), chunk)) {
					ZSTD_freeDCtx(dctx);
					return false;
				}
				crc = gpak_crc32_update(crc, io_buf.ptr(), static_cast<size_t>(chunk));
				remaining -= chunk;

				ZSTD_inBuffer in_b = { io_buf.ptr(), static_cast<size_t>(chunk), 0 };
				bool out_full = false;
				while (in_b.pos < in_b.size || (out_full && last_ret != 0)) {
					ZSTD_outBuffer out_b = { out_buf.ptrw(), static_cast<size_t>(out_buf.size()), 0 };
					last_ret = ZSTD_decompressStream(dctx, &out_b, &in_b);
					if (ZSTD_isError(last_ret)) {
						ZSTD_freeDCtx(dctx);
						return false;
					}
					if (out_b.pos > 0) {
						sha.update(out_buf.ptr(), out_b.pos);
						total_out += out_b.pos;
					}
					out_full = (out_b.pos == out_b.size);
				}
			}
			if (last_ret != 0 || total_out != blob.uncompressed_size) {
				ZSTD_freeDCtx(dctx);
				return false;
			}
		} else {
			if (dctx != nullptr) {
				ZSTD_freeDCtx(dctx);
			}
			return false;
		}

		if (crc != blob.payload_crc32) {
			if (dctx != nullptr) {
				ZSTD_freeDCtx(dctx);
			}
			return false;
		}

		unsigned char hash[32] = {};
		if (sha.finish(hash) != OK || memcmp(hash, blob.content_sha256, 32) != 0) {
			if (dctx != nullptr) {
				ZSTD_freeDCtx(dctx);
			}
			return false;
		}
	}

	if (dctx != nullptr) {
		ZSTD_freeDCtx(dctx);
	}
	return true;
}
