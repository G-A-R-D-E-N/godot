/**************************************************************************/
/*  gpak_resource_saver.cpp                                               */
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

#include "gpak_resource_saver.h"

#include "core/config/project_settings.h"
#include "core/core_string_names.h"
#include "core/io/compression.h"
#include "core/io/file_access.h"
#include "core/io/gpak_writer.h"
#include "core/io/missing_resource.h"
#include "core/io/resource_format_binary.h"
#include "core/io/resource_saver.h"
#include "core/object/script_language.h"
#include "core/templates/rb_map.h"
#include "core/version.h"
#include "scene/property_utils.h"

namespace {

static constexpr uint32_t GPAK_BINARY_RES_FORMAT_VERSION = 6; // Matches FORMAT_VERSION in core/io/resource_format_binary.cpp.
static constexpr uint32_t GPAK_RSCC_BLOCK_SIZE = 256U * 1024U;

class GrowableMemoryFileAccess : public FileAccess {
	GDSOFTCLASS(GrowableMemoryFileAccess, FileAccess);

	std::vector<uint8_t> buffer;
	mutable uint64_t pos = 0;
	bool file_open = true;
	Error last_error = OK;

	void _ensure_capacity(size_t p_needed) {
		if (p_needed <= buffer.capacity()) {
			return;
		}
		size_t new_cap = buffer.capacity() > 0 ? buffer.capacity() : 4096U;
		while (new_cap < p_needed) {
			if (new_cap > (SIZE_MAX / 2U)) {
				new_cap = p_needed;
				break;
			}
			new_cap *= 2U;
		}
		buffer.reserve(new_cap);
	}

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
			_ensure_capacity(static_cast<size_t>(end_pos));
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

	void _find_object_property(const Ref<Resource> &p_res, const PropertyInfo &p_prop) {
		if ((p_prop.usage & PROPERTY_USAGE_STORAGE) == 0) {
			return;
		}
		Variant value = p_res->get(p_prop.name);
		if ((p_prop.usage & PROPERTY_USAGE_RESOURCE_NOT_PERSISTENT) == 0) {
			_find_resources(value);
			return;
		}
		NonPersistentKey npk;
		npk.base = p_res;
		npk.property = p_prop.name;
		non_persistent_map[npk] = value;

		Ref<Resource> sres = value;
		if (sres.is_valid()) {
			resource_set.insert(sres);
			saved_resources.push_back(sres);
		} else {
			_find_resources(value);
		}
	}

	void _find_object_resources(const Ref<Resource> &p_res, bool p_main) {
		if (p_res.is_null() || external_resources.has(p_res) || p_res->get_meta(SNAME("_skip_save_"), false)) {
			return;
		}

		if (!p_main && !bundle_resources && !p_res->is_built_in()) {
			if (p_res->get_path() == res_path) {
				ERR_PRINT(vformat("Circular reference to resource being saved found: '%s' will be null next time it's loaded.", local_path));
				return;
			}
			const int idx = static_cast<int>(external_resources.size());
			external_resources[p_res] = idx;
			return;
		}

		if (resource_set.has(p_res)) {
			return;
		}
		resource_set.insert(p_res);

		List<PropertyInfo> property_list;
		p_res->get_property_list(&property_list);
		for (const PropertyInfo &prop : property_list) {
			_find_object_property(p_res, prop);
		}
		saved_resources.push_back(p_res);
	}

	void _find_array_resources(const Array &p_array) {
		_find_resources(p_array.get_typed_script());
		for (const Variant &v : p_array) {
			_find_resources(v);
		}
	}

	void _find_dictionary_resources(const Dictionary &p_dict) {
		_find_resources(p_dict.get_typed_key_script());
		_find_resources(p_dict.get_typed_value_script());
		for (const KeyValue<Variant, Variant> &kv : p_dict) {
			_find_resources(kv.key);
			_find_resources(kv.value);
		}
	}

	void _find_node_path_resources(const NodePath &p_np) {
		for (int i = 0; i < p_np.get_name_count(); i++) {
			_get_string_index(p_np.get_name(i));
		}
		for (int i = 0; i < p_np.get_subname_count(); i++) {
			_get_string_index(p_np.get_subname(i));
		}
	}

