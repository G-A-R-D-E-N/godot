/**************************************************************************/
/*  garden_baker_c_api.cpp                                                */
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

#include "garden_baker_c_api.h"

#include "GardenCore/gpak/gpak_writer.h"
#include "baker_anim_gpak.h"
#include "baker_audio_batch.h"
#include "baker_gpak_writer.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

// ---------- Heap allocation helpers (matched with free_* exports) ----------

char *alloc_c_string(const std::string &p_str) {
	char *buf = static_cast<char *>(std::malloc(p_str.size() + 1));
	if (buf == nullptr) {
		return nullptr;
	}
	if (!p_str.empty()) {
		std::memcpy(buf, p_str.data(), p_str.size());
	}
	buf[p_str.size()] = '\0';
	return buf;
}

void set_result_json(char **r_result_json, const std::string &p_json) {
	if (r_result_json != nullptr) {
		*r_result_json = alloc_c_string(p_json);
	}
}

bool copy_out_bytes(const PackedByteArray &p_bytes, uint8_t **r_out_bytes, size_t *r_out_size) {
	if (r_out_bytes == nullptr || r_out_size == nullptr) {
		return true;
	}
	const size_t n = static_cast<size_t>(p_bytes.size());
	if (n == 0) {
		*r_out_bytes = nullptr;
		*r_out_size = 0;
		return true;
	}
	uint8_t *buf = static_cast<uint8_t *>(std::malloc(n));
	if (buf == nullptr) {
		return false;
	}
	std::memcpy(buf, p_bytes.ptr(), n);
	*r_out_bytes = buf;
	*r_out_size = n;
	return true;
}

// ---------- Base64 ----------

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
			const uint32_t triple = (static_cast<uint32_t>(quad[0]) << 18) |
					(static_cast<uint32_t>(quad[1]) << 12) |
					(static_cast<uint32_t>(quad[2]) << 6) |
					static_cast<uint32_t>(quad[3]);
			bytes.push_back(static_cast<uint8_t>((triple >> 16) & 0xFF));
			if (pad < 2) {
				bytes.push_back(static_cast<uint8_t>((triple >> 8) & 0xFF));
			}
			if (pad < 1) {
				bytes.push_back(static_cast<uint8_t>(triple & 0xFF));
			}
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

// ---------- JSON serialization ----------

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

void append_variant_json(std::string &r_out, const Variant &p_val);

