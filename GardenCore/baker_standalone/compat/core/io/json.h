/**************************************************************************/
/*  json.h                                                                */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/**************************************************************************/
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

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace GardenJsonCompat {

struct StringifyOpts {
	std::string indent;
	bool sort_keys = true;
	bool full_precision = false;
};

inline void append_escaped_string(std::string &r_out, const std::string &p_str) {
	r_out.push_back('"');
	for (unsigned char c : p_str) {
		switch (c) {
			case '"':
				r_out.append("\\\"");
				break;
			case '\\':
				r_out.append("\\\\");
				break;
			case '\b':
				r_out.append("\\b");
				break;
			case '\f':
				r_out.append("\\f");
				break;
			case '\n':
				r_out.append("\\n");
				break;
			case '\r':
				r_out.append("\\r");
				break;
			case '\t':
				r_out.append("\\t");
				break;
			default:
				if (c < 0x20u) {
					char hex[7];
					std::snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned int>(c));
					r_out.append(hex);
				} else {
					r_out.push_back(static_cast<char>(c));
				}
				break;
		}
	}
	r_out.push_back('"');
}

inline void append_indent(std::string &r_out, const std::string &p_indent, int p_depth) {
	for (int i = 0; i < p_depth; i++) {
		r_out.append(p_indent);
	}
}

inline void append_double(std::string &r_out, double p_val, bool p_full_precision) {
	if (!std::isfinite(p_val)) {
		r_out.append("null");
		return;
	}
	if (p_full_precision) {
		r_out.append(String::num_scientific(p_val).std_string());
		return;
	}
	char buf[64];
	std::snprintf(buf, sizeof(buf), "%.15g", p_val);
	for (char &c : buf) {
		if (c == '\0') {
			break;
		}
		if (c == ',') {
			c = '.';
		}
	}
	r_out.append(buf);
}

inline void stringify_variant(const Variant &p_val, const StringifyOpts &p_opts, int p_depth, std::string &r_out);

inline void stringify_array(const Array &p_arr, const StringifyOpts &p_opts, int p_depth, std::string &r_out) {
	if (p_arr.is_empty()) {
		r_out.append("[]");
		return;
	}
	const bool pretty = !p_opts.indent.empty();
	r_out.push_back('[');
	if (pretty) {
		r_out.push_back('\n');
	}
	const int64_t n = p_arr.size();
	for (int64_t i = 0; i < n; i++) {
		if (pretty) {
			append_indent(r_out, p_opts.indent, p_depth + 1);
		}
		stringify_variant(p_arr[i], p_opts, p_depth + 1, r_out);
		if (i + 1 < n) {
			r_out.push_back(',');
		}
		if (pretty) {
			r_out.push_back('\n');
		}
	}
	if (pretty) {
		append_indent(r_out, p_opts.indent, p_depth);
	}
	r_out.push_back(']');
}

inline void stringify_dict(const Dictionary &p_dict, const StringifyOpts &p_opts, int p_depth, std::string &r_out) {
	if (p_dict.is_empty()) {
		r_out.append("{}");
		return;
	}
	Array raw_keys = p_dict.keys();
	std::vector<std::string> keys;
	keys.reserve(static_cast<size_t>(raw_keys.size()));
	for (int64_t i = 0; i < raw_keys.size(); i++) {
		keys.push_back(String(raw_keys[i]).std_string());
	}
	if (p_opts.sort_keys) {
		std::sort(keys.begin(), keys.end());
	}
	const bool pretty = !p_opts.indent.empty();
	r_out.push_back('{');
	if (pretty) {
		r_out.push_back('\n');
	}
	for (size_t i = 0; i < keys.size(); i++) {
		if (pretty) {
			append_indent(r_out, p_opts.indent, p_depth + 1);
		}
		append_escaped_string(r_out, keys[i]);
		r_out.append(pretty ? ": " : ":");
		stringify_variant(p_dict.get(String::utf8(keys[i].c_str())), p_opts, p_depth + 1, r_out);
		if (i + 1 < keys.size()) {
			r_out.push_back(',');
		}
		if (pretty) {
			r_out.push_back('\n');
		}
	}
	if (pretty) {
		append_indent(r_out, p_opts.indent, p_depth);
	}
	r_out.push_back('}');
}

inline void stringify_variant(const Variant &p_val, const StringifyOpts &p_opts, int p_depth, std::string &r_out) {
	if (p_depth > 1024) {
		r_out.append("null");
		return;
	}
	switch (p_val.get_type()) {
		case Variant::NIL:
			r_out.append("null");
			break;
		case Variant::BOOL:
			r_out.append(bool(p_val) ? "true" : "false");
			break;
		case Variant::INT:
			r_out.append(std::to_string(int64_t(p_val)));
			break;
		case Variant::FLOAT:
			append_double(r_out, double(p_val), p_opts.full_precision);
			break;
		case Variant::STRING:
		case Variant::STRING_NAME:
			append_escaped_string(r_out, String(p_val).std_string());
			break;
		case Variant::ARRAY:
			stringify_array(Array(p_val), p_opts, p_depth, r_out);
			break;
		case Variant::DICTIONARY:
			stringify_dict(Dictionary(p_val), p_opts, p_depth, r_out);
			break;
		default:
			append_escaped_string(r_out, String(p_val).std_string());
			break;
	}
}

} // namespace GardenJsonCompat

class JSON {
public:
	static String stringify(
			const Variant &p_data,
			const String &p_indent = "",
			bool p_sort_keys = true,
			bool p_full_precision = false) {
		GardenJsonCompat::StringifyOpts opts{ p_indent.std_string(), p_sort_keys, p_full_precision };
		std::string out;
		GardenJsonCompat::stringify_variant(p_data, opts, 0, out);
		return String(std::move(out));
	}
};