	void _find_resources(const Variant &p_variant, bool p_main = false) {
		switch (p_variant.get_type()) {
			case Variant::OBJECT:
				_find_object_resources(p_variant, p_main);
				break;
			case Variant::ARRAY:
				_find_array_resources(p_variant);
				break;
			case Variant::DICTIONARY:
				_find_dictionary_resources(p_variant);
				break;
			case Variant::NODE_PATH:
				_find_node_path_resources(p_variant);
				break;
			default:
				break;
		}
	}

	bool _try_collect_property(const Ref<Resource> &p_res, const Dictionary &p_missing_props, const PropertyInfo &p_prop, Property &r_out) {
		if (skip_editor && p_prop.name.begins_with("__editor")) {
			return false;
		}
		if (p_prop.name == META_PROPERTY_MISSING_RESOURCES) {
			return false;
		}
		const bool has_missing = p_missing_props.has(p_prop.name);
		if ((p_prop.usage & PROPERTY_USAGE_STORAGE) == 0 && !has_missing) {
			return false;
		}

		r_out.name_idx = _get_string_index(p_prop.name);
		if (p_prop.usage & PROPERTY_USAGE_RESOURCE_NOT_PERSISTENT) {
			NonPersistentKey npk{ p_res, p_prop.name };
			r_out.value = non_persistent_map.has(npk) ? non_persistent_map[npk] : Variant();
		} else {
			r_out.value = p_res->get(p_prop.name);
		}

		if (p_prop.type == Variant::OBJECT && has_missing && Ref<Resource>(r_out.value).is_null()) {
			r_out.value = p_missing_props[p_prop.name];
		}

		const bool is_script = p_prop.name == CoreStringName(script);
		Variant default_value = is_script ? Variant() : PropertyUtils::get_property_default_value(p_res.ptr(), p_prop.name);
		if (default_value.get_type() != Variant::NIL && bool(Variant::evaluate(Variant::OP_EQUAL, r_out.value, default_value))) {
			return false;
		}

		r_out.pi = p_prop;
		return true;
	}

	void _collect_resource_properties(const Ref<Resource> &p_res, ResourceData &r_rd) {
		Dictionary missing_props = p_res->get_meta(META_MISSING_RESOURCES, Dictionary());
		List<PropertyInfo> property_list;
		p_res->get_property_list(&property_list);

		for (const PropertyInfo &prop : property_list) {
			Property p;
			if (_try_collect_property(p_res, missing_props, prop, p)) {
				r_rd.properties.push_back(p);
			}
		}
	}

	Error _write_header(const Ref<FileAccess> &r_file, const String &p_path, const Ref<Resource> &p_resource, bool p_compress_resource) const {
		if (!p_compress_resource) {
			static const uint8_t header[4] = { 'R', 'S', 'R', 'C' };
			r_file->store_buffer(header, 4);
		}

		r_file->store_32(big_endian ? 1U : 0U);
		r_file->store_32(0); // 64 bits file, false for now.
		r_file->set_big_endian(big_endian);

		r_file->store_32(GODOT_VERSION_MAJOR);
		r_file->store_32(GODOT_VERSION_MINOR);
		r_file->store_32(GPAK_BINARY_RES_FORMAT_VERSION);

		if (r_file->get_error() != OK && r_file->get_error() != ERR_FILE_EOF) {
			return ERR_CANT_CREATE;
		}

		_save_unicode_string(r_file, _resource_get_class(p_resource));
		r_file->store_64(0); // Offset to import metadata.

		uint32_t format_flags = ResourceFormatSaverBinaryInstance::FORMAT_FLAG_NAMED_SCENE_IDS | ResourceFormatSaverBinaryInstance::FORMAT_FLAG_UIDS;
#ifdef REAL_T_IS_DOUBLE
		format_flags |= ResourceFormatSaverBinaryInstance::FORMAT_FLAG_REAL_T_IS_DOUBLE;
#endif
		String script_class;
		if (!p_resource->is_class("PackedScene")) {
			Ref<Script> s = p_resource->get_script();
			if (s.is_valid()) {
				script_class = s->get_global_name();
			}
			if (!script_class.is_empty()) {
				format_flags |= ResourceFormatSaverBinaryInstance::FORMAT_FLAG_HAS_SCRIPT_CLASS;
			}
		}
		r_file->store_32(format_flags);

		const ResourceUID::ID uid = ResourceSaver::get_resource_id_for_path(p_path, true);
		r_file->store_64(static_cast<uint64_t>(uid));
		if (!script_class.is_empty()) {
			_save_unicode_string(r_file, script_class);
		}

		for (int i = 0; i < ResourceFormatSaverBinaryInstance::RESERVED_FIELDS; i++) {
			r_file->store_32(0); // Reserved.
		}
		return OK;
	}