void append_dict_json(std::string &r_out, const Dictionary &p_dict, bool p_skip_bytes_field = false) {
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
				oss << d;
				r_out.append(oss.str());
			}
			break;
		}
		case Variant::STRING:
		case Variant::STRING_NAME:
			append_json_string(r_out, String(p_val).std_string());
			break;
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
						break;
					case 'b':
						r_out.push_back('\b');
						break;
					case 'f':
						r_out.push_back('\f');
						break;
					case 'n':
						r_out.push_back('\n');
						break;
					case 'r':
						r_out.push_back('\r');
						break;
					case 't':
						r_out.push_back('\t');
						break;
					case 'u': {
						uint32_t cp = 0;
						if (!parse_hex4(cp)) {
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
						} else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
							error = "Unexpected low surrogate";
							return false;
						}
						append_utf8(r_out, cp);
						break;
					}
					default:
						error = "Invalid escape sequence";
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

	bool parse_number(Variant &r_out) {
		const char *start = p;
		if (p < end && *p == '-') {
			p++;
		}
		if (p >= end || *p < '0' || *p > '9') {
			error = "Invalid number";
			return false;
		}
		if (*p == '0') {
			p++;
		} else {
			while (p < end && *p >= '0' && *p <= '9') {
				p++;
			}
		}
		bool is_float = false;
		if (p < end && *p == '.') {
			is_float = true;
			p++;
			if (p >= end || *p < '0' || *p > '9') {
				error = "Invalid fraction in number";
				return false;
			}
			while (p < end && *p >= '0' && *p <= '9') {
				p++;
			}
		}
		if (p < end && (*p == 'e' || *p == 'E')) {
			is_float = true;
			p++;
			if (p < end && (*p == '+' || *p == '-')) {
				p++;
			}
			if (p >= end || *p < '0' || *p > '9') {
				error = "Invalid exponent in number";
				return false;
			}
			while (p < end && *p >= '0' && *p <= '9') {
				p++;
			}
		}
		const std::string token(start, static_cast<size_t>(p - start));
		if (!is_float) {
			try {
				size_t idx = 0;
				const long long v = std::stoll(token, &idx, 10);
				if (idx == token.size()) {
					r_out = Variant(static_cast<int64_t>(v));
					return true;
				}
			} catch (...) {
			}
		}
		try {
			size_t idx = 0;
			const double d = std::stod(token, &idx);
			if (idx == token.size() && std::isfinite(d)) {
				r_out = Variant(d);
				return true;
			}
		} catch (...) {
		}
		error = "Number out of range";
		return false;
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
		if (c == 'n') {
			if (!match_literal("null")) {
				error = "Invalid literal";
				return false;
			}
			r_out = Variant();
			return true;
		}
		if (c == 't') {
			if (!match_literal("true")) {
				error = "Invalid literal";
				return false;
			}
			r_out = Variant(true);
			return true;
		}
		if (c == 'f') {
			if (!match_literal("false")) {
				error = "Invalid literal";
				return false;
			}
			r_out = Variant(false);
			return true;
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
		if (c == '{') {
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
		if (c == '-' || (c >= '0' && c <= '9')) {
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

// ---------- Animation JSON -> Godot-compat Dictionary conversion ----------

bool json_to_string_array(const Variant &p_val, PackedStringArray &r_out, std::string &r_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = "track_paths must be a JSON array of strings";
		return false;
	}
	const Array src = p_val;
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		if (src[i].get_type() != Variant::STRING) {
			r_err = "track_paths elements must be strings";
			return false;
		}
		r_out.push_back(String(src[i]));
	}
	return true;
}

bool json_to_vec3_array(const Variant &p_val, const char *p_field, PackedVector3Array &r_out, std::string &r_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = std::string(p_field) + " must be a JSON array of numbers";
		return false;
	}
	const Array src = p_val;
	if (src.size() % 3 != 0) {
		r_err = std::string(p_field) + " length must be a multiple of 3";
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i += 3) {
		Vector3 v;
		v.x = static_cast<real_t>(double(src[i + 0]));
		v.y = static_cast<real_t>(double(src[i + 1]));
		v.z = static_cast<real_t>(double(src[i + 2]));
		r_out.push_back(v);
	}
	return true;
}

bool json_to_vec4_array(const Variant &p_val, const char *p_field, PackedVector4Array &r_out, std::string &r_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = std::string(p_field) + " must be a JSON array of numbers";
		return false;
	}
	const Array src = p_val;
	if (src.size() % 4 != 0) {
		r_err = std::string(p_field) + " length must be a multiple of 4";
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i += 4) {
		Vector4 v;
		v.x = static_cast<real_t>(double(src[i + 0]));
		v.y = static_cast<real_t>(double(src[i + 1]));
		v.z = static_cast<real_t>(double(src[i + 2]));
		v.w = static_cast<real_t>(double(src[i + 3]));
		r_out.push_back(v);
	}
	return true;
}

