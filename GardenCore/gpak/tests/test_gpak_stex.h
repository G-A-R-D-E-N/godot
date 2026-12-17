/**************************************************************************/
/*  test_gpak_stex.h                                                      */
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

#include "GardenCore/gpak/file_access_gpak.h"
#include "GardenCore/gpak/gpak_archive.h"
#include "GardenCore/gpak/gpak_stex_packer.h"
#include "GardenCore/gpak/gpak_writer.h"
#include "core/io/file_access.h"
#include "core/io/file_access_pack.h"
#include "core/io/image.h"
#include "core/io/marshalls.h"
#include "core/io/resource.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "scene/main/node.h"
#include "scene/resources/packed_scene.h"
#include "scene/resources/streamed_texture.h"
#include "tests/test_utils.h"

#include <cstring>

namespace TestGpakStex {

struct ScopedPackedData {
	PackedData *owned = nullptr;

	ScopedPackedData() {
		if (PackedData::get_singleton() == nullptr) {
			owned = memnew(PackedData);
			if (!GpakPackSource::get_singleton()) {
				owned->add_pack_source(memnew(GpakPackSource));
			}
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

static PackedByteArray read_all_bytes(const String &p_path) {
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

TEST_CASE("[Gpak] serialize_resource_bytes matches add_resource and round-trips PackedScene") {
	ScopedPackedData pd;

	Ref<PackedScene> scene;
	scene.instantiate();
	Node *root = memnew(Node);
	root->set_name("AsyncMeshRoot");
	root->set_meta("marker", String("serialized-in-memory"));
	CHECK(scene->pack(root) == OK);
	memdelete(root);
	scene->set_scene_unique_id("async_mesh_fixed_id");

	const String gpak_async = TestUtils::get_temp_path("gpak_serialize_bytes_async.gpak");
	const String gpak_sync = TestUtils::get_temp_path("gpak_serialize_bytes_sync.gpak");

	Ref<GpakWriter> writer_async;
	writer_async.instantiate();
	CHECK(writer_async->open(gpak_async, 0, "user://asyncres/", false, 3) == OK);

	CHECK(writer_async->serialize_resource_bytes("meshes/bad.tscn", scene, 0).is_empty());
	CHECK(writer_async->serialize_resource_bytes("meshes/bad.scn", scene, ResourceSaver::FLAG_BUNDLE_RESOURCES).is_empty());

	const PackedByteArray scn_bytes = writer_async->serialize_resource_bytes("meshes/async_scene.scn", scene, 0);
	REQUIRE(!scn_bytes.is_empty());
	CHECK(writer_async->add_bytes("meshes/async_scene.scn", scn_bytes, GpakWriter::COMPRESSION_ZSTD) == OK);
	CHECK(writer_async->add_bytes("meshes/async_scene_copy.scn", scn_bytes, GpakWriter::COMPRESSION_ZSTD) == OK);
	CHECK(writer_async->finish() == OK);

	CHECK(writer_async->get_entry_count() == 2);
	CHECK(writer_async->get_unique_blob_count() == 1);
	CHECK(GpakArchive::verify(gpak_async, true));

	Ref<GpakWriter> writer_sync;
	writer_sync.instantiate();
	CHECK(writer_sync->open(gpak_sync, 0, "user://asyncres/", false, 3) == OK);
	CHECK(writer_sync->add_resource("meshes/async_scene.scn", scene, GpakWriter::COMPRESSION_ZSTD, 0) == OK);
	CHECK(writer_sync->finish() == OK);
	CHECK(GpakArchive::verify(gpak_sync, true));

	// Verify exact byte-for-byte parity between serialize_resource_bytes and add_resource for the same effective path.
	CHECK(GpakArchive::mount(gpak_sync, true) == OK);
	CHECK(read_all_bytes("user://asyncres/meshes/async_scene.scn") == scn_bytes);

	// Mount the async-written archive and verify live PackedScene round-trip load.
	CHECK(GpakArchive::mount(gpak_async, true) == OK);
	CHECK(read_all_bytes("user://asyncres/meshes/async_scene.scn") == scn_bytes);

	Error load_err = OK;
	Ref<PackedScene> loaded = ResourceLoader::load("user://asyncres/meshes/async_scene.scn", "PackedScene", ResourceFormatLoader::CACHE_MODE_IGNORE, &load_err);
	CHECK(load_err == OK);
	REQUIRE(loaded.is_valid());
	Node *inst = loaded->instantiate();
	REQUIRE(inst != nullptr);
	CHECK(inst->get_name() == "AsyncMeshRoot");
	CHECK(String(inst->get_meta("marker")) == "serialized-in-memory");
	memdelete(inst);
}

TEST_CASE("[SceneTree][Gpak] pack_stex_v2 and add_stex_v2 match StreamedTexture2D GSTF v2 reader") {
	ScopedPackedData pd;

	// 16x16 DXT1 full mip chain: 16x16 (128B) + 8x8 (32B) + 4x4 (8B) + 2x2 (8B) + 1x1 (8B) = 184 bytes.
	PackedByteArray chain;
	chain.resize(184);
	uint8_t *ptr = chain.ptrw();
	for (int i = 0; i < 184; i++) {
		ptr[i] = static_cast<uint8_t>((i < 128) ? 0x55 : (i & 0xFF));
	}

	const PackedByteArray packed = GpakWriter::pack_stex_v2(Image::FORMAT_DXT1, 16, 16, chain, Vector2i(4, 16), 3);
	// Header = 28 prefix + 5*8 mip pairs + 16 trailer = 84 bytes.
	REQUIRE(packed.size() > 84);
	CHECK(std::memcmp(packed.ptr(), "GSTF", 4) == 0);
	CHECK(decode_uint32(packed.ptr() + 4) == 2u);
	CHECK(decode_uint32(packed.ptr() + 8) == 16u);
	CHECK(decode_uint32(packed.ptr() + 12) == 16u);
	CHECK(decode_uint32(packed.ptr() + 16) == 184u);
	CHECK(decode_uint32(packed.ptr() + 20) == static_cast<uint32_t>(Image::FORMAT_DXT1));
	CHECK(decode_uint32(packed.ptr() + 24) == 4u); // num_mipmaps = 5 - 1
	// Level 0 (128B of uniform 0x55) compresses cleanly with 0x80000000 bit set.
	const uint32_t lvl0_field = decode_uint32(packed.ptr() + 28 + 4);
	CHECK((lvl0_field & 0x80000000u) != 0u);
	CHECK((lvl0_field & ~0x80000000u) < 128u);
	// Level 1 (32B <= 64B threshold) stays raw (compressed bit clear).
	const uint32_t lvl1_field = decode_uint32(packed.ptr() + 28 + 8 + 4);
	CHECK((lvl1_field & 0x80000000u) == 0u);
	CHECK(lvl1_field == 32u);
	// Trailer flags, streaming_min, streaming_max, dictionary_id at offset 68.
	CHECK(decode_uint32(packed.ptr() + 68) == 1u);
	CHECK(decode_uint32(packed.ptr() + 72) == 4u);
	CHECK(decode_uint32(packed.ptr() + 76) == 16u);
	CHECK(decode_uint32(packed.ptr() + 80) == 0u);

	// Invalid size must fail cleanly.
	PackedByteArray bad_chain;
	bad_chain.resize(100);
	CHECK(GpakWriter::pack_stex_v2(Image::FORMAT_DXT1, 16, 16, bad_chain, Vector2i(0, 0), 3).is_empty());

	const String gpak_path = TestUtils::get_temp_path("gpak_stex_v2.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	CHECK(writer->open(gpak_path, 0, "user://stexpack/", false, 3) == OK);
	CHECK(writer->add_stex_v2("textures/test_d.stex", Image::FORMAT_DXT1, 16, 16, chain, Vector2i(4, 16), 3) == OK);
	CHECK(writer->finish() == OK);

	CHECK(GpakArchive::verify(gpak_path, true));
	CHECK(GpakArchive::mount(gpak_path, true) == OK);
	CHECK(read_all_bytes("user://stexpack/textures/test_d.stex") == packed);

	// Verify StreamedTexture2D actually parses and decompresses our packed GSTF v2 file byte-for-byte.
	Ref<StreamedTexture2D> stex;
	stex.instantiate();
	CHECK(stex->load("user://stexpack/textures/test_d.stex") == OK);
	CHECK(stex->get_width() == 16);
	CHECK(stex->get_height() == 16);
	Ref<Image> img = stex->get_image();
	REQUIRE(img.is_valid());
	CHECK(img->get_format() == Image::FORMAT_DXT1);
	CHECK(img->get_data() == chain);
}

} // namespace TestGpakStex
