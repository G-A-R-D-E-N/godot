/**************************************************************************/
/*  gpak_format.h                                                         */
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

#include "core/io/marshalls.h"
#include "core/string/ustring.h"
#include "core/typedefs.h"

#include <cstdint>
#include <cstring>

static constexpr uint32_t GPAK_HEADER_MAGIC = 0x4B415047U;
static constexpr uint32_t GPAK_FOOTER_MAGIC = 0x54464B47U;
static constexpr uint16_t GPAK_FORMAT_VERSION_V1 = 1U;
static constexpr uint16_t GPAK_HEADER_SIZE = 64U;
static constexpr uint16_t GPAK_FOOTER_SIZE = 64U;
static constexpr uint64_t GPAK_BLOB_ALIGNMENT = 8ULL;

static constexpr uint32_t GPAK_HEADER_FLAG_FINALIZED = 1U << 0;
static constexpr uint32_t GPAK_HEADER_FLAG_DELTA = 1U << 1;
static constexpr uint32_t GPAK_HEADER_FLAGS_KNOWN_MASK = GPAK_HEADER_FLAG_FINALIZED | GPAK_HEADER_FLAG_DELTA;

static constexpr uint8_t GPAK_CODEC_RAW = 0U;
static constexpr uint8_t GPAK_CODEC_ZSTD = 1U;

static constexpr uint32_t GPAK_ENTRY_FLAG_TOMBSTONE = 1U << 0;
static constexpr uint32_t GPAK_ENTRY_FLAGS_KNOWN_MASK = GPAK_ENTRY_FLAG_TOMBSTONE;

static constexpr uint32_t GPAK_INVALID_INDEX = 0xFFFFFFFFU;
static constexpr uint32_t GPAK_MAX_PATH_LENGTH = 4096U;

static constexpr uint64_t GPAK_ZSTD_SINGLE_SHOT_MAX = 16ULL * 1024ULL * 1024ULL;
static constexpr uint64_t GPAK_MIN_CHUNK_BYTES = 1024ULL * 1024ULL;
static constexpr uint64_t GPAK_DEFAULT_CHUNK_BYTES = 2147483648ULL;
static constexpr uint64_t GPAK_ZSTD_MIN_COMPRESS_SIZE = 65ULL;

struct GpakHeader {
	uint32_t magic = GPAK_HEADER_MAGIC;
	uint16_t version = GPAK_FORMAT_VERSION_V1;
	uint16_t header_size = GPAK_HEADER_SIZE;
	uint32_t flags = 0;
	uint32_t chunk_index = 0;
	uint64_t footer_offset = 0;
	uint64_t toc_offset = 0;
	uint64_t blob_count = 0;
	uint64_t entry_count = 0;
	uint32_t mount_prefix_offset = 0;
	uint32_t mount_prefix_length = 0;
	uint32_t reserved = 0;
	uint32_t header_crc32 = 0;
};
static_assert(sizeof(GpakHeader) == 64, "GpakHeader must be exactly 64 bytes");

struct GpakBlobRecord {
	uint8_t content_sha256[32] = {};
	uint64_t data_offset = GPAK_HEADER_SIZE;
	uint64_t compressed_size = 0;
	uint64_t uncompressed_size = 0;
	uint8_t codec = GPAK_CODEC_RAW;
	uint8_t blob_flags = 0;
	uint16_t reserved = 0;
	uint32_t payload_crc32 = 0;
};
static_assert(sizeof(GpakBlobRecord) == 64, "GpakBlobRecord must be exactly 64 bytes");

struct GpakEntryRecord {
	uint64_t path_hash = 0;
	uint64_t path_offset = 0;
	uint32_t path_length = 0;
	uint32_t blob_index = GPAK_INVALID_INDEX;
	uint32_t entry_flags = 0;
	uint32_t reserved = 0;
};
static_assert(sizeof(GpakEntryRecord) == 32, "GpakEntryRecord must be exactly 32 bytes");

