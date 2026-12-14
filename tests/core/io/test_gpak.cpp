/**************************************************************************/
/*  test_gpak.cpp                                                         */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_gpak)

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/file_access_gpak.h"
#include "core/io/file_access_pack.h"
#include "core/io/gpak_archive.h"
#include "core/io/gpak_format.h"
#include "core/io/gpak_writer.h"
#include "core/os/thread.h"
#include "tests/test_utils.h"

#include <atomic>

namespace TestGpak {

struct ScopedPackedData {
	PackedData *owned = nullptr;

	ScopedPackedData() {
		if (PackedData::get_singleton() == nullptr) {
			owned = memnew(PackedData);
		} else {
			PackedData::get_singleton()->clear();
		}
	}

	~ScopedPackedData() {
		if (owned != nullptr) {
			memdelete(owned);
		} else if (PackedData::get_singleton() != nullptr) {
			PackedData::get_singleton()->clear();
		}
	}
};

static PackedByteArray make_compressible_bytes(int64_t p_size, uint8_t p_seed) {
	PackedByteArray buf;
	buf.resize(p_size);
	uint8_t *ptr = buf.ptrw();
	for (int64_t i = 0; i < p_size; i++) {
		ptr[i] = static_cast<uint8_t>((i / 16 + p_seed) & 0xFF);
	}
	return buf;
}

static PackedByteArray make_incompressible_bytes(int64_t p_size, uint64_t p_seed) {
	PackedByteArray buf;
	buf.resize(p_size);
	uint8_t *ptr = buf.ptrw();
	uint64_t state = p_seed ^ 0x9E3779B97F4A7C15ULL;
	for (int64_t i = 0; i < p_size; i++) {
		state ^= state >> 12;
		state ^= state << 25;
		state ^= state >> 27;
		ptr[i] = static_cast<uint8_t>((state * 0x2545F4914F6CDD1DULL) >> 56);
	}
	return buf;
}

static PackedByteArray read_all_file_bytes(const String &p_path) {
	Error err = OK;
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ, &err);
	if (err != OK || f.is_null()) {
		return PackedByteArray();
	}
	const uint64_t len = f->get_length();
	PackedByteArray out;
	out.resize(static_cast<int64_t>(len));
	if (len > 0) {
		const uint64_t got = f->get_buffer(out.ptrw(), len);
		out.resize(static_cast<int64_t>(got));
	}
	return out;
}

