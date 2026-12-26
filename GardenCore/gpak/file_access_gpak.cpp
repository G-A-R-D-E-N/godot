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

#include "GardenCore/gpak/gpak_parser.h"

#include <zstd.h>

namespace {

static constexpr size_t GPAK_STREAM_BUF_SIZE = 65536;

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
	return simplified.replace_char('\\', '/').simplify_path().trim_prefix("res://");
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
	if (!gpak_parse_and_validate(f, p_offset, parsed)) {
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
		if (!packed_data->has_path(full_virtual_path) || p_replace_files) {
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
		const HashMap<String, MountedEntry>::ConstIterator E = mounted_entries.find(_simplify_key(p_path));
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
	if (ZSTD_isError(ZSTD_DCtx_reset(dctx, ZSTD_reset_session_only))) {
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

bool FileAccessGpak::_refill_zstd_input() const {
	if (stream_in_pos < stream_in_size) {
		return true;
	}
	if (compressed_consumed < entry.compressed_size) {
		const uint64_t remaining = entry.compressed_size - compressed_consumed;
		const uint64_t to_read = MIN(remaining, static_cast<uint64_t>(stream_in_buf.size()));
		if (f->get_buffer(stream_in_buf.ptrw(), to_read) != to_read) {
			last_error = ERR_FILE_CORRUPT;
			return false;
		}
		compressed_consumed += to_read;
		stream_in_pos = 0;
		stream_in_size = static_cast<size_t>(to_read);
		return true;
	}
	if (stream_frame_done) {
		last_error = ERR_FILE_CORRUPT;
		return false;
	}
	return true;
}

bool FileAccessGpak::_finalize_zstd_stream() const {
	if (stream_out_pos < stream_out_size) {
		last_error = ERR_FILE_CORRUPT;
		return false;
	}

	while (!stream_frame_done || compressed_consumed < entry.compressed_size || stream_in_pos < stream_in_size) {
		if (stream_frame_done) {
			stream_frame_done = false;
		}
		if (!_refill_zstd_input()) {
			return false;
		}

		ZSTD_inBuffer in_b = { stream_in_buf.ptr(), stream_in_size, stream_in_pos };
		ZSTD_outBuffer out_b = { stream_out_buf.ptrw(), static_cast<size_t>(stream_out_buf.size()), 0 };
		const size_t ret = ZSTD_decompressStream(dctx, &out_b, &in_b);
		if (ZSTD_isError(ret) || out_b.pos > 0) {
			last_error = ERR_FILE_CORRUPT;
			return false;
		}

		const bool made_progress = (in_b.pos > stream_in_pos);
		stream_in_pos = in_b.pos;
		stream_frame_done = (ret == 0);
		if (!stream_frame_done && !made_progress) {
			last_error = ERR_FILE_CORRUPT;
			return false;
		}
	}

	if (!stream_frame_done || compressed_consumed != entry.compressed_size || stream_in_pos != stream_in_size) {
		last_error = ERR_FILE_CORRUPT;
		return false;
	}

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
		if (stream_frame_done) {
			if (compressed_consumed >= entry.compressed_size && stream_in_pos >= stream_in_size) {
				last_error = ERR_FILE_CORRUPT;
				return 0;
			}
			stream_frame_done = false;
		}
		if (!_refill_zstd_input()) {
			last_error = ERR_FILE_CORRUPT;
			return 0;
		}

		ZSTD_inBuffer in_b = { stream_in_buf.ptr(), stream_in_size, stream_in_pos };
		ZSTD_outBuffer out_b = { stream_out_buf.ptrw(), static_cast<size_t>(stream_out_buf.size()), 0 };
		const size_t ret = ZSTD_decompressStream(dctx, &out_b, &in_b);
		if (ZSTD_isError(ret)) {
			last_error = ERR_FILE_CORRUPT;
			return 0;
		}

		const bool made_progress = (in_b.pos > stream_in_pos) || (out_b.pos > 0);
		stream_in_pos = in_b.pos;
		stream_out_pos = 0;
		stream_out_size = out_b.pos;
		if (ret == 0) {
			stream_frame_done = true;
		}

		const bool has_more_input = (compressed_consumed < entry.compressed_size || stream_in_pos < stream_in_size);
		if (out_b.pos == 0 && (!has_more_input || !made_progress)) {
			last_error = ERR_FILE_CORRUPT;
			return 0;
		}
	}

	if (pos == entry.uncompressed_size && !_finalize_zstd_stream()) {
		return 0;
	}

	return total_written;
}

bool FileAccessGpak::_open_zstd_single_shot() {
	Vector<uint8_t> comp_buf;
	if (comp_buf.resize(static_cast<int64_t>(entry.compressed_size)) != OK) {
		last_error = ERR_OUT_OF_MEMORY;
		return false;
	}
	f->seek(abs_data_offset);
	if (!gpak_read_exact(f, comp_buf.ptrw(), entry.compressed_size)) {
		last_error = ERR_FILE_CORRUPT;
		return false;
	}
	f = Ref<FileAccess>();

	if (decompressed_buf.resize(static_cast<int64_t>(entry.uncompressed_size)) != OK) {
		last_error = ERR_OUT_OF_MEMORY;
		return false;
	}

	ZSTD_DCtx *local_dctx = ZSTD_createDCtx();
	if (local_dctx == nullptr) {
		last_error = ERR_OUT_OF_MEMORY;
		return false;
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
		return false;
	}
	return true;
}

bool FileAccessGpak::_open_zstd_streaming() {
	dctx = ZSTD_createDCtx();
	if (dctx == nullptr) {
		last_error = ERR_OUT_OF_MEMORY;
		return false;
	}
	if (stream_in_buf.resize(static_cast<int64_t>(GPAK_STREAM_BUF_SIZE)) != OK ||
			stream_out_buf.resize(static_cast<int64_t>(GPAK_STREAM_BUF_SIZE)) != OK) {
		last_error = ERR_OUT_OF_MEMORY;
		return false;
	}
	streaming_zstd = true;
	return _reset_zstd_stream();
}

FileAccessGpak::FileAccessGpak(const String &p_path, const GpakPackSource::MountedEntry &p_entry) {
	path = p_path;
	entry = p_entry;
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
		const bool ok = (entry.uncompressed_size <= GPAK_ZSTD_SINGLE_SHOT_MAX)
				? _open_zstd_single_shot()
				: _open_zstd_streaming();
		if (ok) {
			open_ok = true;
			return;
		}
		_cleanup();
		return;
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

	if (p_position < pos && !_reset_zstd_stream()) {
		return;
	}
	if (p_position > pos) {
		const uint64_t to_skip = p_position - pos;
		if (_read_zstd_stream(nullptr, to_skip) != to_skip) {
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

	if (last_error == ERR_FILE_CORRUPT || eof || p_length == 0) {
		return 0;
	}
	if (pos >= entry.uncompressed_size) {
		eof = true;
		return 0;
	}

	uint64_t to_read = p_length;
	const uint64_t remaining = entry.uncompressed_size - pos;
	if (to_read > remaining) {
		eof = true;
		to_read = remaining;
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
	return eof ? ERR_FILE_EOF : OK;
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
