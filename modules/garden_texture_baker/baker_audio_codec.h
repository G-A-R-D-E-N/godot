/**************************************************************************/
/*  baker_audio_codec.h                                                   */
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

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace GardenBaker {

enum GfuzCodec : uint8_t {
	GFUZ_CODEC_LOSSLESS_DELTA_BROTLI = 1,
	GFUZ_CODEC_IMA_ADPCM = 2,
	GFUZ_CODEC_NATIVE_XWM = 3,
};

enum AudioEncodeStatus : uint8_t {
	AUDIO_ENCODE_OK = 0,
	AUDIO_ENCODE_FALLBACK = 1,
	AUDIO_ENCODE_ERROR = 2,
};

static constexpr uint16_t GFUZ_FORMAT_VERSION = 1U;
static constexpr size_t GFUZ_HEADER_SIZE = 32U;
static constexpr int32_t GFUZ_DEFAULT_ADPCM_BLOCK_FRAMES = 1024;

struct AudioByteSpan {
	const uint8_t *data = nullptr;
	size_t size = 0;
};

struct GfuzParsedHeader {
	uint16_t version = 0;
	uint8_t codec = 0;
	uint8_t channels = 0;
	int32_t sample_rate = 0;
	int32_t frame_count = 0;
	int32_t block_frames = 0;
	int32_t audio_bytes = 0;
	int32_t lip_bytes = 0;
	uint32_t payload_crc32 = 0;
};

struct GfuzContainerInfo {
	GfuzCodec codec = GFUZ_CODEC_NATIVE_XWM;
	uint8_t channels = 0;
	int32_t sample_rate = 0;
	int32_t frame_count = 0;
	int32_t block_frames = 0;
};

struct AudioEncodeResult {
	AudioEncodeStatus status = AUDIO_ENCODE_ERROR;
	GfuzCodec output_codec = GFUZ_CODEC_NATIVE_XWM;
	std::vector<uint8_t> gfuz_bytes;
	std::string error;
};

uint32_t gfuz_crc32_update(uint32_t p_crc, const uint8_t *p_data, size_t p_len);
uint32_t gfuz_payload_crc32(AudioByteSpan p_audio, AudioByteSpan p_lip);

AudioByteSpan extract_fuz_lip_block(AudioByteSpan p_raw_fuz);
AudioByteSpan extract_fuz_audio_payload(AudioByteSpan p_raw_fuz);

bool try_parse_xwma_header(AudioByteSpan p_xwm, int32_t &r_sample_rate, int32_t &r_channels);

// Emits a valid RFC 7932 Brotli stream using uncompressed meta-blocks (ISUNCOMPRESSED=1).
// Decodable identically by both Godot thirdparty/brotli and .NET BrotliStream.
void encode_brotli_uncompressed(AudioByteSpan p_input, std::vector<uint8_t> &r_out);

void encode_ima_adpcm(
		AudioByteSpan p_pcm16,
		int32_t p_channels,
		int32_t p_block_frames,
		std::vector<uint8_t> &r_out);

void encode_lossless_delta_brotli(
		AudioByteSpan p_pcm16,
		int32_t p_channels,
		std::vector<uint8_t> &r_out);

bool write_gfuz_container(
		const GfuzContainerInfo &p_info,
		AudioByteSpan p_encoded_audio,
		AudioByteSpan p_encoded_lip,
		std::vector<uint8_t> &r_out);

bool try_read_gfuz_header(AudioByteSpan p_data, GfuzParsedHeader &r_header);

// Encodes a single Fallout 4 audio entry (.fuz / .xwm / .wav) matching C# ConvertStageMain.EncodeAudioEntry.
// Returns AUDIO_ENCODE_FALLBACK for formats requiring Radicle XWMA->PCM decode or non-PCM WAV.
AudioEncodeResult encode_audio_entry_to_gfuz(
		const std::string &p_norm_game_path,
		AudioByteSpan p_raw_bytes,
		GfuzCodec p_requested_codec);

} // namespace GardenBaker
