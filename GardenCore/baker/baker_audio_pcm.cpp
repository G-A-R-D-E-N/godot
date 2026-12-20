/**************************************************************************/
/*  baker_audio_pcm.cpp                                                   */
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

namespace {

static constexpr int32_t kImaIndexTable[16] = {
	-1, -1, -1, -1, 2, 4, 6, 8,
	-1, -1, -1, -1, 2, 4, 6, 8,
};

static constexpr int32_t kImaStepTable[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
	19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
	50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
	130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
	337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
	876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
	2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
	5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
	15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};

inline uint16_t read_u16_le(const uint8_t *p) {
	return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8U);
}

inline int16_t read_i16_le(const uint8_t *p) {
	return static_cast<int16_t>(read_u16_le(p));
}

inline uint32_t read_u32_le(const uint8_t *p) {
	return static_cast<uint32_t>(p[0]) |
			(static_cast<uint32_t>(p[1]) << 8U) |
			(static_cast<uint32_t>(p[2]) << 16U) |
			(static_cast<uint32_t>(p[3]) << 24U);
}

inline void write_u16_le(uint8_t *p, uint16_t v) {
	p[0] = static_cast<uint8_t>(v & 0xFFU);
	p[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
}

inline bool tag_eq(const uint8_t *p, const char p_tag[5]) {
	return std::memcmp(p, p_tag, 4) == 0;
}

int32_t encode_ima_nibble(int16_t p_sample, int32_t &r_predictor, int32_t &r_step_index) {
	int32_t step = kImaStepTable[r_step_index];
	int32_t diff = static_cast<int32_t>(p_sample) - r_predictor;
	int32_t nibble = 0;
	if (diff < 0) {
		nibble = 8;
		diff = -diff;
	}
	int32_t delta = step >> 3;
	if (diff >= step) {
		nibble |= 4;
		diff -= step;
		delta += step;
	}
	step >>= 1;
	if (diff >= step) {
		nibble |= 2;
		diff -= step;
		delta += step;
	}
	step >>= 1;
	if (diff >= step) {
		nibble |= 1;
		delta += step;
	}
	const int32_t next_pred = r_predictor + ((nibble & 8) != 0 ? -delta : delta);
	r_predictor = std::clamp(next_pred, -32768, 32767);
	r_step_index = std::clamp(r_step_index + kImaIndexTable[nibble], 0, 88);
	return nibble;
}

struct DecodedWavPcm16 {
	AudioEncodeStatus status = AUDIO_ENCODE_ERROR;
	bool needs_decoder = false;
	int32_t sample_rate = 0;
	int32_t channels = 0;
	std::vector<uint8_t> pcm16;
	std::string error;
};

void convert_wav_samples_to_pcm16(const uint8_t *p_src, size_t p_sample_count, uint16_t p_bits, std::vector<uint8_t> &r_pcm16) {
	r_pcm16.resize(p_sample_count * 2U);
	if (p_bits == 16U) {
		std::memcpy(r_pcm16.data(), p_src, p_sample_count * 2U);
		return;
	}
	if (p_bits == 8U) {
		for (size_t i = 0; i < p_sample_count; i++) {
			const uint16_t s = static_cast<uint16_t>((static_cast<int32_t>(p_src[i]) - 128) << 8);
			write_u16_le(r_pcm16.data() + i * 2U, s);
		}
		return;
	}
	const size_t stored = p_bits / 8U;
	for (size_t i = 0; i < p_sample_count; i++) {
		r_pcm16[i * 2U + 0U] = p_src[i * stored + stored - 2U];
		r_pcm16[i * 2U + 1U] = p_src[i * stored + stored - 1U];
	}
}

struct WavFmtInfo {
	uint16_t format = 0;
	uint16_t channels = 0;
	uint16_t bits = 0;
	uint32_t rate = 0;
	bool present = false;
};

void read_wav_fmt_chunk(const uint8_t *p_body, uint32_t p_csz, size_t p_avail, WavFmtInfo &r_fmt) {
	r_fmt.format = read_u16_le(p_body + 0U);
	r_fmt.channels = read_u16_le(p_body + 2U);
	r_fmt.rate = read_u32_le(p_body + 4U);
	r_fmt.bits = read_u16_le(p_body + 14U);
	if (r_fmt.format == 0xFFFEU && p_csz >= 26U && 26U <= p_avail) {
		r_fmt.format = read_u16_le(p_body + 24U);
	}
	r_fmt.present = true;
}

void decode_wav_data_chunk(const WavFmtInfo &p_fmt, const uint8_t *p_body, uint32_t p_csz, size_t p_avail, DecodedWavPcm16 &r_out) {
	if (!p_fmt.present || p_csz > p_avail) {
		r_out.error = "malformed WAV data chunk";
		return;
	}
	const uint16_t bits = p_fmt.bits;
	if (p_fmt.format != 1U || (bits != 8U && bits != 16U && bits != 24U && bits != 32U)) {
		r_out.needs_decoder = true;
		r_out.error = "non-PCM WAV format";
		return;
	}
	const uint16_t channels = p_fmt.channels;
	const uint32_t rate = p_fmt.rate;
	if (channels < 1U || channels > 2U || rate == 0U || rate > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
		r_out.error = "unsupported WAV channel count or sample rate";
		return;
	}
	const size_t frame_bytes = static_cast<size_t>(bits / 8U) * channels;
	const size_t frames = p_csz / frame_bytes;
	if (frames == 0U) {
		r_out.error = "empty WAV PCM data";
		return;
	}
	r_out.sample_rate = static_cast<int32_t>(rate);
	r_out.channels = static_cast<int32_t>(channels);
	convert_wav_samples_to_pcm16(p_body, frames * channels, bits, r_out.pcm16);
	r_out.status = AUDIO_ENCODE_OK;
}

DecodedWavPcm16 decode_pcm_wav(AudioByteSpan p_raw) {
	DecodedWavPcm16 out;
	if (p_raw.size < 12U || p_raw.data == nullptr || !tag_eq(p_raw.data, "RIFF") || !tag_eq(p_raw.data + 8U, "WAVE")) {
		out.needs_decoder = true;
		out.error = "not a RIFF/WAVE container";
		return out;
	}
	WavFmtInfo fmt;
	size_t pos = 12U;
	while (pos + 8U <= p_raw.size) {
		const uint32_t csz = read_u32_le(p_raw.data + pos + 4U);
		const size_t body = pos + 8U;
		const size_t avail = p_raw.size - body;
		if (tag_eq(p_raw.data + pos, "fmt ") && csz >= 16U && csz <= avail) {
			read_wav_fmt_chunk(p_raw.data + body, csz, avail, fmt);
		} else if (tag_eq(p_raw.data + pos, "data")) {
			decode_wav_data_chunk(fmt, p_raw.data + body, csz, avail, out);
			return out;
		}
		const size_t step = static_cast<size_t>(csz) + static_cast<size_t>(csz & 1U);
		if (step > avail) {
			break;
		}
		pos = body + step;
	}
	out.error = "WAV missing data chunk";
	return out;
}

DecodedWavPcm16 decode_with_decoder(AudioByteSpan p_raw, const AudioPcmDecoder &p_decoder) {
	DecodedWavPcm16 out;
	DecodedAudioPcm dec;
	if (!p_decoder) {
		out.error = "unsupported audio format and no decoder available";
		return out;
	}
	if (!p_decoder(p_raw, dec)) {
		out.error = dec.error;
		return out;
	}
	if (dec.channels < 1 || dec.channels > 2 || dec.sample_rate <= 0) {
		out.error = "unsupported audio format (" + std::to_string(dec.channels) + "ch " + std::to_string(dec.sample_rate) + "Hz " + std::to_string(dec.bits_per_sample) + "bit)";
		return out;
	}
	if ((dec.bits_per_sample != 8 && dec.bits_per_sample != 16) || dec.pcm.empty()) {
		out.error = "unsupported sample width " + std::to_string(dec.bits_per_sample) + "bit";
		return out;
	}
	const size_t bytes_per_sample = static_cast<size_t>(dec.bits_per_sample / 8);
	if (dec.pcm.size() % (bytes_per_sample * static_cast<size_t>(dec.channels)) != 0U) {
		out.error = "PCM16 payload must contain whole frames.";
		return out;
	}
	out.sample_rate = dec.sample_rate;
	out.channels = dec.channels;
	convert_wav_samples_to_pcm16(dec.pcm.data(), dec.pcm.size() / bytes_per_sample, static_cast<uint16_t>(dec.bits_per_sample), out.pcm16);
	out.status = AUDIO_ENCODE_OK;
	return out;
}

} // namespace

