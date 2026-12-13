/**************************************************************************/
/*  test_ss_effects_hiz.cpp                                               */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_ss_effects_hiz)

#ifdef RD_ENABLED

#include "servers/rendering/renderer_rd/effects/ss_effects_hiz.h"

namespace TestSSEffectsHiz {

TEST_CASE("[SSEffects] DepthPyramidCacheEntry matches identical same-frame pyramid and rejects mismatches") {
	RendererRD::DepthPyramidCacheEntry cached;
	cached.frame = 42;
	cached.buffers_ptr = 0x1000;
	cached.view_count = 1;
	cached.depth_slice0 = RID::from_uint64(101);
	cached.normal_slice0 = RID::from_uint64(202);
	cached.size = Size2i(960, 540);
	cached.mipmaps = 10;
	cached.half_size = true;
	cached.valid = true;
	cached.scope = RendererRD::DepthPyramidCacheEntry::SCOPE_SSGI;

	RendererRD::DepthPyramidCacheEntry wanted = cached;
	wanted.scope = RendererRD::DepthPyramidCacheEntry::SCOPE_SSR;
	CHECK(cached.matches(wanted));
	CHECK(cached.scope == RendererRD::DepthPyramidCacheEntry::SCOPE_SSGI);

	cached.scope = RendererRD::DepthPyramidCacheEntry::SCOPE_SSR;
	wanted.scope = RendererRD::DepthPyramidCacheEntry::SCOPE_SSGI;
	CHECK(cached.matches(wanted));
	CHECK(cached.scope == RendererRD::DepthPyramidCacheEntry::SCOPE_SSR);

	RendererRD::DepthPyramidCacheEntry wrong_frame = wanted;
	wrong_frame.frame = 43;
	CHECK_FALSE(cached.matches(wrong_frame));

	RendererRD::DepthPyramidCacheEntry wrong_size = wanted;
	wrong_size.size = Size2i(1920, 1080);
	CHECK_FALSE(cached.matches(wrong_size));

	RendererRD::DepthPyramidCacheEntry wrong_half = wanted;
	wrong_half.half_size = false;
	CHECK_FALSE(cached.matches(wrong_half));

	RendererRD::DepthPyramidCacheEntry wrong_depth = wanted;
	wrong_depth.depth_slice0 = RID::from_uint64(102);
	CHECK_FALSE(cached.matches(wrong_depth));

	RendererRD::DepthPyramidCacheEntry empty_cached;
	CHECK_FALSE(empty_cached.matches(wanted));
}

} //namespace TestSSEffectsHiz

#endif