bool normalize_clip_dict(const Dictionary &p_src, Dictionary &r_dst, std::string &r_err) {
	if (p_src.has("length")) {
		r_dst["length"] = p_src["length"];
	}
	if (p_src.has("key_count")) {
		r_dst["key_count"] = p_src["key_count"];
	}
	if (p_src.has("loop_mode")) {
		r_dst["loop_mode"] = p_src["loop_mode"];
	}
	if (p_src.has("meta")) {
		r_dst["meta"] = p_src["meta"];
	}
	if (p_src.has("track_paths")) {
		PackedStringArray tracks;
		if (!json_to_string_array(p_src["track_paths"], tracks, r_err)) {
			return false;
		}
		r_dst["track_paths"] = tracks;
	}
	if (p_src.has("translations")) {
		PackedVector3Array arr;
		if (!json_to_vec3_array(p_src["translations"], "translations", arr, r_err)) {
			return false;
		}
		r_dst["translations"] = arr;
	}
	if (p_src.has("rotations")) {
		PackedVector4Array arr;
		if (!json_to_vec4_array(p_src["rotations"], "rotations", arr, r_err)) {
			return false;
		}
		r_dst["rotations"] = arr;
	}
	if (p_src.has("scales")) {
		PackedVector3Array arr;
		if (!json_to_vec3_array(p_src["scales"], "scales", arr, r_err)) {
			return false;
		}
		r_dst["scales"] = arr;
	}
	return true;
}

bool parse_animation_entries_json(const char *p_json, Array &r_entries, std::string &r_err) {
	Variant root;
	JsonParser parser;
	if (!parser.parse(p_json, root, r_err)) {
		return false;
	}
	if (root.get_type() != Variant::ARRAY) {
		r_err = "entries_json must be a JSON array";
		return false;
	}
	const Array src = root;
	r_entries.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		if (src[i].get_type() != Variant::DICTIONARY) {
			r_err = "Each animation entry must be a JSON object";
			return false;
		}
		const Dictionary s = src[i];
		Dictionary d;
		if (s.has("path")) {
			d["path"] = s["path"];
		}
		if (s.has("compress")) {
			d["compress"] = s["compress"];
		}
		if (s.has("bytes_base64")) {
			if (s["bytes_base64"].get_type() != Variant::STRING) {
				r_err = "Entry 'bytes_base64' must be a string";
				return false;
			}
			PackedByteArray decoded;
			if (!base64_decode(String(s["bytes_base64"]).std_string(), decoded, r_err)) {
				return false;
			}
			d["bytes"] = decoded;
		} else if (s.has("clip")) {
			if (s["clip"].get_type() != Variant::DICTIONARY) {
				r_err = "Entry 'clip' must be a JSON object";
				return false;
			}
			Dictionary clip;
			if (!normalize_clip_dict(Dictionary(s["clip"]), clip, r_err)) {
				return false;
			}
			d["clip"] = clip;
		} else {
			if (!normalize_clip_dict(s, d, r_err)) {
				return false;
			}
		}
		r_entries.push_back(d);
	}
	return true;
}

Dictionary make_gpak_options_dict(const garden_baker_gpak_batch_options *p_options) {
	Dictionary opts;
	if (p_options != nullptr) {
		if (p_options->mount_prefix_utf8 != nullptr && p_options->mount_prefix_utf8[0] != '\0') {
			opts["mount_prefix"] = String::utf8(p_options->mount_prefix_utf8);
		}
		opts["is_delta"] = (p_options->is_delta != 0);
		opts["zstd_level"] = p_options->zstd_level;
		opts["max_threads"] = (p_options->max_threads >= 0) ? p_options->max_threads : 0;
	}
	return opts;
}

} // namespace

