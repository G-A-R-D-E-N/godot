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
#include "GardenCore/gpak/gpak_format.h"
#include "core/io/missing_resource.h"
#include "core/io/resource_format_binary.h"
#include "core/io/resource_saver.h"
#include "core/object/script_language.h"
#include "core/version.h"
#include "scene/property_utils.h"

namespace {

static constexpr uint32_t GPAK_BINARY_RES_FORMAT_VERSION = 6; // Matches FORMAT_VERSION in core/io/resource_format_binary.cpp.
static constexpr uint32_t GPAK_RSCC_BLOCK_SIZE = 256U * 1024U;
static constexpr uint64_t GPAK_MAX_EXPANDED_CONTAINER_WORK = 1ULL << 20;
static constexpr uint32_t GPAK_MAX_CONTAINER_DEPTH = 128U;
static constexpr uint32_t GPAK_UNSUPPORTED_SAVER_FLAGS =
		ResourceSaver::FLAG_BUNDLE_RESOURCES | ResourceSaver::FLAG_REPLACE_SUBRESOURCE_PATHS | ResourceSaver::FLAG_CHANGE_PATH;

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

	virtual Error open_internal(const String &p_path, int p_mode_flags) override { return ERR_UNAVAILABLE; }
	virtual bool is_open() const override { return file_open; }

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

	virtual uint64_t get_position() const override { return pos; }
	virtual uint64_t get_length() const override { return static_cast<uint64_t>(buffer.size()); }
	virtual bool eof_reached() const override { return pos >= static_cast<uint64_t>(buffer.size()); }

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

	virtual Error get_error() const override { return last_error; }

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

	virtual void close() override { file_open = false; }
	virtual bool file_exists(const String &p_name) override { return false; }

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
	bool skip_editor = false;
	bool big_endian = false;
	Error discovery_error = OK;
	uint64_t expanded_work = 0;
	uint32_t container_depth = 0;

	HashSet<Ref<Resource>> resource_set;
	HashSet<Ref<Resource>> active_resources;
	HashSet<const void *> active_containers;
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

	List<ResourceData> captured_resources;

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

	bool _try_capture_property(const Ref<Resource> &p_res, const Dictionary &p_missing_props, const PropertyInfo &p_prop, Property &r_out) {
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

		r_out.value = p_res->get(p_prop.name);
		if (p_prop.type == Variant::OBJECT && has_missing && Ref<Resource>(r_out.value).is_null()) {
			r_out.value = p_missing_props[p_prop.name];
		}

		const bool is_script = p_prop.name == CoreStringName(script);
		Variant default_value = is_script ? Variant() : PropertyUtils::get_property_default_value(p_res.ptr(), p_prop.name);
		if (default_value.get_type() != Variant::NIL && bool(Variant::evaluate(Variant::OP_EQUAL, r_out.value, default_value))) {
			return false;
		}

		r_out.name_idx = _get_string_index(p_prop.name);
		r_out.pi = p_prop;
		return true;
	}

	void _find_object_resources(const Ref<Resource> &p_res, bool p_main) {
		if (discovery_error != OK || p_res.is_null() || external_resources.has(p_res) || p_res->get_meta(SNAME("_skip_save_"), false)) {
			return;
		}

		if (!p_main && !p_res->is_built_in()) {
			if (p_res->get_path() == res_path) {
				ERR_PRINT(vformat("Circular reference to resource being saved found: '%s' will be null next time it's loaded.", local_path));
				return;
			}
			const int idx = static_cast<int>(external_resources.size());
			external_resources[p_res] = idx;
			return;
		}

		if (active_resources.has(p_res)) {
			discovery_error = ERR_CYCLIC_LINK;
			return;
		}
		if (resource_set.has(p_res)) {
			return;
		}
		active_resources.insert(p_res);
		resource_set.insert(p_res);

		ResourceData rd;
		rd.type = _resource_get_class(p_res);
		Dictionary missing_props = p_res->get_meta(META_MISSING_RESOURCES, Dictionary());
		List<PropertyInfo> property_list;
		p_res->get_property_list(&property_list);

		// Capture each stored property once and snapshot mutable containers so write_variant never sees later mutations.
		for (const PropertyInfo &prop : property_list) {
			Property p;
			if (_try_capture_property(p_res, missing_props, prop, p)) {
				rd.properties.push_back(p);
			}
		}

		for (Property &p : rd.properties) {
			_snapshot_and_discover(p.value, false);
			if (discovery_error != OK) {
				active_resources.erase(p_res);
				return;
			}
		}

		active_resources.erase(p_res);
		saved_resources.push_back(p_res);
		captured_resources.push_back(std::move(rd));
	}

