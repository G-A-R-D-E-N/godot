/**************************************************************************/
/*  gpak_writer.cpp                                                       */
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

#include "gpak_writer.h"

#include "core/config/project_settings.h"
#include "core/core_string_names.h"
#include "core/crypto/crypto_core.h"
#include "core/io/compression.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/missing_resource.h"
#include "core/io/resource_format_binary.h"
#include "core/io/resource_saver.h"
#include "core/object/class_db.h"
#include "core/object/script_language.h"
#include "core/os/os.h"
#include "core/templates/rb_map.h"
#include "core/version.h"
#include "scene/property_utils.h"

#include <zstd.h>

#include <atomic>
#include <cstdlib>
#include <vector>

namespace {

static constexpr uint32_t GPAK_BINARY_RES_FORMAT_VERSION = 6; // Matches FORMAT_VERSION in core/io/resource_format_binary.cpp.
static constexpr size_t GPAK_TLS_MAX_RETAINED_SCRATCH = 4ULL * 1024ULL * 1024ULL;

static std::atomic<uint64_t> g_gpak_staging_seq{ 0 };

struct ThreadZstdState {
	ZSTD_CCtx *cctx = nullptr;
	uint8_t *scratch = nullptr;
	size_t scratch_capacity = 0;

	~ThreadZstdState() {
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
			uint8_t *new_buf = static_cast<uint8_t *>(std::realloc(scratch, p_needed));
			if (new_buf == nullptr) {
				return nullptr;
			}
			scratch = new_buf;
			scratch_capacity = p_needed;
		}
		return scratch;
	}

	void trim_if_oversized() {
		if (scratch_capacity > GPAK_TLS_MAX_RETAINED_SCRATCH) {
			std::free(scratch);
			scratch = nullptr;
			scratch_capacity = 0;
		}
	}
};

struct ThreadZstdScratchTrimmer {
	ThreadZstdState &state;

	~ThreadZstdScratchTrimmer() {
		state.trim_if_oversized();
	}
};

class GrowableMemoryFileAccess : public FileAccess {
	GDSOFTCLASS(GrowableMemoryFileAccess, FileAccess);

	std::vector<uint8_t> buffer;
	mutable uint64_t pos = 0;
	bool file_open = true;
	Error last_error = OK;

public:
	GrowableMemoryFileAccess() {
		buffer.reserve(4096);
	}

	const std::vector<uint8_t> &get_data() const {
		return buffer;
	}

	std::vector<uint8_t> take_data() {
		return std::move(buffer);
	}

	virtual Error open_internal(const String &p_path, int p_mode_flags) override {
		return ERR_UNAVAILABLE;
	}

	virtual bool is_open() const override {
		return file_open;
	}

	virtual void seek(uint64_t p_position) override {
		if (p_position > static_cast<uint64_t>(SIZE_MAX)) {
			last_error = ERR_OUT_OF_MEMORY;
			return;
		}
		if (p_position > static_cast<uint64_t>(buffer.size())) {
			buffer.resize(static_cast<size_t>(p_position), 0);
		}
		pos = p_position;
	}

	virtual void seek_end(int64_t p_position = 0) override {
		const uint64_t len = static_cast<uint64_t>(buffer.size());
		if (p_position < 0) {
			const uint64_t back = (p_position == INT64_MIN) ? (static_cast<uint64_t>(INT64_MAX) + 1ULL) : static_cast<uint64_t>(-p_position);
			pos = (back >= len) ? 0ULL : (len - back);
			return;
		}
		uint64_t target = 0;
		if (!gpak_checked_add(len, static_cast<uint64_t>(p_position), target)) {
			last_error = ERR_OUT_OF_MEMORY;
			return;
		}
		seek(target);
	}

	virtual uint64_t get_position() const override {
		return pos;
	}

	virtual uint64_t get_length() const override {
		return static_cast<uint64_t>(buffer.size());
	}

	virtual bool eof_reached() const override {
		return pos >= static_cast<uint64_t>(buffer.size());
	}

	virtual uint64_t get_buffer(uint8_t *p_dst, uint64_t p_length) const override {
		if (p_length == 0 || p_dst == nullptr) {
			return 0;
		}
		const uint64_t len = static_cast<uint64_t>(buffer.size());
		const uint64_t avail = pos < len ? (len - pos) : 0ULL;
		const uint64_t to_read = MIN(p_length, avail);
		if (to_read > 0) {
			memcpy(p_dst, buffer.data() + pos, static_cast<size_t>(to_read));
			pos += to_read;
		}
		return to_read;
	}

	virtual Error get_error() const override {
		return last_error;
	}

	virtual Error resize(int64_t p_length) override {
		if (p_length < 0 || static_cast<uint64_t>(p_length) > static_cast<uint64_t>(SIZE_MAX)) {
			return ERR_INVALID_PARAMETER;
		}
		buffer.resize(static_cast<size_t>(p_length), 0);
		if (pos > static_cast<uint64_t>(buffer.size())) {
			pos = static_cast<uint64_t>(buffer.size());
		}
		return OK;
	}

	virtual void flush() override {}

	virtual bool store_buffer(const uint8_t *p_src, uint64_t p_length) override {
		if (p_length == 0) {
			return true;
		}
		if (p_src == nullptr) {
			last_error = ERR_INVALID_PARAMETER;
			return false;
		}
		uint64_t end_pos = 0;
		if (!gpak_checked_add(pos, p_length, end_pos) || end_pos > static_cast<uint64_t>(SIZE_MAX)) {
			last_error = ERR_OUT_OF_MEMORY;
			return false;
		}
		if (end_pos > static_cast<uint64_t>(buffer.size())) {
			if (end_pos > static_cast<uint64_t>(buffer.capacity())) {
				size_t new_cap = buffer.capacity() > 0 ? buffer.capacity() : 4096U;
				while (new_cap < static_cast<size_t>(end_pos)) {
					if (new_cap > (SIZE_MAX / 2U)) {
						new_cap = static_cast<size_t>(end_pos);
						break;
					}
					new_cap *= 2U;
				}
				buffer.reserve(new_cap);
			}
			buffer.resize(static_cast<size_t>(end_pos));
		}
		memcpy(buffer.data() + pos, p_src, static_cast<size_t>(p_length));
		pos = end_pos;
		return true;
	}

	virtual void close() override {
		file_open = false;
	}

	virtual bool file_exists(const String &p_name) override {
		return false;
	}

	virtual uint64_t _get_modified_time(const String &p_file) override { return 0; }
	virtual uint64_t _get_access_time(const String &p_file) override { return 0; }
	virtual int64_t _get_size(const String &p_file) override { return -1; }
	virtual BitField<FileAccess::UnixPermissionFlags> _get_unix_permissions(const String &p_file) override { return 0; }
	virtual Error _set_unix_permissions(const String &p_file, BitField<FileAccess::UnixPermissionFlags> p_permissions) override { return FAILED; }
	virtual bool _get_hidden_attribute(const String &p_file) override { return false; }
	virtual Error _set_hidden_attribute(const String &p_file, bool p_hidden) override { return ERR_UNAVAILABLE; }
	virtual bool _get_read_only_attribute(const String &p_file) override { return false; }
	virtual Error _set_read_only_attribute(const String &p_file, bool p_ro) override { return ERR_UNAVAILABLE; }
};

