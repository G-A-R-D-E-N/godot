/**************************************************************************/
/*  baker_ba2_reader.cpp                                                  */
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

#include "baker_ba2_reader.h"

#include "core/io/compression.h"
#include "core/io/marshalls.h"

#include <cstring>
#include <utility>

namespace GardenBaker {

namespace {

static constexpr size_t BA2_HEADER_BYTES = 24;
static constexpr size_t BA2_ENTRY_HDR_BYTES = 16;
static constexpr size_t BA2_CHUNK_REC_BYTES = 20;

static constexpr char32_t kWin1252C1[32] = {
	0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
	0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
	0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
	0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

String decode_win1252_path(const uint8_t *p_bytes, size_t p_len) {
	String out;
	if (p_len == 0) {
		return out;
	}
	out.resize_uninitialized(static_cast<int>(p_len) + 1);
	char32_t *dst = out.ptrw();
	for (size_t i = 0; i < p_len; i++) {
		const uint8_t b = p_bytes[i];
		if (b < 0x80U) {
			dst[i] = static_cast<char32_t>(b);
		} else if (b < 0xA0U) {
			dst[i] = kWin1252C1[b - 0x80U];
		} else {
			dst[i] = static_cast<char32_t>(b);
		}
	}
	dst[p_len] = 0;
	return out;
}

bool is_supported_gnrl_version(uint32_t p_ver) {
	return p_ver == 1U || p_ver == 7U || p_ver == 8U;
}

struct RawEntryMeta {
	uint32_t first_chunk = 0;
	uint8_t chunk_count = 0;
	uint64_t unpacked_total = 0;
	bool oversized_packed = false;
};

Error parse_ba2_entry_table(
		FileAccess *p_file,
		uint64_t p_file_len,
		uint32_t p_file_count,
		std::vector<Ba2Chunk> &r_chunks,
		std::vector<RawEntryMeta> &r_entries,
		String &r_error) {
	const uint64_t table_bytes = p_file_len - MIN(p_file_len, p_file->get_position());
	if (p_file_count > table_bytes / BA2_ENTRY_HDR_BYTES) {
		r_error = "BA2 file count exceeds record table size";
		return ERR_FILE_CORRUPT;
	}
	r_entries.reserve(p_file_count);
	r_chunks.reserve(p_file_count);

	uint8_t eh[BA2_ENTRY_HDR_BYTES];
	uint8_t cr[BA2_CHUNK_REC_BYTES];
	for (uint32_t i = 0; i < p_file_count; i++) {
		if (p_file->get_buffer(eh, BA2_ENTRY_HDR_BYTES) != BA2_ENTRY_HDR_BYTES) {
			r_error = vformat("BA2 truncated reading entry header %d", static_cast<int64_t>(i));
			return ERR_FILE_CORRUPT;
		}
		const uint8_t chunk_count = eh[13];
		const uint16_t chunk_hdr_size = decode_uint16(eh + 14);
		if (chunk_hdr_size != BA2_GNRL_CHUNK_HDR_SIZE) {
			r_error = vformat("BA2 entry %d has unsupported chunk header size 0x%x", static_cast<int64_t>(i), chunk_hdr_size);
			return ERR_FILE_CORRUPT;
		}
		RawEntryMeta meta;
		meta.first_chunk = static_cast<uint32_t>(r_chunks.size());
		meta.chunk_count = chunk_count;
		for (uint8_t c = 0; c < chunk_count; c++) {
			if (p_file->get_buffer(cr, BA2_CHUNK_REC_BYTES) != BA2_CHUNK_REC_BYTES) {
				r_error = vformat("BA2 truncated reading chunk %d of entry %d", c, static_cast<int64_t>(i));
				return ERR_FILE_CORRUPT;
			}
			const uint64_t offset = decode_uint64(cr + 0);
			const uint32_t packed_size = decode_uint32(cr + 8);
			const uint32_t unpacked_size = decode_uint32(cr + 12);
			const uint32_t sentinel = decode_uint32(cr + 16);
			if (sentinel != BA2_CHUNK_SENTINEL) {
				r_error = vformat("BA2 entry %d chunk %d invalid sentinel", static_cast<int64_t>(i), c);
				return ERR_FILE_CORRUPT;
			}
			const uint64_t disk_len = packed_size != 0U ? packed_size : unpacked_size;
			if (offset > p_file_len || disk_len > p_file_len - offset) {
				r_error = vformat("BA2 entry %d chunk %d out of bounds", static_cast<int64_t>(i), c);
				return ERR_FILE_CORRUPT;
			}
			// Above zlib's worst-case expansion, so packed_size alone cannot force a huge scratch buffer.
			if (packed_size != 0U && packed_size > uint64_t(unpacked_size) + (unpacked_size >> 8) + 64U) {
				meta.oversized_packed = true;
			}
			if (unpacked_size > BA2_MAX_EXTRACT_BYTES - meta.unpacked_total) {
				r_error = vformat("BA2 entry %d exceeds extraction size limit", static_cast<int64_t>(i));
				return ERR_FILE_CORRUPT;
			}
			meta.unpacked_total += unpacked_size;
			r_chunks.push_back(Ba2Chunk{ offset, packed_size, unpacked_size });
		}
		r_entries.push_back(meta);
	}
	return OK;
}

struct Ba2StringTableSource {
	FileAccess *file = nullptr;
	uint64_t file_len = 0;
	uint64_t str_offset = 0;
};

Error parse_ba2_string_table(
		const Ba2StringTableSource &p_src,
		bool p_audio_only,
		const std::vector<Ba2Chunk> &p_all_chunks,
		const std::vector<RawEntryMeta> &p_raw_entries,
		Ba2ArchiveIndex &r_index,
		String &r_error) {
	if (p_raw_entries.empty()) {
		return OK;
	}
	if (p_src.str_offset == 0 || p_src.str_offset >= p_src.file_len) {
		r_error = "BA2 string table offset missing or past EOF";
		return ERR_FILE_CORRUPT;
	}
	const uint64_t table_len = p_src.file_len - p_src.str_offset;
	if (table_len > BA2_MAX_EXTRACT_BYTES) {
		r_error = "BA2 string table exceeds size limit";
		return ERR_FILE_CORRUPT;
	}
	std::vector<uint8_t> str_buf(static_cast<size_t>(table_len));
	p_src.file->seek(p_src.str_offset);
	if (p_src.file->get_buffer(str_buf.data(), table_len) != table_len) {
		r_error = "BA2 truncated reading string table";
		return ERR_FILE_CORRUPT;
	}

	size_t cursor = 0;
	r_index.entries.reserve(p_audio_only ? (p_raw_entries.size() / 2 + 16) : p_raw_entries.size());
	for (size_t i = 0; i < p_raw_entries.size(); i++) {
		if (cursor + 2 > str_buf.size()) {
			r_error = vformat("BA2 string table truncated at entry %d", static_cast<int64_t>(i));
			return ERR_FILE_CORRUPT;
		}
		const uint16_t slen = decode_uint16(str_buf.data() + cursor);
		cursor += 2;
		if (slen > str_buf.size() - cursor) {
			r_error = vformat("BA2 string table entry %d length exceeds EOF", static_cast<int64_t>(i));
			return ERR_FILE_CORRUPT;
		}
		const String raw_path = decode_win1252_path(str_buf.data() + cursor, slen);
		cursor += slen;

		String norm;
		if (!normalize_ba2_game_path(raw_path, norm)) {
			continue;
		}
		if (p_audio_only && !is_audio_archive_path(norm)) {
			continue;
		}
		const RawEntryMeta &rm = p_raw_entries[i];
		Ba2Entry out;
		out.normalized_path = norm;
		out.first_chunk = static_cast<uint32_t>(r_index.chunks.size());
		out.chunk_count = rm.chunk_count;
		out.unpacked_total = rm.unpacked_total;
		out.oversized_packed = rm.oversized_packed;
		for (uint8_t c = 0; c < rm.chunk_count; c++) {
			r_index.chunks.push_back(p_all_chunks[rm.first_chunk + c]);
		}
		r_index.entries.push_back(std::move(out));
	}
	return OK;
}

} // namespace

bool normalize_ba2_game_path(const String &p_raw, String &r_norm) {
	const String trimmed = p_raw.strip_edges();
	if (trimmed.is_empty() || trimmed.contains(":")) {
		return false;
	}
	if (trimmed.begins_with("/") || trimmed.begins_with("\\")) {
		return false;
	}
	String s = trimmed.replace("\\", "/");
	while (s.begins_with("/")) {
		s = s.substr(1);
	}
	while (s.ends_with("/")) {
		s = s.substr(0, s.length() - 1);
	}
	if (s.is_empty()) {
		return false;
	}
	const PackedStringArray parts = s.split("/");
	for (int i = 0; i < parts.size(); i++) {
		const String &seg = parts[i];
		if (seg.is_empty() || seg == "." || seg == "..") {
			return false;
		}
	}
	r_norm = s.to_lower();
	return true;
}

bool is_supported_audio_ext(const String &p_norm_path) {
	return p_norm_path.ends_with(".fuz") || p_norm_path.ends_with(".xwm") || p_norm_path.ends_with(".wav");
}

bool is_audio_archive_path(const String &p_norm_path) {
	if (!is_supported_audio_ext(p_norm_path)) {
		return false;
	}
	return p_norm_path.begins_with("sound/") || p_norm_path.begins_with("music/");
}

bool build_virtual_gfuz_path(const String &p_game_path, String &r_virtual_path) {
	String canonical;
	if (!normalize_ba2_game_path(p_game_path, canonical)) {
		return false;
	}
	const int slash = canonical.rfind("/");
	const int dot = canonical.rfind(".");
	if (dot > slash && dot + 1 < canonical.length()) {
		const String no_ext = canonical.substr(0, dot);
		const String ext = canonical.substr(dot + 1);
		r_virtual_path = "audio/" + no_ext + "_" + ext + ".gfuz";
	} else {
		r_virtual_path = "audio/" + canonical + ".gfuz";
	}
	return true;
}

Error index_ba2_gnrl_archive(
		const String &p_path,
		bool p_skip_non_gnrl,
		bool p_audio_only,
		Ba2ArchiveIndex &r_index,
		String &r_error) {
	r_index = Ba2ArchiveIndex{};
	r_index.file_path = p_path;

	Error open_err = OK;
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ | FileAccess::SKIP_PACK, &open_err);
	if (open_err != OK || f.is_null()) {
		r_error = vformat("could not open BA2 '%s' (%d)", p_path, static_cast<int>(open_err));
		return open_err != OK ? open_err : ERR_FILE_NOT_FOUND;
	}