extern "C" {

uint32_t garden_baker_abi_version(void) {
	return GARDEN_BAKER_ABI_VERSION;
}

void garden_baker_free_string(char *p_str) {
	std::free(p_str);
}

void garden_baker_free_bytes(uint8_t *p_bytes) {
	std::free(p_bytes);
}

int32_t garden_baker_pack_audio_batch(
		const char *p_radicle_lib_path,
		const char *const *p_ba2_paths,
		size_t p_ba2_count,
		const char *p_output_gpak_path,
		const garden_baker_audio_batch_options *p_options,
		char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		if (p_radicle_lib_path == nullptr || p_radicle_lib_path[0] == '\0') {
			set_result_json(r_result_json, make_error_json("radicle_lib_path is empty"));
			return 1;
		}
		if (p_output_gpak_path == nullptr || p_output_gpak_path[0] == '\0') {
			set_result_json(r_result_json, make_error_json("output_gpak_path is empty"));
			return 1;
		}
		if (p_ba2_count > 0 && p_ba2_paths == nullptr) {
			set_result_json(r_result_json, make_error_json("ba2_paths is null with non-zero count"));
			return 1;
		}

		PackedStringArray ba2_paths;
		for (size_t i = 0; i < p_ba2_count; i++) {
			if (p_ba2_paths[i] == nullptr) {
				set_result_json(r_result_json, make_error_json("ba2_paths contains null entry"));
				return 1;
			}
			ba2_paths.push_back(String::utf8(p_ba2_paths[i]));
		}

		int64_t max_chunk_bytes = 0;
		String mount_prefix;
		bool is_delta = false;
		int zstd_level = 3;
		Dictionary opts;
		if (p_options != nullptr) {
			opts["codec"] = p_options->codec;
			opts["wav_compression_mode"] = p_options->wav_compression_mode;
			opts["wave_size"] = (p_options->wave_size > 0) ? p_options->wave_size : 512;
			opts["skip_non_gnrl"] = (p_options->skip_non_gnrl != 0);
			opts["limit"] = p_options->limit;
			if (p_options->filter_utf8 != nullptr && p_options->filter_utf8[0] != '\0') {
				opts["filter"] = String::utf8(p_options->filter_utf8);
			}
			if (p_options->loose_root_count > 0 && p_options->loose_roots == nullptr) {
				set_result_json(r_result_json, make_error_json("loose_roots is null with non-zero count"));
				return 1;
			}
			PackedStringArray loose;
			for (size_t i = 0; i < p_options->loose_root_count; i++) {
				if (p_options->loose_roots[i] == nullptr) {
					set_result_json(r_result_json, make_error_json("loose_roots contains null entry"));
					return 1;
				}
				loose.push_back(String::utf8(p_options->loose_roots[i]));
			}
			opts["loose_roots"] = loose;
			max_chunk_bytes = p_options->max_chunk_bytes;
			if (p_options->mount_prefix_utf8 != nullptr && p_options->mount_prefix_utf8[0] != '\0') {
				mount_prefix = String::utf8(p_options->mount_prefix_utf8);
			}
			is_delta = (p_options->is_delta != 0);
			zstd_level = p_options->zstd_level;
			if (p_options->progress_cb != nullptr) {
				auto cb = p_options->progress_cb;
				void *ud = p_options->progress_userdata;
				opts["progress_callback"] = Callable([cb, ud](const std::vector<Variant> &p_args) {
					const int64_t done = (p_args.size() > 0) ? int64_t(p_args[0]) : 0;
					const int64_t total = (p_args.size() > 1) ? int64_t(p_args[1]) : 0;
					const int64_t failed = (p_args.size() > 2) ? int64_t(p_args[2]) : 0;
					const int64_t written = (p_args.size() > 3) ? int64_t(p_args[3]) : 0;
					cb(done, total, failed, written, ud);
					return Variant();
				});
			}
		}

		Ref<GpakWriter> writer;
		writer.instantiate();
		const Error open_err = writer->open(String::utf8(p_output_gpak_path), max_chunk_bytes, mount_prefix, is_delta, zstd_level);
		if (open_err != OK) {
			set_result_json(r_result_json, make_error_json("Failed to open output GPAK writer (err " + std::to_string(static_cast<int>(open_err)) + ")"));
			return static_cast<int32_t>(open_err);
		}

		Dictionary res = GardenBaker::execute_ba2_audio_batch(String::utf8(p_radicle_lib_path), ba2_paths, opts, writer);
		bool ok = bool(res.get("ok", false));
		if (ok) {
			const Error fin_err = writer->finish();
			if (fin_err != OK) {
				ok = false;
				res["ok"] = false;
				res["first_error"] = String::utf8(("GpakWriter finish failed (err " + std::to_string(static_cast<int>(fin_err)) + ")").c_str());
			}
		} else {
			writer->abort();
		}

		res["written_chunks"] = writer->get_written_chunks();
		res["entry_count"] = static_cast<int64_t>(writer->get_entry_count());
		res["unique_blob_count"] = static_cast<int64_t>(writer->get_unique_blob_count());
		res["dedup_bytes_saved"] = static_cast<int64_t>(writer->get_dedup_bytes_saved());
		res["total_uncompressed_bytes"] = static_cast<int64_t>(writer->get_total_uncompressed_bytes());
		res["total_compressed_bytes"] = static_cast<int64_t>(writer->get_total_compressed_bytes());

		std::string json;
		append_dict_json(json, res);
		set_result_json(r_result_json, json);
		return ok ? 0 : 1;
	} catch (const std::exception &e) {
		set_result_json(r_result_json, make_error_json(e.what()));
		return 1;
	} catch (...) {
		set_result_json(r_result_json, make_error_json("Unhandled exception in garden_baker_pack_audio_batch"));
		return 1;
	}
}