TEST_CASE("[Gpak] Round-trip write, mount, read, seek, and verify") {
	ScopedPackedData pd;

	const String gpak_path = TestUtils::get_temp_path("gpak_roundtrip.gpak");
	const PackedByteArray raw_payload = make_compressible_bytes(4096, 11);
	const PackedByteArray zstd_payload = make_compressible_bytes(256 * 1024, 37);
	const PackedByteArray empty_payload;

	{
		Ref<GpakWriter> writer;
		writer.instantiate();
		CHECK(writer->open(gpak_path, 0, "user://garden/cache/", false, 3) == OK);
		CHECK(writer->add_bytes("meshes/house01.scn", zstd_payload, GpakWriter::COMPRESSION_ZSTD) == OK);
		CHECK(writer->add_bytes("textures/wood_d.stex", raw_payload, GpakWriter::COMPRESSION_RAW) == OK);
		CHECK(writer->add_bytes("scripts/empty.pex", empty_payload, GpakWriter::COMPRESSION_ZSTD) == OK);
		CHECK(writer->finish() == OK);

		CHECK(writer->get_written_chunks().size() == 1);
		CHECK(writer->get_entry_count() == 3);
		CHECK(writer->get_unique_blob_count() == 3);
		CHECK(writer->get_total_uncompressed_bytes() == static_cast<uint64_t>(raw_payload.size() + zstd_payload.size()));
		CHECK(writer->get_total_compressed_bytes() < writer->get_total_uncompressed_bytes());
	}

	CHECK(GpakArchive::verify(gpak_path, false));
	CHECK(GpakArchive::verify(gpak_path, true));

	const Dictionary info = GpakArchive::inspect(gpak_path);
	CHECK(static_cast<int64_t>(info["version"]) == 1);
	CHECK(static_cast<int64_t>(info["chunk_index"]) == 0);
	CHECK(static_cast<bool>(info["is_delta"]) == false);
	CHECK(String(info["mount_prefix"]) == "user://garden/cache/");
	CHECK(static_cast<int64_t>(info["entry_count"]) == 3);
	CHECK(static_cast<int64_t>(info["blob_count"]) == 3);

	const PackedStringArray entries = GpakArchive::list_entries(gpak_path);
	CHECK(entries.size() == 3);

	CHECK(PackedData::get_singleton()->add_pack(gpak_path, true, 0) == OK);

	CHECK(FileAccess::exists("user://garden/cache/meshes/house01.scn"));
	CHECK(FileAccess::exists("user://garden/cache/textures/wood_d.stex"));
	CHECK(FileAccess::exists("user://garden/cache/scripts/empty.pex"));

	CHECK(PackedData::get_singleton()->get_size("user://garden/cache/meshes/house01.scn") == zstd_payload.size());
	CHECK(PackedData::get_singleton()->get_size("user://garden/cache/textures/wood_d.stex") == raw_payload.size());
	CHECK(PackedData::get_singleton()->get_size("user://garden/cache/scripts/empty.pex") == 0);

	CHECK(read_all_file_bytes("user://garden/cache/meshes/house01.scn") == zstd_payload);
	CHECK(read_all_file_bytes("user://garden/cache/textures/wood_d.stex") == raw_payload);
	CHECK(read_all_file_bytes("user://garden/cache/scripts/empty.pex").is_empty());

	for (const String &vpath : { String("user://garden/cache/meshes/house01.scn"), String("user://garden/cache/textures/wood_d.stex") }) {
		const PackedByteArray &expected = vpath.ends_with(".scn") ? zstd_payload : raw_payload;
		Ref<FileAccess> f = FileAccess::open(vpath, FileAccess::READ);
		REQUIRE(f.is_valid());
		CHECK(f->get_length() == static_cast<uint64_t>(expected.size()));
		CHECK(f->get_position() == 0);
		CHECK(!f->eof_reached());

		f->seek(1024);
		CHECK(f->get_position() == 1024);
		uint8_t slice[64] = {};
		CHECK(f->get_buffer(slice, 64) == 64);
		CHECK(memcmp(slice, expected.ptr() + 1024, 64) == 0);

		f->seek_end(-32);
		CHECK(f->get_position() == static_cast<uint64_t>(expected.size() - 32));
		uint8_t tail[64] = {};
		CHECK(f->get_buffer(tail, 64) == 32);
		CHECK(f->eof_reached());
		CHECK(memcmp(tail, expected.ptr() + expected.size() - 32, 32) == 0);
	}

	CHECK(GpakArchive::mount(gpak_path, true, "user://relocated/cache/") == OK);
	CHECK(read_all_file_bytes("user://relocated/cache/meshes/house01.scn") == zstd_payload);
}

TEST_CASE("[Gpak] Content-addressed SHA-256 deduplication") {
	ScopedPackedData pd;

	const String gpak_path = TestUtils::get_temp_path("gpak_dedup.gpak");
	const PackedByteArray shared_payload = make_compressible_bytes(8192, 77);

	Ref<GpakWriter> writer;
	writer.instantiate();
	CHECK(writer->open(gpak_path, 0, "", false, 3) == OK);
	CHECK(writer->add_bytes("textures/variant_a.stex", shared_payload, GpakWriter::COMPRESSION_ZSTD) == OK);
	CHECK(writer->add_bytes("textures/variant_b.stex", shared_payload, GpakWriter::COMPRESSION_ZSTD) == OK);
	CHECK(writer->finish() == OK);

	CHECK(writer->get_unique_blob_count() == 1);
	CHECK(writer->get_entry_count() == 2);
	CHECK(writer->get_dedup_bytes_saved() == static_cast<uint64_t>(shared_payload.size()));

	CHECK(GpakArchive::verify(gpak_path, true));
	CHECK(GpakArchive::mount(gpak_path, true) == OK);
	CHECK(read_all_file_bytes("res://textures/variant_a.stex") == shared_payload);
	CHECK(read_all_file_bytes("res://textures/variant_b.stex") == shared_payload);
}