	const uint64_t file_len = f->get_length();
	if (file_len < BA2_HEADER_BYTES) {
		r_error = vformat("BA2 '%s' truncated before 24-byte header", p_path);
		return ERR_FILE_CORRUPT;
	}

	uint8_t hdr[BA2_HEADER_BYTES];
	if (f->get_buffer(hdr, BA2_HEADER_BYTES) != BA2_HEADER_BYTES) {
		r_error = vformat("BA2 '%s' header read failed", p_path);
		return ERR_FILE_CANT_READ;
	}
	if (decode_uint32(hdr + 0) != BA2_MAGIC_BTDX) {
		r_error = vformat("'%s' is not a BA2 archive (missing BTDX magic)", p_path);
		return ERR_FILE_UNRECOGNIZED;
	}
	const uint32_t version = decode_uint32(hdr + 4);
	const uint32_t tag = decode_uint32(hdr + 8);
	const uint32_t file_count = decode_uint32(hdr + 12);
	const uint64_t str_offset = decode_uint64(hdr + 16);

	if (tag != BA2_TAG_GNRL) {
		if (p_skip_non_gnrl && tag == BA2_TAG_DX10) {
			return OK;
		}
		r_error = vformat("BA2 '%s' has unsupported content tag 0x%x", p_path, tag);
		return ERR_FILE_UNRECOGNIZED;
	}
	if (!is_supported_gnrl_version(version)) {
		r_error = vformat("BA2 '%s' has unsupported GNRL version %d", p_path, version);
		return ERR_FILE_UNRECOGNIZED;
	}
	r_index.version = version;