int32_t garden_baker_pack_resources_batch(
		const garden_baker_gpak_entry *p_entries,
		size_t p_entry_count,
		const char *p_output_path,
		const garden_baker_gpak_batch_options *p_options,
		uint8_t **r_out_bytes,
		size_t *r_out_size,
		char **r_result_json) {
	if (r_out_bytes != nullptr) {
		*r_out_bytes = nullptr;
	}
	if (r_out_size != nullptr) {
		*r_out_size = 0;
	}
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		if (p_entry_count > 0 && p_entries == nullptr) {
			set_result_json(r_result_json, make_error_json("entries is null with non-zero count"));
			return 1;
		}
		Array entries;
		for (size_t i = 0; i < p_entry_count; i++) {
			const garden_baker_gpak_entry &e = p_entries[i];
			if (e.virtual_path_utf8 == nullptr) {
				set_result_json(r_result_json, make_error_json("Entry virtual_path_utf8 is null"));
				return 1;
			}
			if (e.byte_count > 0 && e.bytes == nullptr) {
				set_result_json(r_result_json, make_error_json("Entry bytes is null with non-zero byte_count"));
				return 1;
			}
			PackedByteArray raw;
			if (e.byte_count > 0) {
				if (raw.resize(static_cast<int64_t>(e.byte_count)) != OK) {
					set_result_json(r_result_json, make_error_json("Out of memory copying entry bytes"));
					return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
				}
				std::memcpy(raw.ptrw(), e.bytes, e.byte_count);
			}
			Dictionary d;
			d["path"] = String::utf8(e.virtual_path_utf8);
			d["bytes"] = raw;
			d["compress"] = (e.compress != 0);
			entries.push_back(d);
		}

		const String out_path = (p_output_path != nullptr && p_output_path[0] != '\0') ? String::utf8(p_output_path) : String();
		const Dictionary opts = make_gpak_options_dict(p_options);
		Dictionary res = GardenBaker::execute_gpak_batch_v1(entries, out_path, opts);
		bool ok = bool(res.get("ok", false));
		if (ok && out_path.is_empty() && res.has("bytes")) {
			if (!copy_out_bytes(PackedByteArray(res["bytes"]), r_out_bytes, r_out_size)) {
				set_result_json(r_result_json, make_error_json("Out of memory allocating output archive buffer"));
				return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
			}
		}

		std::string json;
		append_dict_json(json, res, true);
		set_result_json(r_result_json, json);
		return ok ? 0 : (int(res.get("error", 1)) != 0 ? int32_t(res.get("error", 1)) : 1);
	} catch (const std::exception &e) {
		set_result_json(r_result_json, make_error_json(e.what()));
		return 1;
	} catch (...) {
		set_result_json(r_result_json, make_error_json("Unhandled exception in garden_baker_pack_resources_batch"));
		return 1;
	}
}

