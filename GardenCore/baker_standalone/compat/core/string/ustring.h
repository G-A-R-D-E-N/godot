/**************************************************************************/
/*  ustring.h                                                             */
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

#include "core/templates/vector.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>

class CharString {
	std::string data;

public:
	CharString() = default;
	explicit CharString(std::string p_s) :
			data(std::move(p_s)) {}

	const char *get_data() const { return data.c_str(); }
	int length() const { return static_cast<int>(data.size()); }
	int size() const { return static_cast<int>(data.size() + 1); }
	bool is_empty() const { return data.empty(); }
};

class Char16String {
	std::u16string data;

public:
	Char16String() = default;
	explicit Char16String(std::u16string p_s) :
			data(std::move(p_s)) {}

	const char16_t *get_data() const { return data.c_str(); }
	int length() const { return static_cast<int>(data.size()); }
	int size() const { return static_cast<int>(data.size() + 1); }
	bool is_empty() const { return data.empty(); }
};

class String {
	std::string data;

public:
	String() = default;
	String(const char *p_str) :
			data(p_str ? p_str : "") {}
	explicit String(std::string p_str) :
			data(std::move(p_str)) {}

	static String utf8(const char *p_str, int p_len = -1) {
		if (p_str == nullptr) {
			return String();
		}
		if (p_len < 0) {
			return String(std::string(p_str));
		}
		return String(std::string(p_str, static_cast<size_t>(p_len)));
	}

	CharString utf8() const { return CharString(data); }
	CharString ascii() const {
		std::string out;
		out.reserve(data.size());
		for (unsigned char c : data) {
			out.push_back((c < 0x80u) ? static_cast<char>(c) : '?');
		}
		return CharString(std::move(out));
	}
	Char16String utf16() const;
	String c_escape() const;
	static String num(double p_num, int p_decimals = -1);
	const std::string &std_string() const { return data; }

	bool is_empty() const { return data.empty(); }
	int length() const { return static_cast<int>(data.size()); }
	char operator[](int p_idx) const { return data[static_cast<size_t>(p_idx)]; }

	static String num_int64(int64_t p_num, int p_base = 10, bool p_capitalize_hex = false);
	static String num_scientific(double p_num);
	Vector<uint8_t> to_utf8_buffer() const;

	bool contains(const char *p_sub) const { return p_sub != nullptr && data.find(p_sub) != std::string::npos; }
	bool contains(const String &p_sub) const { return data.find(p_sub.data) != std::string::npos; }

	bool begins_with(const char *p_prefix) const {
		if (p_prefix == nullptr) {
			return false;
		}
		const size_t n = std::strlen(p_prefix);
		return data.size() >= n && data.compare(0, n, p_prefix) == 0;
	}
	bool begins_with(const String &p_prefix) const {
		return data.size() >= p_prefix.data.size() && data.compare(0, p_prefix.data.size(), p_prefix.data) == 0;
	}

	bool ends_with(const char *p_suffix) const {
		if (p_suffix == nullptr) {
			return false;
		}
		const size_t n = std::strlen(p_suffix);
		return data.size() >= n && data.compare(data.size() - n, n, p_suffix) == 0;
	}
	bool ends_with(const String &p_suffix) const {
		return data.size() >= p_suffix.data.size() && data.compare(data.size() - p_suffix.data.size(), p_suffix.data.size(), p_suffix.data) == 0;
	}

	int rfind(const char *p_sub) const {
		if (p_sub == nullptr) {
			return -1;
		}
		const size_t pos = data.rfind(p_sub);
		return (pos == std::string::npos) ? -1 : static_cast<int>(pos);
	}
	int rfind(const String &p_sub) const {
		const size_t pos = data.rfind(p_sub.data);
		return (pos == std::string::npos) ? -1 : static_cast<int>(pos);
	}
	int64_t findn(const String &p_what, int64_t p_from = 0) const;
	int rfind_char(char32_t p_char) const {
		if (p_char > 0x7Fu) {
			return -1;
		}
		const size_t pos = data.rfind(static_cast<char>(p_char));
		return (pos == std::string::npos) ? -1 : static_cast<int>(pos);
	}
	String replace_char(char32_t p_key, char32_t p_with) const {
		if (p_key > 0x7Fu || p_with > 0x7Fu) {
			return *this;
		}
		std::string out = data;
		const char k = static_cast<char>(p_key);
		const char w = static_cast<char>(p_with);
		for (char &c : out) {
			if (c == k) {
				c = w;
			}
		}
		return String(std::move(out));
	}

