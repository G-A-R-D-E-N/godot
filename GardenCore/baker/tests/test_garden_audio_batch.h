/**************************************************************************/
/*  test_garden_audio_batch.h                                             */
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

#include "tests/test_macros.h"

#include "core/io/compression.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/file_access_pack.h"
#include "GardenCore/gpak/file_access_gpak.h"
#include "GardenCore/gpak/gpak_archive.h"
#include "GardenCore/gpak/gpak_writer.h"
#include "core/io/marshalls.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/os/os.h"
#include "GardenCore/baker/baker_audio_codec.h"
#include "GardenCore/baker/garden_texture_baker.h"
#include "scene/resources/animation.h"
#include "tests/test_utils.h"

#include <cstring>
#include <string>
#include <vector>

namespace TestGardenAudioBatch {

// Synthetic BA2 layout (values from the retired baker_ba2_reader.h).
static constexpr uint32_t BA2_MAGIC_BTDX = 0x58445442U;
static constexpr uint32_t BA2_TAG_GNRL = 0x4C524E47U;
static constexpr uint32_t BA2_TAG_DX10 = 0x30315844U;
static constexpr uint32_t BA2_CHUNK_SENTINEL = 0xBAADF00DU;
static constexpr uint16_t BA2_GNRL_CHUNK_HDR_SIZE = 0x10U;

// Radicle is loaded from this path. Unset = the Radicle-backed cases are skipped.
static String radicle_lib_from_env() {
	return OS::get_singleton()->get_environment("GARDEN_RADICLE_LIB").strip_edges();
}

struct ScopedAudioPackedData {
	PackedData *owned = nullptr;
	ScopedAudioPackedData() {
		if (PackedData::get_singleton() == nullptr) {
			owned = memnew(PackedData);
			if (!GpakPackSource::get_singleton()) {
				owned->add_pack_source(memnew(GpakPackSource));
			}
		} else {
			PackedData::get_singleton()->clear();
		}
	}
	~ScopedAudioPackedData() {
		if (owned != nullptr) {
			memdelete(owned);
		} else if (PackedData::get_singleton() != nullptr) {
			PackedData::get_singleton()->clear();
		}
	}
};

static PackedByteArray read_mounted_bytes(const String &p_path) {
	Error err = OK;
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ, &err);
	if (err != OK || f.is_null()) {
		return PackedByteArray();
	}
	const uint64_t len = f->get_length();
	PackedByteArray out;
	out.resize(static_cast<int64_t>(len));
	if (len > 0) {
		out.resize(static_cast<int64_t>(f->get_buffer(out.ptrw(), len)));
	}
	return out;
}

static void append_u16(std::vector<uint8_t> &r_out, uint16_t p_v) {
	uint8_t b[2];
	encode_uint16(p_v, b);
	r_out.insert(r_out.end(), b, b + 2);
}
static void append_u32(std::vector<uint8_t> &r_out, uint32_t p_v) {
	uint8_t b[4];
	encode_uint32(p_v, b);
	r_out.insert(r_out.end(), b, b + 4);
}
static void append_u64(std::vector<uint8_t> &r_out, uint64_t p_v) {
	uint8_t b[8];
	encode_uint64(p_v, b);
	r_out.insert(r_out.end(), b, b + 8);
}
static void append_tag(std::vector<uint8_t> &r_out, const char p_tag[5]) {
	r_out.insert(r_out.end(), reinterpret_cast<const uint8_t *>(p_tag), reinterpret_cast<const uint8_t *>(p_tag) + 4);
}

static std::vector<uint8_t> make_test_xwma(uint32_t p_rate, uint16_t p_ch, const std::vector<uint8_t> &p_data) {
	std::vector<uint8_t> body;
	append_tag(body, "XWMA");
	append_tag(body, "fmt ");
	append_u32(body, 18U);
	append_u16(body, 0x0161U);
	append_u16(body, p_ch);
	append_u32(body, p_rate);
	append_u32(body, 6000U);
	append_u16(body, 2230U);
	append_u16(body, 16U);
	append_u16(body, 0U);
	append_tag(body, "dpds");
	append_u32(body, 4U);
	append_u32(body, 4096U);
	append_tag(body, "data");
	append_u32(body, static_cast<uint32_t>(p_data.size()));
	body.insert(body.end(), p_data.begin(), p_data.end());
	if ((p_data.size() & 1U) != 0U) {
		body.push_back(0U);
	}
	std::vector<uint8_t> riff;
	append_tag(riff, "RIFF");
	append_u32(riff, static_cast<uint32_t>(body.size()));
	riff.insert(riff.end(), body.begin(), body.end());
	return riff;
}