struct GpakHashBucket {
	uint64_t path_hash = 0;
	uint32_t entry_index = GPAK_INVALID_INDEX;
	uint32_t reserved = 0;
};
static_assert(sizeof(GpakHashBucket) == 16, "GpakHashBucket must be exactly 16 bytes");

struct GpakFooter {
	uint64_t blob_table_offset = 0;
	uint64_t entry_table_offset = 0;
	uint64_t string_table_offset = 0;
	uint64_t string_table_size = 0;
	uint64_t hash_table_offset = 0;
	uint64_t hash_bucket_count = 0;
	uint32_t toc_crc32 = 0;
	uint32_t version = GPAK_FORMAT_VERSION_V1;
	uint32_t magic = GPAK_FOOTER_MAGIC;
	uint32_t footer_crc32 = 0;
};
static_assert(sizeof(GpakFooter) == 64, "GpakFooter must be exactly 64 bytes");

static _FORCE_INLINE_ bool gpak_checked_add(uint64_t p_a, uint64_t p_b, uint64_t &r_out) {
	if (p_a > UINT64_MAX - p_b) {
		return false;
	}
	r_out = p_a + p_b;
	return true;
}

static _FORCE_INLINE_ bool gpak_checked_mul(uint64_t p_a, uint64_t p_b, uint64_t &r_out) {
	if (p_a != 0 && p_b > UINT64_MAX / p_a) {
		return false;
	}
	r_out = p_a * p_b;
	return true;
}

static _FORCE_INLINE_ bool gpak_is_power_of_two(uint64_t p_val) {
	return p_val != 0 && (p_val & (p_val - 1ULL)) == 0;
}

static _FORCE_INLINE_ uint64_t gpak_align_up_8(uint64_t p_val) {
	return (p_val + 7ULL) & ~7ULL;
}

static _FORCE_INLINE_ uint64_t gpak_fnv1a_64(const uint8_t *p_data, size_t p_len) {
	uint64_t h = 0xcbf29ce484222325ULL;
	for (size_t i = 0; i < p_len; i++) {
		h ^= static_cast<uint64_t>(p_data[i]);
		h *= 0x100000001b3ULL;
	}
	return h;
}

static inline uint32_t gpak_crc32_update(uint32_t p_crc, const uint8_t *p_data, size_t p_len) {
	struct Crc32Table {
		uint32_t entries[256] = {};
		Crc32Table() {
			for (uint32_t i = 0; i < 256; i++) {
				uint32_t c = i;
				for (int j = 0; j < 8; j++) {
					c = (c & 1U) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
				}
				entries[i] = c;
			}
		}
	};
	static const Crc32Table table;

	uint32_t crc = p_crc ^ 0xFFFFFFFFU;
	for (size_t i = 0; i < p_len; i++) {
		crc = table.entries[(crc ^ p_data[i]) & 0xFFU] ^ (crc >> 8);
	}
	return crc ^ 0xFFFFFFFFU;
}

static _FORCE_INLINE_ uint32_t gpak_crc32(const uint8_t *p_data, size_t p_len) {
	if (p_len == 0) {
		return 0;
	}
	return gpak_crc32_update(0, p_data, p_len);
}

