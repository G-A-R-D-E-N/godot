/**************************************************************************/
/*  packed_scene_instantiate_helpers.h                                    */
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

#include "core/extension/gdextension_manager.h"
#include "core/io/missing_resource.h"
#include "core/io/resource.h"
#include "core/object/object.h"
#include "core/string/string_name.h"
#include "core/templates/local_vector.h"
#include "core/templates/pair.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"
#include "scene/main/node.h"

namespace PackedSceneInstantiateHelpers {

struct MetaKeyCache {
	static constexpr int CACHE_SIZE = 16;
	static constexpr int CACHE_MASK = CACHE_SIZE - 1;

	struct Entry {
		int name_idx = -1;
		bool is_meta = false;
		StringName meta_key;
	};

	Entry entries[CACHE_SIZE];
	int8_t extensions_state = -1;

	_FORCE_INLINE_ bool _has_loaded_extensions() {
		if (unlikely(extensions_state < 0)) {
			GDExtensionManager *mgr = GDExtensionManager::get_singleton();
			extensions_state = (mgr && !mgr->get_loaded_extensions().is_empty()) ? 1 : 0;
		}
		return extensions_state != 0;
	}

	_FORCE_INLINE_ bool try_apply_metadata(Node *p_node, int p_name_idx, const StringName &p_prop_name, const Variant &p_value, bool p_is_editor) {
		if (p_is_editor || p_node->get_script_instance() != nullptr) {
			return false;
		}
		Entry &entry = entries[p_name_idx & CACHE_MASK];
		if (entry.name_idx != p_name_idx) {
			entry.name_idx = p_name_idx;
			const String prop_str = p_prop_name.string();
			if (prop_str.begins_with("metadata/")) {
				entry.is_meta = true;
				entry.meta_key = StringName(prop_str.substr(9));
			} else {
				entry.is_meta = false;
				entry.meta_key = StringName();
			}
		}
		if (!entry.is_meta || _has_loaded_extensions()) {
			return false;
		}
		p_node->set_meta(entry.meta_key, p_value);
		return true;
	}
};

_FORCE_INLINE_ Resource *get_local_to_scene_resource(const Variant &p_value) {
	Object *obj = p_value.get_validated_object();
	Resource *res = Object::cast_to<Resource>(obj);
	return (res && res->is_local_to_scene()) ? res : nullptr;
}

_FORCE_INLINE_ bool try_record_missing_resource(const Variant &p_value, const StringName &p_name, LocalVector<Pair<StringName, Variant>> &r_missing) {
	Object *obj = p_value.get_validated_object();
	if (Object::cast_to<MissingResource>(obj) != nullptr) {
		r_missing.push_back(Pair<StringName, Variant>(p_name, p_value));
		return true;
	}
	return false;
}

_FORCE_INLINE_ void apply_missing_resource_meta(Node *p_node, const LocalVector<Pair<StringName, Variant>> &p_missing, const StringName &p_meta_name) {
	if (p_missing.is_empty()) {
		return;
	}
	Dictionary dict;
	for (const Pair<StringName, Variant> &entry : p_missing) {
		dict[entry.first] = entry.second;
	}
	p_node->set_meta(p_meta_name, dict);
}

} // namespace PackedSceneInstantiateHelpers
