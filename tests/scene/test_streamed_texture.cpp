/**************************************************************************/
/*  test_streamed_texture.cpp                                             */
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

TEST_FORCE_LINK(test_streamed_texture)

#include "core/io/compression.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "scene/resources/streamed_texture.h"
#include "tests/test_utils.h"

#ifdef RD_ENABLED

namespace TestStreamedTexture {

static Ref<Image> make_test_image_with_mips() {
	Ref<Image> img = Image::create_empty(32, 32, false, Image::FORMAT_RGBA8);
	for (int y = 0; y < 32; y++) {
		for (int x = 0; x < 32; x++) {
			float r = ((x / 8) % 2 == 0) ? 0.25f : 0.75f;
			float g = ((y / 8) % 2 == 0) ? 0.30f : 0.80f;
			img->set_pixel(x, y, Color(r, g, 0.5f, 1.0f));
		}
	}
	img->generate_mipmaps();
	return img;
}

static bool write_gstf_file(const String &p_path, const Ref<Image> &p_img, uint32_t p_version) {
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::WRITE);
	if (f.is_null()) {
		return false;
	}
	Vector<uint8_t> raw = p_img->get_data();
	uint32_t num_mips = p_img->get_mipmap_count();

	Vector<Vector<uint8_t>> payloads;
	Vector<uint32_t> size_fields;
	payloads.resize(num_mips + 1);
	size_fields.resize(num_mips + 1);

	for (uint32_t i = 0; i <= num_mips; i++) {
		int64_t mip_off = 0, mip_sz = 0;
		p_img->get_mipmap_offset_and_size(i, mip_off, mip_sz);
		if (p_version == 2 && mip_sz > 64) {
			int64_t bound = Compression::get_max_compressed_buffer_size(mip_sz, Compression::MODE_ZSTD);
			Vector<uint8_t> comp;
			comp.resize(bound);
			int64_t written = Compression::compress(comp.ptrw(), raw.ptr() + mip_off, mip_sz, Compression::MODE_ZSTD);
			if (written > 0 && written < mip_sz) {
				comp.resize(written);
				payloads.write[i] = comp;
				size_fields.write[i] = (uint32_t)written | 0x80000000u;
				continue;
			}
		}
		Vector<uint8_t> copy;
		copy.resize(mip_sz);
		memcpy(copy.ptrw(), raw.ptr() + mip_off, mip_sz);
		payloads.write[i] = copy;
		size_fields.write[i] = (uint32_t)mip_sz;
	}

	f->store_8('G');
	f->store_8('S');
	f->store_8('T');
	f->store_8('F');
	f->store_32(p_version);
	f->store_32(p_img->get_width());
	f->store_32(p_img->get_height());
	f->store_32(raw.size());
	f->store_32((uint32_t)p_img->get_format());
	f->store_32(num_mips);

	uint32_t offset = 0;
	for (uint32_t i = 0; i <= num_mips; i++) {
		f->store_32(offset);
		f->store_32(size_fields[i]);
		offset += (uint32_t)payloads[i].size();
	}
	f->store_32(p_version == 2 ? 1u : 0u);
	f->store_32(0u);
	f->store_32(0u);
	f->store_32(0u);
	for (uint32_t i = 0; i <= num_mips; i++) {
		f->store_buffer(payloads[i].ptr(), payloads[i].size());
	}
	return true;
}

TEST_CASE("[SceneTree][StreamedTexture2D] GSTF v1 and v2 Zstd round-trip") {
	Ref<Image> src = make_test_image_with_mips();
	String p1 = TestUtils::get_temp_path("gstf_test_v1.stex");
	String p2 = TestUtils::get_temp_path("gstf_test_v2.stex");
	REQUIRE(write_gstf_file(p1, src, 1));
	REQUIRE(write_gstf_file(p2, src, 2));

	uint64_t len1 = FileAccess::get_size(p1);
	uint64_t len2 = FileAccess::get_size(p2);
	CHECK(len2 < len1);

	Ref<StreamedTexture2D> t1 = memnew(StreamedTexture2D);
	Ref<StreamedTexture2D> t2 = memnew(StreamedTexture2D);
	CHECK(t1->load(p1) == OK);
	CHECK(t2->load(p2) == OK);
	CHECK(t2->get_width() == 32);
	CHECK(t2->get_height() == 32);

	Ref<Image> img1 = t1->get_image();
	Ref<Image> img2 = t2->get_image();
	REQUIRE(img1.is_valid());
	REQUIRE(img2.is_valid());
	CHECK(img1->get_data() == img2->get_data());

	DirAccess::remove_absolute(p1);
	DirAccess::remove_absolute(p2);
}

TEST_CASE("[SceneTree][StreamedTexture2D] GSTF v2 rejects truncated payload") {
	Ref<Image> src = make_test_image_with_mips();
	String p2 = TestUtils::get_temp_path("gstf_test_v2_trunc.stex");
	REQUIRE(write_gstf_file(p2, src, 2));

	Vector<uint8_t> bytes = FileAccess::get_file_as_bytes(p2);
	REQUIRE(bytes.size() > 80);
	bytes.resize(bytes.size() - 24);
	{
		Ref<FileAccess> f = FileAccess::open(p2, FileAccess::WRITE);
		REQUIRE(f.is_valid());
		f->store_buffer(bytes.ptr(), bytes.size());
	}

	Ref<StreamedTexture2D> t = memnew(StreamedTexture2D);
	ERR_PRINT_OFF;
	Error err = t->load(p2);
	ERR_PRINT_ON;
	CHECK(err != OK);

	DirAccess::remove_absolute(p2);
}

} // namespace TestStreamedTexture

#endif
