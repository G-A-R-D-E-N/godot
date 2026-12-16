/**************************************************************************/
/*  baker_rsrc_writer.h                                                   */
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

#include "core/string/ustring.h"
#include "core/variant/variant.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace GardenBaker {

struct RsrcRef {
	enum Kind : uint8_t {
		EMPTY = 0,
		INTERNAL = 1,
		EXTERNAL = 2,
	};

	Kind kind = EMPTY;
	int32_t index = -1;

	static RsrcRef empty() { return RsrcRef{ EMPTY, -1 }; }
	static RsrcRef internal(int32_t p_index) { return RsrcRef{ INTERNAL, p_index }; }
	static RsrcRef external(int32_t p_index) { return RsrcRef{ EXTERNAL, p_index }; }
};

struct RsrcValue {
	enum Kind : uint8_t {
		VARIANT = 0,
		REF = 1,
		ARRAY = 2,
		DICT = 3,
	};

	Kind kind = VARIANT;
	Variant variant;
	RsrcRef ref;
	std::vector<RsrcValue> array_items;
	std::vector<std::pair<RsrcValue, RsrcValue>> dict_items;

	static RsrcValue from_variant(const Variant &p_var) {
		RsrcValue v;
		v.kind = VARIANT;
		v.variant = p_var;
		return v;
	}

	static RsrcValue from_ref(const RsrcRef &p_ref) {
		RsrcValue v;
		v.kind = REF;
		v.ref = p_ref;
		return v;
	}

	static RsrcValue make_array() {
		RsrcValue v;
		v.kind = ARRAY;
		return v;
	}

	static RsrcValue make_dict() {
		RsrcValue v;
		v.kind = DICT;
		return v;
	}

	void push_array(RsrcValue &&p_item) {
		array_items.push_back(std::move(p_item));
	}

	void push_dict(const String &p_key, RsrcValue &&p_val) {
		dict_items.emplace_back(from_variant(p_key), std::move(p_val));
	}
};

struct RsrcExtResource {
	String type;
	String path;
	int64_t uid = -1;
};

struct RsrcIntResource {
	String local_id;
	String type;
	std::vector<std::pair<String, RsrcValue>> properties;

	void add_property(const String &p_name, RsrcValue &&p_value) {
		properties.emplace_back(p_name, std::move(p_value));
	}
};

struct RsrcDocument {
	String main_type = "PackedScene";
	int64_t uid = -1;
	bool compress_resource = false;
	std::vector<RsrcExtResource> ext_resources;
	std::vector<RsrcIntResource> int_resources;

	int32_t add_ext_resource(const String &p_type, const String &p_path, int64_t p_uid = -1);
	int32_t add_int_resource(const String &p_local_id, const String &p_type);
};

// Pure off-main-thread Godot binary RSRC v6 serializer.
// Never touches Object, Resource, RenderingServer, PhysicsServer, or SceneTree.
bool serialize_rsrc_document(const RsrcDocument &p_doc, std::vector<uint8_t> &r_out, String &r_error);

} // namespace GardenBaker