void encode_ima_adpcm(AudioByteSpan p_pcm16, int32_t p_channels, int32_t p_block_frames, std::vector<uint8_t> &r_out) {
	const int32_t total_frames = static_cast<int32_t>(p_pcm16.size / static_cast<size_t>(p_channels * 2));
	r_out.clear();
	r_out.reserve(p_pcm16.size / 3U + 64U);

	int32_t predictor[2] = { 0, 0 };
	int32_t step_index[2] = { 0, 0 };

	for (int32_t block_start = 0; block_start < total_frames; block_start += p_block_frames) {
		const int32_t count = std::min(p_block_frames, total_frames - block_start);
		for (int32_t c = 0; c < p_channels; c++) {
			const int16_t first = read_i16_le(p_pcm16.data + static_cast<size_t>(block_start * p_channels + c) * 2U);
			predictor[c] = first;
			if (block_start == 0) {
				step_index[c] = 0;
			}
			uint8_t hdr[4];
			write_u16_le(hdr, static_cast<uint16_t>(first));
			hdr[2] = static_cast<uint8_t>(step_index[c]);
			hdr[3] = 0U;
			r_out.insert(r_out.end(), hdr, hdr + 4);
		}
		uint8_t packed = 0U;
		bool high_nibble = false;
		for (int32_t f = 1; f < count; f++) {
			const int32_t frame = block_start + f;
			for (int32_t c = 0; c < p_channels; c++) {
				const int16_t sample = read_i16_le(p_pcm16.data + static_cast<size_t>(frame * p_channels + c) * 2U);
				const int32_t nib = encode_ima_nibble(sample, predictor[c], step_index[c]);
				if (!high_nibble) {
					packed = static_cast<uint8_t>(nib & 0x0F);
					high_nibble = true;
				} else {
					packed |= static_cast<uint8_t>((nib & 0x0F) << 4);
					r_out.push_back(packed);
					high_nibble = false;
				}
			}
		}
		if (high_nibble && (count - 1) * p_channels > 0) {
			r_out.push_back(packed);
		}
	}
}

