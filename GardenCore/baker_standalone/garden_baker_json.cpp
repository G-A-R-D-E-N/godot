/**************************************************************************/
/*  garden_baker_json.cpp                                                 */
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

#include "garden_baker_json.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <locale>
#include <sstream>
#include <utility>
#include <vector>

namespace GardenBakerCApi {

namespace {

int base64_val(char p_c) {
	if (p_c >= 'A' && p_c <= 'Z') {
		return p_c - 'A';
	}
	if (p_c >= 'a' && p_c <= 'z') {
		return 26 + (p_c - 'a');
	}
	if (p_c >= '0' && p_c <= '9') {
		return 52 + (p_c - '0');
	}
	if (p_c == '+') {
		return 62;
	}
	if (p_c == '/') {
		return 63;
	}
	return -1;
}

void flush_base64_quad(const int p_quad[4], int p_pad, std::vector<uint8_t> &r_bytes) {
	const uint32_t triple = (static_cast<uint32_t>(p_quad[0]) << 18) |
			(static_cast<uint32_t>(p_quad[1]) << 12) |
			(static_cast<uint32_t>(p_quad[2]) << 6) |
			static_cast<uint32_t>(p_quad[3]);
	r_bytes.push_back(static_cast<uint8_t>((triple >> 16) & 0xFF));
	if (p_pad < 2) {
		r_bytes.push_back(static_cast<uint8_t>((triple >> 8) & 0xFF));
	}
	if (p_pad < 1) {
		r_bytes.push_back(static_cast<uint8_t>(triple & 0xFF));
	}
}

bool is_ascii_digit(char p_c) {
	return p_c >= '0' && p_c <= '9';
}

// ---------- Compact RFC 8259 JSON parser ----------

class JsonParser {
	const char *p = nullptr;
	const char *end = nullptr;
	std::string error;

	static constexpr int MAX_DEPTH = 64;

	void skip_ws() {
		while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
			p++;
		}
	}

	bool match_literal(const char *p_lit) {
		const size_t n = std::strlen(p_lit);
		if (static_cast<size_t>(end - p) < n || std::memcmp(p, p_lit, n) != 0) {
			return false;
		}
		p += n;
		return true;
	}

	bool parse_hex4(uint32_t &r_val) {
		if (end - p < 4) {
			error = "Truncated unicode escape";
			return false;
		}
		r_val = 0;
		for (int i = 0; i < 4; i++) {
			const char c = *p++;
			r_val <<= 4;
			if (c >= '0' && c <= '9') {
				r_val |= static_cast<uint32_t>(c - '0');
			} else if (c >= 'a' && c <= 'f') {
				r_val |= static_cast<uint32_t>(10 + (c - 'a'));
			} else if (c >= 'A' && c <= 'F') {
				r_val |= static_cast<uint32_t>(10 + (c - 'A'));
			} else {
				error = "Invalid unicode escape hex digit";
				return false;
			}
		}
		return true;
	}