static inline bool gpak_is_valid_utf8_no_nul(const uint8_t *p_data, size_t p_len) {
	size_t i = 0;
	while (i < p_len) {
		uint8_t c = p_data[i];
		if (c == 0) {
			return false;
		}
		if (c <= 0x7F) {
			i += 1;
		} else if ((c & 0xE0) == 0xC0) {
			if (i + 1 >= p_len) {
				return false;
			}
			uint8_t c1 = p_data[i + 1];
			if ((c1 & 0xC0) != 0x80 || c < 0xC2) {
				return false;
			}
			i += 2;
		} else if ((c & 0xF0) == 0xE0) {
			if (i + 2 >= p_len) {
				return false;
			}
			uint8_t c1 = p_data[i + 1];
			uint8_t c2 = p_data[i + 2];
			if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) {
				return false;
			}
			if (c == 0xE0 && c1 < 0xA0) {
				return false; // Overlong.
			}
			if (c == 0xED && c1 >= 0xA0) {
				return false; // UTF-16 surrogate.
			}
			i += 3;
		} else if ((c & 0xF8) == 0xF0) {
			if (i + 3 >= p_len) {
				return false;
			}
			uint8_t c1 = p_data[i + 1];
			uint8_t c2 = p_data[i + 2];
			uint8_t c3 = p_data[i + 3];
			if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) {
				return false;
			}
			if (c == 0xF0 && c1 < 0x90) {
				return false; // Overlong.
			}
			if (c > 0xF4 || (c == 0xF4 && c1 > 0x8F)) {
				return false; // > U+10FFFF.
			}
			i += 4;
		} else {
			return false;
		}
	}
	return true;
}

static inline bool gpak_validate_virtual_path_utf8(const uint8_t *p_utf8, size_t p_len) {
	if (p_len == 0 || p_len > GPAK_MAX_PATH_LENGTH) {
		return false;
	}
	if (!gpak_is_valid_utf8_no_nul(p_utf8, p_len)) {
		return false;
	}
	if (p_utf8[0] == '/' || p_utf8[p_len - 1] == '/') {
		return false;
	}

	size_t seg_start = 0;
	for (size_t i = 0; i <= p_len; i++) {
		if (i < p_len && p_utf8[i] == '\\') {
			return false;
		}
		if (i == p_len || p_utf8[i] == '/') {
			size_t seg_len = i - seg_start;
			if (seg_len == 0) {
				return false; // Empty segment ("//").
			}
			if (seg_len == 1 && p_utf8[seg_start] == '.') {
				return false;
			}
			if (seg_len == 2 && p_utf8[seg_start] == '.' && p_utf8[seg_start + 1] == '.') {
				return false;
			}
			seg_start = i + 1;
		}
	}
	return true;
}

static inline void gpak_encode_header(const GpakHeader &p_h, uint8_t r_buf[GPAK_HEADER_SIZE]) {
	encode_uint32(p_h.magic, r_buf + 0);
	encode_uint16(p_h.version, r_buf + 4);
	encode_uint16(p_h.header_size, r_buf + 6);
	encode_uint32(p_h.flags, r_buf + 8);
	encode_uint32(p_h.chunk_index, r_buf + 12);
	encode_uint64(p_h.footer_offset, r_buf + 16);
	encode_uint64(p_h.toc_offset, r_buf + 24);
	encode_uint64(p_h.blob_count, r_buf + 32);
	encode_uint64(p_h.entry_count, r_buf + 40);
	encode_uint32(p_h.mount_prefix_offset, r_buf + 48);
	encode_uint32(p_h.mount_prefix_length, r_buf + 52);
	encode_uint32(p_h.reserved, r_buf + 56);
	uint32_t crc = gpak_crc32(r_buf, 60);
	encode_uint32(crc, r_buf + 60);
}

static inline void gpak_decode_header(const uint8_t p_buf[GPAK_HEADER_SIZE], GpakHeader &r_h) {
	r_h.magic = decode_uint32(p_buf + 0);
	r_h.version = decode_uint16(p_buf + 4);
	r_h.header_size = decode_uint16(p_buf + 6);
	r_h.flags = decode_uint32(p_buf + 8);
	r_h.chunk_index = decode_uint32(p_buf + 12);
	r_h.footer_offset = decode_uint64(p_buf + 16);
	r_h.toc_offset = decode_uint64(p_buf + 24);
	r_h.blob_count = decode_uint64(p_buf + 32);
	r_h.entry_count = decode_uint64(p_buf + 40);
	r_h.mount_prefix_offset = decode_uint32(p_buf + 48);
	r_h.mount_prefix_length = decode_uint32(p_buf + 52);
	r_h.reserved = decode_uint32(p_buf + 56);
	r_h.header_crc32 = decode_uint32(p_buf + 60);
}

