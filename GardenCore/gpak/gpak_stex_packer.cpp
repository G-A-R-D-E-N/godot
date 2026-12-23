/**************************************************************************/
/*  gpak_stex_packer.cpp                                                  */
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

#include "gpak_stex_packer.h"

#include "core/io/image.h"
#include "core/io/marshalls.h"

#include <zstd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {

static constexpr size_t STEX_TLS_MAX_RETAINED_SCRATCH = 4ULL * 1024ULL * 1024ULL;
static constexpr size_t STEX_TLS_MAX_RETAINED_CCTX = 4ULL * 1024ULL * 1024ULL;
static constexpr uint32_t STEX_MIN_COMPRESS_MIP_BYTES = 65u;
static constexpr uint32_t GSTF_VERSION_V2 = 2u;
static constexpr uint32_t GSTF_PREFIX_BYTES = 28u;
static constexpr uint32_t GSTF_MIP_PAIR_BYTES = 8u;
static constexpr uint32_t GSTF_TRAILER_BYTES = 16u;
static constexpr uint32_t GSTF_MAX_MIPMAPS = 16u;
static constexpr uint32_t GSTF_FLAG_ZSTD_MIPS = 1u;
static constexpr uint32_t GSTF_MIP_COMPRESSED_BIT = 0x80000000u;
static constexpr uint64_t GSTF_MAX_STORED_BYTES = 0x7FFFFFFFULL;

struct StexThreadZstdState {
	ZSTD_CCtx *cctx = nullptr;
	uint8_t *scratch = nullptr;
	size_t scratch_capacity = 0;

	~StexThreadZstdState() {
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
			uint8_t *buf = static_cast<uint8_t *>(std::realloc(scratch, p_needed));
			if (buf == nullptr) {
				return nullptr;
			}
			scratch = buf;
			scratch_capacity = p_needed;
		}
		return scratch;
	}

	void trim_if_oversized() {
		if (scratch_capacity > STEX_TLS_MAX_RETAINED_SCRATCH) {
			std::free(scratch);
			scratch = nullptr;
			scratch_capacity = 0;
		}
		if (cctx != nullptr && ZSTD_sizeof_CCtx(cctx) > STEX_TLS_MAX_RETAINED_CCTX) {
			ZSTD_freeCCtx(cctx);
			cctx = nullptr;
		}
	}
};

struct StexZstdTrimmer {
	StexThreadZstdState &state;
	~StexZstdTrimmer() { state.trim_if_oversized(); }
};

struct PackedMipEntry {
	uint32_t stored_size = 0;
	bool compressed = false;
	std::vector<uint8_t> payload;
};

static bool _try_format_block_info(int p_godot_format, uint32_t &r_block_side, uint32_t &r_block_bytes) {
	switch (static_cast<Image::Format>(p_godot_format)) {
		case Image::FORMAT_DXT1:
		case Image::FORMAT_RGTC_R:
			r_block_side = 4u;
			r_block_bytes = 8u;
			return true;
		case Image::FORMAT_DXT3:
		case Image::FORMAT_DXT5:
		case Image::FORMAT_RGTC_RG:
		case Image::FORMAT_BPTC_RGBA:
		case Image::FORMAT_BPTC_RGBF:
		case Image::FORMAT_BPTC_RGBFU:
			r_block_side = 4u;
			r_block_bytes = 16u;
			return true;
		case Image::FORMAT_R16:
			r_block_side = 1u;
			r_block_bytes = 2u;
			return true;
		case Image::FORMAT_RGBA8:
			r_block_side = 1u;
			r_block_bytes = 4u;
			return true;
		case Image::FORMAT_R8:
			r_block_side = 1u;
			r_block_bytes = 1u;
			return true;
		default:
			return false;
	}
}

static bool _try_compress_mip_zstd(StexThreadZstdState &r_tls, const uint8_t *p_src, uint32_t p_len, int p_level, std::vector<uint8_t> &r_dst) {
	if (p_len < STEX_MIN_COMPRESS_MIP_BYTES) {
		return false;
	}
	ZSTD_CCtx *cctx = r_tls.ensure_cctx();
	if (cctx == nullptr) {
		return false;
	}
	const size_t bound = ZSTD_compressBound(static_cast<size_t>(p_len));
	if (ZSTD_isError(bound)) {
		return false;
	}
	uint8_t *scratch = r_tls.ensure_scratch(bound);
	if (scratch == nullptr) {
		return false;
	}
	const size_t csize = ZSTD_compressCCtx(cctx, scratch, bound, p_src, static_cast<size_t>(p_len), p_level);
	if (ZSTD_isError(csize) || csize == 0 || csize >= static_cast<size_t>(p_len) || csize > GSTF_MAX_STORED_BYTES) {
		return false;
	}
	r_dst.assign(scratch, scratch + csize);
	return true;
}

static void _pack_single_mip(StexThreadZstdState &r_tls, const uint8_t *p_src, uint32_t p_len, int p_level, PackedMipEntry &r_entry) {
	if (_try_compress_mip_zstd(r_tls, p_src, p_len, p_level, r_entry.payload)) {
		r_entry.stored_size = static_cast<uint32_t>(r_entry.payload.size());
		r_entry.compressed = true;
	} else {
		r_entry.payload.assign(p_src, p_src + p_len);
		r_entry.stored_size = p_len;
		r_entry.compressed = false;
	}
}