class InMemoryResourceBinarySaver {
	String local_path;
	String res_path;

	bool relative_paths = false;
	bool bundle_resources = false;
	bool skip_editor = false;
	bool big_endian = false;
	bool takeover_paths = false;
	HashSet<Ref<Resource>> resource_set;

	struct NonPersistentKey {
		Ref<Resource> base;
		StringName property;
		bool operator<(const NonPersistentKey &p_key) const {
			return base == p_key.base ? property < p_key.property : base < p_key.base;
		}
	};

	RBMap<NonPersistentKey, Variant> non_persistent_map;
	HashMap<StringName, int> string_map;
	Vector<StringName> strings;

	HashMap<Ref<Resource>, int> external_resources;
	List<Ref<Resource>> saved_resources;

	struct Property {
		int name_idx = 0;
		Variant value;
		PropertyInfo pi;
	};

	struct ResourceData {
		String type;
		List<Property> properties;
	};

	static String _resource_get_class(const Ref<Resource> &p_resource) {
		Ref<MissingResource> missing_resource = p_resource;
		if (missing_resource.is_valid()) {
			return missing_resource->get_original_class();
		}
		return p_resource->get_class();
	}

	static void _save_unicode_string(const Ref<FileAccess> &r_file, const String &p_string, bool p_bit_on_len = false) {
		CharString utf8 = p_string.utf8();
		if (p_bit_on_len) {
			r_file->store_32(static_cast<uint32_t>((utf8.length() + 1) | 0x80000000U));
		} else {
			r_file->store_32(static_cast<uint32_t>(utf8.length() + 1));
		}
		r_file->store_buffer(reinterpret_cast<const uint8_t *>(utf8.get_data()), static_cast<uint64_t>(utf8.length() + 1));
	}

	int _get_string_index(const String &p_string) {
		StringName s = p_string;
		if (string_map.has(s)) {
			return string_map[s];
		}

		const int idx = static_cast<int>(strings.size());
		string_map[s] = idx;
		strings.push_back(s);
		return idx;
	}

	void _find_resources(const Variant &p_variant, bool p_main = false) {
		switch (p_variant.get_type()) {
			case Variant::OBJECT: {
				Ref<Resource> res = p_variant;

				if (res.is_null() || external_resources.has(res) || res->get_meta(SNAME("_skip_save_"), false)) {
					return;
				}

				if (!p_main && !bundle_resources && !res->is_built_in()) {
					if (res->get_path() == res_path) {
						ERR_PRINT(vformat("Circular reference to resource being saved found: '%s' will be null next time it's loaded.", local_path));
						return;
					}
					const int idx = static_cast<int>(external_resources.size());
					external_resources[res] = idx;
					return;
				}

				if (resource_set.has(res)) {
					return;
				}

				resource_set.insert(res);

				List<PropertyInfo> property_list;
				res->get_property_list(&property_list);

				for (const PropertyInfo &E : property_list) {
					if (E.usage & PROPERTY_USAGE_STORAGE) {
						Variant value = res->get(E.name);
						if (E.usage & PROPERTY_USAGE_RESOURCE_NOT_PERSISTENT) {
							NonPersistentKey npk;
							npk.base = res;
							npk.property = E.name;
							non_persistent_map[npk] = value;

							Ref<Resource> sres = value;
							if (sres.is_valid()) {
								resource_set.insert(sres);
								saved_resources.push_back(sres);
							} else {
								_find_resources(value);
							}
						} else {
							_find_resources(value);
						}
					}
				}

				saved_resources.push_back(res);
			} break;

			case Variant::ARRAY: {
				Array varray = p_variant;
				_find_resources(varray.get_typed_script());
				for (const Variant &v : varray) {
					_find_resources(v);
				}
			} break;

			case Variant::DICTIONARY: {
				Dictionary d = p_variant;
				_find_resources(d.get_typed_key_script());
				_find_resources(d.get_typed_value_script());
				for (const KeyValue<Variant, Variant> &kv : d) {
					_find_resources(kv.key);
					_find_resources(kv.value);
				}
			} break;

			case Variant::NODE_PATH: {
				NodePath np = p_variant;
				for (int i = 0; i < np.get_name_count(); i++) {
					_get_string_index(np.get_name(i));
				}
				for (int i = 0; i < np.get_subname_count(); i++) {
					_get_string_index(np.get_subname(i));
				}
			} break;

			default: {
			} break;
		}
	}

