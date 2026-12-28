/**************************************************************************/
/*  string_utils.cpp                                                      */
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

#include "string_utils.h"

#include "core/io/file_access.h"
#include "core/string/string_builder.h"

#include <cstdio>

namespace {

int sfind(const String &p_text, int p_from) {
	if (p_from < 0) {
		return -1;
	}

	const int len = p_text.length();
	if (len < 2) {
		return -1;
	}

	const char32_t *src = p_text.get_data();
	const int limit = len - 2;

	for (int i = p_from; i <= limit; i++) {
		if (src[i] == '%') {
			char32_t c = src[i + 1];
			if (c == 's' || (c >= '0' && c <= '5')) {
				return i;
			}
		}
	}

	return -1;
}
} // namespace

String sformat(const String &p_text, const String &p1, const String &p2,
		const String &p3, const String &p4, const String &p5, const String &p6) {
	if (p_text.length() < 2) {
		return p_text;
	}

	int result = sfind(p_text, 0);
	if (result < 0) {
		return p_text;
	}

	const String *args[6] = { &p1, &p2, &p3, &p4, &p5, &p6 };

	StringBuilder new_string;

	int findex = 0;
	int search_from = 0;

	do {
		char32_t c = p_text[result + 1];

		int req_index = (c == 's' ? findex++ : c - '0');

		if (result > search_from) {
			new_string.append(p_text.substr(search_from, result - search_from));
		}
		new_string.append(*args[req_index]);
		search_from = result + 2;
	} while ((result = sfind(p_text, search_from)) >= 0);

	if (search_from < p_text.length()) {
		new_string.append(p_text.substr(search_from));
	}

	return new_string.as_string();
}

#ifdef TOOLS_ENABLED
bool is_csharp_keyword(const String &p_name) {
	// Reserved keywords

	const int len = p_name.length();
	if (len < 2 || len > 10) {
		return false;
	}

	switch (p_name[0]) {
		case 'a':
			return p_name == "abstract" || p_name == "as";
		case 'b':
			return p_name == "base" || p_name == "bool" || p_name == "break" || p_name == "byte";
		case 'c':
			return p_name == "case" || p_name == "catch" || p_name == "char" || p_name == "checked" ||
					p_name == "class" || p_name == "const" || p_name == "continue";
		case 'd':
			return p_name == "decimal" || p_name == "default" || p_name == "delegate" || p_name == "do" || p_name == "double";
		case 'e':
			return p_name == "else" || p_name == "enum" || p_name == "event" || p_name == "explicit" || p_name == "extern";
		case 'f':
			return p_name == "false" || p_name == "finally" || p_name == "fixed" || p_name == "float" ||
					p_name == "for" || p_name == "foreach";
		case 'g':
			return p_name == "goto";
		case 'i':
			return p_name == "if" || p_name == "implicit" || p_name == "in" || p_name == "int" ||
					p_name == "interface" || p_name == "internal" || p_name == "is";
		case 'l':
			return p_name == "lock" || p_name == "long";
		case 'n':
			return p_name == "namespace" || p_name == "new" || p_name == "null";
		case 'o':
			return p_name == "object" || p_name == "operator" || p_name == "out" || p_name == "override";
		case 'p':
			return p_name == "params" || p_name == "private" || p_name == "protected" || p_name == "public";
		case 'r':
			return p_name == "readonly" || p_name == "ref" || p_name == "return";
		case 's':
			return p_name == "sbyte" || p_name == "sealed" || p_name == "short" || p_name == "sizeof" ||
					p_name == "stackalloc" || p_name == "static" || p_name == "string" || p_name == "struct" || p_name == "switch";
		case 't':
			return p_name == "this" || p_name == "throw" || p_name == "true" || p_name == "try" || p_name == "typeof";
		case 'u':
			return p_name == "uint" || p_name == "ulong" || p_name == "unchecked" || p_name == "unsafe" ||
					p_name == "ushort" || p_name == "using";
		case 'v':
			return p_name == "virtual" || p_name == "volatile" || p_name == "void";
		case 'w':
			return p_name == "while";
		default:
			return false;
	}
}

String escape_csharp_keyword(const String &p_name) {
	return is_csharp_keyword(p_name) ? "@" + p_name : p_name;
}
#endif

Error read_all_file_utf8(const String &p_path, String &r_content) {
	Vector<uint8_t> sourcef;
	Error err;
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ, &err);
	ERR_FAIL_COND_V_MSG(err != OK, err, "Cannot open file '" + p_path + "'.");

	uint64_t len = f->get_length();
	ERR_FAIL_COND_V(sourcef.resize_uninitialized(len + 1) != OK, ERR_OUT_OF_MEMORY);
	uint8_t *w = sourcef.ptrw();
	uint64_t r = f->get_buffer(w, len);
	ERR_FAIL_COND_V(r != len, ERR_CANT_OPEN);
	w[len] = 0;

	String source;
	if (source.append_utf8((const char *)w, len) != OK) {
		ERR_FAIL_V(ERR_INVALID_DATA);
	}

	r_content = source;
	return OK;
}

// TODO: Move to variadic templates once we upgrade to C++11

String str_format(const char *p_format, ...) {
	va_list list;

	va_start(list, p_format);
	String res = str_format(p_format, list);
	va_end(list);

	return res;
}

#if defined(MINGW_ENABLED)
#define RSnprintf(m_buffer, m_count, m_format, m_args_copy) vsnprintf_s(m_buffer, m_count, _TRUNCATE, m_format, m_args_copy)
#define RScprintf(m_format, m_args_copy) _vscprintf(m_format, m_args_copy)
#else
#define RSnprintf(m_buffer, m_count, m_format, m_args_copy) vsnprintf(m_buffer, m_count, m_format, m_args_copy)
#define RScprintf(m_format, m_args_copy) vsnprintf(nullptr, 0, p_format, m_args_copy)
#endif

String str_format(const char *p_format, va_list p_list) {
	char *buffer = str_format_new(p_format, p_list);

	String res(buffer);
	memdelete_arr(buffer);

	return res;
}

char *str_format_new(const char *p_format, ...) {
	va_list list;

	va_start(list, p_format);
	char *res = str_format_new(p_format, list);
	va_end(list);

	return res;
}

char *str_format_new(const char *p_format, va_list p_list) {
	va_list list;

	va_copy(list, p_list);
	int len = RScprintf(p_format, list);
	va_end(list);

	len += 1; // for the trailing '/0'

	char *buffer(memnew_arr(char, len));

	va_copy(list, p_list);
	RSnprintf(buffer, len, p_format, list);
	va_end(list);

	return buffer;
}