	bool _charge_container_work() {
		expanded_work++;
		if (expanded_work > GPAK_MAX_EXPANDED_CONTAINER_WORK) {
			discovery_error = ERR_OUT_OF_MEMORY;
			return false;
		}
		return true;
	}

	void _snapshot_array(Variant &r_variant) {
		const Array src = r_variant;
		const void *cid = src.id();
		if (active_containers.has(cid)) {
			discovery_error = ERR_CYCLIC_LINK;
			return;
		}
		if (container_depth >= GPAK_MAX_CONTAINER_DEPTH || !_charge_container_work()) {
			discovery_error = ERR_OUT_OF_MEMORY;
			return;
		}

		active_containers.insert(cid);
		container_depth++;

		Variant typed_script = src.get_typed_script();
		_snapshot_and_discover(typed_script, false);

		Array copy;
		if (src.is_typed()) {
			copy.set_typed(src.get_typed_builtin(), src.get_typed_class_name(), src.get_typed_script());
		}
		copy.resize(src.size());
		for (int i = 0; i < src.size() && discovery_error == OK; i++) {
			if (!_charge_container_work()) {
				break;
			}
			Variant elem = src[i];
			_snapshot_and_discover(elem, false);
			copy[i] = elem;
		}

		container_depth--;
		active_containers.erase(cid);
		if (discovery_error == OK) {
			r_variant = copy;
		}
	}

	void _snapshot_dictionary(Variant &r_variant) {
		const Dictionary src = r_variant;
		const void *cid = src.id();
		if (active_containers.has(cid)) {
			discovery_error = ERR_CYCLIC_LINK;
			return;
		}
		if (container_depth >= GPAK_MAX_CONTAINER_DEPTH || !_charge_container_work()) {
			discovery_error = ERR_OUT_OF_MEMORY;
			return;
		}

		active_containers.insert(cid);
		container_depth++;

		Variant key_script = src.get_typed_key_script();
		Variant val_script = src.get_typed_value_script();
		_snapshot_and_discover(key_script, false);
		_snapshot_and_discover(val_script, false);

		Dictionary copy;
		if (src.is_typed()) {
			copy.set_typed(src.get_typed_key_builtin(), src.get_typed_key_class_name(), src.get_typed_key_script(),
					src.get_typed_value_builtin(), src.get_typed_value_class_name(), src.get_typed_value_script());
		}
		for (const KeyValue<Variant, Variant> &kv : src) {
			if (discovery_error != OK || !_charge_container_work()) {
				break;
			}
			Variant k = kv.key;
			Variant v = kv.value;
			_snapshot_and_discover(k, false);
			_snapshot_and_discover(v, false);
			if (discovery_error == OK) {
				copy[k] = v;
			}
		}

		container_depth--;
		active_containers.erase(cid);
		if (discovery_error == OK) {
			r_variant = copy;
		}
	}

	void _find_node_path_resources(const NodePath &p_np) {
		if (p_np.get_name_count() > 0xFFFF || p_np.get_subname_count() > 0x7FFF) {
			discovery_error = ERR_INVALID_DATA;
			return;
		}
		for (int i = 0; i < p_np.get_name_count(); i++) {
			_get_string_index(p_np.get_name(i));
		}
		for (int i = 0; i < p_np.get_subname_count(); i++) {
			_get_string_index(p_np.get_subname(i));
		}
	}

