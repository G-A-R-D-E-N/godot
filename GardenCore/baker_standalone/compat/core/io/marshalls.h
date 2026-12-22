/**************************************************************************/
/*  marshalls.h                                                           */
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

#include "core/typedefs.h"

static inline unsigned int encode_uint16(uint16_t p_uint, uint8_t *p_arr) {
	p_arr[0] = static_cast<uint8_t>(p_uint & 0xFFU);
	p_arr[1] = static_cast<uint8_t>((p_uint >> 8U) & 0xFFU);
	return sizeof(uint16_t);
}

static inline unsigned int encode_uint32(uint32_t p_uint, uint8_t *p_arr) {
	p_arr[0] = static_cast<uint8_t>(p_uint & 0xFFU);
	p_arr[1] = static_cast<uint8_t>((p_uint >> 8U) & 0xFFU);
	p_arr[2] = static_cast<uint8_t>((p_uint >> 16U) & 0xFFU);
	p_arr[3] = static_cast<uint8_t>((p_uint >> 24U) & 0xFFU);
	return sizeof(uint32_t);
}

static inline unsigned int encode_uint64(uint64_t p_uint, uint8_t *p_arr) {
	for (int i = 0; i < 8; i++) {
		p_arr[i] = static_cast<uint8_t>(p_uint & 0xFFU);
		p_uint >>= 8U;
	}
	return sizeof(uint64_t);
}

static inline uint16_t decode_uint16(const uint8_t *p_arr) {
	return static_cast<uint16_t>(p_arr[0]) | (static_cast<uint16_t>(p_arr[1]) << 8U);
}

static inline uint32_t decode_uint32(const uint8_t *p_arr) {
	return static_cast<uint32_t>(p_arr[0]) |
			(static_cast<uint32_t>(p_arr[1]) << 8U) |
			(static_cast<uint32_t>(p_arr[2]) << 16U) |
			(static_cast<uint32_t>(p_arr[3]) << 24U);
}

static inline uint64_t decode_uint64(const uint8_t *p_arr) {
	uint64_t u = 0;
	for (int i = 7; i >= 0; i--) {
		u = (u << 8U) | static_cast<uint64_t>(p_arr[i]);
	}
	return u;
}