TEST_CASE("[Gpak] Incompressible payload automatic RAW fallback") {
	const String gpak_path = TestUtils::get_temp_path("gpak_incompressible.gpak");
	const PackedByteArray random_payload = make_incompressible_bytes(4096, 0xCAFEBABE12345678ULL);

	Ref<GpakWriter> writer;
	writer.instantiate();
	CHECK(writer->open(gpak_path, 0, "", false, 3) == OK);
	CHECK(writer->add_bytes("textures/noise.stex", random_payload, GpakWriter::COMPRESSION_ZSTD) == OK);
	CHECK(writer->finish() == OK);

	CHECK(writer->get_total_compressed_bytes() == static_cast<uint64_t>(random_payload.size()));
	CHECK(GpakArchive::verify(gpak_path, true));

	Ref<FileAccess> f = FileAccess::open(gpak_path, FileAccess::READ | FileAccess::SKIP_PACK);
	REQUIRE(f.is_valid());
	uint8_t hdr_buf[GPAK_HEADER_SIZE];
	CHECK(f->get_buffer(hdr_buf, GPAK_HEADER_SIZE) == GPAK_HEADER_SIZE);
	GpakHeader hdr;
	gpak_decode_header(hdr_buf, hdr);

	f->seek(hdr.toc_offset);
	uint8_t blob_buf[64];
	CHECK(f->get_buffer(blob_buf, 64) == 64);
	GpakBlobRecord blob;
	gpak_decode_blob(blob_buf, blob);
	CHECK(blob.codec == GPAK_CODEC_RAW);
	CHECK(blob.compressed_size == static_cast<uint64_t>(random_payload.size()));
	CHECK(blob.uncompressed_size == static_cast<uint64_t>(random_payload.size()));
}

TEST_CASE("[Gpak] 64-bit offset safety (>4 GiB) and struct sizes") {
	static_assert(sizeof(GpakHeader) == 64, "GpakHeader size");
	static_assert(sizeof(GpakBlobRecord) == 64, "GpakBlobRecord size");
	static_assert(sizeof(GpakEntryRecord) == 32, "GpakEntryRecord size");
	static_assert(sizeof(GpakHashBucket) == 16, "GpakHashBucket size");
	static_assert(sizeof(GpakFooter) == 64, "GpakFooter size");

	const uint64_t large_toc_offset = 0x180000000ULL;
	const uint64_t blob_count = 2;
	const uint64_t entry_count = 2;
	const uint64_t str_size = 32;
	const uint64_t bucket_count = 16;

	const uint64_t entry_table_offset = large_toc_offset + blob_count * 64ULL;
	const uint64_t string_table_offset = entry_table_offset + entry_count * 32ULL;
	const uint64_t hash_table_offset = string_table_offset + str_size;
	const uint64_t footer_offset = hash_table_offset + bucket_count * 16ULL;
	const uint64_t archive_size = footer_offset + GPAK_FOOTER_SIZE;

	GpakHeader h_in;
	h_in.flags = GPAK_HEADER_FLAG_FINALIZED;
	h_in.chunk_index = 0;
	h_in.footer_offset = footer_offset;
	h_in.toc_offset = large_toc_offset;
	h_in.blob_count = blob_count;
	h_in.entry_count = entry_count;

	uint8_t h_buf[GPAK_HEADER_SIZE];
	gpak_encode_header(h_in, h_buf);
	GpakHeader h_out;
	gpak_decode_header(h_buf, h_out);
	CHECK(h_out.toc_offset == large_toc_offset);
	CHECK(h_out.footer_offset == footer_offset);

	GpakFooter f_in;
	f_in.blob_table_offset = large_toc_offset;
	f_in.entry_table_offset = entry_table_offset;
	f_in.string_table_offset = string_table_offset;
	f_in.string_table_size = str_size;
	f_in.hash_table_offset = hash_table_offset;
	f_in.hash_bucket_count = bucket_count;

	uint8_t f_buf[GPAK_FOOTER_SIZE];
	gpak_encode_footer(f_in, f_buf);
	GpakFooter f_out;
	gpak_decode_footer(f_buf, f_out);
	CHECK(f_out.blob_table_offset == large_toc_offset);
	CHECK(f_out.hash_table_offset == hash_table_offset);

	GpakBlobRecord b_in;
	b_in.data_offset = 0x140000000ULL; // 5 GiB
	b_in.compressed_size = 4096;
	b_in.uncompressed_size = 4096;
	b_in.codec = GPAK_CODEC_RAW;
	uint8_t b_buf[64];
	gpak_encode_blob(b_in, b_buf);
	GpakBlobRecord b_out;
	gpak_decode_blob(b_buf, b_out);
	CHECK(b_out.data_offset == 0x140000000ULL);

	CHECK(gpak_validate_layout_bounds(archive_size, h_out, f_out));

	GpakFooter f_overflow = f_out;
	f_overflow.string_table_size = UINT64_MAX - 16ULL;
	CHECK(!gpak_validate_layout_bounds(archive_size, h_out, f_overflow));
}

