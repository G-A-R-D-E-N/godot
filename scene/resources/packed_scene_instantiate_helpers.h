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

#ifndef _3D_DISABLED
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/node_3d.h"
#ifndef PHYSICS_3D_DISABLED
#include "scene/3d/physics/collision_object_3d.h"
#include "scene/3d/physics/collision_shape_3d.h"
#endif
#endif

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

_FORCE_INLINE_ Array prepare_typed_array(Node *p_node, const StringName &p_prop_name, const Variant &p_value) {
	Array set_array = p_value;
	bool is_get_valid = false;
	Variant get_value = p_node->get(p_prop_name, &is_get_valid);
	if (is_get_valid && get_value.get_type() == Variant::ARRAY) {
		Array get_array = get_value;
		set_array = set_array.is_same_typed(get_array) ? set_array.duplicate() : Array(set_array, get_array.get_element_type());
	}
	return set_array;
}

_FORCE_INLINE_ Dictionary prepare_typed_dictionary(Node *p_node, const StringName &p_prop_name, const Variant &p_value) {
	Dictionary set_dict = p_value;
	bool is_get_valid = false;
	Variant get_value = p_node->get(p_prop_name, &is_get_valid);
	if (is_get_valid && get_value.get_type() == Variant::DICTIONARY) {
		Dictionary get_dict = get_value;
		set_dict = set_dict.is_same_typed(get_dict) ? set_dict.duplicate() : Dictionary(set_dict, get_dict.get_key_type(), get_dict.get_value_type());
	}
	return set_dict;
}

template <typename NodeDataT>
_FORCE_INLINE_ void count_direct_children(const NodeDataT *p_nd, int p_nc, uint32_t p_flag_is_path, uint32_t *r_counts) {
	memset(r_counts, 0, sizeof(uint32_t) * p_nc);
	for (int i = 1; i < p_nc; i++) {
		const int p = p_nd[i].parent;
		if (!(p & p_flag_is_path) && p >= 0 && p < p_nc) {
			r_counts[p]++;
		}
	}
}

#ifndef _3D_DISABLED
#ifndef PHYSICS_3D_DISABLED
_FORCE_INLINE_ bool try_set_common_3d_physics_property(Node *p_node, const StringName &p_prop_name, const Variant &p_value, Variant::Type p_vt) {
	static const StringName sn_shape = SNAME("shape");
	static const StringName sn_col_layer = SNAME("collision_layer");
	static const StringName sn_col_mask = SNAME("collision_mask");
	if (p_prop_name == sn_shape && (p_vt == Variant::OBJECT || p_vt == Variant::NIL)) {
		if (CollisionShape3D *cs = Object::cast_to<CollisionShape3D>(p_node)) {
			Object *obj = p_vt == Variant::OBJECT ? p_value.get_validated_object() : nullptr;
			if (!obj) {
				cs->set_shape(Ref<Shape3D>());
				return true;
			}
			if (Shape3D *shape = Object::cast_to<Shape3D>(obj)) {
				cs->set_shape(Ref<Shape3D>(shape));
				return true;
			}
		}
		return false;
	}
	if (p_vt != Variant::INT) {
		return false;
	}
	if (p_prop_name == sn_col_layer) {
		if (CollisionObject3D *co = Object::cast_to<CollisionObject3D>(p_node)) {
			co->set_collision_layer((uint32_t)p_value.operator int64_t());
			return true;
		}
	} else if (p_prop_name == sn_col_mask) {
		if (CollisionObject3D *co = Object::cast_to<CollisionObject3D>(p_node)) {
			co->set_collision_mask((uint32_t)p_value.operator int64_t());
			return true;
		}
	}
	return false;
}
#endif

_FORCE_INLINE_ bool try_set_common_3d_geometry_property(Node *p_node, const StringName &p_prop_name, const Variant &p_value, Variant::Type p_vt) {
	static const StringName sn_vis_end = SNAME("visibility_range_end");
	static const StringName sn_vis_end_margin = SNAME("visibility_range_end_margin");
	static const StringName sn_vis_begin = SNAME("visibility_range_begin");
	static const StringName sn_vis_begin_margin = SNAME("visibility_range_begin_margin");
	static const StringName sn_vis_fade = SNAME("visibility_range_fade_mode");
	static const StringName sn_cast_shadow = SNAME("cast_shadow");
	GeometryInstance3D *gi = Object::cast_to<GeometryInstance3D>(p_node);
	if (!gi) {
		return false;
	}
	if (p_vt == Variant::FLOAT || p_vt == Variant::INT) {
		if (p_prop_name == sn_vis_end) {
			gi->set_visibility_range_end((float)p_value.operator double());
			return true;
		}
		if (p_prop_name == sn_vis_end_margin) {
			gi->set_visibility_range_end_margin((float)p_value.operator double());
			return true;
		}
		if (p_prop_name == sn_vis_begin) {
			gi->set_visibility_range_begin((float)p_value.operator double());
			return true;
		}
		if (p_prop_name == sn_vis_begin_margin) {
			gi->set_visibility_range_begin_margin((float)p_value.operator double());
			return true;
		}
	}
	if (p_vt == Variant::INT) {
		if (p_prop_name == sn_vis_fade) {
			gi->set_visibility_range_fade_mode((GeometryInstance3D::VisibilityRangeFadeMode)p_value.operator int64_t());
			return true;
		}
		if (p_prop_name == sn_cast_shadow) {
			gi->set_cast_shadows_setting((GeometryInstance3D::ShadowCastingSetting)p_value.operator int64_t());
			return true;
		}
	}
	return false;
}

_FORCE_INLINE_ bool try_set_common_3d_property(Node *p_node, const StringName &p_prop_name, const Variant &p_value) {
	static const StringName sn_transform = SNAME("transform");
	static const StringName sn_mesh = SNAME("mesh");
	static const StringName sn_layers = SNAME("layers");
	const Variant::Type vt = p_value.get_type();
	if (p_prop_name == sn_transform && vt == Variant::TRANSFORM3D) {
		if (Node3D *n3d = Object::cast_to<Node3D>(p_node)) {
			n3d->set_transform(p_value.operator Transform3D());
			return true;
		}
		return false;
	}
	if (p_prop_name == sn_mesh && (vt == Variant::OBJECT || vt == Variant::NIL)) {
		if (MeshInstance3D *mi = Object::cast_to<MeshInstance3D>(p_node)) {
			Object *obj = vt == Variant::OBJECT ? p_value.get_validated_object() : nullptr;
			if (!obj) {
				mi->set_mesh(Ref<Mesh>());
				return true;
			}
			if (Mesh *mesh = Object::cast_to<Mesh>(obj)) {
				mi->set_mesh(Ref<Mesh>(mesh));
				return true;
			}
		}
		return false;
	}
	if (p_prop_name == sn_layers && vt == Variant::INT) {
		if (VisualInstance3D *vi = Object::cast_to<VisualInstance3D>(p_node)) {
			vi->set_layer_mask((uint32_t)p_value.operator int64_t());
			return true;
		}
		return false;
	}
	if (try_set_common_3d_geometry_property(p_node, p_prop_name, p_value, vt)) {
		return true;
	}
#ifndef PHYSICS_3D_DISABLED
	return try_set_common_3d_physics_property(p_node, p_prop_name, p_value, vt);
#else
	return false;
#endif
}
#endif

} // namespace PackedSceneInstantiateHelpers
