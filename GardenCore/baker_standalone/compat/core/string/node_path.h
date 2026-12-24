/**************************************************************************/
/*  node_path.h                                                           */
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

#include "core/string/string_name.h"
#include "core/string/ustring.h"

#include <string>
#include <vector>

class NodePath {
	std::vector<StringName> names;
	std::vector<StringName> subnames;
	bool absolute = false;

public:
	NodePath() = default;
	explicit NodePath(const String &p_path) {
		const std::string &s = p_path.std_string();
		if (s.empty()) {
			return;
		}
		size_t pos = 0;
		if (s[pos] == '/') {
			absolute = true;
			pos++;
		}
		size_t start = pos;
		bool in_subname = false;
		while (pos <= s.size()) {
			const bool at_end = (pos == s.size());
			const char c = at_end ? '\0' : s[pos];
			if (at_end || c == ':' || (!in_subname && c == '/')) {
				if (pos > start) {
					const String seg(s.substr(start, pos - start));
					if (in_subname) {
						subnames.emplace_back(seg);
					} else {
						names.emplace_back(seg);
					}
				}
				if (c == ':') {
					in_subname = true;
				}
				start = pos + 1;
			}
			pos++;
		}
	}

	int get_name_count() const { return static_cast<int>(names.size()); }
	int get_subname_count() const { return static_cast<int>(subnames.size()); }
	bool is_absolute() const { return absolute; }

	StringName get_name(int p_idx) const { return names[static_cast<size_t>(p_idx)]; }
	StringName get_subname(int p_idx) const { return subnames[static_cast<size_t>(p_idx)]; }

	bool operator==(const NodePath &p_o) const {
		return absolute == p_o.absolute && names == p_o.names && subnames == p_o.subnames;
	}
};