TEST_CASE("[Gpak] Chunk rollover produces independently valid chunks") {
	ScopedPackedData pd;

	const String base_path = TestUtils::get_temp_path("gpak_rollover.gpak");
	const PackedByteArray chunk_a = make_incompressible_bytes(700 * 1024, 1);
	const PackedByteArray chunk_b = make_incompressible_bytes(700 * 1024, 2);

	Ref<GpakWriter> writer;
	writer.instantiate();
	CHECK(writer->open(base_path, -1, "user://rollover/", false, 3) == ERR_INVALID_PARAMETER);
	CHECK(writer->open(base_path, GPAK_MIN_CHUNK_BYTES, "user://rollover/", false, 3) == OK);
	CHECK(writer->add_bytes("a.bin", chunk_a, GpakWriter::COMPRESSION_RAW) == OK);
	CHECK(writer->add_bytes("b.bin", chunk_b, GpakWriter::COMPRESSION_RAW) == OK);
	CHECK(writer->finish() == OK);

	const PackedStringArray chunks = writer->get_written_chunks();
	REQUIRE(chunks.size() == 2);
	CHECK(chunks[0].ends_with("_01.gpak"));
	CHECK(chunks[1].ends_with("_02.gpak"));

	CHECK(GpakArchive::verify(chunks[0], true));
	CHECK(GpakArchive::verify(chunks[1], true));

	CHECK(GpakArchive::mount(chunks[0], true) == OK);
	CHECK(GpakArchive::mount(chunks[1], true) == OK);
	CHECK(read_all_file_bytes("user://rollover/a.bin") == chunk_a);
	CHECK(read_all_file_bytes("user://rollover/b.bin") == chunk_b);

	const String single_base = TestUtils::get_temp_path("gpak_single_flush.gpak");
	Ref<GpakWriter> single_w;
	single_w.instantiate();
	CHECK(single_w->open(single_base, 0, "user://singleflush/", false, 3) == OK);
	CHECK(single_w->add_bytes("first.bin", String("first").to_utf8_buffer(), GpakWriter::COMPRESSION_RAW) == OK);
	CHECK(single_w->flush_chunk() == OK);
	CHECK(single_w->add_bytes("second.bin", String("second").to_utf8_buffer(), GpakWriter::COMPRESSION_RAW) == OK);
	CHECK(single_w->finish() == OK);
	const PackedStringArray flushed_chunks = single_w->get_written_chunks();
	REQUIRE(flushed_chunks.size() == 2);
	CHECK(flushed_chunks[0] != flushed_chunks[1]);
	CHECK(GpakArchive::verify(flushed_chunks[0], true));
	CHECK(GpakArchive::verify(flushed_chunks[1], true));
}

