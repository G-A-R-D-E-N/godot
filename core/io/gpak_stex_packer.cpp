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
		default:
			return false;
	}
}

static inline void _append_u32(std::vector<uint8_t> &r_out, uint32_t p_val) {
	uint8_t buf[4];
	encode_uint32(p_val, buf);
	r_out.insert(r_out.end(), buf, buf + 4);
}

} // namespace

bool gpak_try_stex_level_sizes(int p_godot_format, int p_width, int p_height, uint64_t p_data_size, Vector<uint32_t> &r_sizes) {
	r_sizes.clear();
	uint32_t block_side = 0;
	uint32_t block_bytes = 0;
	if (!_try_format_block_info(p_godot_format, block_side, block_bytes)) {
		return false;
	}
	if (p_width < 1 || p_height < 1 || p_data_size == 0 || p_data_size > 0xFFFFFFFFULL) {
		return false;
	}
	if (block_side == 4u && (p_width < 4 || p_height < 4 || (p_width & 3) != 0 || (p_height & 3) != 0)) {
		return false;
	}

	uint64_t total = 0;
	int w = p_width;
	int h = p_height;
	while (true) {
		const uint64_t bx = static_cast<uint64_t>(std::max(1, (w + static_cast<int>(block_side) - 1) / static_cast<int>(block_side)));
		const uint64_t by = static_cast<uint64_t>(std::max(1, (h + static_cast<int>(block_side) - 1) / static_cast<int>(block_side)));
		const uint64_t level_bytes = bx * by * static_cast<uint64_t>(block_bytes);
		if (level_bytes == 0 || level_bytes > 0x7FFFFFFFULL) {
			r_sizes.clear();
			return false;
		}
		r_sizes.push_back(static_cast<uint32_t>(level_bytes));
		total += level_bytes;
		if (total > p_data_size || static_cast<uint32_t>(r_sizes.size() - 1) > GPAK_GSTF_MAX_MIPMAPS) {
			r_sizes.clear();
			return false;
		}
		if (w == 1 && h == 1) {
			break;
		}
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}

	if (total != p_data_size) {
		r_sizes.clear();
		return false;
	}
	return true;
}

Error gpak_pack_stex_v2(
		int p_godot_format,
		int p_width,
		int p_height,
		const uint8_t *p_raw_data,
		uint64_t p_raw_size,
		uint32_t p_streaming_min,
		uint32_t p_streaming_max,
		int p_zstd_level,
		std::vector<uint8_t> &r_out) {
	r_out.clear();
	if (p_raw_data == nullptr || p_raw_size == 0) {
		return ERR_INVALID_PARAMETER;
	}

	Vector<uint32_t> raw_sizes;
	if (!gpak_try_stex_level_sizes(p_godot_format, p_width, p_height, p_raw_size, raw_sizes)) {
		return ERR_INVALID_PARAMETER;
	}

	const int level = std::max(1, std::min(p_zstd_level, 22));
	const int mip_count = raw_sizes.size();
	std::vector<uint32_t> mip_offsets(static_cast<size_t>(mip_count), 0u);
	std::vector<uint32_t> mip_stored_sizes(static_cast<size_t>(mip_count), 0u);
	std::vector<uint8_t> payload_buf;
	payload_buf.reserve(static_cast<size_t>(p_raw_size));

	thread_local StexThreadZstdState tls_zstd;
	StexZstdTrimmer trimmer{ tls_zstd };
	ZSTD_CCtx *cctx = tls_zstd.ensure_cctx();

	uint64_t src_offset = 0;
	for (int i = 0; i < mip_count; i++) {
		const uint32_t raw_len = raw_sizes[i];
		const uint8_t *mip_ptr = p_raw_data + src_offset;
		src_offset += raw_len;

		const uint32_t dst_offset = static_cast<uint32_t>(payload_buf.size());
		mip_offsets[static_cast<size_t>(i)] = dst_offset;

		bool compressed = false;
		if (cctx != nullptr && raw_len >= STEX_MIN_COMPRESS_MIP_BYTES) {
			const size_t bound = ZSTD_compressBound(static_cast<size_t>(raw_len));
			if (!ZSTD_isError(bound)) {
				uint8_t *scratch = tls_zstd.ensure_scratch(bound);
				if (scratch != nullptr) {
					const size_t csize = ZSTD_compressCCtx(cctx, scratch, bound, mip_ptr, static_cast<size_t>(raw_len), level);
					if (!ZSTD_isError(csize) && csize < static_cast<size_t>(raw_len) && csize <= 0x7FFFFFFFULL) {
						payload_buf.insert(payload_buf.end(), scratch, scratch + csize);
						mip_stored_sizes[static_cast<size_t>(i)] = static_cast<uint32_t>(csize) | GPAK_GSTF_MIP_COMPRESSED_BIT;
						compressed = true;
					}
				}
			}
		}

		if (!compressed) {
			payload_buf.insert(payload_buf.end(), mip_ptr, mip_ptr + raw_len);
			mip_stored_sizes[static_cast<size_t>(i)] = raw_len;
		}
	}

	const size_t header_bytes = 28u + static_cast<size_t>(mip_count) * 8u + 16u;
	r_out.reserve(header_bytes + payload_buf.size());
	r_out.push_back('G');
	r_out.push_back('S');
	r_out.push_back('T');
	r_out.push_back('F');
	_append_u32(r_out, GPAK_GSTF_VERSION_V2);
	_append_u32(r_out, static_cast<uint32_t>(p_width));
	_append_u32(r_out, static_cast<uint32_t>(p_height));
	_append_u32(r_out, static_cast<uint32_t>(p_raw_size));
	_append_u32(r_out, static_cast<uint32_t>(p_godot_format));
	_append_u32(r_out, static_cast<uint32_t>(mip_count - 1));
	for (int i = 0; i < mip_count; i++) {
		_append_u32(r_out, mip_offsets[static_cast<size_t>(i)]);
		_append_u32(r_out, mip_stored_sizes[static_cast<size_t>(i)]);
	}
	_append_u32(r_out, GPAK_GSTF_FLAG_ZSTD_MIPS);
	_append_u32(r_out, p_streaming_min);
	_append_u32(r_out, p_streaming_max);
	_append_u32(r_out, 0u);
	r_out.insert(r_out.end(), payload_buf.begin(), payload_buf.end());
	return OK;
}
