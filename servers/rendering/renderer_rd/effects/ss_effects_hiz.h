/**************************************************************************/
/*  ss_effects_hiz.h                                                      */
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

#include "core/math/vector2i.h"
#include "core/string/string_name.h"
#include "core/templates/rid.h"

namespace RendererRD {

struct DepthPyramidBinding {
	StringName hiz_scope;
	StringName normal_scope;
	uint32_t hiz_base_mip = 0;
};

struct DepthPyramidCacheEntry {
	enum Scope : uint8_t {
		SCOPE_NONE,
		SCOPE_SSR,
		SCOPE_SSGI,
		SCOPE_UNIFIED,
	};

	uint64_t frame = UINT64_MAX;
	uintptr_t buffers_ptr = 0;
	uint32_t view_count = 0;
	RID depth_slice0;
	RID normal_slice0;
	Size2i size;
	uint32_t mipmaps = 0;
	bool half_size = false;
	bool valid = false;
	Scope scope = SCOPE_NONE;

	bool matches(const DepthPyramidCacheEntry &p_other) const {
		return valid &&
				frame == p_other.frame &&
				buffers_ptr == p_other.buffers_ptr &&
				view_count == p_other.view_count &&
				depth_slice0 == p_other.depth_slice0 &&
				normal_slice0 == p_other.normal_slice0 &&
				size == p_other.size &&
				mipmaps == p_other.mipmaps &&
				half_size == p_other.half_size;
	}
};

} //namespace RendererRD
