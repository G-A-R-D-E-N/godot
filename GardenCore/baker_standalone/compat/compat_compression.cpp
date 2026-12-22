/**************************************************************************/
/*  compat_compression.cpp                                                */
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

#include "core/io/compression.h"

#include <zstd.h>

int64_t Compression::get_max_compressed_buffer_size(int64_t p_src_size, Mode p_mode) {
	if (p_mode != MODE_ZSTD || p_src_size < 0) {
		return -1;
	}
	const size_t bound = ZSTD_compressBound(static_cast<size_t>(p_src_size));
	return ZSTD_isError(bound) ? -1 : static_cast<int64_t>(bound);
}

int64_t Compression::compress(uint8_t *p_dst, const uint8_t *p_src, int64_t p_src_size, Mode p_mode) {
	if (p_mode != MODE_ZSTD || p_dst == nullptr || p_src_size < 0 || (p_src_size > 0 && p_src == nullptr)) {
		return -1;
	}
	const size_t bound = ZSTD_compressBound(static_cast<size_t>(p_src_size));
	if (ZSTD_isError(bound)) {
		return -1;
	}
	const size_t csize = ZSTD_compress(p_dst, bound, p_src, static_cast<size_t>(p_src_size), 3);
	return ZSTD_isError(csize) ? -1 : static_cast<int64_t>(csize);
}
