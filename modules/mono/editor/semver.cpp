/**************************************************************************/
/*  semver.cpp                                                            */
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

#include "semver.h"

bool godotsharp::SemVer::parse_digit_only_field(const String &p_field, uint64_t &r_result) {
	const int len = p_field.length();
	if (len == 0) {
		return false;
	}

	int64_t integer = 0;
	const char32_t *ptr = p_field.ptr();

	for (int i = 0; i < len; i++) {
		char32_t c = ptr[i];
		if (is_digit(c)) {
			bool overflow = ((uint64_t)integer > UINT64_MAX / 10) || ((uint64_t)integer == UINT64_MAX / 10 && c > '5');
			ERR_FAIL_COND_V_MSG(overflow, false, "Cannot represent '" + p_field + "' as a 64-bit unsigned integer, since the value is too large.");
			integer *= 10;
			integer += c - '0';
		} else {
			return false;
		}
	}

	r_result = (uint64_t)integer;
	return true;
}

int godotsharp::SemVer::cmp(const godotsharp::SemVer &p_a, const godotsharp::SemVer &p_b) {
	if (p_a.major != p_b.major) {
		return p_a.major > p_b.major ? 1 : -1;
	}

	if (p_a.minor != p_b.minor) {
		return p_a.minor > p_b.minor ? 1 : -1;
	}

	if (p_a.patch != p_b.patch) {
		return p_a.patch > p_b.patch ? 1 : -1;
	}

	if (p_a.prerelease.is_empty() && p_b.prerelease.is_empty()) {
		return 0;
	}

	if (p_a.prerelease.is_empty() || p_b.prerelease.is_empty()) {
		return p_a.prerelease.is_empty() ? 1 : -1;
	}

	if (p_a.prerelease != p_b.prerelease) {
		const int a_len = p_a.prerelease.length();
		const int b_len = p_b.prerelease.length();
		const char32_t *a_ptr = p_a.prerelease.ptr();
		const char32_t *b_ptr = p_b.prerelease.ptr();

		int a_pos = 0;
		int b_pos = 0;

		while (true) {
			const int a_dot = p_a.prerelease.find_char('.', a_pos);
			const int b_dot = p_b.prerelease.find_char('.', b_pos);
			const int a_end = (a_dot == -1) ? a_len : a_dot;
			const int b_end = (b_dot == -1) ? b_len : b_dot;
			const int a_seg_len = a_end - a_pos;
			const int b_seg_len = b_end - b_pos;

			bool equal = (a_seg_len == b_seg_len);
			if (equal) {
				for (int i = 0; i < a_seg_len; i++) {
					if (a_ptr[a_pos + i] != b_ptr[b_pos + i]) {
						equal = false;
						break;
					}
				}
			}

			if (!equal) {
				const String a_field = p_a.prerelease.substr(a_pos, a_seg_len);
				const String b_field = p_b.prerelease.substr(b_pos, b_seg_len);

				uint64_t a_num;
				bool a_is_digit_only = parse_digit_only_field(a_field, a_num);

				uint64_t b_num;
				bool b_is_digit_only = parse_digit_only_field(b_field, b_num);

				if (a_is_digit_only && b_is_digit_only) {
					if (a_num != b_num) {
						return a_num > b_num ? 1 : -1;
					}
				} else if (a_is_digit_only || b_is_digit_only) {
					return b_is_digit_only ? 1 : -1;
				} else {
					return a_field > b_field ? 1 : -1;
				}
			}

			if (a_dot == -1 || b_dot == -1) {
				if (a_dot != b_dot) {
					return a_dot != -1 ? 1 : -1;
				}
				break;
			}

			a_pos = a_dot + 1;
			b_pos = b_dot + 1;
		}
	}

	return 0;
}

bool godotsharp::SemVerParser::parse(const String &p_ver_text, godotsharp::SemVer &r_semver) {
	if (!regex.is_valid() && regex.get_pattern().is_empty()) {
		regex.compile("^(?P<major>0|[1-9]\\d*)\\.(?P<minor>0|[1-9]\\d*)\\.(?P<patch>0|[1-9]\\d*)(?:-(?P<prerelease>(?:0|[1-9]\\d*|\\d*[a-zA-Z-][0-9a-zA-Z-]*)(?:\\.(?:0|[1-9]\\d*|\\d*[a-zA-Z-][0-9a-zA-Z-]*))*))?(?:\\+(?P<buildmetadata>[0-9a-zA-Z-]+(?:\\.[0-9a-zA-Z-]+)*))?$");
		ERR_FAIL_COND_V(!regex.is_valid(), false);
	}

	Ref<RegExMatch> match = regex.search(p_ver_text);

	if (match.is_valid()) {
		r_semver = SemVer(
				match->get_string("major").to_int(),
				match->get_string("minor").to_int(),
				match->get_string("patch").to_int(),
				match->get_string("prerelease"),
				match->get_string("buildmetadata"));
		return true;
	}

	return false;
}