int32_t garden_baker_pack_animations_v1(
		const char *p_entries_json_utf8,
		const char *p_output_path,
		const garden_baker_gpak_batch_options *p_options,
		uint8_t **r_out_bytes,
		size_t *r_out_size,
		char **r_result_json) {
	if (r_out_bytes != nullptr) {
		*r_out_bytes = nullptr;
	}
	if (r_out_size != nullptr) {
		*r_out_size = 0;
	}
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Array entries;
		std::string err;
		if (!parse_animation_entries_json(p_entries_json_utf8, entries, err)) {
			set_result_json(r_result_json, make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		const String out_path = (p_output_path != nullptr && p_output_path[0] != '\0') ? String::utf8(p_output_path) : String();
		const Dictionary opts = make_gpak_options_dict(p_options);
		Dictionary res = GardenBaker::execute_animation_batch_to_gpak_v1(entries, out_path, opts);
		const bool ok = bool(res.get("ok", false));
		if (ok && out_path.is_empty() && res.has("bytes")) {
			if (!copy_out_bytes(PackedByteArray(res["bytes"]), r_out_bytes, r_out_size)) {
				set_result_json(r_result_json, make_error_json("Out of memory allocating output archive buffer"));
				return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
			}
		}

		std::string json;
		append_dict_json(json, res, true);
		set_result_json(r_result_json, json);
		return ok ? 0 : (int(res.get("error", 1)) != 0 ? int32_t(res.get("error", 1)) : 1);
	} catch (const std::exception &e) {
		set_result_json(r_result_json, make_error_json(e.what()));
		return 1;
	} catch (...) {
		set_result_json(r_result_json, make_error_json("Unhandled exception in garden_baker_pack_animations_v1"));
		return 1;
	}
}

int32_t garden_baker_compile_animations_v1(
		const char *p_entries_json_utf8,
		int32_t p_max_threads,
		int32_t p_compress_resource,
		char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Array entries;
		std::string err;
		if (!parse_animation_entries_json(p_entries_json_utf8, entries, err)) {
			set_result_json(r_result_json, make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		Dictionary opts;
		opts["max_threads"] = p_max_threads;
		opts["compress_resource"] = (p_compress_resource != 0);
		const Dictionary res = GardenBaker::execute_animation_clips_compile_v1(entries, opts);

		std::string json = "{\"ok\":";
		const bool ok = bool(res.get("ok", false));
		json.append(ok ? "true" : "false");
		json.append(",\"thread_count_used\":");
		json.append(std::to_string(int(res.get("thread_count_used", 0))));
		if (res.has("error_message")) {
			json.append(",\"error_message\":");
			append_json_string(json, String(res["error_message"]).std_string());
		}
		json.append(",\"results\":[");
		const Array results = res.get("results", Array());
		for (int64_t i = 0; i < results.size(); i++) {
			if (i > 0) {
				json.push_back(',');
			}
			const Dictionary item = results[i];
			const PackedByteArray bytes = item.get("bytes", PackedByteArray());
			json.append("{\"ok\":");
			json.append(bool(item.get("ok", false)) ? "true" : "false");
			json.append(",\"path\":");
			append_json_string(json, String(item.get("path", String())).std_string());
			json.append(",\"bytes_base64\":");
			append_json_string(json, base64_encode(bytes.ptr(), static_cast<size_t>(bytes.size())));
			json.append(",\"error\":");
			append_json_string(json, String(item.get("error", String())).std_string());
			json.push_back('}');
		}
		json.append("]}");
		set_result_json(r_result_json, json);
		return ok ? 0 : 1;
	} catch (const std::exception &e) {
		set_result_json(r_result_json, make_error_json(e.what()));
		return 1;
	} catch (...) {
		set_result_json(r_result_json, make_error_json("Unhandled exception in garden_baker_compile_animations_v1"));
		return 1;
	}
}

} // extern "C"