	static Error _wrap_rscc_zstd(const std::vector<uint8_t> &p_raw, std::vector<uint8_t> &r_out) {
		static constexpr uint32_t RSCC_BLOCK_SIZE = 256U * 1024U;
		if (p_raw.size() > static_cast<size_t>(UINT32_MAX)) {
			return ERR_OUT_OF_MEMORY;
		}

		Ref<GrowableMemoryFileAccess> cf;
		cf.instantiate();

		const uint32_t raw_size = static_cast<uint32_t>(p_raw.size());
		static const uint8_t rscc_magic[4] = { 'R', 'S', 'C', 'C' };
		cf->store_buffer(rscc_magic, 4);
		cf->store_32(static_cast<uint32_t>(Compression::MODE_ZSTD));
		cf->store_32(RSCC_BLOCK_SIZE);
		cf->store_32(raw_size);

		const uint32_t block_count = (raw_size / RSCC_BLOCK_SIZE) + 1U;
		for (uint32_t i = 0; i < block_count; i++) {
			cf->store_32(0);
		}

		const uint32_t last_block_size = raw_size % RSCC_BLOCK_SIZE;
		const int64_t max_cblock = Compression::get_max_compressed_buffer_size(
				static_cast<int64_t>(block_count == 1U ? last_block_size : RSCC_BLOCK_SIZE),
				Compression::MODE_ZSTD);
		if (max_cblock < 0) {
			return ERR_CANT_CREATE;
		}

		std::vector<uint8_t> temp_cblock(static_cast<size_t>(max_cblock));
		std::vector<uint32_t> block_sizes;
		block_sizes.reserve(block_count);

		for (uint32_t i = 0; i < block_count; i++) {
			const uint32_t bl = (i == block_count - 1U) ? last_block_size : RSCC_BLOCK_SIZE;
			const uint8_t *bp = (bl > 0) ? (p_raw.data() + static_cast<size_t>(i) * RSCC_BLOCK_SIZE) : p_raw.data();
			const int64_t compressed_size = Compression::compress(temp_cblock.data(), bp, static_cast<int64_t>(bl), Compression::MODE_ZSTD);
			if (compressed_size < 0 || static_cast<uint64_t>(compressed_size) > static_cast<uint64_t>(UINT32_MAX)) {
				return ERR_CANT_CREATE;
			}
			if (!cf->store_buffer(temp_cblock.data(), static_cast<uint64_t>(compressed_size))) {
				return ERR_CANT_CREATE;
			}
			block_sizes.push_back(static_cast<uint32_t>(compressed_size));
		}

		cf->seek(16);
		for (uint32_t i = 0; i < block_count; i++) {
			cf->store_32(block_sizes[i]);
		}
		cf->seek_end();
		cf->store_buffer(rscc_magic, 4);

		if (cf->get_error() != OK && cf->get_error() != ERR_FILE_EOF) {
			return ERR_CANT_CREATE;
		}

		r_out = cf->take_data();
		return OK;
	}

public:
	Error save(const String &p_path, const Ref<Resource> &p_resource, uint32_t p_flags, std::vector<uint8_t> &r_out) {
		Resource::seed_scene_unique_id(p_path.hash());

		Ref<GrowableMemoryFileAccess> mem_file;
		mem_file.instantiate();
		Ref<FileAccess> f = mem_file;

		relative_paths = (p_flags & ResourceSaver::FLAG_RELATIVE_PATHS) != 0;
		skip_editor = (p_flags & ResourceSaver::FLAG_OMIT_EDITOR_PROPERTIES) != 0;
		bundle_resources = (p_flags & ResourceSaver::FLAG_BUNDLE_RESOURCES) != 0;
		big_endian = (p_flags & ResourceSaver::FLAG_SAVE_BIG_ENDIAN) != 0;
		takeover_paths = (p_flags & ResourceSaver::FLAG_REPLACE_SUBRESOURCE_PATHS) != 0;
		const bool compress_resource = (p_flags & ResourceSaver::FLAG_COMPRESS) != 0;

		if (!p_path.begins_with("res://")) {
			takeover_paths = false;
		}

		local_path = p_path.get_base_dir();
		res_path = ProjectSettings::get_singleton() ? ProjectSettings::get_singleton()->localize_path(p_path) : p_path;

		_find_resources(p_resource, true);

		if (!compress_resource) {
			static const uint8_t header[4] = { 'R', 'S', 'R', 'C' };
			f->store_buffer(header, 4);
		}

		f->store_32(big_endian ? 1U : 0U);
		f->store_32(0); // 64 bits file, false for now.
		f->set_big_endian(big_endian);

		f->store_32(GODOT_VERSION_MAJOR);
		f->store_32(GODOT_VERSION_MINOR);
		f->store_32(GPAK_BINARY_RES_FORMAT_VERSION);

		if (f->get_error() != OK && f->get_error() != ERR_FILE_EOF) {
			return ERR_CANT_CREATE;
		}

		_save_unicode_string(f, _resource_get_class(p_resource));
		f->store_64(0); // Offset to import metadata.

		String script_class;
		{
			uint32_t format_flags = ResourceFormatSaverBinaryInstance::FORMAT_FLAG_NAMED_SCENE_IDS | ResourceFormatSaverBinaryInstance::FORMAT_FLAG_UIDS;
#ifdef REAL_T_IS_DOUBLE
			format_flags |= ResourceFormatSaverBinaryInstance::FORMAT_FLAG_REAL_T_IS_DOUBLE;
#endif
			if (!p_resource->is_class("PackedScene")) {
				Ref<Script> s = p_resource->get_script();
				if (s.is_valid()) {
					script_class = s->get_global_name();
					if (!script_class.is_empty()) {
						format_flags |= ResourceFormatSaverBinaryInstance::FORMAT_FLAG_HAS_SCRIPT_CLASS;
					}
				}
			}
			f->store_32(format_flags);
		}

		const ResourceUID::ID uid = ResourceSaver::get_resource_id_for_path(p_path, true);
		f->store_64(static_cast<uint64_t>(uid));
		if (!script_class.is_empty()) {
			_save_unicode_string(f, script_class);
		}

		for (int i = 0; i < ResourceFormatSaverBinaryInstance::RESERVED_FIELDS; i++) {
			f->store_32(0); // Reserved.
		}

		List<ResourceData> resources;
		for (const Ref<Resource> &E : saved_resources) {
			Dictionary missing_resource_properties = E->get_meta(META_MISSING_RESOURCES, Dictionary());

			ResourceData &rd = resources.push_back(ResourceData())->get();
			rd.type = _resource_get_class(E);

			List<PropertyInfo> property_list;
			E->get_property_list(&property_list);

			for (const PropertyInfo &F : property_list) {
				if (skip_editor && F.name.begins_with("__editor")) {
					continue;
				}
				if (F.name == META_PROPERTY_MISSING_RESOURCES) {
					continue;
				}

				if ((F.usage & PROPERTY_USAGE_STORAGE) || missing_resource_properties.has(F.name)) {
					Property p;
					p.name_idx = _get_string_index(F.name);

					if (F.usage & PROPERTY_USAGE_RESOURCE_NOT_PERSISTENT) {
						NonPersistentKey npk;
						npk.base = E;
						npk.property = F.name;
						if (non_persistent_map.has(npk)) {
							p.value = non_persistent_map[npk];
						}
					} else {
						p.value = E->get(F.name);
					}

					if (F.type == Variant::OBJECT && missing_resource_properties.has(F.name)) {
						Ref<Resource> res = p.value;
						if (res.is_null()) {
							p.value = missing_resource_properties[F.name];
						}
					}

					const bool is_script = F.name == CoreStringName(script);
					Variant default_value = is_script ? Variant() : PropertyUtils::get_property_default_value(E.ptr(), F.name);

					if (default_value.get_type() != Variant::NIL && bool(Variant::evaluate(Variant::OP_EQUAL, p.value, default_value))) {
						continue;
					}

					p.pi = F;
					rd.properties.push_back(p);
				}
			}
		}

		f->store_32(static_cast<uint32_t>(strings.size()));
		for (int64_t i = 0; i < strings.size(); i++) {
			_save_unicode_string(f, strings[i]);
		}

		f->store_32(static_cast<uint32_t>(external_resources.size()));
		Vector<Ref<Resource>> save_order;
		save_order.resize(static_cast<int64_t>(external_resources.size()));

		for (const KeyValue<Ref<Resource>, int> &E : external_resources) {
			save_order.write[E.value] = E.key;
		}

		for (int64_t i = 0; i < save_order.size(); i++) {
			_save_unicode_string(f, save_order[i]->get_save_class());
			String ext_path = save_order[i]->get_path();
			ext_path = relative_paths ? local_path.path_to_file(ext_path) : ext_path;
			_save_unicode_string(f, ext_path);
			const ResourceUID::ID ruid = ResourceSaver::get_resource_id_for_path(save_order[i]->get_path(), false);
			f->store_64(static_cast<uint64_t>(ruid));
		}

		f->store_32(static_cast<uint32_t>(saved_resources.size()));
		Vector<uint64_t> ofs_pos;
		HashSet<String> used_unique_ids;

		for (Ref<Resource> &r : saved_resources) {
			if (r->is_built_in()) {
				if (!r->get_scene_unique_id().is_empty()) {
					if (used_unique_ids.has(r->get_scene_unique_id())) {
						r->set_scene_unique_id("");
					} else {
						used_unique_ids.insert(r->get_scene_unique_id());
					}
				}
			}
		}

		HashMap<Ref<Resource>, int> resource_map;
		int res_index = 0;
		for (Ref<Resource> &r : saved_resources) {
			if (r->is_built_in()) {
				if (r->get_scene_unique_id().is_empty()) {
					String new_id;
					while (true) {
						new_id = _resource_get_class(r) + "_" + Resource::generate_scene_unique_id();
						if (!used_unique_ids.has(new_id)) {
							break;
						}
					}
					r->set_scene_unique_id(new_id);
					used_unique_ids.insert(new_id);
				}

				_save_unicode_string(f, "local://" + r->get_scene_unique_id());
				if (takeover_paths) {
					r->set_path(p_path + "::" + r->get_scene_unique_id(), true);
				}
#ifdef TOOLS_ENABLED
				r->set_edited(false);
#endif
			} else {
				_save_unicode_string(f, r->get_path());
			}
			ofs_pos.push_back(f->get_position());
			f->store_64(0);
			resource_map[r] = res_index++;
		}

		Vector<uint64_t> ofs_table;
		for (const ResourceData &rd : resources) {
			ofs_table.push_back(f->get_position());
			_save_unicode_string(f, rd.type);
			f->store_32(static_cast<uint32_t>(rd.properties.size()));

			for (const Property &p : rd.properties) {
				f->store_32(static_cast<uint32_t>(p.name_idx));
				ResourceFormatSaverBinaryInstance::write_variant(f, p.value, resource_map, external_resources, string_map, p.pi);
			}
		}

		for (int64_t i = 0; i < ofs_table.size(); i++) {
			f->seek(ofs_pos[i]);
			f->store_64(ofs_table[i]);
		}

		f->seek_end();
		f->store_buffer(reinterpret_cast<const uint8_t *>("RSRC"), 4);

		if (f->get_error() != OK && f->get_error() != ERR_FILE_EOF) {
			return ERR_CANT_CREATE;
		}

		if (compress_resource) {
			return _wrap_rscc_zstd(mem_file->get_data(), r_out);
		}

		r_out = mem_file->take_data();
		return OK;
	}
};