	std::vector<Ba2Chunk> all_chunks;
	std::vector<RawEntryMeta> raw_entries;
	const Error tbl_err = parse_ba2_entry_table(f.ptr(), file_len, file_count, all_chunks, raw_entries, r_error);
	if (tbl_err != OK) {
		return tbl_err;
	}
	const Ba2StringTableSource str_src{ f.ptr(), file_len, str_offset };
	return parse_ba2_string_table(str_src, p_audio_only, all_chunks, raw_entries, r_index, r_error);
}

Error read_ba2_entry_from_file(
		FileAccess *p_file,
		const Ba2ArchiveIndex &p_archive,
		const Ba2Entry &p_entry,
		std::vector<uint8_t> &r_out,
		std::vector<uint8_t> &r_scratch,
		String &r_error) {
	if (p_file == nullptr) {
		r_error = "null BA2 file handle";
		return ERR_INVALID_PARAMETER;
	}
	if (p_entry.unpacked_total > BA2_MAX_EXTRACT_BYTES) {
		r_error = "BA2 entry exceeds extraction limit";
		return ERR_OUT_OF_MEMORY;
	}
	if (p_entry.oversized_packed) {
		r_error = "BA2 entry has a chunk whose packed size is larger than its data";
		return ERR_FILE_CORRUPT;
	}
	r_out.resize(static_cast<size_t>(p_entry.unpacked_total));
	size_t write_pos = 0;

	for (uint8_t c = 0; c < p_entry.chunk_count; c++) {
		const Ba2Chunk &ch = p_archive.chunks[p_entry.first_chunk + c];
		if (ch.unpacked_size == 0) {
			continue;
		}
		p_file->seek(ch.offset);
		if (ch.packed_size == 0) {
			if (p_file->get_buffer(r_out.data() + write_pos, ch.unpacked_size) != ch.unpacked_size) {
				r_error = "short read on stored BA2 chunk";
				return ERR_FILE_CANT_READ;
			}
			write_pos += ch.unpacked_size;
			continue;
		}
		const uint64_t file_len = p_file->get_length();
		if (ch.offset > file_len || ch.packed_size > file_len - ch.offset) {
			r_error = "BA2 compressed chunk runs past the end of the archive";
			return ERR_FILE_CORRUPT;
		}
		r_scratch.resize(ch.packed_size);
		if (p_file->get_buffer(r_scratch.data(), ch.packed_size) != ch.packed_size) {
			r_error = "short read on compressed BA2 chunk";
			return ERR_FILE_CANT_READ;
		}
		const int64_t dec = Compression::decompress(
				r_out.data() + write_pos,
				static_cast<int64_t>(ch.unpacked_size),
				r_scratch.data(),
				static_cast<int64_t>(ch.packed_size),
				Compression::MODE_DEFLATE);
		if (dec != static_cast<int64_t>(ch.unpacked_size)) {
			r_error = vformat("zlib inflate failed on BA2 chunk (got %d, expected %d)", dec, static_cast<int64_t>(ch.unpacked_size));
			return ERR_FILE_CORRUPT;
		}
		write_pos += ch.unpacked_size;
	}
	return OK;
}

std::unique_ptr<Ba2WorkerSlot> Ba2HandlePool::acquire() {
	{
		MutexLock lock(pool_mutex);
		if (!idle_slots.empty()) {
			std::unique_ptr<Ba2WorkerSlot> slot = std::move(idle_slots.back());
			idle_slots.pop_back();
			return slot;
		}
	}
	std::unique_ptr<Ba2WorkerSlot> slot = std::make_unique<Ba2WorkerSlot>();
	slot->handles.resize(archives.size());
	return slot;
}

void Ba2HandlePool::release(std::unique_ptr<Ba2WorkerSlot> p_slot) {
	if (!p_slot) {
		return;
	}
	MutexLock lock(pool_mutex);
	idle_slots.push_back(std::move(p_slot));
}

Error Ba2HandlePool::read_entry(
		Ba2WorkerSlot &r_slot,
		uint32_t p_archive_idx,
		uint32_t p_entry_idx,
		std::vector<uint8_t> &r_out,
		String &r_error) {
	if (p_archive_idx >= archives.size() || p_entry_idx >= archives[p_archive_idx].entries.size()) {
		r_error = "BA2 archive/entry index out of range";
		return ERR_INVALID_PARAMETER;
	}
	const Ba2ArchiveIndex &arch = archives[p_archive_idx];
	Ref<FileAccess> &handle = r_slot.handles[p_archive_idx];
	if (handle.is_null()) {
		Error err = OK;
		handle = FileAccess::open(arch.file_path, FileAccess::READ | FileAccess::SKIP_PACK, &err);
		if (err != OK || handle.is_null()) {
			r_error = vformat("worker failed to open BA2 '%s' (%d)", arch.file_path, static_cast<int>(err));
			return err != OK ? err : ERR_FILE_CANT_OPEN;
		}
	}
	return read_ba2_entry_from_file(handle.ptr(), arch, arch.entries[p_entry_idx], r_out, r_slot.read_scratch, r_error);
}

} // namespace GardenBaker