static std::vector<uint8_t> make_test_fuz(const std::vector<uint8_t> &p_lip, const std::vector<uint8_t> &p_xwm) {
	std::vector<uint8_t> out;
	append_tag(out, "FUZE");
	append_u32(out, 1U);
	append_u32(out, static_cast<uint32_t>(p_lip.size()));
	out.insert(out.end(), p_lip.begin(), p_lip.end());
	out.insert(out.end(), p_xwm.begin(), p_xwm.end());
	return out;
}

static std::vector<uint8_t> make_test_pcm_wav(uint32_t p_rate, uint16_t p_ch, uint16_t p_bits, const std::vector<uint8_t> &p_samples, bool p_with_junk = false, uint16_t p_format_tag = 1U) {
	std::vector<uint8_t> body;
	append_tag(body, "WAVE");
	if (p_with_junk) {
		append_tag(body, "JUNK");
		append_u32(body, 4U);
		append_u32(body, 0x12345678U);
	}
	const uint16_t block_align = static_cast<uint16_t>(p_ch * (p_bits / 8U));
	append_tag(body, "fmt ");
	append_u32(body, 16U);
	append_u16(body, p_format_tag);
	append_u16(body, p_ch);
	append_u32(body, p_rate);
	append_u32(body, p_rate * block_align);
	append_u16(body, block_align);
	append_u16(body, p_bits);
	append_tag(body, "data");
	append_u32(body, static_cast<uint32_t>(p_samples.size()));
	body.insert(body.end(), p_samples.begin(), p_samples.end());
	std::vector<uint8_t> riff;
	append_tag(riff, "RIFF");
	append_u32(riff, static_cast<uint32_t>(body.size()));
	riff.insert(riff.end(), body.begin(), body.end());
	return riff;
}

struct SyntheticBa2Spec {
	std::string path;
	std::vector<std::vector<uint8_t>> chunks;
	std::vector<bool> compress_chunk;
};

static bool write_bytes_file(const String &p_path, const std::vector<uint8_t> &p_bytes) {
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::WRITE | FileAccess::SKIP_PACK);
	return f.is_valid() && f->store_buffer(p_bytes.data(), p_bytes.size());
}

static bool write_synthetic_ba2_gnrl(const String &p_file_path, uint32_t p_version, const std::vector<SyntheticBa2Spec> &p_specs) {
	std::vector<std::vector<uint8_t>> disk_chunks;
	std::vector<uint32_t> packed_sizes, unpacked_sizes;
	size_t table_bytes = 24U;
	for (const SyntheticBa2Spec &s : p_specs) {
		table_bytes += 16U + s.chunks.size() * 20U;
		for (size_t c = 0; c < s.chunks.size(); c++) {
			const auto &raw = s.chunks[c];
			if (c < s.compress_chunk.size() && s.compress_chunk[c] && !raw.empty()) {
				const int64_t bound = Compression::get_max_compressed_buffer_size(static_cast<int64_t>(raw.size()), Compression::MODE_DEFLATE);
				std::vector<uint8_t> zbuf(static_cast<size_t>(bound));
				const int64_t zlen = Compression::compress(zbuf.data(), raw.data(), static_cast<int64_t>(raw.size()), Compression::MODE_DEFLATE);
				if (zlen <= 0) {
					return false;
				}
				zbuf.resize(static_cast<size_t>(zlen));
				packed_sizes.push_back(static_cast<uint32_t>(zbuf.size()));
				unpacked_sizes.push_back(static_cast<uint32_t>(raw.size()));
				disk_chunks.push_back(std::move(zbuf));
			} else {
				packed_sizes.push_back(0U);
				unpacked_sizes.push_back(static_cast<uint32_t>(raw.size()));
				disk_chunks.push_back(raw);
			}
		}
	}
	uint64_t data_cursor = static_cast<uint64_t>(table_bytes);
	std::vector<uint64_t> offsets;
	for (const auto &dc : disk_chunks) {
		offsets.push_back(data_cursor);
		data_cursor += dc.size();
	}
	std::vector<uint8_t> out;
	append_u32(out, BA2_MAGIC_BTDX);
	append_u32(out, p_version);
	append_u32(out, BA2_TAG_GNRL);
	append_u32(out, static_cast<uint32_t>(p_specs.size()));
	append_u64(out, data_cursor);
	size_t flat_chunk = 0;
	for (const SyntheticBa2Spec &s : p_specs) {
		append_u32(out, 0U);
		append_u32(out, 0U);
		append_u32(out, 0U);
		out.push_back(0U);
		out.push_back(static_cast<uint8_t>(s.chunks.size()));
		append_u16(out, BA2_GNRL_CHUNK_HDR_SIZE);
		for (size_t c = 0; c < s.chunks.size(); c++) {
			append_u64(out, offsets[flat_chunk]);
			append_u32(out, packed_sizes[flat_chunk]);
			append_u32(out, unpacked_sizes[flat_chunk]);
			append_u32(out, BA2_CHUNK_SENTINEL);
			flat_chunk++;
		}
	}
	for (const auto &dc : disk_chunks) {
		out.insert(out.end(), dc.begin(), dc.end());
	}
	for (const SyntheticBa2Spec &s : p_specs) {
		append_u16(out, static_cast<uint16_t>(s.path.size()));
		out.insert(out.end(), s.path.begin(), s.path.end());
	}
	return write_bytes_file(p_file_path, out);
}

