/**************************************************************************/
/*  baker_rsrc_writer.cpp                                                 */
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

#include "baker_rsrc_writer.h"

#include "baker_rsrc_variants.h"

#include "core/io/compression.h"
#include "core/version.h"

namespace GardenBaker {

namespace {

constexpr uint32_t RSRC_VARIANT_OBJECT = 24;
constexpr uint32_t RSRC_VARIANT_DICTIONARY = 26;
constexpr uint32_t RSRC_VARIANT_ARRAY = 30;
constexpr uint32_t RSRC_OBJECT_EMPTY = 0;
constexpr uint32_t RSRC_OBJECT_INTERNAL_RESOURCE = 2;
constexpr uint32_t RSRC_OBJECT_EXTERNAL_RESOURCE_INDEX = 3;

constexpr uint32_t RSRC_FORMAT_VERSION = 6;
constexpr uint32_t RSRC_FORMAT_FLAG_NAMED_SCENE_IDS = 1;
constexpr uint32_t RSRC_FORMAT_FLAG_UIDS = 2;
constexpr uint32_t RSRC_FORMAT_FLAG_REAL_T_IS_DOUBLE = 4;
constexpr int RSRC_RESERVED_FIELDS = 11;
constexpr uint32_t RSCC_BLOCK_SIZE = 256U * 1024U;

void collect_value_strings(const RsrcValue &p_val, RsrcStringTable &r_st) {
	if (p_val.kind == RsrcValue::ARRAY) {
		for (const RsrcValue &item : p_val.array_items) {
			collect_value_strings(item, r_st);
		}
		return;
	}
	if (p_val.kind == RsrcValue::DICT) {
		for (const auto &kv : p_val.dict_items) {
			collect_value_strings(kv.first, r_st);
			collect_value_strings(kv.second, r_st);
		}
		return;
	}
	if (p_val.kind == RsrcValue::VARIANT && p_val.variant.get_type() == Variant::NODE_PATH) {
		const NodePath np = p_val.variant;
		for (int i = 0; i < np.get_name_count(); i++) {
			r_st.intern(String(np.get_name(i)));
		}
		for (int i = 0; i < np.get_subname_count(); i++) {
			r_st.intern(String(np.get_subname(i)));
		}
	}
}

bool write_rsrc_value(RsrcByteSink &r_out, const RsrcValue &p_val, const RsrcStringTable &p_st, String &r_error) {
	if (p_val.kind == RsrcValue::REF) {
		r_out.put_u32(RSRC_VARIANT_OBJECT);
		if (p_val.ref.kind == RsrcRef::INTERNAL) {
			r_out.put_u32(RSRC_OBJECT_INTERNAL_RESOURCE);
			r_out.put_u32(static_cast<uint32_t>(p_val.ref.index));
		} else if (p_val.ref.kind == RsrcRef::EXTERNAL) {
			r_out.put_u32(RSRC_OBJECT_EXTERNAL_RESOURCE_INDEX);
			r_out.put_u32(static_cast<uint32_t>(p_val.ref.index));
		} else {
			r_out.put_u32(RSRC_OBJECT_EMPTY);
		}
		return true;
	}
	if (p_val.kind == RsrcValue::ARRAY) {
		r_out.put_u32(RSRC_VARIANT_ARRAY);
		r_out.put_u32(static_cast<uint32_t>(p_val.array_items.size()));
		for (const RsrcValue &item : p_val.array_items) {
			if (!write_rsrc_value(r_out, item, p_st, r_error)) {
				return false;
			}
		}
		return true;
	}
	if (p_val.kind == RsrcValue::DICT) {
		r_out.put_u32(RSRC_VARIANT_DICTIONARY);
		r_out.put_u32(static_cast<uint32_t>(p_val.dict_items.size()));
		for (const auto &kv : p_val.dict_items) {
			if (!write_rsrc_value(r_out, kv.first, p_st, r_error) || !write_rsrc_value(r_out, kv.second, p_st, r_error)) {
				return false;
			}
		}
		return true;
	}
	return write_rsrc_variant_value(r_out, p_val.variant, p_st, r_error);
}

bool wrap_rscc_zstd(const std::vector<uint8_t> &p_raw, std::vector<uint8_t> &r_out, String &r_error) {
	if (p_raw.size() > static_cast<size_t>(UINT32_MAX)) {
		r_error = "RSCC payload exceeds 4 GiB";
		return false;
	}
	const uint32_t raw_size = static_cast<uint32_t>(p_raw.size());
	const uint32_t block_count = (raw_size / RSCC_BLOCK_SIZE) + 1U;
	const uint32_t last_block_size = raw_size % RSCC_BLOCK_SIZE;
	const int64_t max_cblock = Compression::get_max_compressed_buffer_size(
			static_cast<int64_t>(block_count == 1U ? last_block_size : RSCC_BLOCK_SIZE),
			Compression::MODE_ZSTD);
	if (max_cblock < 0) {
		r_error = "Zstd max compressed size query failed";
		return false;
	}

	RsrcByteSink sink;
	sink.data.reserve(p_raw.size() / 2U + 64U);
	sink.put_bytes("RSCC", 4);
	sink.put_u32(static_cast<uint32_t>(Compression::MODE_ZSTD));
	sink.put_u32(RSCC_BLOCK_SIZE);
	sink.put_u32(raw_size);
	const size_t sizes_pos = sink.data.size();
	for (uint32_t i = 0; i < block_count; i++) {
		sink.put_u32(0);
	}

	std::vector<uint8_t> cblock(static_cast<size_t>(max_cblock));
	std::vector<uint32_t> block_sizes(block_count, 0U);
	for (uint32_t i = 0; i < block_count; i++) {
		const uint32_t bl = (i == block_count - 1U) ? last_block_size : RSCC_BLOCK_SIZE;
		const uint8_t *bp = (bl > 0) ? (p_raw.data() + static_cast<size_t>(i) * RSCC_BLOCK_SIZE) : p_raw.data();
		const int64_t csize = Compression::compress(cblock.data(), bp, static_cast<int64_t>(bl), Compression::MODE_ZSTD);
		if (csize < 0 || static_cast<uint64_t>(csize) > static_cast<uint64_t>(UINT32_MAX)) {
			r_error = "Zstd RSCC block compression failed";
			return false;
		}
		sink.put_bytes(cblock.data(), static_cast<size_t>(csize));
		block_sizes[i] = static_cast<uint32_t>(csize);
	}
	for (uint32_t i = 0; i < block_count; i++) {
		sink.patch_u32(sizes_pos + static_cast<size_t>(i) * 4U, block_sizes[i]);
	}
	sink.put_bytes("RSCC", 4);
	r_out = std::move(sink.data);
	return true;
}

void write_rsrc_header(RsrcByteSink &r_sink, const RsrcDocument &p_doc) {
	if (!p_doc.compress_resource) {
		r_sink.put_bytes("RSRC", 4);
	}
	r_sink.put_u32(0); // little-endian
	r_sink.put_u32(0); // 64-bit offsets flag (unused/0)
	r_sink.put_u32(GODOT_VERSION_MAJOR);
	r_sink.put_u32(GODOT_VERSION_MINOR);
	r_sink.put_u32(RSRC_FORMAT_VERSION);
	r_sink.put_unicode_string(p_doc.main_type);
	r_sink.put_u64(0); // import metadata offset

	uint32_t format_flags = RSRC_FORMAT_FLAG_NAMED_SCENE_IDS | RSRC_FORMAT_FLAG_UIDS;
#ifdef REAL_T_IS_DOUBLE
	format_flags |= RSRC_FORMAT_FLAG_REAL_T_IS_DOUBLE;
#endif
	r_sink.put_u32(format_flags);
	r_sink.put_u64(static_cast<uint64_t>(p_doc.uid));
	for (int i = 0; i < RSRC_RESERVED_FIELDS; i++) {
		r_sink.put_u32(0);
	}
}

} // namespace

int32_t RsrcDocument::add_ext_resource(const String &p_type, const String &p_path, int64_t p_uid) {
	for (size_t i = 0; i < ext_resources.size(); i++) {
		if (ext_resources[i].type == p_type && ext_resources[i].path == p_path && ext_resources[i].uid == p_uid) {
			return static_cast<int32_t>(i);
		}
	}
	const int32_t idx = static_cast<int32_t>(ext_resources.size());
	ext_resources.push_back(RsrcExtResource{ p_type, p_path, p_uid });
	return idx;
}

int32_t RsrcDocument::add_int_resource(const String &p_local_id, const String &p_type) {
	const int32_t idx = static_cast<int32_t>(int_resources.size());
	RsrcIntResource res;
	res.local_id = p_local_id;
	res.type = p_type;
	int_resources.push_back(std::move(res));
	return idx;
}

bool serialize_rsrc_document(const RsrcDocument &p_doc, std::vector<uint8_t> &r_out, String &r_error) {
	if (p_doc.int_resources.empty()) {
		r_error = "RSRC document has no internal resources";
		return false;
	}

	RsrcStringTable st;
	for (const RsrcIntResource &res : p_doc.int_resources) {
		for (const auto &prop : res.properties) {
			if (prop.first.is_empty()) {
				r_error = vformat("RSRC resource '%s' (%s) has an empty property name", res.local_id, res.type);
				return false;
			}
			st.intern(prop.first);
			collect_value_strings(prop.second, st);
		}
	}

	RsrcByteSink sink;
	sink.data.reserve(4096);
	write_rsrc_header(sink, p_doc);

	sink.put_u32(static_cast<uint32_t>(st.list.size()));
	for (const String &s : st.list) {
		sink.put_unicode_string(s);
	}

	sink.put_u32(static_cast<uint32_t>(p_doc.ext_resources.size()));
	for (const RsrcExtResource &ext : p_doc.ext_resources) {
		sink.put_unicode_string(ext.type);
		sink.put_unicode_string(ext.path);
		sink.put_u64(static_cast<uint64_t>(ext.uid));
	}

	sink.put_u32(static_cast<uint32_t>(p_doc.int_resources.size()));
	std::vector<size_t> ofs_positions(p_doc.int_resources.size(), 0);
	for (size_t i = 0; i < p_doc.int_resources.size(); i++) {
		const String &lid = p_doc.int_resources[i].local_id;
		sink.put_unicode_string(lid.is_empty() ? String() : ("local://" + lid));
		ofs_positions[i] = sink.data.size();
		sink.put_u64(0);
	}

	for (size_t i = 0; i < p_doc.int_resources.size(); i++) {
		const RsrcIntResource &res = p_doc.int_resources[i];
		sink.patch_u64(ofs_positions[i], static_cast<uint64_t>(sink.data.size()));
		sink.put_unicode_string(res.type);
		sink.put_u32(static_cast<uint32_t>(res.properties.size()));
		for (const auto &prop : res.properties) {
			sink.put_u32(st.map[prop.first]);
			if (!write_rsrc_value(sink, prop.second, st, r_error)) {
				return false;
			}
		}
	}

	sink.put_bytes("RSRC", 4);
	if (p_doc.compress_resource) {
		return wrap_rscc_zstd(sink.data, r_out, r_error);
	}
	r_out = std::move(sink.data);
	return true;
}

} // namespace GardenBaker
