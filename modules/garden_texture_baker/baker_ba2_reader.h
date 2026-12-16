/**************************************************************************/
/*  baker_ba2_reader.h                                                    */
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

#include "core/error/error_list.h"
#include "core/io/file_access.h"
#include "core/os/mutex.h"
#include "core/string/ustring.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace GardenBaker {

static constexpr uint32_t BA2_MAGIC_BTDX = 0x58445442U;
static constexpr uint32_t BA2_TAG_GNRL = 0x4C524E47U;
static constexpr uint32_t BA2_TAG_DX10 = 0x30315844U;
static constexpr uint32_t BA2_CHUNK_SENTINEL = 0xBAADF00DU;
static constexpr uint16_t BA2_GNRL_CHUNK_HDR_SIZE = 0x10U;
static constexpr uint64_t BA2_MAX_EXTRACT_BYTES = 512ULL * 1024ULL * 1024ULL;

struct Ba2Chunk {
	uint64_t offset = 0;
	uint32_t packed_size = 0; // 0 means stored/uncompressed.
	uint32_t unpacked_size = 0;
};

struct Ba2Entry {
	String normalized_path;
	uint32_t first_chunk = 0;
	uint8_t chunk_count = 0;
	uint64_t unpacked_total = 0;
	bool oversized_packed = false;
};

struct Ba2ArchiveIndex {
	String file_path;
	uint32_t version = 0;
	std::vector<Ba2Chunk> chunks;
	std::vector<Ba2Entry> entries;
};

bool normalize_ba2_game_path(const String &p_raw, String &r_norm);
bool is_supported_audio_ext(const String &p_norm_path);
bool is_audio_archive_path(const String &p_norm_path);
bool build_virtual_gfuz_path(const String &p_game_path, String &r_virtual_path);

Error index_ba2_gnrl_archive(
		const String &p_path,
		bool p_skip_non_gnrl,
		bool p_audio_only,
		Ba2ArchiveIndex &r_index,
		String &r_error);

Error read_ba2_entry_from_file(
		FileAccess *p_file,
		const Ba2ArchiveIndex &p_archive,
		const Ba2Entry &p_entry,
		std::vector<uint8_t> &r_out,
		std::vector<uint8_t> &r_scratch,
		String &r_error);

// Call-scoped pool of per-worker BA2 FileAccess handle sets (zero global read lock,
// deterministic teardown before batch returns — never leaks thread_local Godot Refs).
struct Ba2WorkerSlot {
	std::vector<Ref<FileAccess>> handles;
	std::vector<uint8_t> read_scratch;
	std::vector<uint8_t> raw_buf;
};

class Ba2HandlePool {
	const std::vector<Ba2ArchiveIndex> &archives;
	Mutex pool_mutex;
	std::vector<std::unique_ptr<Ba2WorkerSlot>> idle_slots;

public:
	explicit Ba2HandlePool(const std::vector<Ba2ArchiveIndex> &p_archives) :
			archives(p_archives) {}

	std::unique_ptr<Ba2WorkerSlot> acquire();
	void release(std::unique_ptr<Ba2WorkerSlot> p_slot);

	Error read_entry(
			Ba2WorkerSlot &r_slot,
			uint32_t p_archive_idx,
			uint32_t p_entry_idx,
			std::vector<uint8_t> &r_out,
			String &r_error);
};

} // namespace GardenBaker