static uint64_t _next_pow2_u64(uint64_t p_v) {
	if (p_v <= 1ULL) {
		return 1ULL;
	}
	p_v--;
	p_v |= p_v >> 1;
	p_v |= p_v >> 2;
	p_v |= p_v >> 4;
	p_v |= p_v >> 8;
	p_v |= p_v >> 16;
	p_v |= p_v >> 32;
	return p_v + 1ULL;
}

static uint64_t _compute_hash_bucket_count(uint64_t p_entry_count) {
	if (p_entry_count == 0) {
		return 0;
	}
	uint64_t doubled = 0;
	if (!gpak_checked_mul(p_entry_count, 2ULL, doubled)) {
		return 0;
	}
	return _next_pow2_u64(MAX(16ULL, doubled));
}

static bool _write_zero_padding(const Ref<FileAccess> &p_f, uint64_t p_pad_bytes) {
	static const uint8_t zeros[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	while (p_pad_bytes > 0) {
		const uint64_t n = MIN(p_pad_bytes, 8ULL);
		if (!p_f->store_buffer(zeros, n)) {
			return false;
		}
		p_pad_bytes -= n;
	}
	return true;
}

} // namespace

void GpakWriter::_bind_methods() {
	ClassDB::bind_method(
			D_METHOD("open", "base_path", "max_chunk_bytes", "mount_prefix", "is_delta", "zstd_level"),
			&GpakWriter::open,
			DEFVAL(static_cast<int64_t>(GPAK_DEFAULT_CHUNK_BYTES)),
			DEFVAL(String()),
			DEFVAL(false),
			DEFVAL(3));
	ClassDB::bind_method(D_METHOD("add_bytes", "virtual_path", "data", "mode"), &GpakWriter::add_bytes, DEFVAL(COMPRESSION_ZSTD));
	ClassDB::bind_method(D_METHOD("add_file", "virtual_path", "source_file_path", "mode"), &GpakWriter::add_file, DEFVAL(COMPRESSION_ZSTD));
	ClassDB::bind_method(D_METHOD("add_resource", "virtual_path", "resource", "mode", "saver_flags"), &GpakWriter::add_resource, DEFVAL(COMPRESSION_ZSTD), DEFVAL(0));
	ClassDB::bind_method(D_METHOD("add_tombstone", "virtual_path"), &GpakWriter::add_tombstone);
	ClassDB::bind_method(D_METHOD("flush_chunk"), &GpakWriter::flush_chunk);
	ClassDB::bind_method(D_METHOD("finish"), &GpakWriter::finish);
	ClassDB::bind_method(D_METHOD("abort"), &GpakWriter::abort);

	ClassDB::bind_method(D_METHOD("get_written_chunks"), &GpakWriter::get_written_chunks);
	ClassDB::bind_method(D_METHOD("get_entry_count"), &GpakWriter::get_entry_count);
	ClassDB::bind_method(D_METHOD("get_unique_blob_count"), &GpakWriter::get_unique_blob_count);
	ClassDB::bind_method(D_METHOD("get_dedup_bytes_saved"), &GpakWriter::get_dedup_bytes_saved);
	ClassDB::bind_method(D_METHOD("get_total_uncompressed_bytes"), &GpakWriter::get_total_uncompressed_bytes);
	ClassDB::bind_method(D_METHOD("get_total_compressed_bytes"), &GpakWriter::get_total_compressed_bytes);

	BIND_ENUM_CONSTANT(COMPRESSION_RAW);
	BIND_ENUM_CONSTANT(COMPRESSION_ZSTD);
}

String GpakWriter::_make_chunk_path(uint32_t p_index) const {
	if (max_chunk_bytes == 0 && p_index == 0) {
		return base_path;
	}
	String stem = base_path;
	String ext = ".gpak";
	if (stem.ends_with(".gpak")) {
		stem = stem.substr(0, stem.length() - 5);
	}
	return vformat("%s_%02d%s", stem, p_index + 1U, ext);
}

String GpakWriter::_make_unique_tmp_path(const String &p_chunk_path) const {
	const int64_t pid = OS::get_singleton() ? static_cast<int64_t>(OS::get_singleton()->get_process_id()) : 0;
	const uint64_t ticks = OS::get_singleton() ? OS::get_singleton()->get_ticks_usec() : 0;
	String candidate;
	do {
		const uint64_t seq = g_gpak_staging_seq.fetch_add(1ULL, std::memory_order_relaxed) + 1ULL;
		candidate = p_chunk_path + "." + itos(pid) + "." + itos(static_cast<int64_t>(ticks)) + "." + itos(static_cast<int64_t>(seq)) + ".tmp";
	} while (FileAccess::exists(candidate));
	return candidate;
}

uint64_t GpakWriter::_estimate_toc_bytes(uint64_t p_extra_blobs, uint64_t p_extra_entries, uint64_t p_extra_string_bytes) const {
	const uint64_t blobs = static_cast<uint64_t>(chunk_blobs.size()) + p_extra_blobs;
	const uint64_t entries = static_cast<uint64_t>(chunk_entries.size()) + p_extra_entries;
	const uint64_t strings = chunk_string_bytes + p_extra_string_bytes;
	const uint64_t buckets = _compute_hash_bucket_count(entries);
	return blobs * 64ULL + entries * 32ULL + strings + buckets * 16ULL + GPAK_FOOTER_SIZE;
}

void GpakWriter::_reset_chunk_state_locked() {
	chunk_file = Ref<FileAccess>();
	current_chunk_path = String();
	current_tmp_path = String();
	current_data_pos = 0;
	chunk_blobs.clear();
	chunk_entries.clear();
	chunk_path_to_entry.clear();
	chunk_dedup.clear();
	chunk_string_bytes = static_cast<uint64_t>(mount_prefix_utf8.length());
}