TEST_CASE("[GardenTextureBaker] GFUZ codec parity, FUZ split, WAV PCM, and RFC 7932 Brotli") {
	String vpath;
	CHECK(GardenBaker::build_virtual_gfuz_path("Sound\\Voice\\Fallout4.esm\\NPC\\0001.FUZ", vpath));
	CHECK(vpath == "audio/sound/voice/fallout4.esm/npc/0001_fuz.gfuz");
	CHECK(GardenBaker::build_virtual_gfuz_path("Music/Special/Theme.xwm", vpath));
	CHECK(vpath == "audio/music/special/theme_xwm.gfuz");
	CHECK_FALSE(GardenBaker::build_virtual_gfuz_path("../escape.fuz", vpath));
	CHECK_FALSE(GardenBaker::build_virtual_gfuz_path("C:/abs/a.wav", vpath));

	const std::vector<uint8_t> xwm = make_test_xwma(44100U, 2U, { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 });
	const GardenBaker::AudioEncodeResult xwm_res = GardenBaker::encode_audio_entry_to_gfuz("music/test.xwm", { xwm.data(), xwm.size() }, GardenBaker::GFUZ_CODEC_NATIVE_XWM);
	REQUIRE(xwm_res.status == GardenBaker::AUDIO_ENCODE_OK);
	REQUIRE(xwm_res.gfuz_bytes.size() == 32U + xwm.size());
	CHECK(std::memcmp(xwm_res.gfuz_bytes.data(), "GFUZ", 4) == 0);
	CHECK(decode_uint16(xwm_res.gfuz_bytes.data() + 4) == 1U);
	CHECK(xwm_res.gfuz_bytes[6] == GardenBaker::GFUZ_CODEC_NATIVE_XWM);
	CHECK(xwm_res.gfuz_bytes[7] == 2U);
	CHECK(decode_uint32(xwm_res.gfuz_bytes.data() + 8) == 44100U);
	CHECK(decode_uint32(xwm_res.gfuz_bytes.data() + 12) == 0U);
	CHECK(decode_uint32(xwm_res.gfuz_bytes.data() + 16) == 1U);
	CHECK(decode_uint32(xwm_res.gfuz_bytes.data() + 20) == static_cast<uint32_t>(xwm.size()));
	CHECK(decode_uint32(xwm_res.gfuz_bytes.data() + 24) == 0U);
	CHECK(decode_uint32(xwm_res.gfuz_bytes.data() + 28) == gpak_crc32(xwm.data(), xwm.size()));
	CHECK(std::memcmp(xwm_res.gfuz_bytes.data() + 32, xwm.data(), xwm.size()) == 0);

	const std::vector<uint8_t> lip = { 'L', 'I', 'P', '0', 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
	const std::vector<uint8_t> fuz = make_test_fuz(lip, xwm);
	const GardenBaker::AudioEncodeResult fuz_res = GardenBaker::encode_audio_entry_to_gfuz("sound/voice/a.fuz", { fuz.data(), fuz.size() }, GardenBaker::GFUZ_CODEC_NATIVE_XWM);
	REQUIRE(fuz_res.status == GardenBaker::AUDIO_ENCODE_OK);
	GardenBaker::GfuzParsedHeader fuz_hdr;
	REQUIRE(GardenBaker::try_read_gfuz_header({ fuz_res.gfuz_bytes.data(), fuz_res.gfuz_bytes.size() }, fuz_hdr));
	CHECK(fuz_hdr.codec == GardenBaker::GFUZ_CODEC_NATIVE_XWM);
	CHECK(fuz_hdr.audio_bytes == static_cast<int32_t>(xwm.size()));
	CHECK(fuz_hdr.lip_bytes > 0);
#ifdef BROTLI_ENABLED
	std::vector<uint8_t> dec_lip(lip.size());
	CHECK(Compression::decompress(dec_lip.data(), static_cast<int64_t>(dec_lip.size()), fuz_res.gfuz_bytes.data() + 32 + fuz_hdr.audio_bytes, fuz_hdr.lip_bytes, Compression::MODE_BROTLI) == static_cast<int64_t>(lip.size()));
	CHECK(dec_lip == lip);
#endif

	std::vector<uint8_t> big_in(70000U), big_br;
	for (size_t i = 0; i < big_in.size(); i++) {
		big_in[i] = static_cast<uint8_t>((i * 37U + 13U) & 0xFFU);
	}
	GardenBaker::encode_brotli_uncompressed({ big_in.data(), big_in.size() }, big_br);
#ifdef BROTLI_ENABLED
	std::vector<uint8_t> big_out(70000U);
	CHECK(Compression::decompress(big_out.data(), static_cast<int64_t>(big_out.size()), big_br.data(), static_cast<int64_t>(big_br.size()), Compression::MODE_BROTLI) == static_cast<int64_t>(big_in.size()));
	CHECK(big_out == big_in);
#endif

	const std::vector<uint8_t> pcm16 = { 0x00, 0x01, 0x10, 0x02, 0x20, 0x03, 0x30, 0x04 };
	const std::vector<uint8_t> wav16 = make_test_pcm_wav(22050U, 1U, 16U, pcm16, true, 1U);
	const GardenBaker::AudioEncodeResult wav_res = GardenBaker::encode_audio_entry_to_gfuz("sound/fx/click.wav", { wav16.data(), wav16.size() }, GardenBaker::GFUZ_CODEC_NATIVE_XWM);
	REQUIRE(wav_res.status == GardenBaker::AUDIO_ENCODE_OK);
	GardenBaker::GfuzParsedHeader wav_hdr;
	REQUIRE(GardenBaker::try_read_gfuz_header({ wav_res.gfuz_bytes.data(), wav_res.gfuz_bytes.size() }, wav_hdr));
	CHECK(wav_hdr.codec == GardenBaker::GFUZ_CODEC_LOSSLESS_DELTA_BROTLI);
	CHECK(wav_hdr.frame_count == 4);
	const std::vector<uint8_t> wav_adpcm = make_test_pcm_wav(22050U, 1U, 16U, pcm16, false, 2U);
	CHECK(GardenBaker::encode_audio_entry_to_gfuz("sound/fx/msadpcm.wav", { wav_adpcm.data(), wav_adpcm.size() }, GardenBaker::GFUZ_CODEC_NATIVE_XWM).status == GardenBaker::AUDIO_ENCODE_FALLBACK);
}

TEST_CASE("[GardenTextureBaker] pack_ba2_audio_batch_to_gpak fails cleanly without a Radicle library") {
	ScopedAudioPackedData pd;
	const String gpak_path = TestUtils::get_temp_path("test_audio_missing_lib.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	REQUIRE(writer->open(gpak_path, 0, "user://audiobatch_missing/", false) == OK);

	PackedStringArray ba2s;
	ba2s.push_back("C:/nonexistent/missing.ba2");
	GardenTextureBaker baker;
	const Dictionary res = baker.pack_ba2_audio_batch_to_gpak("C:/nonexistent/missing_radicle_lib.dll", ba2s, Dictionary(), writer);
	CHECK(bool(res["ok"]) == false);
	CHECK(int64_t(res["total"]) == 0);
	CHECK(String(res["first_error"]) != String());
	writer->finish();
	DirAccess::remove_absolute(gpak_path);
}

TEST_CASE("[GardenTextureBaker] pack_ba2_audio_batch_to_gpak multi-BA2, zlib, loose roots, and GpakArchive verify") {
	const String radicle_lib = radicle_lib_from_env();
	if (radicle_lib.is_empty()) {
		MESSAGE("Skipped: set GARDEN_RADICLE_LIB to the pinned Radicle library path to run this test.");
		return;
	}
	ScopedAudioPackedData pd;
	const String base_ba2 = TestUtils::get_temp_path("test_audio_base.ba2");
	const String mod_ba2 = TestUtils::get_temp_path("test_audio_mod.ba2");
	const String dx10_ba2 = TestUtils::get_temp_path("test_audio_dx10.ba2");
	const String loose_root = TestUtils::get_temp_path("test_audio_loose_root");
	const String loose_xwm_path = loose_root.path_join("sound/voice/override.xwm");
	const String gpak_path = TestUtils::get_temp_path("test_audio_out.gpak");

	const std::vector<uint8_t> xwm_v1 = make_test_xwma(22050U, 1U, { 1, 2, 3, 4 });
	const std::vector<uint8_t> xwm_v2 = make_test_xwma(48000U, 2U, { 9, 8, 7, 6, 5, 4 });
	const std::vector<uint8_t> xwm_loose = make_test_xwma(44100U, 2U, { 0xAA, 0xBB, 0xCC, 0xDD });
	const std::vector<uint8_t> lip_data = { 'L', 'I', 'P', 0x42, 0x43, 0x44 };
	const std::vector<uint8_t> fuz_comp = make_test_fuz(lip_data, xwm_v1);
	const std::vector<uint8_t> wav_24 = make_test_pcm_wav(44100U, 1U, 24U, { 0x00, 0x10, 0x20, 0x00, 0x30, 0x40 });
	const std::vector<uint8_t> wav_part1(wav_24.begin(), wav_24.begin() + 24);
	const std::vector<uint8_t> wav_part2(wav_24.begin() + 24, wav_24.end());

	REQUIRE(write_synthetic_ba2_gnrl(base_ba2, 1U, {
													 { "Sound\\Voice\\Fallout4.esm\\A\\line1.fuz", { fuz_comp }, { true } },
													 { "Music\\Theme.xwm", { xwm_v1 }, { false } },
													 { "Sound\\FX\\MultiChunk.wav", { wav_part1, wav_part2 }, { true, false } },
													 { "Meshes\\Ignored.nif", { { 1, 2, 3 } }, { false } },
											 }));
	REQUIRE(write_synthetic_ba2_gnrl(mod_ba2, 8U, {
													{ "music\\theme.xwm", { xwm_v2 }, { true } },
											}));

	std::vector<uint8_t> dx10;
	append_u32(dx10, BA2_MAGIC_BTDX);
	append_u32(dx10, 1U);
	append_u32(dx10, BA2_TAG_DX10);
	append_u32(dx10, 0U);
	append_u64(dx10, 0U);
	REQUIRE(write_bytes_file(dx10_ba2, dx10));
	Ref<DirAccess> loose_da = DirAccess::create_for_path(loose_root);
	REQUIRE(loose_da->make_dir_recursive(loose_root.path_join("sound/voice")) == OK);
	REQUIRE(write_bytes_file(loose_xwm_path, xwm_loose));

	Ref<GpakWriter> writer;
	writer.instantiate();
	REQUIRE(writer->open(gpak_path, 0, "user://audiobatch/", false) == OK);

	PackedStringArray ba2s;
	ba2s.push_back(base_ba2);
	ba2s.push_back(mod_ba2);
	ba2s.push_back(dx10_ba2);

	PackedStringArray loose_roots;
	loose_roots.push_back(loose_root);
	Dictionary opts;
	opts["loose_roots"] = loose_roots;
	opts["wave_size"] = 2;

	GardenTextureBaker baker;
	const Dictionary res = baker.pack_ba2_audio_batch_to_gpak(radicle_lib, ba2s, opts, writer);
	CHECK(bool(res["ok"]) == true);
	CHECK(int64_t(res["total"]) == 4);
	CHECK(int64_t(res["done"]) == 4);
	CHECK(int64_t(res["failed"]) == 0);
	CHECK(int64_t(res["fallback_count"]) == 0);
	REQUIRE(writer->finish() == OK);

	CHECK(GpakArchive::verify(gpak_path, true));
	const PackedStringArray listed = GpakArchive::list_entries(gpak_path);
	REQUIRE(listed.size() == 4);
	CHECK(listed[0] == "audio/music/theme_xwm.gfuz");
	CHECK(listed[1] == "audio/sound/fx/multichunk_wav.gfuz");
	CHECK(listed[2] == "audio/sound/voice/fallout4.esm/a/line1_fuz.gfuz");
	CHECK(listed[3] == "audio/sound/voice/override_xwm.gfuz");

	REQUIRE(GpakArchive::mount(gpak_path, true) == OK);

	const PackedByteArray theme_gfuz = read_mounted_bytes("user://audiobatch/audio/music/theme_xwm.gfuz");
	GardenBaker::GfuzParsedHeader th;
	REQUIRE(GardenBaker::try_read_gfuz_header(GardenBaker::AudioByteSpan{ theme_gfuz.ptr(), static_cast<size_t>(theme_gfuz.size()) }, th));
	CHECK(th.sample_rate == 48000);
	CHECK(th.channels == 2);

	const PackedByteArray ov_gfuz = read_mounted_bytes("user://audiobatch/audio/sound/voice/override_xwm.gfuz");
	GardenBaker::GfuzParsedHeader oh;
	REQUIRE(GardenBaker::try_read_gfuz_header(GardenBaker::AudioByteSpan{ ov_gfuz.ptr(), static_cast<size_t>(ov_gfuz.size()) }, oh));
	CHECK(oh.sample_rate == 44100);
	CHECK(oh.channels == 2);

	DirAccess::remove_absolute(base_ba2);
	DirAccess::remove_absolute(mod_ba2);
	DirAccess::remove_absolute(dx10_ba2);
	DirAccess::remove_absolute(loose_xwm_path);
	DirAccess::remove_absolute(loose_root.path_join("sound/voice"));
	DirAccess::remove_absolute(loose_root.path_join("sound"));
	DirAccess::remove_absolute(loose_root);
	DirAccess::remove_absolute(gpak_path);
}

TEST_CASE("[SceneTree][GardenTextureBaker] pack_resources_batch_to_gpak parallel Animation round-trip") {
	ScopedAudioPackedData pd;
	const String gpak_path = TestUtils::get_temp_path("test_anim_batch.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	REQUIRE(writer->open(gpak_path, 0, "user://animbatch/", false) == OK);

	PackedStringArray vpaths;
	Array resources;
	constexpr int kAnimCount = 16;
	for (int i = 0; i < kAnimCount; i++) {
		Ref<Animation> anim;
		anim.instantiate();
		anim->set_length(1.0 + 0.1 * static_cast<double>(i));
		const int t = anim->add_track(Animation::TYPE_POSITION_3D);
		anim->track_set_path(t, NodePath("Skeleton3D:Pelvis"));
		anim->position_track_insert_key(t, 0.0, Vector3(0.0f, static_cast<float>(i), 0.0f));
		anim->position_track_insert_key(t, 0.5, Vector3(1.0f, static_cast<float>(i), 2.0f));
		vpaths.push_back(vformat("meshes/actors/character/animations/clip_%02d.res", i));
		resources.push_back(anim);
	}

	GardenTextureBaker baker;
	const Dictionary res = baker.pack_resources_batch_to_gpak(vpaths, resources, writer, GpakWriter::COMPRESSION_ZSTD, 0);
	CHECK(bool(res["ok"]) == true);
	CHECK(int64_t(res["total"]) == kAnimCount);
	CHECK(int64_t(res["done"]) == kAnimCount);
	CHECK(int64_t(res["failed"]) == 0);
	CHECK(int64_t(res["bytes_written"]) > 0);
	REQUIRE(writer->finish() == OK);

	CHECK(GpakArchive::verify(gpak_path, true));
	REQUIRE(GpakArchive::mount(gpak_path, true) == OK);
	for (int i = 0; i < kAnimCount; i++) {
		const String mounted = "user://animbatch/" + vpaths[i];
		const PackedByteArray bytes = read_mounted_bytes(mounted);
		REQUIRE(bytes.size() > 16);
		CHECK(std::memcmp(bytes.ptr(), "RSRC", 4) == 0);

		Error load_err = OK;
		Ref<Animation> loaded = ResourceLoader::load(mounted, "Animation", ResourceFormatLoader::CACHE_MODE_IGNORE, &load_err);
		CHECK(load_err == OK);
		REQUIRE(loaded.is_valid());
		CHECK(loaded->get_track_count() == 1);
		CHECK(loaded->get_length() == doctest::Approx(1.0 + 0.1 * static_cast<double>(i)));
	}
	DirAccess::remove_absolute(gpak_path);
}

} // namespace TestGardenAudioBatch