	static void append_utf8(std::string &r_out, uint32_t p_cp) {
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

	bool parse_unicode_escape(std::string &r_out) {
		uint32_t cp = 0;
		if (!parse_hex4(cp)) {
			return false;
		}
		if (cp >= 0xDC00u && cp <= 0xDFFFu) {
			error = "Unexpected low surrogate";
			return false;
		}
		if (cp >= 0xD800u && cp <= 0xDBFFu) {
			if (end - p < 2 || p[0] != '\\' || p[1] != 'u') {
				error = "Missing low surrogate";
				return false;
			}
			p += 2;
			uint32_t low = 0;
			if (!parse_hex4(low) || low < 0xDC00u || low > 0xDFFFu) {
				error = "Invalid low surrogate";
				return false;
			}
			cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
		}
		append_utf8(r_out, cp);
		return true;
	}

	bool parse_escape_sequence(std::string &r_out) {
		if (p >= end) {
			error = "Unterminated escape sequence";
			return false;
		}
		const char esc = *p++;
		switch (esc) {
			case '"':
			case '\\':
			case '/':
				r_out.push_back(esc);
				return true;
			case 'b':
				r_out.push_back('\b');
				return true;
			case 'f':
				r_out.push_back('\f');
				return true;
			case 'n':
				r_out.push_back('\n');
				return true;
			case 'r':
				r_out.push_back('\r');
				return true;
			case 't':
				r_out.push_back('\t');
				return true;
			case 'u':
				return parse_unicode_escape(r_out);
			default:
				error = "Invalid escape sequence";
				return false;
		}
	}

	bool parse_string(std::string &r_out) {
		if (p >= end || *p != '"') {
			error = "Expected string";
			return false;
		}
		p++;
		r_out.clear();
		while (p < end) {
			const char c = *p++;
			if (c == '"') {
				return true;
			}
			if (c == '\\') {
				if (!parse_escape_sequence(r_out)) {
					return false;
				}
			} else if (static_cast<unsigned char>(c) < 0x20u) {
				error = "Control character in string";
				return false;
			} else {
				r_out.push_back(c);
			}
		}
		error = "Unterminated string";
		return false;
	}

	bool scan_digits(const char *p_err_msg) {
		if (p >= end || !is_ascii_digit(*p)) {
			error = p_err_msg;
			return false;
		}
		while (p < end && is_ascii_digit(*p)) {
			p++;
		}
		return true;
	}

	bool scan_number_token(bool &r_is_float, std::string &r_token) {
		const char *start = p;
		if (p < end && *p == '-') {
			p++;
		}
		if (p >= end || !is_ascii_digit(*p)) {
			error = "Invalid number";
			return false;
		}
		if (*p == '0') {
			p++;
		} else {
			scan_digits("Invalid number");
		}
		r_is_float = false;
		if (p < end && *p == '.') {
			r_is_float = true;
			p++;
			if (!scan_digits("Invalid fraction in number")) {
				return false;
			}
		}
		if (p < end && (*p == 'e' || *p == 'E')) {
			r_is_float = true;
			p++;
			if (p < end && (*p == '+' || *p == '-')) {
				p++;
			}
			if (!scan_digits("Invalid exponent in number")) {
				return false;
			}
		}
		r_token.assign(start, static_cast<size_t>(p - start));
		return true;
	}

	bool convert_number(const std::string &p_token, bool p_is_float, Variant &r_out) {
		if (!p_is_float) {
			try {
				size_t idx = 0;
				const long long v = std::stoll(p_token, &idx, 10);
				if (idx == p_token.size()) {
					r_out = Variant(static_cast<int64_t>(v));
					return true;
				}
			} catch (...) {
			}
		}
		std::istringstream iss(p_token);
		iss.imbue(std::locale::classic());
		double d = 0.0;
		if ((iss >> d) && iss.eof() && std::isfinite(d)) {
			r_out = Variant(d);
			return true;
		}
		error = "Number out of range";
		return false;
	}

	bool parse_number(Variant &r_out) {
		bool is_float = false;
		std::string token;
		if (!scan_number_token(is_float, token)) {
			return false;
		}
		return convert_number(token, is_float, r_out);
	}

	bool parse_literal(Variant &r_out) {
		const char c = *p;
		if (c == 'n' && match_literal("null")) {
			r_out = Variant();
			return true;
		}
		if (c == 't' && match_literal("true")) {
			r_out = Variant(true);
			return true;
		}
		if (c == 'f' && match_literal("false")) {
			r_out = Variant(false);
			return true;
		}
		error = "Invalid literal";
		return false;
	}

	bool parse_array(Variant &r_out, int p_depth) {
		p++;
		Array arr;
		skip_ws();
		if (p < end && *p == ']') {
			p++;
			r_out = Variant(arr);
			return true;
		}
		while (true) {
			Variant elem;
			if (!parse_value(elem, p_depth + 1)) {
				return false;
			}
			arr.push_back(std::move(elem));
			skip_ws();
			if (p >= end) {
				error = "Unterminated JSON array";
				return false;
			}
			if (*p == ']') {
				p++;
				r_out = Variant(arr);
				return true;
			}
			if (*p != ',') {
				error = "Expected ',' or ']' in JSON array";
				return false;
			}
			p++;
		}
	}

	bool parse_object(Variant &r_out, int p_depth) {
		p++;
		Dictionary dict;
		skip_ws();
		if (p < end && *p == '}') {
			p++;
			r_out = Variant(dict);
			return true;
		}
		while (true) {
			skip_ws();
			std::string key;
			if (!parse_string(key)) {
				return false;
			}
			skip_ws();
			if (p >= end || *p != ':') {
				error = "Expected ':' in JSON object";
				return false;
			}
			p++;
			Variant val;
			if (!parse_value(val, p_depth + 1)) {
				return false;
			}
			dict[String(std::move(key))] = std::move(val);
			skip_ws();
			if (p >= end) {
				error = "Unterminated JSON object";
				return false;
			}
			if (*p == '}') {
				p++;
				r_out = Variant(dict);
				return true;
			}
			if (*p != ',') {
				error = "Expected ',' or '}' in JSON object";
				return false;
			}
			p++;
		}
	}

	bool parse_value(Variant &r_out, int p_depth) {
		if (p_depth > MAX_DEPTH) {
			error = "JSON nesting depth exceeded";
			return false;
		}
		skip_ws();
		if (p >= end) {
			error = "Unexpected end of JSON";
			return false;
		}
		const char c = *p;
		if (c == 'n' || c == 't' || c == 'f') {
			return parse_literal(r_out);
		}
		if (c == '"') {
			std::string s;
			if (!parse_string(s)) {
				return false;
			}
			r_out = Variant(String(std::move(s)));
			return true;
		}
		if (c == '[') {
			return parse_array(r_out, p_depth);
		}
		if (c == '{') {
			return parse_object(r_out, p_depth);
		}
		if (c == '-' || is_ascii_digit(c)) {
			return parse_number(r_out);
		}
		error = "Unexpected character in JSON";
		return false;
	}

public:
	bool parse(const char *p_json, Variant &r_out, std::string &r_err) {
		if (p_json == nullptr) {
			r_err = "JSON input is null";
			return false;
		}
		p = p_json;
		end = p_json + std::strlen(p_json);
		if (!parse_value(r_out, 0)) {
			r_err = error;
			return false;
		}
		skip_ws();
		if (p != end) {
			r_err = "Trailing characters after JSON value";
			return false;
		}
		return true;
	}
};

} // namespace

std::string base64_encode(const uint8_t *p_data, size_t p_len) {
	static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out;
	out.reserve(((p_len + 2) / 3) * 4);
	for (size_t i = 0; i < p_len; i += 3) {
		const uint32_t a = p_data[i];
		const uint32_t b = (i + 1 < p_len) ? p_data[i + 1] : 0;
		const uint32_t c = (i + 2 < p_len) ? p_data[i + 2] : 0;
		const uint32_t triple = (a << 16) | (b << 8) | c;
		out.push_back(kAlphabet[(triple >> 18) & 0x3F]);
		out.push_back(kAlphabet[(triple >> 12) & 0x3F]);
		out.push_back((i + 1 < p_len) ? kAlphabet[(triple >> 6) & 0x3F] : '=');
		out.push_back((i + 2 < p_len) ? kAlphabet[triple & 0x3F] : '=');
	}
	return out;
}

bool base64_decode(const std::string &p_in, PackedByteArray &r_out, std::string &r_err) {
	std::vector<uint8_t> bytes;
	bytes.reserve((p_in.size() / 4) * 3);
	int quad[4] = {};
	int qlen = 0;
	int pad = 0;
	bool saw_pad = false;
	for (char c : p_in) {
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
			continue;
		}
		if (c == '=') {
			saw_pad = true;
			pad++;
			quad[qlen++] = 0;
		} else {
			if (saw_pad) {
				r_err = "Invalid base64 padding";
				return false;
			}
			const int v = base64_val(c);
			if (v < 0) {
				r_err = "Invalid base64 character";
				return false;
			}
			quad[qlen++] = v;
		}
		if (qlen == 4) {
			if (pad > 2) {
				r_err = "Invalid base64 padding length";
				return false;
			}
			flush_base64_quad(quad, pad, bytes);
			qlen = 0;
			pad = 0;
		}
	}
	if (qlen != 0) {
		r_err = "Truncated base64 input";
		return false;
	}
	if (r_out.resize(static_cast<int64_t>(bytes.size())) != OK) {
		r_err = "Out of memory decoding base64";
		return false;
	}
	if (!bytes.empty()) {
		std::memcpy(r_out.ptrw(), bytes.data(), bytes.size());
	}
	return true;
}