static void _write_stex_v2_prefix(uint8_t *p_dst, const GpakStexPackRequest &p_req, uint32_t p_num_mipmaps) {
	std::memcpy(p_dst, "GSTF", 4);
	encode_uint32(GSTF_VERSION_V2, p_dst + 4);
	encode_uint32(static_cast<uint32_t>(p_req.width), p_dst + 8);
	encode_uint32(static_cast<uint32_t>(p_req.height), p_dst + 12);
	encode_uint32(static_cast<uint32_t>(p_req.raw_size), p_dst + 16);
	encode_uint32(static_cast<uint32_t>(p_req.godot_format), p_dst + 20);
	encode_uint32(p_num_mipmaps, p_dst + 24);
}

static void _write_stex_v2_trailer(uint8_t *p_dst, const GpakStexPackRequest &p_req) {
	encode_uint32(GSTF_FLAG_ZSTD_MIPS, p_dst + 0);
	encode_uint32(p_req.streaming_min, p_dst + 4);
	encode_uint32(p_req.streaming_max, p_dst + 8);
	encode_uint32(0u, p_dst + 12);
}

} // namespace

bool gpak_try_stex_level_sizes(
		int p_godot_format,
		int p_width,
		int p_height,
		uint64_t p_data_length,
		std::vector<uint32_t> &r_level_sizes) {
	r_level_sizes.clear();
	if (p_width < 1 || p_height < 1 || p_width > 16384 || p_height > 16384 || p_data_length == 0 || p_data_length > GSTF_MAX_STORED_BYTES) {
		return false;
	}
	uint32_t block_side = 0;
	uint32_t block_bytes = 0;
	if (!_try_format_block_info(p_godot_format, block_side, block_bytes)) {
		return false;
	}

	int w = p_width;
	int h = p_height;
	uint64_t total = 0;
	while (true) {
		const uint64_t bx = (block_side == 1u) ? static_cast<uint64_t>(w) : static_cast<uint64_t>(std::max(1, (w + 3) >> 2));
		const uint64_t by = (block_side == 1u) ? static_cast<uint64_t>(h) : static_cast<uint64_t>(std::max(1, (h + 3) >> 2));
		const uint64_t lvl_bytes = bx * by * static_cast<uint64_t>(block_bytes);
		if (lvl_bytes > GSTF_MAX_STORED_BYTES) {
			r_level_sizes.clear();
			return false;
		}
		r_level_sizes.push_back(static_cast<uint32_t>(lvl_bytes));
		total += lvl_bytes;
		if (w == 1 && h == 1) {
			break;
		}
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}
	if (r_level_sizes.empty() || r_level_sizes.size() - 1u > GSTF_MAX_MIPMAPS || total != p_data_length) {
		r_level_sizes.clear();
		return false;
	}
	return true;
}

Error gpak_pack_stex_v2(const GpakStexPackRequest &p_req, std::vector<uint8_t> &r_out) {
	r_out.clear();
	if (p_req.raw_data == nullptr || p_req.raw_size == 0 || p_req.raw_size > GSTF_MAX_STORED_BYTES) {
		return ERR_INVALID_PARAMETER;
	}
	std::vector<uint32_t> level_sizes;
	if (!gpak_try_stex_level_sizes(p_req.godot_format, p_req.width, p_req.height, p_req.raw_size, level_sizes)) {
		return ERR_INVALID_PARAMETER;
	}

	const int level = std::max(1, std::min(19, p_req.zstd_level));
	const size_t mip_count = level_sizes.size();
	std::vector<PackedMipEntry> packed(mip_count);
	thread_local StexThreadZstdState tls;
	StexZstdTrimmer trimmer{ tls };

	uint64_t raw_off = 0;
	uint64_t total_payload_bytes = 0;
	for (size_t i = 0; i < mip_count; i++) {
		_pack_single_mip(tls, p_req.raw_data + raw_off, level_sizes[i], level, packed[i]);
		raw_off += level_sizes[i];
		total_payload_bytes += packed[i].stored_size;
	}
	if (total_payload_bytes > GSTF_MAX_STORED_BYTES) {
		return ERR_INVALID_PARAMETER;
	}

	const uint64_t table_end = static_cast<uint64_t>(GSTF_PREFIX_BYTES) + static_cast<uint64_t>(mip_count) * GSTF_MIP_PAIR_BYTES;
	const uint64_t payload_start = table_end + GSTF_TRAILER_BYTES;
	r_out.resize(static_cast<size_t>(payload_start + total_payload_bytes));
	uint8_t *dst = r_out.data();
	_write_stex_v2_prefix(dst, p_req, static_cast<uint32_t>(mip_count - 1u));
	_write_stex_v2_trailer(dst + table_end, p_req);

	uint32_t rel_off = 0;
	for (size_t i = 0; i < mip_count; i++) {
		uint8_t *pair = dst + GSTF_PREFIX_BYTES + i * GSTF_MIP_PAIR_BYTES;
		const uint32_t size_field = packed[i].compressed
				? (packed[i].stored_size | GSTF_MIP_COMPRESSED_BIT)
				: packed[i].stored_size;
		encode_uint32(rel_off, pair + 0);
		encode_uint32(size_field, pair + 4);
		if (packed[i].stored_size > 0) {
			std::memcpy(dst + payload_start + rel_off, packed[i].payload.data(), packed[i].stored_size);
		}
		rel_off += packed[i].stored_size;
	}
	return OK;
}