Error GpakWriter::_fail_chunk_locked(Error p_err) {
	if (sticky_error == OK) {
		sticky_error = p_err;
	}
	if (chunk_file.is_valid()) {
		chunk_file->close();
		chunk_file = Ref<FileAccess>();
	}
	if (!current_tmp_path.is_empty() && FileAccess::exists(current_tmp_path)) {
		DirAccess::remove_absolute(current_tmp_path);
	}
	_reset_chunk_state_locked();
	return sticky_error;
}

Error GpakWriter::_open_chunk_locked() {
	_reset_chunk_state_locked();

	current_chunk_path = _make_chunk_path(chunk_index);
	current_tmp_path = _make_unique_tmp_path(current_chunk_path);

	const String parent_dir = current_chunk_path.get_base_dir();
	if (!parent_dir.is_empty() && !DirAccess::dir_exists_absolute(parent_dir)) {
		const Error mk_err = DirAccess::make_dir_recursive_absolute(parent_dir);
		if (mk_err != OK && mk_err != ERR_ALREADY_EXISTS) {
			return _fail_chunk_locked(mk_err);
		}
	}

	Error err = OK;
	chunk_file = FileAccess::open(current_tmp_path, FileAccess::WRITE | FileAccess::SKIP_PACK, &err);
	if (err != OK || chunk_file.is_null()) {
		return _fail_chunk_locked(err != OK ? err : ERR_CANT_CREATE);
	}

	GpakHeader provisional;
	provisional.magic = GPAK_HEADER_MAGIC;
	provisional.version = GPAK_FORMAT_VERSION_V1;
	provisional.header_size = GPAK_HEADER_SIZE;
	provisional.flags = 0;
	provisional.chunk_index = chunk_index;

	uint8_t header_buf[GPAK_HEADER_SIZE];
	gpak_encode_header(provisional, header_buf);
	if (!chunk_file->store_buffer(header_buf, GPAK_HEADER_SIZE)) {
		return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
	}

	current_data_pos = GPAK_HEADER_SIZE;
	return OK;
}