	void _write_external_resources(const Ref<FileAccess> &r_file) const {
		r_file->store_32(static_cast<uint32_t>(external_resources.size()));
		Vector<Ref<Resource>> save_order;
		save_order.resize(static_cast<int64_t>(external_resources.size()));

		for (const KeyValue<Ref<Resource>, int> &E : external_resources) {
			save_order.write[E.value] = E.key;
		}

		for (int64_t i = 0; i < save_order.size(); i++) {
			_save_unicode_string(r_file, save_order[i]->get_save_class());
			String ext_path = save_order[i]->get_path();
			ext_path = relative_paths ? local_path.path_to_file(ext_path) : ext_path;
			_save_unicode_string(r_file, ext_path);
			const ResourceUID::ID ruid = ResourceSaver::get_resource_id_for_path(save_order[i]->get_path(), false);
			r_file->store_64(static_cast<uint64_t>(ruid));
		}
	}

	void _dedup_scene_unique_ids(HashSet<String> &r_used_unique_ids) {
		for (Ref<Resource> &r : saved_resources) {
			if (!r->is_built_in() || r->get_scene_unique_id().is_empty()) {
				continue;
			}
			if (r_used_unique_ids.has(r->get_scene_unique_id())) {
				r->set_scene_unique_id("");
			} else {
				r_used_unique_ids.insert(r->get_scene_unique_id());
			}
		}
	}

	void _ensure_scene_unique_id(Ref<Resource> &p_res, HashSet<String> &r_used_unique_ids) const {
		if (!p_res->get_scene_unique_id().is_empty()) {
			return;
		}
		String new_id;
		do {
			new_id = _resource_get_class(p_res) + "_" + Resource::generate_scene_unique_id();
		} while (r_used_unique_ids.has(new_id));
		p_res->set_scene_unique_id(new_id);
		r_used_unique_ids.insert(new_id);
	}

	void _write_single_internal_resource(const Ref<FileAccess> &r_file, const String &p_path, Ref<Resource> &r_res, HashSet<String> &r_used_unique_ids) const {
		if (!r_res->is_built_in()) {
			_save_unicode_string(r_file, r_res->get_path());
			return;
		}
		_ensure_scene_unique_id(r_res, r_used_unique_ids);
		_save_unicode_string(r_file, "local://" + r_res->get_scene_unique_id());
		if (takeover_paths) {
			r_res->set_path(p_path + "::" + r_res->get_scene_unique_id(), true);
		}
#ifdef TOOLS_ENABLED
		r_res->set_edited(false);
#endif
	}

	void _write_internal_resources(const Ref<FileAccess> &r_file, const String &p_path, Vector<uint64_t> &r_ofs_pos, HashMap<Ref<Resource>, int> &r_resource_map) {
		r_file->store_32(static_cast<uint32_t>(saved_resources.size()));
		HashSet<String> used_unique_ids;
		_dedup_scene_unique_ids(used_unique_ids);

		int res_index = 0;
		for (Ref<Resource> &r : saved_resources) {
			_write_single_internal_resource(r_file, p_path, r, used_unique_ids);
			r_ofs_pos.push_back(r_file->get_position());
			r_file->store_64(0);
			r_resource_map[r] = res_index++;
		}
	}

	void _write_resource_bodies(const Ref<FileAccess> &r_file, const List<ResourceData> &p_resources, HashMap<Ref<Resource>, int> &r_resource_map, const Vector<uint64_t> &p_ofs_pos) {
		Vector<uint64_t> ofs_table;
		for (const ResourceData &rd : p_resources) {
			ofs_table.push_back(r_file->get_position());
			_save_unicode_string(r_file, rd.type);
			r_file->store_32(static_cast<uint32_t>(rd.properties.size()));

			for (const Property &p : rd.properties) {
				r_file->store_32(static_cast<uint32_t>(p.name_idx));
				ResourceFormatSaverBinaryInstance::write_variant(r_file, p.value, r_resource_map, external_resources, string_map, p.pi);
			}
		}

		for (int64_t i = 0; i < ofs_table.size(); i++) {
			r_file->seek(p_ofs_pos[i]);
			r_file->store_64(ofs_table[i]);
		}
	}

