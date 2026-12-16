/**************************************************************************/
/*  baker_audio_codec.cpp                                                 */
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

#include "baker_audio_codec.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace GardenBaker {

// Implemented in baker_audio_pcm.cpp.
AudioEncodeResult encode_pcm_wav_to_gfuz(
		AudioByteSpan p_raw_bytes,
		AudioByteSpan p_lip,
		GfuzCodec p_requested_codec);

namespace {

inline uint16_t read_u16_le(const uint8_t *p) {
	return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8U);
}

inline uint32_t read_u32_le(const uint8_t *p) {
	return static_cast<uint32_t>(p[0]) |
			(static_cast<uint32_t>(p[1]) << 8U) |
			(static_cast<uint32_t>(p[2]) << 16U) |
			(static_cast<uint32_t>(p[3]) << 24U);
}

inline int32_t read_i32_le(const uint8_t *p) {
	return static_cast<int32_t>(read_u32_le(p));
}

inline void write_u16_le(uint8_t *p, uint16_t v) {
	p[0] = static_cast<uint8_t>(v & 0xFFU);
	p[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
}

inline void write_u32_le(uint8_t *p, uint32_t v) {
	p[0] = static_cast<uint8_t>(v & 0xFFU);
	p[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
	p[2] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
	p[3] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
}

inline bool tag_eq(const uint8_t *p, const char p_tag[5]) {
	return std::memcmp(p, p_tag, 4) == 0;
}

inline bool ends_with_ci(const std::string &p_str, const char *p_suffix) {
	const size_t slen = std::strlen(p_suffix);
	if (p_str.size() < slen) {
		return false;
	}
	const size_t off = p_str.size() - slen;
	for (size_t i = 0; i < slen; i++) {
		unsigned char a = static_cast<unsigned char>(p_str[off + i]);
		unsigned char b = static_cast<unsigned char>(p_suffix[i]);
		if (a >= 'A' && a <= 'Z') {
			a = static_cast<unsigned char>(a + ('a' - 'A'));
		}
		if (a != b) {
			return false;
		}
	}
	return true;
}

struct BrotliBitWriter {
	std::vector<uint8_t> &out;
	uint64_t bit_buf = 0;
	int bit_count = 0;

	void put(uint64_t p_val, int p_bits) {
		bit_buf |= (p_val << bit_count);
		bit_count += p_bits;
		while (bit_count >= 8) {
			out.push_back(static_cast<uint8_t>(bit_buf & 0xFFU));
			bit_buf >>= 8;
			bit_count -= 8;
		}
	}

	void align_zero() {
		if (bit_count > 0) {
			out.push_back(static_cast<uint8_t>(bit_buf & 0xFFU));
			bit_buf = 0;
			bit_count = 0;
		}
	}
};

bool try_parse_xwma_fmt(AudioByteSpan p_xwm, size_t p_data_start, uint32_t p_chunk_size, int32_t &r_sr, int32_t &r_ch) {
	if (p_chunk_size < 16U || p_chunk_size > p_xwm.size - p_data_start) {
		return false;
	}
	const uint8_t *fmt = p_xwm.data + p_data_start;
	const uint16_t format_tag = read_u16_le(fmt + 0);
	const uint16_t ch = read_u16_le(fmt + 2);
	const int32_t sr = read_i32_le(fmt + 4);
	const uint32_t avg_bps = read_u32_le(fmt + 8);
	const uint16_t block_align = read_u16_le(fmt + 12);
	if ((format_tag != 0x0161U && format_tag != 0x0162U) || ch < 1U || ch > 2U || sr <= 0 || avg_bps == 0U || block_align == 0U) {
		return false;
	}
	r_sr = sr;
	r_ch = static_cast<int32_t>(ch);
	return true;
}

} // namespace

uint32_t gfuz_crc32_update(uint32_t p_crc, const uint8_t *p_data, size_t p_len) {
	struct CrcTable {
		uint32_t entries[256] = {};
		CrcTable() {
			for (uint32_t i = 0; i < 256U; i++) {
				uint32_t c = i;
				for (int j = 0; j < 8; j++) {
					c = (c & 1U) ? (0xEDB88320U ^ (c >> 1U)) : (c >> 1U);
				}
				entries[i] = c;
			}
		}
	};
	static const CrcTable table;

	uint32_t crc = p_crc ^ 0xFFFFFFFFU;
	for (size_t i = 0; i < p_len; i++) {
		crc = table.entries[(crc ^ p_data[i]) & 0xFFU] ^ (crc >> 8U);
	}
	return crc ^ 0xFFFFFFFFU;
}

uint32_t gfuz_payload_crc32(AudioByteSpan p_audio, AudioByteSpan p_lip) {
	uint32_t crc = 0U;
	if (p_audio.size > 0U && p_audio.data != nullptr) {
		crc = gfuz_crc32_update(crc, p_audio.data, p_audio.size);
	}
	if (p_lip.size > 0U && p_lip.data != nullptr) {
		crc = gfuz_crc32_update(crc, p_lip.data, p_lip.size);
	}
	return crc;
}

AudioByteSpan extract_fuz_lip_block(AudioByteSpan p_raw_fuz) {
	if (p_raw_fuz.size < 12U || p_raw_fuz.data == nullptr) {
		return AudioByteSpan{};
	}
	if (tag_eq(p_raw_fuz.data, "FUZE")) {
		const uint32_t version = read_u32_le(p_raw_fuz.data + 4U);
		const uint32_t lip_size = read_u32_le(p_raw_fuz.data + 8U);
		if (version != 1U || lip_size == 0U || lip_size > p_raw_fuz.size - 12U) {
			return AudioByteSpan{};
		}
		return AudioByteSpan{ p_raw_fuz.data + 12U, static_cast<size_t>(lip_size) };
	}
	return p_raw_fuz;
}

AudioByteSpan extract_fuz_audio_payload(AudioByteSpan p_raw_fuz) {
	if (p_raw_fuz.size < 12U || p_raw_fuz.data == nullptr || !tag_eq(p_raw_fuz.data, "FUZE")) {
		return AudioByteSpan{};
	}
	const uint32_t version = read_u32_le(p_raw_fuz.data + 4U);
	const uint32_t lip_size = read_u32_le(p_raw_fuz.data + 8U);
	if (version != 1U || lip_size > p_raw_fuz.size - 12U) {
		return AudioByteSpan{};
	}
	const size_t audio_off = 12U + static_cast<size_t>(lip_size);
	if (audio_off >= p_raw_fuz.size) {
		return AudioByteSpan{};
	}
	return AudioByteSpan{ p_raw_fuz.data + audio_off, p_raw_fuz.size - audio_off };
}

bool try_parse_xwma_header(AudioByteSpan p_xwm, int32_t &r_sample_rate, int32_t &r_channels) {
	r_sample_rate = 0;
	r_channels = 0;
	if (p_xwm.size < 20U || p_xwm.data == nullptr || !tag_eq(p_xwm.data, "RIFF") || !tag_eq(p_xwm.data + 8U, "XWMA")) {
		return false;
	}
	bool has_fmt = false;
	bool has_data = false;
	int32_t sr = 0;
	int32_t ch = 0;
	size_t offset = 12U;

	while (offset + 8U <= p_xwm.size) {
		const uint32_t csz = read_u32_le(p_xwm.data + offset + 4U);
		const size_t data_start = offset + 8U;
		if (tag_eq(p_xwm.data + offset, "fmt ")) {
			if (!try_parse_xwma_fmt(p_xwm, data_start, csz, sr, ch)) {
				return false;
			}
			has_fmt = true;
		} else if (tag_eq(p_xwm.data + offset, "data")) {
			if (csz == 0U || csz > p_xwm.size - data_start) {
				return false;
			}
			has_data = true;
		}
		const size_t step = static_cast<size_t>(csz) + static_cast<size_t>(csz & 1U);
		if (step > p_xwm.size - data_start) {
			break;
		}
		offset = data_start + step;
	}
	if (!has_fmt || !has_data) {
		return false;
	}
	r_sample_rate = sr;
	r_channels = ch;
	return true;
}

void encode_brotli_uncompressed(AudioByteSpan p_input, std::vector<uint8_t> &r_out) {
	static constexpr size_t kMaxMetaBlock = 1U << 24;
	r_out.clear();
	r_out.reserve(p_input.size + (p_input.size / kMaxMetaBlock) * 6U + 16U);

	BrotliBitWriter bw{ r_out };
	bw.put(0U, 1); // WBITS = 16.

	size_t offset = 0;
	while (offset < p_input.size) {
		const size_t chunk = std::min<size_t>(p_input.size - offset, kMaxMetaBlock);
		const uint32_t mlen_m1 = static_cast<uint32_t>(chunk - 1U);
		int mnibbles = 0;
		int mlen_bits = 16;
		if (chunk > (1U << 20)) {
			mnibbles = 2;
			mlen_bits = 24;
		} else if (chunk > (1U << 16)) {
			mnibbles = 1;
			mlen_bits = 20;
		}
		bw.put(0U, 1); // ISLAST = 0.
		bw.put(static_cast<uint64_t>(mnibbles), 2);
		bw.put(static_cast<uint64_t>(mlen_m1), mlen_bits);
		bw.put(1U, 1); // ISUNCOMPRESSED = 1.
		bw.align_zero();
		r_out.insert(r_out.end(), p_input.data + offset, p_input.data + offset + chunk);
		offset += chunk;
	}

	bw.put(1U, 1); // ISLAST = 1.
	bw.put(1U, 1); // ISLASTEMPTY = 1.
	bw.align_zero();
}

bool write_gfuz_container(
		GfuzCodec p_codec,
		uint8_t p_channels,
		int32_t p_sample_rate,
		int32_t p_frame_count,
		int32_t p_block_frames,
		AudioByteSpan p_encoded_audio,
		AudioByteSpan p_encoded_lip,
		std::vector<uint8_t> &r_out) {
	const size_t max_i32 = static_cast<size_t>(std::numeric_limits<int32_t>::max());
	if (p_encoded_audio.size > max_i32 || p_encoded_lip.size > max_i32) {
		return false;
	}
	const uint32_t crc = gfuz_payload_crc32(p_encoded_audio, p_encoded_lip);
	r_out.resize(GFUZ_HEADER_SIZE + p_encoded_audio.size + p_encoded_lip.size);
	uint8_t *b = r_out.data();
	b[0] = 'G';
	b[1] = 'F';
	b[2] = 'U';
	b[3] = 'Z';
	write_u16_le(b + 4U, GFUZ_FORMAT_VERSION);
	b[6] = static_cast<uint8_t>(p_codec);
	b[7] = p_channels;
	write_u32_le(b + 8U, static_cast<uint32_t>(p_sample_rate));
	write_u32_le(b + 12U, static_cast<uint32_t>(p_frame_count));
	write_u32_le(b + 16U, static_cast<uint32_t>(p_block_frames));
	write_u32_le(b + 20U, static_cast<uint32_t>(p_encoded_audio.size));
	write_u32_le(b + 24U, static_cast<uint32_t>(p_encoded_lip.size));
	write_u32_le(b + 28U, crc);
	if (p_encoded_audio.size > 0U) {
		std::memcpy(b + GFUZ_HEADER_SIZE, p_encoded_audio.data, p_encoded_audio.size);
	}
	if (p_encoded_lip.size > 0U) {
		std::memcpy(b + GFUZ_HEADER_SIZE + p_encoded_audio.size, p_encoded_lip.data, p_encoded_lip.size);
	}
	return true;
}

bool try_read_gfuz_header(AudioByteSpan p_data, GfuzParsedHeader &r_header) {
	r_header = GfuzParsedHeader{};
	if (p_data.size < GFUZ_HEADER_SIZE || p_data.data == nullptr || !tag_eq(p_data.data, "GFUZ")) {
		return false;
	}
	r_header.version = read_u16_le(p_data.data + 4U);
	r_header.codec = p_data.data[6];
	r_header.channels = p_data.data[7];
	r_header.sample_rate = read_i32_le(p_data.data + 8U);
	r_header.frame_count = read_i32_le(p_data.data + 12U);
	r_header.block_frames = read_i32_le(p_data.data + 16U);
	r_header.audio_bytes = read_i32_le(p_data.data + 20U);
	r_header.lip_bytes = read_i32_le(p_data.data + 24U);
	r_header.payload_crc32 = read_u32_le(p_data.data + 28U);

	const bool valid_codec = (r_header.codec == GFUZ_CODEC_LOSSLESS_DELTA_BROTLI) ||
			(r_header.codec == GFUZ_CODEC_IMA_ADPCM) ||
			(r_header.codec == GFUZ_CODEC_NATIVE_XWM);
	const bool valid_frames = (r_header.codec == GFUZ_CODEC_NATIVE_XWM)
			? (r_header.frame_count >= 0 && r_header.audio_bytes > 0)
			: (r_header.frame_count > 0 && r_header.audio_bytes >= 0);
	if (r_header.version != GFUZ_FORMAT_VERSION || !valid_codec || r_header.channels < 1U || r_header.channels > 2U ||
			r_header.sample_rate <= 0 || !valid_frames || r_header.block_frames <= 0 || r_header.lip_bytes < 0) {
		return false;
	}
	const uint64_t total = static_cast<uint64_t>(GFUZ_HEADER_SIZE) +
			static_cast<uint64_t>(r_header.audio_bytes) +
			static_cast<uint64_t>(r_header.lip_bytes);
	return total <= p_data.size;
}

AudioEncodeResult encode_audio_entry_to_gfuz(
		const std::string &p_norm_game_path,
		AudioByteSpan p_raw_bytes,
		GfuzCodec p_requested_codec) {
	const bool is_fuz = ends_with_ci(p_norm_game_path, ".fuz");
	const AudioByteSpan lip = is_fuz ? extract_fuz_lip_block(p_raw_bytes) : AudioByteSpan{};

	if (p_requested_codec == GFUZ_CODEC_NATIVE_XWM) {
		AudioByteSpan xwm{};
		if (is_fuz) {
			xwm = extract_fuz_audio_payload(p_raw_bytes);
		} else if (ends_with_ci(p_norm_game_path, ".xwm")) {
			xwm = p_raw_bytes;
		}
		int32_t sr = 0;
		int32_t ch = 0;
		if (try_parse_xwma_header(xwm, sr, ch)) {
			AudioEncodeResult res;
			std::vector<uint8_t> enc_lip;
			if (lip.size > 0U) {
				encode_brotli_uncompressed(lip, enc_lip);
			}
			const AudioByteSpan lip_span{ enc_lip.empty() ? nullptr : enc_lip.data(), enc_lip.size() };
			if (!write_gfuz_container(GFUZ_CODEC_NATIVE_XWM, static_cast<uint8_t>(ch), sr, 0, 1, xwm, lip_span, res.gfuz_bytes)) {
				res.error = "GFUZ native XWM payload exceeds 2 GiB";
				return res;
			}
			res.status = AUDIO_ENCODE_OK;
			res.output_codec = GFUZ_CODEC_NATIVE_XWM;
			return res;
		}
	}

	return encode_pcm_wav_to_gfuz(p_raw_bytes, lip, p_requested_codec);
}

} // namespace GardenBaker
