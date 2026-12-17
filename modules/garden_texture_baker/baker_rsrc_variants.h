/**************************************************************************/
/*  baker_rsrc_variants.h                                                 */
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

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/variant/variant.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace GardenBaker {

struct RsrcByteSink {
	std::vector<uint8_t> data;

	void put_bytes(const void *p_src, size_t p_len) {
		if (p_len == 0) {
			return;
		}
		const size_t old = data.size();
		data.resize(old + p_len);
		std::memcpy(data.data() + old, p_src, p_len);
	}

	void put_u16(uint16_t p_v) {
		const uint8_t b[2] = { static_cast<uint8_t>(p_v & 0xFFu), static_cast<uint8_t>((p_v >> 8) & 0xFFu) };
		put_bytes(b, 2);
	}

	void put_u32(uint32_t p_v) {
		const uint8_t b[4] = {
			static_cast<uint8_t>(p_v & 0xFFu),
			static_cast<uint8_t>((p_v >> 8) & 0xFFu),
			static_cast<uint8_t>((p_v >> 16) & 0xFFu),
			static_cast<uint8_t>((p_v >> 24) & 0xFFu),
		};
		put_bytes(b, 4);
	}

	void put_u64(uint64_t p_v) {
		put_u32(static_cast<uint32_t>(p_v & 0xFFFFFFFFULL));
		put_u32(static_cast<uint32_t>(p_v >> 32));
	}

	void patch_u32(size_t p_pos, uint32_t p_v) {
		data[p_pos + 0] = static_cast<uint8_t>(p_v & 0xFFu);
		data[p_pos + 1] = static_cast<uint8_t>((p_v >> 8) & 0xFFu);
		data[p_pos + 2] = static_cast<uint8_t>((p_v >> 16) & 0xFFu);
		data[p_pos + 3] = static_cast<uint8_t>((p_v >> 24) & 0xFFu);
	}

	void patch_u64(size_t p_pos, uint64_t p_v) {
		patch_u32(p_pos, static_cast<uint32_t>(p_v & 0xFFFFFFFFULL));
		patch_u32(p_pos + 4, static_cast<uint32_t>(p_v >> 32));
	}

	void put_f32(float p_v) {
		uint32_t bits = 0;
		std::memcpy(&bits, &p_v, sizeof(bits));
		put_u32(bits);
	}

	void put_f64(double p_v) {
		uint64_t bits = 0;
		std::memcpy(&bits, &p_v, sizeof(bits));
		put_u64(bits);
	}

	void put_real(real_t p_v) {
#ifdef REAL_T_IS_DOUBLE
		put_f64(static_cast<double>(p_v));
#else
		put_f32(static_cast<float>(p_v));
#endif
	}

	void put_unicode_string(const String &p_str, bool p_bit_on_len = false) {
		const CharString utf8 = p_str.utf8();
		const uint32_t len = static_cast<uint32_t>(utf8.length() + 1);
		put_u32(p_bit_on_len ? (len | 0x80000000U) : len);
		put_bytes(utf8.get_data(), len);
	}

	void pad4(size_t p_len) {
		const size_t extra = (4U - (p_len % 4U)) % 4U;
		static const uint8_t zeros[4] = { 0, 0, 0, 0 };
		put_bytes(zeros, extra);
	}
};

struct RsrcStringTable {
	HashMap<String, uint32_t> map;
	std::vector<String> list;

	uint32_t intern(const String &p_str) {
		const uint32_t *existing = map.getptr(p_str);
		if (existing != nullptr) {
			return *existing;
		}
		const uint32_t idx = static_cast<uint32_t>(list.size());
		map[p_str] = idx;
		list.push_back(p_str);
		return idx;
	}
};

bool write_rsrc_variant_value(RsrcByteSink &r_out, const Variant &p_var, const RsrcStringTable &p_st, String &r_error);

} // namespace GardenBaker