void append_json_string(std::string &r_out, const std::string &p_str) {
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
				if (c < 0x20) {
					char hex[8];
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

void append_dict_json(std::string &r_out, const Dictionary &p_dict, bool p_skip_bytes_field) {
	r_out.push_back('{');
	const Array keys = p_dict.keys();
	bool first = true;
	for (int64_t i = 0; i < keys.size(); i++) {
		const String key = String(keys[i]);
		if (p_skip_bytes_field && key == "bytes") {
			continue;
		}
		if (!first) {
			r_out.push_back(',');
		}
		first = false;
		append_json_string(r_out, key.std_string());
		r_out.push_back(':');
		append_variant_json(r_out, p_dict[keys[i]]);
	}
	r_out.push_back('}');
}

void append_variant_json(std::string &r_out, const Variant &p_val) {
	switch (p_val.get_type()) {
		case Variant::NIL:
			r_out.append("null");
			break;
		case Variant::BOOL:
			r_out.append(bool(p_val) ? "true" : "false");
			break;
		case Variant::INT:
			r_out.append(std::to_string(static_cast<int64_t>(p_val)));
			break;
		case Variant::FLOAT: {
			const double d = static_cast<double>(p_val);
			if (!std::isfinite(d)) {
				r_out.append("null");
			} else {
				std::ostringstream oss;
				oss.imbue(std::locale::classic());
				oss << d;
				r_out.append(oss.str());
			}
			break;
		}
		case Variant::STRING:
		case Variant::STRING_NAME:
			append_json_string(r_out, String(p_val).std_string());
			break;
		case Variant::VECTOR3: {
			const Vector3 v = p_val;
			r_out.push_back('[');
			append_variant_json(r_out, static_cast<double>(v.x));
			r_out.push_back(',');
			append_variant_json(r_out, static_cast<double>(v.y));
			r_out.push_back(',');
			append_variant_json(r_out, static_cast<double>(v.z));
			r_out.push_back(']');
			break;
		}
		case Variant::PACKED_VECTOR3_ARRAY: {
			const PackedVector3Array arr = p_val;
			r_out.push_back('[');
			for (int64_t i = 0; i < arr.size(); i++) {
				if (i > 0) {
					r_out.push_back(',');
				}
				append_variant_json(r_out, arr[i]);
			}
			r_out.push_back(']');
			break;
		}
		case Variant::PACKED_STRING_ARRAY: {
			const PackedStringArray arr = p_val;
			r_out.push_back('[');
			for (int64_t i = 0; i < arr.size(); i++) {
				if (i > 0) {
					r_out.push_back(',');
				}
				append_json_string(r_out, arr[i].std_string());
			}
			r_out.push_back(']');
			break;
		}
		case Variant::PACKED_BYTE_ARRAY: {
			const PackedByteArray arr = p_val;
			append_json_string(r_out, base64_encode(arr.ptr(), static_cast<size_t>(arr.size())));
			break;
		}
		case Variant::ARRAY: {
			const Array arr = p_val;
			r_out.push_back('[');
			for (int64_t i = 0; i < arr.size(); i++) {
				if (i > 0) {
					r_out.push_back(',');
				}
				append_variant_json(r_out, arr[i]);
			}
			r_out.push_back(']');
			break;
		}
		case Variant::DICTIONARY:
			append_dict_json(r_out, Dictionary(p_val));
			break;
		default:
			r_out.append("null");
			break;
	}
}

std::string make_error_json(const std::string &p_msg) {
	std::string out = "{\"ok\":false,\"first_error\":";
	append_json_string(out, p_msg);
	out.append(",\"error_message\":");
	append_json_string(out, p_msg);
	out.push_back('}');
	return out;
}

bool parse_json_value(const char *p_json, Variant &r_out, std::string &r_err) {
	JsonParser parser;
	return parser.parse(p_json, r_out, r_err);
}

} // namespace GardenBakerCApi
