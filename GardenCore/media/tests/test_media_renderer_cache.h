/**************************************************************************/
/*  test_media_renderer_cache.h                                           */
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

#include "tests/test_macros.h"

#ifdef RD_ENABLED

#include "GardenCore/media/media_renderer_rd.h"

namespace TestGardenMediaCache {

TEST_CASE("[GardenMedia] compute_static_resolve_hash tracks resolve inputs and ignores transform or medium") {
	MediaRendererRD::InstanceGPU a = {};
	a.origin_voxel[3] = 0.25f;
	a.size_step[0] = 4.0f;
	a.size_step[1] = 2.0f;
	a.size_step[2] = 4.0f;
	a.shape[0] = 1.0f;
	a.shape[1] = 0.2f;
	a.shape[2] = 0.5f;
	a.shape[3] = 0.4f;
	a.noise_offset[0] = 1.5f;
	a.bricks[0] = 2u;
	a.bricks[1] = 1u;
	a.bricks[2] = 2u;
	a.bricks[3] = 0u;
	a.lattice[0] = 17u;
	a.lattice[1] = 9u;
	a.lattice[2] = 17u;
	a.info[0] = 1u;

	uint64_t h0 = MediaRendererRD::compute_static_resolve_hash(a);

	MediaRendererRD::InstanceGPU moved = a;
	moved.local_to_world[3] = 99.0f;
	moved.size_step[3] = 2.0f;
	moved.detail[0] = 0.8f;
	CHECK(MediaRendererRD::compute_static_resolve_hash(moved) == h0);

	MediaRendererRD::InstanceGPU scrolled = a;
	scrolled.noise_offset[0] = 1.6f;
	CHECK(MediaRendererRD::compute_static_resolve_hash(scrolled) != h0);

	MediaRendererRD::InstanceGPU denser = a;
	denser.shape[0] = 1.5f;
	CHECK(MediaRendererRD::compute_static_resolve_hash(denser) != h0);

	MediaRendererRD::InstanceGPU reboxed = a;
	reboxed.size_step[1] = 3.0f;
	CHECK(MediaRendererRD::compute_static_resolve_hash(reboxed) != h0);
}

TEST_CASE("[GardenMedia] Smoke volumes are updated at the set rate and held in between") {
	using RendererRD::MediaRenderer;
	uint64_t last = 0;
	CHECK(MediaRenderer::take_update(0, 5, last));
	CHECK(last == 0);

	uint32_t updates = 0;
	last = 1000000;
	for (uint64_t now = 1000000; now < 2000000; now += 1500) {
		updates += MediaRenderer::take_update(60, now, last) ? 1 : 0;
	}
	CHECK(updates >= 58);
	CHECK(updates <= 60);

	updates = 0;
	for (uint64_t now = 3000000; now < 4000000; now += 40000) {
		updates += MediaRenderer::take_update(60, now, last) ? 1 : 0;
	}
	CHECK(updates == 25);

	CHECK_FALSE(MediaRenderer::holds_splats(0, 100));
	CHECK_FALSE(MediaRenderer::holds_splats(60, MediaRenderer::NOTHING_HELD));
	CHECK(MediaRenderer::holds_splats(60, 16667));
	CHECK_FALSE(MediaRenderer::holds_splats(60, 200000));

	uint64_t held = MediaRenderer::add_held(60, 1500, MediaRenderer::NOTHING_HELD);
	CHECK(held == MediaRenderer::NOTHING_HELD);
	held = MediaRenderer::add_held(60, 1500, 0);
	CHECK(held == 1500);
	held = MediaRenderer::add_held(60, 900000, held);
	CHECK(held == 1500 + 16666);
	CHECK(MediaRenderer::holds_splats(60, held));
}

} //namespace TestGardenMediaCache

#endif
