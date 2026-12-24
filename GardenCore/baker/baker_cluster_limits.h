/**************************************************************************/
/*  baker_cluster_limits.h                                                */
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

#include "servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.h"

#include <cstdint>
#include <vector>

namespace GardenBaker {

struct ClusterLimitCorner {
	float position[3] = {};
	float normal[3] = {};
	float color[3] = { 0.5f, 0.5f, 0.5f };
};

class ClusterLimits {
public:
	static constexpr int DISTANCE_COUNT = 8;
	static constexpr int STEP_COUNT = 10;
	static constexpr int UNCHANGED_STEP = 3;
	static constexpr uint32_t VERSION = 0x4D31U;

	struct Reading {
		float wrong = 0.0f;
		uint32_t clusters = 0U;
		uint32_t triangles = 0U;
	};

	void measure(const RendererRD::VisbufClusterDag::Result &p_tree, const std::vector<ClusterLimitCorner> &p_corners,
			const std::vector<uint32_t> &p_vertex_surface, const std::vector<uint8_t> &p_two_sided);
	void choose(const Reading p_readings[DISTANCE_COUNT][STEP_COUNT]);
	float move(float p_error) const;
	void apply(RendererRD::VisbufClusterDag::Result &r_tree) const;

private:
	float limits[DISTANCE_COUNT] = {};
};

} // namespace GardenBaker
