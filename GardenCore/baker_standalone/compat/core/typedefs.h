/**************************************************************************/
/*  typedefs.h                                                            */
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

#include "core/error/error_list.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>

inline void _garden_compat_warn_print(const char *p_msg) {
	std::fprintf(stderr, "%s\n", (p_msg != nullptr) ? p_msg : "");
}

#ifndef WARN_PRINT
#define WARN_PRINT(m_msg) _garden_compat_warn_print(m_msg)
#endif

#ifndef ERR_FAIL_COND_V_MSG
#define ERR_FAIL_COND_V_MSG(m_cond, m_retval, m_msg) \
	do { \
		if (m_cond) { \
			_garden_compat_warn_print(m_msg); \
			return m_retval; \
		} \
	} while (0)
#endif

#ifndef _FORCE_INLINE_
#if defined(_MSC_VER)
#define _FORCE_INLINE_ __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define _FORCE_INLINE_ __attribute__((always_inline)) inline
#else
#define _FORCE_INLINE_ inline
#endif
#endif

#ifndef _STR
#define _STR(m_x) #m_x
#define _MKSTR(m_x) _STR(m_x)
#endif

template <typename T, typename T2 = T>
constexpr auto MIN(const T m_a, const T2 m_b) {
	return (m_a < m_b) ? m_a : m_b;
}

template <typename T, typename T2 = T>
constexpr auto MAX(const T m_a, const T2 m_b) {
	return (m_a > m_b) ? m_a : m_b;
}

template <typename T, typename T2 = T, typename T3 = T>
constexpr auto CLAMP(const T m_a, const T2 m_min, const T3 m_max) {
	return (m_a < m_min) ? m_min : ((m_a > m_max) ? m_max : m_a);
}

#ifdef REAL_T_IS_DOUBLE
typedef double real_t;
#else
typedef float real_t;
#endif
