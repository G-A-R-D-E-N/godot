/**************************************************************************/
/*  compat_md5.cpp                                                        */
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

#include "core/crypto/crypto_core.h"

#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t MD5_TURNS[4][4] = { { 7, 12, 17, 22 }, { 5, 9, 14, 20 }, { 4, 11, 16, 23 }, { 6, 10, 15, 21 } };

void add_md5_block(uint32_t r_state[4], const uint8_t *p_block) {
	uint32_t words[16];
	std::memcpy(words, p_block, sizeof(words));
	uint32_t a = r_state[0], b = r_state[1], c = r_state[2], d = r_state[3];
	for (uint32_t i = 0; i < 64U; i++) {
		uint32_t mixed = 0U;
		uint32_t word = 0U;
		switch (i / 16U) {
			case 0:
				mixed = (b & c) | (~b & d);
				word = i;
				break;
			case 1:
				mixed = (d & b) | (~d & c);
				word = (5U * i + 1U) % 16U;
				break;
			case 2:
				mixed = b ^ c ^ d;
				word = (3U * i + 5U) % 16U;
				break;
			default:
				mixed = c ^ (b | ~d);
				word = (7U * i) % 16U;
				break;
		}
		const uint32_t sum = a + mixed + static_cast<uint32_t>(std::floor(std::fabs(std::sin(double(i + 1U))) * 4294967296.0)) + words[word];
		const uint32_t turn = MD5_TURNS[i / 16U][i % 4U];
		a = d;
		d = c;
		c = b;
		b += (sum << turn) | (sum >> (32U - turn));
	}
	r_state[0] += a;
	r_state[1] += b;
	r_state[2] += c;
	r_state[3] += d;
}

} // namespace

Error CryptoCore::md5(const uint8_t *p_src, size_t p_src_len, unsigned char r_hash[16]) {
	uint32_t state[4] = { 0x67452301U, 0xefcdab89U, 0x98badcfeU, 0x10325476U };
	size_t at = 0;
	for (; at + 64U <= p_src_len; at += 64U) {
		add_md5_block(state, p_src + at);
	}
	uint8_t tail[128] = {};
	const size_t left = p_src_len - at;
	if (left > 0U) {
		std::memcpy(tail, p_src + at, left);
	}
	tail[left] = 0x80U;
	const size_t tail_size = left < 56U ? 64U : 128U;
	const uint64_t bits = static_cast<uint64_t>(p_src_len) * 8U;
	std::memcpy(tail + tail_size - 8U, &bits, sizeof(bits));
	add_md5_block(state, tail);
	if (tail_size == 128U) {
		add_md5_block(state, tail + 64U);
	}
	std::memcpy(r_hash, state, sizeof(state));
	return OK;
}