Error GpakWriter::_build_toc_locked(Vector<uint8_t> &r_string_table, Vector<GpakEntryRecord> &r_entries, Vector<GpakHashBucket> &r_buckets) const {
	const uint64_t entry_count = static_cast<uint64_t>(chunk_entries.size());
	const uint32_t mount_prefix_length = static_cast<uint32_t>(mount_prefix_utf8.length());

	uint64_t total_str_size = mount_prefix_length;
	for (int64_t i = 0; i < chunk_entries.size(); i++) {
		total_str_size += static_cast<uint64_t>(chunk_entries[i].path_utf8.length());
	}
	if (r_string_table.resize(static_cast<int64_t>(total_str_size)) != OK ||
			r_entries.resize(chunk_entries.size()) != OK) {
		return ERR_OUT_OF_MEMORY;
	}

	uint64_t str_cursor = 0;
	if (mount_prefix_length > 0) {
		memcpy(r_string_table.ptrw(), mount_prefix_utf8.get_data(), mount_prefix_length);
		str_cursor += mount_prefix_length;
	}

	for (int64_t i = 0; i < chunk_entries.size(); i++) {
		const PendingEntry &pe = chunk_entries[i];
		const uint32_t plen = static_cast<uint32_t>(pe.path_utf8.length());
		memcpy(r_string_table.ptrw() + str_cursor, pe.path_utf8.get_data(), plen);

		GpakEntryRecord rec;
		rec.path_hash = pe.path_hash;
		rec.path_offset = str_cursor;
		rec.path_length = plen;
		rec.blob_index = pe.blob_index;
		rec.entry_flags = pe.entry_flags;
		rec.reserved = 0;
		r_entries.write[i] = rec;
		str_cursor += plen;
	}

	const uint64_t hash_bucket_count = _compute_hash_bucket_count(entry_count);
	if (r_buckets.resize(static_cast<int64_t>(hash_bucket_count)) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	if (hash_bucket_count > 0) {
		const uint64_t mask = hash_bucket_count - 1ULL;
		for (uint64_t i = 0; i < entry_count; i++) {
			const uint64_t h = r_entries[static_cast<int64_t>(i)].path_hash;
			uint64_t slot = h & mask;
			while (r_buckets[static_cast<int64_t>(slot)].entry_index != GPAK_INVALID_INDEX) {
				slot = (slot + 1ULL) & mask;
			}
			r_buckets.write[static_cast<int64_t>(slot)].path_hash = h;
			r_buckets.write[static_cast<int64_t>(slot)].entry_index = static_cast<uint32_t>(i);
			r_buckets.write[static_cast<int64_t>(slot)].reserved = 0;
		}
	}
	return OK;
}

Error GpakWriter::_write_toc_and_footer_locked(uint64_t p_blob_table_offset, const Vector<uint8_t> &p_string_table, const Vector<GpakEntryRecord> &p_entries, const Vector<GpakHashBucket> &p_buckets, uint64_t &r_footer_offset) {
	uint32_t toc_crc = 0;
	uint8_t blob_buf[64];
	for (int64_t i = 0; i < chunk_blobs.size(); i++) {
		gpak_encode_blob(chunk_blobs[i], blob_buf);
		if (!chunk_file->store_buffer(blob_buf, 64)) {
			return ERR_FILE_CANT_WRITE;
		}
		toc_crc = gpak_crc32_update(toc_crc, blob_buf, 64);
	}

	uint8_t entry_buf[32];
	for (int64_t i = 0; i < p_entries.size(); i++) {
		gpak_encode_entry(p_entries[i], entry_buf);
		if (!chunk_file->store_buffer(entry_buf, 32)) {
			return ERR_FILE_CANT_WRITE;
		}
		toc_crc = gpak_crc32_update(toc_crc, entry_buf, 32);
	}

	const uint64_t str_size = static_cast<uint64_t>(p_string_table.size());
	if (str_size > 0) {
		if (!chunk_file->store_buffer(p_string_table.ptr(), str_size)) {
			return ERR_FILE_CANT_WRITE;
		}
		toc_crc = gpak_crc32_update(toc_crc, p_string_table.ptr(), static_cast<size_t>(str_size));
	}

	uint8_t bucket_buf[16];
	for (int64_t i = 0; i < p_buckets.size(); i++) {
		gpak_encode_bucket(p_buckets[i], bucket_buf);
		if (!chunk_file->store_buffer(bucket_buf, 16)) {
			return ERR_FILE_CANT_WRITE;
		}
		toc_crc = gpak_crc32_update(toc_crc, bucket_buf, 16);
	}

	const uint64_t entry_table_offset = p_blob_table_offset + static_cast<uint64_t>(chunk_blobs.size()) * 64ULL;
	const uint64_t string_table_offset = entry_table_offset + static_cast<uint64_t>(p_entries.size()) * 32ULL;
	const uint64_t hash_table_offset = string_table_offset + str_size;
	const uint64_t hash_bucket_count = static_cast<uint64_t>(p_buckets.size());
	r_footer_offset = hash_table_offset + hash_bucket_count * 16ULL;

	GpakFooter footer;
	footer.blob_table_offset = p_blob_table_offset;
	footer.entry_table_offset = entry_table_offset;
	footer.string_table_offset = string_table_offset;
	footer.string_table_size = str_size;
	footer.hash_table_offset = hash_table_offset;
	footer.hash_bucket_count = hash_bucket_count;
	footer.toc_crc32 = toc_crc;
	footer.version = GPAK_FORMAT_VERSION_V1;
	footer.magic = GPAK_FOOTER_MAGIC;

	uint8_t footer_buf[GPAK_FOOTER_SIZE];
	gpak_encode_footer(footer, footer_buf);
	return chunk_file->store_buffer(footer_buf, GPAK_FOOTER_SIZE) ? OK : ERR_FILE_CANT_WRITE;
}

Error GpakWriter::_commit_chunk_locked() {
	if (chunk_file.is_null()) {
		return ERR_UNCONFIGURED;
	}

	const uint64_t aligned_toc = gpak_align_up_8(current_data_pos);
	if (!_write_zero_padding(chunk_file, aligned_toc - current_data_pos)) {
		return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
	}
	current_data_pos = aligned_toc;

	const uint64_t blob_count = static_cast<uint64_t>(chunk_blobs.size());
	const uint64_t entry_count = static_cast<uint64_t>(chunk_entries.size());
	if (blob_count >= GPAK_INVALID_INDEX || entry_count >= GPAK_INVALID_INDEX) {
		return _fail_chunk_locked(ERR_OUT_OF_MEMORY);
	}

	Vector<uint8_t> string_table;
	Vector<GpakEntryRecord> entry_records;
	Vector<GpakHashBucket> buckets;
	const Error build_err = _build_toc_locked(string_table, entry_records, buckets);
	if (build_err != OK) {
		return _fail_chunk_locked(build_err);
	}

	uint64_t footer_offset = 0;
	const Error write_err = _write_toc_and_footer_locked(current_data_pos, string_table, entry_records, buckets, footer_offset);
	if (write_err != OK) {
		return _fail_chunk_locked(write_err);
	}
	if (chunk_file->get_error() != OK) {
		return _fail_chunk_locked(chunk_file->get_error());
	}

	GpakHeader header;
	header.magic = GPAK_HEADER_MAGIC;
	header.version = GPAK_FORMAT_VERSION_V1;
	header.header_size = GPAK_HEADER_SIZE;
	header.flags = GPAK_HEADER_FLAG_FINALIZED | (is_delta ? GPAK_HEADER_FLAG_DELTA : 0U);
	header.chunk_index = chunk_index;
	header.footer_offset = footer_offset;
	header.toc_offset = current_data_pos;
	header.blob_count = blob_count;
	header.entry_count = entry_count;
	header.mount_prefix_offset = 0;
	header.mount_prefix_length = static_cast<uint32_t>(mount_prefix_utf8.length());
	header.reserved = 0;

	uint8_t header_buf[GPAK_HEADER_SIZE];
	gpak_encode_header(header, header_buf);
	chunk_file->seek(0);
	if (!chunk_file->store_buffer(header_buf, GPAK_HEADER_SIZE) || chunk_file->get_error() != OK) {
		return _fail_chunk_locked(chunk_file->get_error() != OK ? chunk_file->get_error() : ERR_FILE_CANT_WRITE);
	}

	chunk_file->flush();
	const Error flush_err = chunk_file->get_error();
	if (flush_err != OK) {
		return _fail_chunk_locked(flush_err);
	}

	chunk_file->close();
	chunk_file = Ref<FileAccess>();

	const String tmp_path = current_tmp_path;
	const String final_path = current_chunk_path;
	const Error rename_err = DirAccess::rename_absolute(tmp_path, final_path);
	if (rename_err != OK) {
		return _fail_chunk_locked(rename_err);
	}

	written_chunks.push_back(final_path);
	chunk_index++;
	_reset_chunk_state_locked();
	return OK;
}

void GpakWriter::_abort_locked() {
	if (chunk_file.is_valid()) {
		chunk_file->close();
		chunk_file = Ref<FileAccess>();
	}
	if (!current_tmp_path.is_empty() && FileAccess::exists(current_tmp_path)) {
		DirAccess::remove_absolute(current_tmp_path);
	}
	_reset_chunk_state_locked();
	opened = false;
}

Error GpakWriter::open(const String &p_base_path, int64_t p_max_chunk_bytes, const String &p_mount_prefix, bool p_is_delta, int p_zstd_level) {
	MutexLock lock(mutex);

	if (opened) {
		_abort_locked();
	}

	if (p_base_path.is_empty() || p_max_chunk_bytes < 0) {
		return ERR_INVALID_PARAMETER;
	}
	const uint64_t chunk_limit = static_cast<uint64_t>(p_max_chunk_bytes);
	if (chunk_limit != 0 && chunk_limit < GPAK_MIN_CHUNK_BYTES) {
		return ERR_INVALID_PARAMETER;
	}

	const CharString prefix_utf8 = p_mount_prefix.utf8();
	if (prefix_utf8.length() > 0 && !gpak_is_valid_utf8_no_nul(reinterpret_cast<const uint8_t *>(prefix_utf8.get_data()), static_cast<size_t>(prefix_utf8.length()))) {
		return ERR_INVALID_PARAMETER;
	}

	base_path = p_base_path;
	max_chunk_bytes = chunk_limit;
	mount_prefix = p_mount_prefix;
	mount_prefix_utf8 = prefix_utf8;
	is_delta = p_is_delta;
	zstd_level = p_zstd_level;
	sticky_error = OK;

	chunk_index = 0;
	written_chunks.clear();
	total_entries = 0;
	total_unique_blobs = 0;
	total_dedup_bytes_saved = 0;
	total_uncompressed_bytes = 0;
	total_compressed_bytes = 0;

	const Error err = _open_chunk_locked();
	if (err != OK) {
		_abort_locked();
		return err;
	}

	opened = true;
	return OK;
}

void GpakWriter::_record_entry_locked(const String &p_virtual_path, const CharString &p_path_utf8, uint64_t p_path_hash, uint32_t p_blob_index) {
	HashMap<String, uint32_t>::Iterator existing = chunk_path_to_entry.find(p_virtual_path);
	if (existing) {
		PendingEntry &pe = chunk_entries.write[static_cast<int64_t>(existing->value)];
		pe.blob_index = p_blob_index;
		pe.entry_flags = 0;
	} else {
		PendingEntry pe;
		pe.path = p_virtual_path;
		pe.path_utf8 = p_path_utf8;
		pe.path_hash = p_path_hash;
		pe.blob_index = p_blob_index;
		pe.entry_flags = 0;

		const uint32_t entry_idx = static_cast<uint32_t>(chunk_entries.size());
		chunk_entries.push_back(pe);
		chunk_path_to_entry[p_virtual_path] = entry_idx;
		chunk_string_bytes += static_cast<uint64_t>(p_path_utf8.length());
		total_entries++;
	}
}

Error GpakWriter::_write_prepared_blob_locked(const BlobKey &p_key, const uint8_t *p_store_data, uint64_t p_store_size, uint64_t p_uncompressed_size, uint8_t p_codec, uint32_t p_payload_crc, size_t p_path_len, uint32_t &r_blob_index) {
	const uint64_t aligned_pos = gpak_align_up_8(current_data_pos);
	const uint64_t projected_toc = _estimate_toc_bytes(1ULL, 1ULL, p_path_len);
	uint64_t projected_total = 0;
	const bool overflowed = !gpak_checked_add(aligned_pos, p_store_size, projected_total) ||
			!gpak_checked_add(projected_total, projected_toc, projected_total);

	if (max_chunk_bytes > 0 && !chunk_entries.is_empty() && (overflowed || projected_total > max_chunk_bytes)) {
		const Error commit_err = _commit_chunk_locked();
		if (commit_err != OK) {
			return commit_err;
		}
		const Error open_err = _open_chunk_locked();
		if (open_err != OK) {
			return open_err;
		}
	}

	uint64_t data_offset = GPAK_HEADER_SIZE;
	if (p_uncompressed_size > 0) {
		const uint64_t aligned = gpak_align_up_8(current_data_pos);
		if (!_write_zero_padding(chunk_file, aligned - current_data_pos)) {
			return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
		}
		current_data_pos = aligned;
		data_offset = current_data_pos;

		if (!chunk_file->store_buffer(p_store_data, p_store_size)) {
			return _fail_chunk_locked(ERR_FILE_CANT_WRITE);
		}
		current_data_pos += p_store_size;
	}

	GpakBlobRecord blob;
	memcpy(blob.content_sha256, p_key.sha256, 32);
	blob.data_offset = data_offset;
	blob.compressed_size = p_store_size;
	blob.uncompressed_size = p_uncompressed_size;
	blob.codec = p_codec;
	blob.blob_flags = 0;
	blob.reserved = 0;
	blob.payload_crc32 = p_uncompressed_size > 0 ? p_payload_crc : 0;

	r_blob_index = static_cast<uint32_t>(chunk_blobs.size());
	chunk_blobs.push_back(blob);
	chunk_dedup[p_key] = r_blob_index;

	total_unique_blobs++;
	total_uncompressed_bytes += p_uncompressed_size;
	total_compressed_bytes += p_store_size;
	return OK;
}

Error GpakWriter::_add_raw_bytes(const String &p_virtual_path, const uint8_t *p_data, uint64_t p_size, CompressionMode p_mode) {
	if (p_mode != COMPRESSION_RAW && p_mode != COMPRESSION_ZSTD) {
		return ERR_INVALID_PARAMETER;
	}
	if (p_size > 0 && p_data == nullptr) {
		return ERR_INVALID_PARAMETER;
	}

	const CharString path_utf8 = p_virtual_path.utf8();
	const uint8_t *path_bytes = reinterpret_cast<const uint8_t *>(path_utf8.get_data());
	const size_t path_len = static_cast<size_t>(path_utf8.length());
	if (!gpak_validate_virtual_path_utf8(path_bytes, path_len)) {
		return ERR_INVALID_PARAMETER;
	}

	// Lock-free path hash and SHA-256 computation before acquiring the writer mutex.
	const uint64_t path_hash = gpak_fnv1a_64(path_bytes, path_len);

	BlobKey key;
	key.uncompressed_size = p_size;
	CryptoCore::SHA256Context sha;
	if (sha.start() != OK || (p_size > 0 && sha.update(p_data, static_cast<size_t>(p_size)) != OK) || sha.finish(key.sha256) != OK) {
		return FAILED;
	}

	int level = 3;
	{
		MutexLock lock(mutex);
		if (!opened) {
			return ERR_UNCONFIGURED;
		}
		if (sticky_error != OK) {
			return sticky_error;
		}
		if (chunk_file.is_null()) {
			const Error open_err = _open_chunk_locked();
			if (open_err != OK) {
				return open_err;
			}
		}

		// Dedup-before-compress: if this blob already exists in the current chunk, skip Zstd/CRC entirely.
		const HashMap<BlobKey, uint32_t, BlobKeyHasher>::ConstIterator dedup_it = chunk_dedup.find(key);
		if (dedup_it) {
			total_dedup_bytes_saved += p_size;
			total_uncompressed_bytes += p_size;
			_record_entry_locked(p_virtual_path, path_utf8, path_hash, dedup_it->value);
			return OK;
		}

		// Tiny payloads (<= 64 bytes) never use Zstd and CRC in nanoseconds; commit directly without a second lock.
		if (p_size < GPAK_ZSTD_MIN_COMPRESS_SIZE) {
			const uint32_t payload_crc = p_size > 0 ? gpak_crc32(p_data, static_cast<size_t>(p_size)) : 0;
			uint32_t blob_index = GPAK_INVALID_INDEX;
			const Error blob_err = _write_prepared_blob_locked(key, p_data, p_size, p_size, GPAK_CODEC_RAW, payload_crc, path_len, blob_index);
			if (blob_err != OK) {
				return blob_err;
			}
			_record_entry_locked(p_virtual_path, path_utf8, path_hash, blob_index);
			return OK;
		}

		level = zstd_level;
	}

	// Lock-free Zstd compression and payload CRC32 outside the writer mutex.
	thread_local ThreadZstdState tls_zstd;
	ThreadZstdScratchTrimmer scratch_trimmer{ tls_zstd };

	const uint8_t *store_ptr = p_data;
	uint64_t store_size = p_size;
	uint8_t codec = GPAK_CODEC_RAW;

	if (p_mode == COMPRESSION_ZSTD && p_size <= static_cast<uint64_t>(SIZE_MAX)) {
		ZSTD_CCtx *local_cctx = tls_zstd.ensure_cctx();
		if (local_cctx != nullptr) {
			const size_t bound = ZSTD_compressBound(static_cast<size_t>(p_size));
			if (!ZSTD_isError(bound)) {
				uint8_t *scratch_ptr = tls_zstd.ensure_scratch(bound);
				if (scratch_ptr != nullptr) {
					const size_t csize = ZSTD_compressCCtx(local_cctx, scratch_ptr, bound, p_data, static_cast<size_t>(p_size), level);
					if (!ZSTD_isError(csize) && static_cast<uint64_t>(csize) < p_size) {
						store_ptr = scratch_ptr;
						store_size = static_cast<uint64_t>(csize);
						codec = GPAK_CODEC_ZSTD;
					}
				}
			}
		}
	}

	const uint32_t payload_crc = store_size > 0 ? gpak_crc32(store_ptr, static_cast<size_t>(store_size)) : 0;

	// Re-acquire mutex to check for concurrent dedup/state changes, handle rollover, and write sequentially.
	MutexLock lock(mutex);
	if (!opened) {
		return ERR_UNCONFIGURED;
	}
	if (sticky_error != OK) {
		return sticky_error;
	}
	if (chunk_file.is_null()) {
		const Error open_err = _open_chunk_locked();
		if (open_err != OK) {
			return open_err;
		}
	}

	const HashMap<BlobKey, uint32_t, BlobKeyHasher>::ConstIterator dedup_it = chunk_dedup.find(key);
	if (dedup_it) {
		total_dedup_bytes_saved += p_size;
		total_uncompressed_bytes += p_size;
		_record_entry_locked(p_virtual_path, path_utf8, path_hash, dedup_it->value);
		return OK;
	}

	uint32_t blob_index = GPAK_INVALID_INDEX;
	const Error blob_err = _write_prepared_blob_locked(key, store_ptr, store_size, p_size, codec, payload_crc, path_len, blob_index);
	if (blob_err != OK) {
		return blob_err;
	}

	_record_entry_locked(p_virtual_path, path_utf8, path_hash, blob_index);
	return OK;
}

Error GpakWriter::add_bytes(const String &p_virtual_path, const PackedByteArray &p_data, CompressionMode p_mode) {
	return _add_raw_bytes(p_virtual_path, p_data.ptr(), static_cast<uint64_t>(p_data.size()), p_mode);
}

Error GpakWriter::add_file(const String &p_virtual_path, const String &p_source_file_path, CompressionMode p_mode) {
	Error err = OK;
	Ref<FileAccess> src = FileAccess::open(p_source_file_path, FileAccess::READ | FileAccess::SKIP_PACK, &err);
	if (err != OK || src.is_null()) {
		return err != OK ? err : ERR_FILE_NOT_FOUND;
	}

	const uint64_t len = src->get_length();
	Vector<uint8_t> data;
	if (len > 0) {
		if (data.resize(static_cast<int64_t>(len)) != OK) {
			return ERR_OUT_OF_MEMORY;
		}
		if (src->get_buffer(data.ptrw(), len) != len) {
			return ERR_FILE_CANT_READ;
		}
	}
	src->close();

	return _add_raw_bytes(p_virtual_path, data.ptr(), len, p_mode);
}

Error GpakWriter::add_resource(const String &p_virtual_path, const Ref<Resource> &p_resource, CompressionMode p_mode, uint32_t p_saver_flags) {
	if (p_resource.is_null()) {
		return ERR_INVALID_PARAMETER;
	}
	if (p_mode != COMPRESSION_RAW && p_mode != COMPRESSION_ZSTD) {
		return ERR_INVALID_PARAMETER;
	}

	const CharString path_utf8 = p_virtual_path.utf8();
	const uint8_t *path_bytes = reinterpret_cast<const uint8_t *>(path_utf8.get_data());
	const size_t path_len = static_cast<size_t>(path_utf8.length());
	if (!gpak_validate_virtual_path_utf8(path_bytes, path_len)) {
		return ERR_INVALID_PARAMETER;
	}

	String prefix_snapshot;
	{
		MutexLock lock(mutex);
		if (!opened) {
			return ERR_UNCONFIGURED;
		}
		if (sticky_error != OK) {
			return sticky_error;
		}
		prefix_snapshot = mount_prefix;
	}

	String effective_path;
	if (prefix_snapshot.is_empty()) {
		effective_path = "res://" + p_virtual_path;
	} else if (prefix_snapshot.ends_with("/")) {
		effective_path = prefix_snapshot + p_virtual_path;
	} else {
		effective_path = prefix_snapshot + "/" + p_virtual_path;
	}

	const bool change_path = (p_saver_flags & ResourceSaver::FLAG_CHANGE_PATH) != 0;
	const String old_path = change_path ? p_resource->get_path() : String();
	if (change_path) {
		const String localized = ProjectSettings::get_singleton() ? ProjectSettings::get_singleton()->localize_path(effective_path) : effective_path;
		p_resource->set_path(localized);
	}

	std::vector<uint8_t> serialized;
	InMemoryResourceBinarySaver saver;
	const Error save_err = saver.save(effective_path, p_resource, p_saver_flags, serialized);

	if (change_path) {
		p_resource->set_path(old_path);
	}

	if (save_err != OK) {
		return save_err;
	}

	return _add_raw_bytes(p_virtual_path, serialized.data(), static_cast<uint64_t>(serialized.size()), p_mode);
}

Error GpakWriter::add_tombstone(const String &p_virtual_path) {
	MutexLock lock(mutex);
	if (!opened) {
		return ERR_UNCONFIGURED;
	}
	if (sticky_error != OK) {
		return sticky_error;
	}
	if (!is_delta) {
		return ERR_INVALID_PARAMETER;
	}

	const CharString path_utf8 = p_virtual_path.utf8();
	const uint8_t *path_bytes = reinterpret_cast<const uint8_t *>(path_utf8.get_data());
	const size_t path_len = static_cast<size_t>(path_utf8.length());
	if (!gpak_validate_virtual_path_utf8(path_bytes, path_len)) {
		return ERR_INVALID_PARAMETER;
	}

	if (chunk_file.is_null()) {
		const Error open_err = _open_chunk_locked();
		if (open_err != OK) {
			return open_err;
		}
	}

	const uint64_t path_hash = gpak_fnv1a_64(path_bytes, path_len);
	HashMap<String, uint32_t>::Iterator existing = chunk_path_to_entry.find(p_virtual_path);
	if (existing) {
		PendingEntry &pe = chunk_entries.write[static_cast<int64_t>(existing->value)];
		pe.blob_index = GPAK_INVALID_INDEX;
		pe.entry_flags = GPAK_ENTRY_FLAG_TOMBSTONE;
	} else {
		PendingEntry pe;
		pe.path = p_virtual_path;
		pe.path_utf8 = path_utf8;
		pe.path_hash = path_hash;
		pe.blob_index = GPAK_INVALID_INDEX;
		pe.entry_flags = GPAK_ENTRY_FLAG_TOMBSTONE;

		const uint32_t entry_idx = static_cast<uint32_t>(chunk_entries.size());
		chunk_entries.push_back(pe);
		chunk_path_to_entry[p_virtual_path] = entry_idx;
		chunk_string_bytes += path_len;
		total_entries++;
	}
	return OK;
}

Error GpakWriter::flush_chunk() {
	MutexLock lock(mutex);
	if (!opened) {
		return ERR_UNCONFIGURED;
	}
	if (sticky_error != OK) {
		return sticky_error;
	}
	if (chunk_file.is_null() || chunk_entries.is_empty()) {
		return OK;
	}
	return _commit_chunk_locked();
}

Error GpakWriter::finish() {
	MutexLock lock(mutex);
	if (!opened) {
		return ERR_UNCONFIGURED;
	}

	Error err = sticky_error;
	if (err == OK && chunk_file.is_valid() && (!chunk_entries.is_empty() || written_chunks.is_empty())) {
		err = _commit_chunk_locked();
	} else if (chunk_file.is_valid()) {
		chunk_file->close();
		chunk_file = Ref<FileAccess>();
		if (!current_tmp_path.is_empty() && FileAccess::exists(current_tmp_path)) {
			DirAccess::remove_absolute(current_tmp_path);
		}
		_reset_chunk_state_locked();
	}

	opened = false;
	return err != OK ? err : sticky_error;
}

void GpakWriter::abort() {
	MutexLock lock(mutex);
	_abort_locked();
}

PackedStringArray GpakWriter::get_written_chunks() const {
	MutexLock lock(mutex);
	return written_chunks;
}

uint64_t GpakWriter::get_entry_count() const {
	MutexLock lock(mutex);
	return total_entries;
}

uint64_t GpakWriter::get_unique_blob_count() const {
	MutexLock lock(mutex);
	return total_unique_blobs;
}

uint64_t GpakWriter::get_dedup_bytes_saved() const {
	MutexLock lock(mutex);
	return total_dedup_bytes_saved;
}

uint64_t GpakWriter::get_total_uncompressed_bytes() const {
	MutexLock lock(mutex);
	return total_uncompressed_bytes;
}

uint64_t GpakWriter::get_total_compressed_bytes() const {
	MutexLock lock(mutex);
	return total_compressed_bytes;
}

GpakWriter::~GpakWriter() {
	abort();
}