	String substr(int p_from, int p_chars = -1) const {
		if (p_from < 0) {
			p_from = 0;
		}
		if (static_cast<size_t>(p_from) >= data.size()) {
			return String();
		}
		if (p_chars < 0) {
			return String(data.substr(static_cast<size_t>(p_from)));
		}
		return String(data.substr(static_cast<size_t>(p_from), static_cast<size_t>(p_chars)));
	}

	String strip_edges() const {
		size_t start = 0;
		while (start < data.size() && static_cast<unsigned char>(data[start]) <= 32U) {
			start++;
		}
		size_t end = data.size();
		while (end > start && static_cast<unsigned char>(data[end - 1]) <= 32U) {
			end--;
		}
		return String(data.substr(start, end - start));
	}

	String to_lower() const;

	String replace(const char *p_key, const char *p_with) const {
		if (p_key == nullptr || p_key[0] == '\0') {
			return *this;
		}
		const std::string key(p_key);
		const std::string with(p_with ? p_with : "");
		std::string out;
		out.reserve(data.size());
		size_t pos = 0;
		while (true) {
			const size_t found = data.find(key, pos);
			if (found == std::string::npos) {
				out.append(data, pos, std::string::npos);
				break;
			}
			out.append(data, pos, found - pos);
			out.append(with);
			pos = found + key.size();
		}
		return String(std::move(out));
	}

	Vector<String> split(const char *p_delim, bool p_allow_empty = true) const {
		Vector<String> out;
		if (p_delim == nullptr || p_delim[0] == '\0') {
			out.push_back(*this);
			return out;
		}
		const size_t dlen = std::strlen(p_delim);
		size_t pos = 0;
		while (true) {
			const size_t found = data.find(p_delim, pos);
			std::string part = (found == std::string::npos) ? data.substr(pos) : data.substr(pos, found - pos);
			if (p_allow_empty || !part.empty()) {
				out.push_back(String(std::move(part)));
			}
			if (found == std::string::npos) {
				break;
			}
			pos = found + dlen;
		}
		return out;
	}

	String get_base_dir() const {
		const size_t pos = data.find_last_of("/\\");
		if (pos == std::string::npos) {
			return String();
		}
		if (pos == 0) {
			return String(data.substr(0, 1));
		}
		if (pos == 2 && data[1] == ':') {
			return String(data.substr(0, 3));
		}
		return String(data.substr(0, pos));
	}

	String get_file() const {
		const size_t pos = data.find_last_of("/\\");
		return (pos == std::string::npos) ? *this : String(data.substr(pos + 1));
	}

	String get_basename() const {
		const size_t slash = data.find_last_of("/\\");
		const size_t dot = data.rfind('.');
		if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
			return *this;
		}
		return String(data.substr(0, dot));
	}

	String get_extension() const {
		const size_t slash = data.find_last_of("/\\");
		const size_t dot = data.rfind('.');
		if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
			return String();
		}
		return String(data.substr(dot + 1));
	}

	String simplify_path() const {
		std::string s = data;
		for (char &c : s) {
			if (c == '\\') {
				c = '/';
			}
		}
		std::string prefix;
		size_t start = 0;
		if (s.size() >= 2 && ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) && s[1] == ':') {
			prefix = s.substr(0, 2);
			start = 2;
			if (start < s.size() && s[start] == '/') {
				prefix.push_back('/');
				while (start < s.size() && s[start] == '/') {
					start++;
				}
			}
		} else if (!s.empty() && s[0] == '/') {
			prefix = (s.size() >= 2 && s[1] == '/') ? "//" : "/";
			while (start < s.size() && s[start] == '/') {
				start++;
			}
		}
		std::vector<std::string> parts;
		size_t pos = start;
		while (pos < s.size()) {
			const size_t slash = s.find('/', pos);
			std::string seg = (slash == std::string::npos) ? s.substr(pos) : s.substr(pos, slash - pos);
			pos = (slash == std::string::npos) ? s.size() : slash + 1;
			if (seg.empty() || seg == ".") {
				continue;
			}
			if (seg == "..") {
				if (!parts.empty() && parts.back() != "..") {
					parts.pop_back();
				} else if (prefix.empty() || prefix.back() != '/') {
					parts.push_back("..");
				}
				continue;
			}
			parts.push_back(std::move(seg));
		}
		std::string out = prefix;
		for (size_t i = 0; i < parts.size(); i++) {
			if (i > 0) {
				out.push_back('/');
			}
			out.append(parts[i]);
		}
		return String(std::move(out));
	}

	String lpad(int p_min_length, const String &p_character = " ") const {
		if (p_min_length <= length() || p_character.is_empty()) {
			return *this;
		}
		std::string out;
		const size_t pad_needed = static_cast<size_t>(p_min_length - length());
		out.reserve(pad_needed + data.size());
		while (out.size() < pad_needed) {
			const size_t rem = pad_needed - out.size();
			const size_t take = (rem < p_character.data.size()) ? rem : p_character.data.size();
			out.append(p_character.data, 0, take);
		}
		out.append(data);
		return String(std::move(out));
	}

	String operator+(const String &p_o) const { return String(data + p_o.data); }
	String operator+(const char *p_o) const { return String(data + (p_o ? p_o : "")); }
	String &operator+=(const String &p_o) {
		data += p_o.data;
		return *this;
	}
	bool operator==(const String &p_o) const { return data == p_o.data; }
	bool operator!=(const String &p_o) const { return data != p_o.data; }
	bool operator==(const char *p_o) const { return data == (p_o ? p_o : ""); }
	bool operator!=(const char *p_o) const { return data != (p_o ? p_o : ""); }
	bool operator<(const String &p_o) const { return data < p_o.data; }
};