void encode_lossless_delta_brotli(AudioByteSpan p_pcm16, int32_t p_channels, std::vector<uint8_t> &r_out) {
	const size_t frame_count = p_pcm16.size / static_cast<size_t>(p_channels * 2);
	std::vector<uint8_t> deltas(p_pcm16.size);
	uint16_t prev[2] = { 0U, 0U };
	for (size_t f = 0; f < frame_count; f++) {
		for (int32_t c = 0; c < p_channels; c++) {
			const size_t off = (f * static_cast<size_t>(p_channels) + static_cast<size_t>(c)) * 2U;
			const uint16_t sample = read_u16_le(p_pcm16.data + off);
			const uint16_t diff = static_cast<uint16_t>(sample - prev[c]);
			prev[c] = sample;
			write_u16_le(deltas.data() + off, diff);
		}
	}
	encode_brotli_uncompressed(AudioByteSpan{ deltas.data(), deltas.size() }, r_out);
}

AudioEncodeResult encode_pcm_wav_to_gfuz(AudioByteSpan p_raw_bytes, AudioByteSpan p_lip, GfuzCodec p_requested_codec, const AudioPcmDecoder &p_decoder) {
	AudioEncodeResult res;
	DecodedWavPcm16 wav = decode_pcm_wav(p_raw_bytes);
	if (wav.needs_decoder) {
		wav = decode_with_decoder(p_raw_bytes, p_decoder);
	}
	if (wav.status != AUDIO_ENCODE_OK) {
		res.status = wav.status;
		res.error = wav.error;
		return res;
	}
	const GfuzCodec pcm_codec = (p_requested_codec == GFUZ_CODEC_IMA_ADPCM)
			? GFUZ_CODEC_IMA_ADPCM
			: GFUZ_CODEC_LOSSLESS_DELTA_BROTLI;
	const AudioByteSpan pcm_span{ wav.pcm16.data(), wav.pcm16.size() };
	const int32_t frame_count = static_cast<int32_t>(wav.pcm16.size() / static_cast<size_t>(wav.channels * 2));
	std::vector<uint8_t> enc_audio;
	if (pcm_codec == GFUZ_CODEC_IMA_ADPCM) {
		encode_ima_adpcm(pcm_span, wav.channels, GFUZ_DEFAULT_ADPCM_BLOCK_FRAMES, enc_audio);
	} else {
		encode_lossless_delta_brotli(pcm_span, wav.channels, enc_audio);
	}
	std::vector<uint8_t> enc_lip;
	if (p_lip.size > 0U) {
		encode_brotli_uncompressed(p_lip, enc_lip);
	}
	const AudioByteSpan audio_span{ enc_audio.data(), enc_audio.size() };
	const AudioByteSpan lip_span{ enc_lip.empty() ? nullptr : enc_lip.data(), enc_lip.size() };
	const GfuzContainerInfo info{ pcm_codec, static_cast<uint8_t>(wav.channels), wav.sample_rate, frame_count, GFUZ_DEFAULT_ADPCM_BLOCK_FRAMES };
	if (!write_gfuz_container(info, audio_span, lip_span, res.gfuz_bytes)) {
		res.error = "GFUZ PCM payload exceeds 2 GiB";
		return res;
	}
	res.status = AUDIO_ENCODE_OK;
	res.output_codec = pcm_codec;
	return res;
}

} // namespace GardenBaker