TEST_CASE("[Gpak] Mod/delta overlay precedence and tombstones") {
	ScopedPackedData pd;

	const String base_gpak = TestUtils::get_temp_path("gpak_base.gpak");
	const String delta_gpak = TestUtils::get_temp_path("gpak_delta.gpak");
	const String mod2_gpak = TestUtils::get_temp_path("gpak_mod2.gpak");

	const PackedByteArray v1_bytes = String("base-mesh-v1").to_utf8_buffer();
	const PackedByteArray v2_bytes = String("mod-mesh-v2-override").to_utf8_buffer();
	const PackedByteArray doomed_bytes = String("will-be-tombstoned").to_utf8_buffer();
	const PackedByteArray revived_bytes = String("revived-by-mod2").to_utf8_buffer();

	{
		Ref<GpakWriter> w;
		w.instantiate();
		CHECK(w->open(base_gpak, 0, "user://modtest/", false, 3) == OK);
		CHECK(w->add_bytes("meshes/gun.scn", v1_bytes, GpakWriter::COMPRESSION_RAW) == OK);
		CHECK(w->add_bytes("meshes/old.scn", doomed_bytes, GpakWriter::COMPRESSION_RAW) == OK);
		CHECK(w->add_tombstone("meshes/old.scn") == ERR_INVALID_PARAMETER);
		CHECK(w->finish() == OK);
	}

	{
		Ref<GpakWriter> w;
		w.instantiate();
		CHECK(w->open(delta_gpak, 0, "user://modtest/", true, 3) == OK);
		CHECK(w->add_bytes("meshes/gun.scn", v2_bytes, GpakWriter::COMPRESSION_RAW) == OK);
		CHECK(w->add_tombstone("meshes/old.scn") == OK);
		CHECK(w->finish() == OK);
	}

	{
		Ref<GpakWriter> w;
		w.instantiate();
		CHECK(w->open(mod2_gpak, 0, "user://modtest/", true, 3) == OK);
		CHECK(w->add_bytes("meshes/old.scn", revived_bytes, GpakWriter::COMPRESSION_RAW) == OK);
		CHECK(w->finish() == OK);
	}

	CHECK(GpakArchive::mount(base_gpak, true) == OK);
	CHECK(read_all_file_bytes("user://modtest/meshes/gun.scn") == v1_bytes);
	CHECK(FileAccess::exists("user://modtest/meshes/old.scn"));

	CHECK(GpakArchive::mount(delta_gpak, true) == OK);
	CHECK(read_all_file_bytes("user://modtest/meshes/gun.scn") == v2_bytes);
	CHECK(!FileAccess::exists("user://modtest/meshes/old.scn"));

	CHECK(GpakArchive::mount(mod2_gpak, true) == OK);
	CHECK(FileAccess::exists("user://modtest/meshes/old.scn"));
	CHECK(read_all_file_bytes("user://modtest/meshes/old.scn") == revived_bytes);
}

TEST_CASE("[Gpak] Corrupt, truncated, unfinalized, and malicious archive rejection") {
	ScopedPackedData pd;

	const String valid_path = TestUtils::get_temp_path("gpak_valid_src.gpak");
	const PackedByteArray payload = make_compressible_bytes(4096, 55);
	{
		Ref<GpakWriter> w;
		w.instantiate();
		CHECK(w->open(valid_path, 0, "", false, 3) == OK);
		CHECK(w->add_bytes("../escape.txt", payload) == ERR_INVALID_PARAMETER);
		CHECK(w->add_bytes("/leading.txt", payload) == ERR_INVALID_PARAMETER);
		CHECK(w->add_bytes("back\\slash.txt", payload) == ERR_INVALID_PARAMETER);
		CHECK(w->add_bytes("a/./b.txt", payload) == ERR_INVALID_PARAMETER);
		CHECK(w->add_bytes("valid/data.bin", payload, GpakWriter::COMPRESSION_ZSTD) == OK);
		CHECK(w->finish() == OK);
	}

	PackedByteArray orig_bytes;
	{
		Ref<FileAccess> f = FileAccess::open(valid_path, FileAccess::READ | FileAccess::SKIP_PACK);
		REQUIRE(f.is_valid());
		orig_bytes.resize(static_cast<int64_t>(f->get_length()));
		CHECK(f->get_buffer(orig_bytes.ptrw(), static_cast<uint64_t>(orig_bytes.size())) == static_cast<uint64_t>(orig_bytes.size()));
	}

	auto write_mutated = [](const String &p_name, const PackedByteArray &p_bytes) -> String {
		const String p = TestUtils::get_temp_path(p_name);
		Ref<FileAccess> f = FileAccess::open(p, FileAccess::WRITE | FileAccess::SKIP_PACK);
		if (f.is_valid() && !p_bytes.is_empty()) {
			f->store_buffer(p_bytes.ptr(), static_cast<uint64_t>(p_bytes.size()));
		}
		return p;
	};

	{
		PackedByteArray b = orig_bytes.slice(0, 64);
		const String p = write_mutated("gpak_bad_trunc.gpak", b);
		CHECK(!GpakArchive::verify(p, false));
		CHECK(GpakArchive::mount(p, true) != OK);
	}

	{
		PackedByteArray b = orig_bytes.duplicate();
		b.write[0] ^= 0xFF;
		const String p = write_mutated("gpak_bad_hmagic.gpak", b);
		CHECK(!GpakArchive::verify(p, false));
		CHECK(GpakArchive::mount(p, true) != OK);
	}

	{
		PackedByteArray b = orig_bytes.duplicate();
		GpakHeader h;
		gpak_decode_header(b.ptr(), h);
		h.flags &= ~GPAK_HEADER_FLAG_FINALIZED;
		gpak_encode_header(h, b.ptrw());
		const String p = write_mutated("gpak_bad_unfinalized.gpak", b);
		CHECK(!GpakArchive::verify(p, false));
		CHECK(GpakArchive::mount(p, true) != OK);
	}

	{
		PackedByteArray b = orig_bytes.duplicate();
		b.write[60] ^= 0x01;
		const String p = write_mutated("gpak_bad_hcrc.gpak", b);
		CHECK(!GpakArchive::verify(p, false));
	}

	{
		PackedByteArray b = orig_bytes.duplicate();
		b.write[b.size() - 8] ^= 0xFF;
		const String p = write_mutated("gpak_bad_fmagic.gpak", b);
		CHECK(!GpakArchive::verify(p, false));
	}

	{
		PackedByteArray b = orig_bytes.duplicate();
		b.write[b.size() - 16] ^= 0x01;
		const String p = write_mutated("gpak_bad_tcrc.gpak", b);
		CHECK(!GpakArchive::verify(p, false));
	}

	{
		PackedByteArray b = orig_bytes.duplicate();
		b.write[GPAK_HEADER_SIZE + 2] ^= 0xAA;
		b.write[GPAK_HEADER_SIZE + 3] ^= 0x55;
		const String p = write_mutated("gpak_bad_zstd.gpak", b);
		CHECK(GpakArchive::verify(p, false));
		CHECK(!GpakArchive::verify(p, true));
		CHECK(GpakArchive::mount(p, true, "user://corrupt/") == OK);
		Ref<FileAccess> bad_fa = FileAccess::open("user://corrupt/valid/data.bin", FileAccess::READ);
		CHECK(bad_fa.is_null());
	}
}