static inline void gpak_encode_blob(const GpakBlobRecord &p_b, uint8_t r_buf[64]) {
	memcpy(r_buf, p_b.content_sha256, 32);
	encode_uint64(p_b.data_offset, r_buf + 32);
	encode_uint64(p_b.compressed_size, r_buf + 40);
	encode_uint64(p_b.uncompressed_size, r_buf + 48);
	r_buf[56] = p_b.codec;
	r_buf[57] = p_b.blob_flags;
	encode_uint16(p_b.reserved, r_buf + 58);
	encode_uint32(p_b.payload_crc32, r_buf + 60);
}

static inline void gpak_decode_blob(const uint8_t p_buf[64], GpakBlobRecord &r_b) {
	memcpy(r_b.content_sha256, p_buf, 32);
	r_b.data_offset = decode_uint64(p_buf + 32);
	r_b.compressed_size = decode_uint64(p_buf + 40);
	r_b.uncompressed_size = decode_uint64(p_buf + 48);
	r_b.codec = p_buf[56];
	r_b.blob_flags = p_buf[57];
	r_b.reserved = decode_uint16(p_buf + 58);
	r_b.payload_crc32 = decode_uint32(p_buf + 60);
}

static inline void gpak_encode_entry(const GpakEntryRecord &p_e, uint8_t r_buf[32]) {
	encode_uint64(p_e.path_hash, r_buf + 0);
	encode_uint64(p_e.path_offset, r_buf + 8);
	encode_uint32(p_e.path_length, r_buf + 16);
	encode_uint32(p_e.blob_index, r_buf + 20);
	encode_uint32(p_e.entry_flags, r_buf + 24);
	encode_uint32(p_e.reserved, r_buf + 28);
}

static inline void gpak_decode_entry(const uint8_t p_buf[32], GpakEntryRecord &r_e) {
	r_e.path_hash = decode_uint64(p_buf + 0);
	r_e.path_offset = decode_uint64(p_buf + 8);
	r_e.path_length = decode_uint32(p_buf + 16);
	r_e.blob_index = decode_uint32(p_buf + 20);
	r_e.entry_flags = decode_uint32(p_buf + 24);
	r_e.reserved = decode_uint32(p_buf + 28);
}

static inline void gpak_encode_bucket(const GpakHashBucket &p_k, uint8_t r_buf[16]) {
	encode_uint64(p_k.path_hash, r_buf + 0);
	encode_uint32(p_k.entry_index, r_buf + 8);
	encode_uint32(p_k.reserved, r_buf + 12);
}

static inline void gpak_decode_bucket(const uint8_t p_buf[16], GpakHashBucket &r_k) {
	r_k.path_hash = decode_uint64(p_buf + 0);
	r_k.entry_index = decode_uint32(p_buf + 8);
	r_k.reserved = decode_uint32(p_buf + 12);
}

static inline void gpak_encode_footer(const GpakFooter &p_f, uint8_t r_buf[GPAK_FOOTER_SIZE]) {
	encode_uint64(p_f.blob_table_offset, r_buf + 0);
	encode_uint64(p_f.entry_table_offset, r_buf + 8);
	encode_uint64(p_f.string_table_offset, r_buf + 16);
	encode_uint64(p_f.string_table_size, r_buf + 24);
	encode_uint64(p_f.hash_table_offset, r_buf + 32);
	encode_uint64(p_f.hash_bucket_count, r_buf + 40);
	encode_uint32(p_f.toc_crc32, r_buf + 48);
	encode_uint32(p_f.version, r_buf + 52);
	encode_uint32(p_f.magic, r_buf + 56);
	uint32_t crc = gpak_crc32(r_buf, 60);
	encode_uint32(crc, r_buf + 60);
}