	void _snapshot_and_discover(Variant &r_variant, bool p_main) {
		if (discovery_error != OK) {
			return;
		}
		switch (r_variant.get_type()) {
			case Variant::OBJECT:
				_find_object_resources(r_variant, p_main);
				break;
			case Variant::ARRAY:
				_snapshot_array(r_variant);
				break;
			case Variant::DICTIONARY:
				_snapshot_dictionary(r_variant);
				break;
			case Variant::NODE_PATH:
				_find_node_path_resources(r_variant);
				break;
			default:
				break;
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

	// Keep all generated scene IDs in serializer-local state so concurrent add_resource never mutates live Resources.
	String _resolve_local_scene_id(const Ref<Resource> &p_res, HashSet<String> &r_used_unique_ids) const {
		const String existing = p_res->get_scene_unique_id();
		if (!existing.is_empty() && !r_used_unique_ids.has(existing)) {
			r_used_unique_ids.insert(existing);
			return existing;
		}
		String new_id;
		do {
			new_id = _resource_get_class(p_res) + "_" + Resource::generate_scene_unique_id();
		} while (r_used_unique_ids.has(new_id));
		r_used_unique_ids.insert(new_id);
		return new_id;
	}

	void _write_internal_resources(const Ref<FileAccess> &r_file, Vector<uint64_t> &r_ofs_pos, HashMap<Ref<Resource>, int> &r_resource_map) const {
		r_file->store_32(static_cast<uint32_t>(saved_resources.size()));
		HashSet<String> used_unique_ids;

		int res_index = 0;
		for (const Ref<Resource> &r : saved_resources) {
			if (r->is_built_in()) {
				const String local_id = _resolve_local_scene_id(r, used_unique_ids);
				_save_unicode_string(r_file, "local://" + local_id);
			} else {
				_save_unicode_string(r_file, r->get_path());
			}
			r_ofs_pos.push_back(r_file->get_position());
			r_file->store_64(0);
			r_resource_map[r] = res_index++;
		}
	}

	void _write_resource_bodies(const Ref<FileAccess> &r_file, HashMap<Ref<Resource>, int> &r_resource_map, const Vector<uint64_t> &p_ofs_pos) {
		Vector<uint64_t> ofs_table;
		for (const ResourceData &rd : captured_resources) {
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
		if ((p_flags & GPAK_UNSUPPORTED_SAVER_FLAGS) != 0) {
			return ERR_UNAVAILABLE;
		}

		Resource::seed_scene_unique_id(p_path.hash());

		Ref<GrowableMemoryFileAccess> mem_file;
		mem_file.instantiate();
		Ref<FileAccess> f = mem_file;

		relative_paths = (p_flags & ResourceSaver::FLAG_RELATIVE_PATHS) != 0;
		skip_editor = (p_flags & ResourceSaver::FLAG_OMIT_EDITOR_PROPERTIES) != 0;
		big_endian = (p_flags & ResourceSaver::FLAG_SAVE_BIG_ENDIAN) != 0;
		const bool compress_resource = (p_flags & ResourceSaver::FLAG_COMPRESS) != 0;

		local_path = p_path.get_base_dir();
		res_path = ProjectSettings::get_singleton() ? ProjectSettings::get_singleton()->localize_path(p_path) : p_path;

		Variant root_var = p_resource;
		_snapshot_and_discover(root_var, true);
		if (discovery_error != OK) {
			return discovery_error;
		}
		if (saved_resources.is_empty() || saved_resources.back()->get() != p_resource) {
			return ERR_INVALID_PARAMETER;
		}

		const Error hdr_err = _write_header(f, p_path, p_resource, compress_resource);
		if (hdr_err != OK) {
			return hdr_err;
		}

		f->store_32(static_cast<uint32_t>(strings.size()));
		for (int64_t i = 0; i < strings.size(); i++) {
			_save_unicode_string(f, strings[i]);
		}

		_write_external_resources(f);

		Vector<uint64_t> ofs_pos;
		HashMap<Ref<Resource>, int> resource_map;
		_write_internal_resources(f, ofs_pos, resource_map);
		_write_resource_bodies(f, resource_map, ofs_pos);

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
