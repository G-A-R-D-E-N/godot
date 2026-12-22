/**************************************************************************/
/*  compat_string.cpp                                                     */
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

#include "core/string/ucaps.h"
#include "core/string/ustring.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>

namespace {

bool decode_utf8_cp(const std::string &p_in, size_t p_pos, uint32_t &r_cp, size_t &r_len) {
	const auto c0 = static_cast<uint8_t>(p_in[p_pos]);
	if ((c0 & 0xE0u) == 0xC0u && p_pos + 1 < p_in.size()) {
		const auto c1 = static_cast<uint8_t>(p_in[p_pos + 1]);
		if ((c1 & 0xC0u) == 0x80u && c0 >= 0xC2u) {
			r_cp = ((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu);
			r_len = 2;
			return true;
		}
	} else if ((c0 & 0xF0u) == 0xE0u && p_pos + 2 < p_in.size()) {
		const auto c1 = static_cast<uint8_t>(p_in[p_pos + 1]);
		const auto c2 = static_cast<uint8_t>(p_in[p_pos + 2]);
		if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u) {
			r_cp = ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
			r_len = 3;
			return true;
		}
	} else if ((c0 & 0xF8u) == 0xF0u && p_pos + 3 < p_in.size()) {
		const auto c1 = static_cast<uint8_t>(p_in[p_pos + 1]);
		const auto c2 = static_cast<uint8_t>(p_in[p_pos + 2]);
		const auto c3 = static_cast<uint8_t>(p_in[p_pos + 3]);
		if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u && (c3 & 0xC0u) == 0x80u) {
			r_cp = ((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
			r_len = 4;
			return true;
		}
	}
	return false;
}

void append_utf8_cp(std::string &r_out, uint32_t p_cp) {
	if (p_cp <= 0x7Fu) {
		r_out.push_back(static_cast<char>(p_cp));
	} else if (p_cp <= 0x7FFu) {
		r_out.push_back(static_cast<char>(0xC0u | (p_cp >> 6)));
		r_out.push_back(static_cast<char>(0x80u | (p_cp & 0x3Fu)));
	} else if (p_cp <= 0xFFFFu) {
		r_out.push_back(static_cast<char>(0xE0u | (p_cp >> 12)));
		r_out.push_back(static_cast<char>(0x80u | ((p_cp >> 6) & 0x3Fu)));
		r_out.push_back(static_cast<char>(0x80u | (p_cp & 0x3Fu)));
	} else {
		r_out.push_back(static_cast<char>(0xF0u | (p_cp >> 18)));
		r_out.push_back(static_cast<char>(0x80u | ((p_cp >> 12) & 0x3Fu)));
		r_out.push_back(static_cast<char>(0x80u | ((p_cp >> 6) & 0x3Fu)));
		r_out.push_back(static_cast<char>(0x80u | (p_cp & 0x3Fu)));
	}
}

} // namespace

String String::to_lower() const {
	std::string out;
	out.reserve(data.size());
	size_t i = 0;
	while (i < data.size()) {
		const auto b = static_cast<uint8_t>(data[i]);
		if (b < 0x80u) {
			out.push_back((b >= 'A' && b <= 'Z') ? static_cast<char>(b + ('a' - 'A')) : static_cast<char>(b));
			i++;
			continue;
		}
		uint32_t cp = 0;
		size_t seq_len = 0;
		if (!decode_utf8_cp(data, i, cp, seq_len)) {
			out.push_back(static_cast<char>(b));
			i++;
			continue;
		}
		const uint32_t lower = static_cast<uint32_t>(_find_lower(static_cast<int>(cp)));
		append_utf8_cp(out, lower);
		i += seq_len;
	}
	return String(std::move(out));
}

int64_t String::findn(const String &p_what, int64_t p_from) const {
	if (p_what.is_empty() || p_from < 0) {
		return -1;
	}
	if (static_cast<size_t>(p_from) >= data.size()) {
		return -1;
	}
	const std::string hay = substr(static_cast<int>(p_from)).to_lower().std_string();
	const std::string needle = p_what.to_lower().std_string();
	const size_t pos = hay.find(needle);
	return (pos == std::string::npos) ? -1 : (p_from + static_cast<int64_t>(pos));
}

Char16String String::utf16() const {
	std::u16string out;
	out.reserve(data.size());
	size_t i = 0;
	while (i < data.size()) {
		const auto b = static_cast<uint8_t>(data[i]);
		if (b < 0x80u) {
			out.push_back(static_cast<char16_t>(b));
			i++;
			continue;
		}
		uint32_t cp = 0;
		size_t seq_len = 0;
		if (!decode_utf8_cp(data, i, cp, seq_len)) {
			out.push_back(static_cast<char16_t>(0xFFFDu));
			i++;
			continue;
		}
		if (cp <= 0xFFFFu) {
			out.push_back(static_cast<char16_t>(cp));
		} else {
			cp -= 0x10000u;
			out.push_back(static_cast<char16_t>(0xD800u | (cp >> 10)));
			out.push_back(static_cast<char16_t>(0xDC00u | (cp & 0x3FFu)));
		}
		i += seq_len;
	}
	return Char16String(std::move(out));
}

String String::c_escape() const {
	std::string out;
	out.reserve(data.size() + 4);
	for (char c : data) {
		switch (c) {
			case '\a':
				out.append("\\a");
				break;
			case '\b':
				out.append("\\b");
				break;
			case '\f':
				out.append("\\f");
				break;
			case '\n':
				out.append("\\n");
				break;
			case '\r':
				out.append("\\r");
				break;
			case '\t':
				out.append("\\t");
				break;
			case '\v':
				out.append("\\v");
				break;
			case '\\':
				out.append("\\\\");
				break;
			case '\'':
				out.append("\\'");
				break;
			case '"':
				out.append("\\\"");
				break;
			default:
				out.push_back(c);
				break;
		}
	}
	return String(std::move(out));
}

String String::num(double p_num, int p_decimals) {
	if (std::isnan(p_num)) {
		return "nan";
	}
	if (std::isinf(p_num)) {
		return p_num < 0.0 ? "-inf" : "inf";
	}
	if (p_num == 0.0) {
		p_num = 0.0;
	}
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	if (p_decimals >= 0) {
		oss << std::fixed << std::setprecision(p_decimals) << p_num;
		std::string s = oss.str();
		const size_t dot = (p_decimals > 0) ? s.find('.') : std::string::npos;
		if (dot != std::string::npos) {
			while (s.size() > dot + 2 && s.back() == '0') {
				s.pop_back();
			}
		}
		return String(std::move(s));
	}
	oss << std::setprecision(14) << p_num;
	return String(oss.str());
}

String String::num_int64(int64_t p_num, int p_base, bool p_capitalize_hex) {
	const int base = (p_base >= 2 && p_base <= 36) ? p_base : 10;
	const bool neg = p_num < 0;
	uint64_t mag = neg ? (static_cast<uint64_t>(-(p_num + 1)) + 1ULL) : static_cast<uint64_t>(p_num);
	const char *digits = p_capitalize_hex ? "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ" : "0123456789abcdefghijklmnopqrstuvwxyz";
	std::string out;
	if (mag == 0) {
		return String("0");
	}
	while (mag > 0) {
		out.push_back(digits[mag % static_cast<uint64_t>(base)]);
		mag /= static_cast<uint64_t>(base);
	}
	if (neg) {
		out.push_back('-');
	}
	std::reverse(out.begin(), out.end());
	return String(std::move(out));
}

String String::num_scientific(double p_num) {
	if (std::isnan(p_num)) {
		return String("nan");
	}
	if (std::isinf(p_num)) {
		return p_num < 0.0 ? String("-inf") : String("inf");
	}
	char buf[64];
	std::snprintf(buf, sizeof(buf), "%.17g", p_num);
	for (char &c : buf) {
		if (c == '\0') {
			break;
		}
		if (c == ',') {
			c = '.';
		}
	}
	return String(buf);
}

Vector<uint8_t> String::to_utf8_buffer() const {
	Vector<uint8_t> out;
	if (!data.empty() && out.resize(static_cast<int64_t>(data.size())) == OK) {
		std::memcpy(out.ptrw(), data.data(), data.size());
	}
	return out;
}