inline String operator+(const char *p_a, const String &p_b) {
	return String((p_a ? std::string(p_a) : std::string()) + p_b.std_string());
}

inline String itos(int64_t p_val) {
	return String(std::to_string(p_val));
}

namespace GardenCompat {

inline std::string format_arg(const char *p_v) {
	return p_v ? std::string(p_v) : std::string();
}
inline std::string format_arg(const std::string &p_v) {
	return p_v;
}
inline std::string format_arg(const String &p_v) {
	return p_v.std_string();
}
inline std::string format_arg(int p_v) {
	return std::to_string(p_v);
}
inline std::string format_arg(unsigned int p_v) {
	return std::to_string(p_v);
}
inline std::string format_arg(long p_v) {
	return std::to_string(p_v);
}
inline std::string format_arg(unsigned long p_v) {
	return std::to_string(p_v);
}
inline std::string format_arg(long long p_v) {
	return std::to_string(p_v);
}
inline std::string format_arg(unsigned long long p_v) {
	return std::to_string(p_v);
}
inline std::string format_arg(float p_v) {
	return std::to_string(p_v);
}
inline std::string format_arg(double p_v) {
	return std::to_string(p_v);
}

inline void vformat_impl(std::string &r_out, const char *p_fmt) {
	for (const char *p = p_fmt; *p != '\0'; p++) {
		if (*p == '%' && p[1] == '%') {
			r_out.push_back('%');
			p++;
		} else {
			r_out.push_back(*p);
		}
	}
}

template <typename T, typename... Args>
void vformat_impl(std::string &r_out, const char *p_fmt, const T &p_first, const Args &...p_rest) {
	const char *p = p_fmt;
	while (*p != '\0') {
		if (*p == '%') {
			if (p[1] == '%') {
				r_out.push_back('%');
				p += 2;
				continue;
			}
			p++;
			while (*p == '-' || *p == '+' || *p == ' ' || *p == '#' || *p == '0' || (*p >= '1' && *p <= '9') || *p == '.') {
				p++;
			}
			while (*p == 'l' || *p == 'h' || *p == 'z' || *p == 't') {
				p++;
			}
			if (*p != '\0') {
				p++;
			}
			r_out.append(format_arg(p_first));
			vformat_impl(r_out, p, p_rest...);
			return;
		}
		r_out.push_back(*p);
		p++;
	}
}

} // namespace GardenCompat

template <typename... Args>
String vformat(const char *p_fmt, const Args &...p_args) {
	std::string out;
	if (p_fmt != nullptr) {
		GardenCompat::vformat_impl(out, p_fmt, p_args...);
	}
	return String(std::move(out));
}

template <typename... Args>
String vformat(const String &p_fmt, const Args &...p_args) {
	return vformat(p_fmt.std_string().c_str(), p_args...);
}

inline void _garden_compat_warn_print(const String &p_msg) {
	std::fprintf(stderr, "%s\n", p_msg.std_string().c_str());
}

namespace std {
template <>
struct hash<String> {
	size_t operator()(const String &p_s) const noexcept {
		return std::hash<std::string>{}(p_s.std_string());
	}
};
} // namespace std
