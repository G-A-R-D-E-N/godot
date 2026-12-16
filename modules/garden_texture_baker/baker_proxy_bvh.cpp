/**************************************************************************/
/*  baker_proxy_bvh.cpp                                                   */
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

#include "baker_proxy_bvh.h"

#include <algorithm>
#include <vector>

namespace GardenScenery {

// Invariant: children sit after their parent and have one parent, so the walk visits each node once.
bool valid_bvh(const Bvh &bvh, int id_limit) {
	if (bvh.triangle_count < 0) {
		return false;
	}
	if (bvh.triangle_count == 0) {
		return true;
	}
	if (bvh.nodes == nullptr || bvh.triangles == nullptr || bvh.ids == nullptr || bvh.node_count < 1) {
		return false;
	}
	std::vector<int> depth(static_cast<std::size_t>(bvh.node_count), 0);
	for (int i = 0; i < bvh.node_count; i++) {
		const BvhNode &n = bvh.nodes[i];
		if (n.first < 0) {
			return false;
		}
		if (n.count > 0) {
			if (n.count > bvh.triangle_count - n.first) {
				return false;
			}
			continue;
		}
		if (n.first <= i || n.first >= bvh.node_count - 1 || depth[i] >= BVH_TRACE_STACK - 2) {
			return false;
		}
		for (int child = n.first; child <= n.first + 1; child++) {
			if (depth[child] != 0) {
				return false;
			}
			depth[child] = depth[i] + 1;
		}
	}
	return std::all_of(bvh.ids, bvh.ids + bvh.triangle_count, [id_limit](int32_t id) { return id >= 0 && id < id_limit; });
}

} // namespace GardenScenery