static inline void gpak_decode_footer(const uint8_t p_buf[GPAK_FOOTER_SIZE], GpakFooter &r_f) {
	r_f.blob_table_offset = decode_uint64(p_buf + 0);
	r_f.entry_table_offset = decode_uint64(p_buf + 8);
	r_f.string_table_offset = decode_uint64(p_buf + 16);
	r_f.string_table_size = decode_uint64(p_buf + 24);
	r_f.hash_table_offset = decode_uint64(p_buf + 32);
	r_f.hash_bucket_count = decode_uint64(p_buf + 40);
	r_f.toc_crc32 = decode_uint32(p_buf + 48);
	r_f.version = decode_uint32(p_buf + 52);
	r_f.magic = decode_uint32(p_buf + 56);
	r_f.footer_crc32 = decode_uint32(p_buf + 60);
}

static inline bool gpak_validate_layout_bounds(uint64_t p_archive_size, const GpakHeader &p_h, const GpakFooter &p_f) {
	if (p_archive_size < static_cast<uint64_t>(GPAK_HEADER_SIZE) + static_cast<uint64_t>(GPAK_FOOTER_SIZE)) {
		return false;
	}
	if (p_h.magic != GPAK_HEADER_MAGIC || p_h.version != GPAK_FORMAT_VERSION_V1 || p_h.header_size != GPAK_HEADER_SIZE) {
		return false;
	}
	if ((p_h.flags & GPAK_HEADER_FLAG_FINALIZED) == 0 || (p_h.flags & ~GPAK_HEADER_FLAGS_KNOWN_MASK) != 0) {
		return false;
	}
	if (p_h.reserved != 0) {
		return false;
	}
	if (p_h.footer_offset != p_archive_size - GPAK_FOOTER_SIZE) {
		return false;
	}
	if (p_f.magic != GPAK_FOOTER_MAGIC || p_f.version != p_h.version) {
		return false;
	}
	if (p_h.toc_offset < GPAK_HEADER_SIZE || p_f.blob_table_offset != p_h.toc_offset) {
		return false;
	}
	if (p_h.blob_count >= GPAK_INVALID_INDEX || p_h.entry_count >= GPAK_INVALID_INDEX) {
		return false;
	}

	uint64_t blob_table_bytes = 0;
	uint64_t blob_table_end = 0;
	if (!gpak_checked_mul(p_h.blob_count, 64ULL, blob_table_bytes) ||
			!gpak_checked_add(p_f.blob_table_offset, blob_table_bytes, blob_table_end) ||
			blob_table_end > p_f.entry_table_offset) {
		return false;
	}

	uint64_t entry_table_bytes = 0;
	uint64_t entry_table_end = 0;
	if (!gpak_checked_mul(p_h.entry_count, 32ULL, entry_table_bytes) ||
			!gpak_checked_add(p_f.entry_table_offset, entry_table_bytes, entry_table_end) ||
			entry_table_end > p_f.string_table_offset) {
		return false;
	}

	uint64_t string_table_end = 0;
	if (!gpak_checked_add(p_f.string_table_offset, p_f.string_table_size, string_table_end) ||
			string_table_end > p_f.hash_table_offset) {
		return false;
	}

	if (p_h.entry_count == 0) {
		if (p_f.hash_bucket_count != 0) {
			return false;
		}
	} else {
		if (!gpak_is_power_of_two(p_f.hash_bucket_count) || p_f.hash_bucket_count < p_h.entry_count) {
			return false;
		}
	}

	uint64_t hash_table_bytes = 0;
	uint64_t hash_table_end = 0;
	if (!gpak_checked_mul(p_f.hash_bucket_count, 16ULL, hash_table_bytes) ||
			!gpak_checked_add(p_f.hash_table_offset, hash_table_bytes, hash_table_end) ||
			hash_table_end > p_h.footer_offset) {
		return false;
	}

	uint64_t prefix_end = 0;
	if (!gpak_checked_add(static_cast<uint64_t>(p_h.mount_prefix_offset), static_cast<uint64_t>(p_h.mount_prefix_length), prefix_end) ||
			prefix_end > p_f.string_table_size) {
		return false;
	}

	return true;
}
