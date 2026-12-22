/**************************************************************************/
/*  compat_sha256.cpp                                                     */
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

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace {

// FIPS 180-4 derives SHA-256 initial state H0..H7 and round constants K[0..63]
// from the first 32 fractional bits of sqrt(p) (first 8 primes) and cbrt(p) (first 64 primes).
struct Sha256Constants {
	uint32_t h0[8] = {};
	uint32_t k[64] = {};

	static bool is_prime(int p_n) {
		for (int d = 2; d * d <= p_n; d++) {
			if (p_n % d == 0) {
				return false;
			}
		}
		return p_n >= 2;
	}

	static uint32_t frac_bits_u32(double p_val) {
		const double frac = p_val - std::floor(p_val);
		return static_cast<uint32_t>(std::floor(frac * 4294967296.0));
	}

	Sha256Constants() {
		int found = 0;
		for (int n = 2; found < 64; n++) {
			if (!is_prime(n)) {
				continue;
			}
			const double x = static_cast<double>(n);
			double r = 1.0;
			for (int i = 0; i < 32; i++) {
				r = (2.0 * r + x / (r * r)) / 3.0;
			}
			k[found] = frac_bits_u32(r);
			if (found < 8) {
				double s = x;
				for (int i = 0; i < 32; i++) {
					s = 0.5 * (s + x / s);
				}
				h0[found] = frac_bits_u32(s);
			}
			found++;
		}
	}
};

const Sha256Constants &sha256_constants() {
	static const Sha256Constants table;
	return table;
}

inline uint32_t rotr32(uint32_t p_x, uint32_t p_n) {
	return (p_x >> p_n) | (p_x << (32u - p_n));
}

void sha256_transform(uint32_t r_state[8], const uint8_t p_block[64]) {
	const Sha256Constants &consts = sha256_constants();
	uint32_t w[64];
	for (int i = 0; i < 16; i++) {
		w[i] = (static_cast<uint32_t>(p_block[i * 4 + 0]) << 24) |
				(static_cast<uint32_t>(p_block[i * 4 + 1]) << 16) |
				(static_cast<uint32_t>(p_block[i * 4 + 2]) << 8) |
				static_cast<uint32_t>(p_block[i * 4 + 3]);
	}
	for (int i = 16; i < 64; i++) {
		const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}

	uint32_t a = r_state[0];
	uint32_t b = r_state[1];
	uint32_t c = r_state[2];
	uint32_t d = r_state[3];
	uint32_t e = r_state[4];
	uint32_t f = r_state[5];
	uint32_t g = r_state[6];
	uint32_t h = r_state[7];

	for (int i = 0; i < 64; i++) {
		const uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
		const uint32_t ch = (e & f) ^ ((~e) & g);
		const uint32_t temp1 = h + s1 + ch + consts.k[i] + w[i];
		const uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
		const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		const uint32_t temp2 = s0 + maj;

		h = g;
		g = f;
		f = e;
		e = d + temp1;
		d = c;
		c = b;
		b = a;
		a = temp1 + temp2;
	}

	r_state[0] += a;
	r_state[1] += b;
	r_state[2] += c;
	r_state[3] += d;
	r_state[4] += e;
	r_state[5] += f;
	r_state[6] += g;
	r_state[7] += h;
}

} // namespace

Error CryptoCore::SHA256Context::start() {
	const Sha256Constants &consts = sha256_constants();
	std::memcpy(state, consts.h0, sizeof(state));
	bit_len = 0;
	buffer_len = 0;
	return OK;
}

Error CryptoCore::SHA256Context::update(const uint8_t *p_src, size_t p_len) {
	if (p_len == 0) {
		return OK;
	}
	if (p_src == nullptr) {
		return ERR_INVALID_PARAMETER;
	}
	bit_len += static_cast<uint64_t>(p_len) * 8ULL;
	size_t offset = 0;
	if (buffer_len > 0) {
		const size_t take = std::min(size_t(64) - buffer_len, p_len);
		std::memcpy(buffer + buffer_len, p_src, take);
		buffer_len += take;
		offset += take;
		if (buffer_len == 64) {
			sha256_transform(state, buffer);
			buffer_len = 0;
		}
	}
	while (offset + 64 <= p_len) {
		sha256_transform(state, p_src + offset);
		offset += 64;
	}
	if (offset < p_len) {
		buffer_len = p_len - offset;
		std::memcpy(buffer, p_src + offset, buffer_len);
	}
	return OK;
}

Error CryptoCore::SHA256Context::finish(uint8_t r_hash[32]) {
	buffer[buffer_len++] = 0x80u;
	if (buffer_len > 56) {
		std::memset(buffer + buffer_len, 0, 64 - buffer_len);
		sha256_transform(state, buffer);
		buffer_len = 0;
	}
	std::memset(buffer + buffer_len, 0, 56 - buffer_len);
	for (int i = 0; i < 8; i++) {
		buffer[56 + i] = static_cast<uint8_t>((bit_len >> (56 - i * 8)) & 0xFFu);
	}
	sha256_transform(state, buffer);
	for (int i = 0; i < 8; i++) {
		r_hash[i * 4 + 0] = static_cast<uint8_t>((state[i] >> 24) & 0xFFu);
		r_hash[i * 4 + 1] = static_cast<uint8_t>((state[i] >> 16) & 0xFFu);
		r_hash[i * 4 + 2] = static_cast<uint8_t>((state[i] >> 8) & 0xFFu);
		r_hash[i * 4 + 3] = static_cast<uint8_t>(state[i] & 0xFFu);
	}
	return OK;
}