	static Error _wrap_rscc_zstd(const std::vector<uint8_t> &p_raw, std::vector<uint8_t> &r_out) {
		if (p_raw.size() > static_cast<size_t>(UINT32_MAX)) {
			return ERR_OUT_OF_MEMORY;
		}

		Ref<GrowableMemoryFileAccess> cf;
		cf.instantiate();

		const uint32_t raw_size = static_cast<uint32_t>(p_raw.size());
		static const uint8_t rscc_magic[4] = { 'R', 'S', 'C', 'C' };
		cf->store_buffer(rscc_magic, 4);
		cf->store_32(static_cast<uint32_t>(Compression::MODE_ZSTD));
		cf->store_32(GPAK_RSCC_BLOCK_SIZE);
		cf->store_32(raw_size);

		const uint32_t block_count = (raw_size / GPAK_RSCC_BLOCK_SIZE) + 1U;
		for (uint32_t i = 0; i < block_count; i++) {
			cf->store_32(0);
		}

		const uint32_t last_block_size = raw_size % GPAK_RSCC_BLOCK_SIZE;
		const int64_t max_cblock = Compression::get_max_compressed_buffer_size(
				static_cast<int64_t>(block_count == 1U ? last_block_size : GPAK_RSCC_BLOCK_SIZE),
				Compression::MODE_ZSTD);
		if (max_cblock < 0) {
			return ERR_CANT_CREATE;
		}

		std::vector<uint8_t> temp_cblock(static_cast<size_t>(max_cblock));
		std::vector<uint32_t> block_sizes;
		block_sizes.reserve(block_count);

		for (uint32_t i = 0; i < block_count; i++) {
			const uint32_t bl = (i == block_count - 1U) ? last_block_size : GPAK_RSCC_BLOCK_SIZE;
			const uint8_t *bp = (bl > 0) ? (p_raw.data() + static_cast<size_t>(i) * GPAK_RSCC_BLOCK_SIZE) : p_raw.data();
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

		const Error hdr_err = _write_header(f, p_path, p_resource, compress_resource);
		if (hdr_err != OK) {
			return hdr_err;
		}

		List<ResourceData> resources;
		for (const Ref<Resource> &E : saved_resources) {
			ResourceData &rd = resources.push_back(ResourceData())->get();
			rd.type = _resource_get_class(E);
			_collect_resource_properties(E, rd);
		}

		f->store_32(static_cast<uint32_t>(strings.size()));
		for (int64_t i = 0; i < strings.size(); i++) {
			_save_unicode_string(f, strings[i]);
		}

		_write_external_resources(f);

		Vector<uint64_t> ofs_pos;
		HashMap<Ref<Resource>, int> resource_map;
		_write_internal_resources(f, p_path, ofs_pos, resource_map);
		_write_resource_bodies(f, resources, resource_map, ofs_pos);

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

} // namespace

Error gpak_serialize_resource_binary_to_memory(const String &p_path, const Ref<Resource> &p_resource, uint32_t p_flags, std::vector<uint8_t> &r_out) {
	if (p_resource.is_null()) {
		return ERR_INVALID_PARAMETER;
	}
	InMemoryResourceBinarySaver saver;
	return saver.save(p_path, p_resource, p_flags, r_out);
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
	uint64_t expected_session = 0;
	{
		MutexLock lock(mutex);
		if (!opened) {
			return ERR_UNCONFIGURED;
		}
		if (sticky_error != OK) {
			return sticky_error;
		}
		prefix_snapshot = mount_prefix;
		expected_session = session_id;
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
	const Error save_err = gpak_serialize_resource_binary_to_memory(effective_path, p_resource, p_saver_flags, serialized);

	if (change_path) {
		p_resource->set_path(old_path);
	}

	if (save_err != OK) {
		return save_err;
	}

	return _add_raw_bytes(p_virtual_path, serialized.data(), static_cast<uint64_t>(serialized.size()), p_mode, true, expected_session);
}