#ifdef THREADS_ENABLED
struct ConcurrentReadJob {
	String raw_path;
	String zstd_path;
	PackedByteArray expected_raw;
	PackedByteArray expected_zstd;
	std::atomic<int> failures{ 0 };
};

static void _concurrent_reader_thread(void *p_userdata) {
	ConcurrentReadJob *job = static_cast<ConcurrentReadJob *>(p_userdata);
	for (int iter = 0; iter < 16; iter++) {
		if (read_all_file_bytes(job->raw_path) != job->expected_raw) {
			job->failures.fetch_add(1);
		}
		if (read_all_file_bytes(job->zstd_path) != job->expected_zstd) {
			job->failures.fetch_add(1);
		}
	}
}

TEST_CASE("[Gpak] Concurrent multi-threaded RAW and Zstd reads") {
	ScopedPackedData pd;

	const String gpak_path = TestUtils::get_temp_path("gpak_concurrent.gpak");
	ConcurrentReadJob job;
	job.raw_path = "user://mt/raw.bin";
	job.zstd_path = "user://mt/zstd.bin";
	job.expected_raw = make_incompressible_bytes(8192, 99);
	job.expected_zstd = make_compressible_bytes(16384, 42);

	{
		Ref<GpakWriter> w;
		w.instantiate();
		CHECK(w->open(gpak_path, 0, "user://mt/", false, 3) == OK);
		CHECK(w->add_bytes("raw.bin", job.expected_raw, GpakWriter::COMPRESSION_RAW) == OK);
		CHECK(w->add_bytes("zstd.bin", job.expected_zstd, GpakWriter::COMPRESSION_ZSTD) == OK);
		CHECK(w->finish() == OK);
	}

	CHECK(GpakArchive::mount(gpak_path, true) == OK);

	Thread threads[4];
	for (int i = 0; i < 4; i++) {
		threads[i].start(_concurrent_reader_thread, &job);
	}
	for (int i = 0; i < 4; i++) {
		threads[i].wait_to_finish();
	}

	CHECK(job.failures.load() == 0);
}
#endif

} // namespace TestGpak
