/**************************************************************************/
/*  test_visbuf_cluster_dag.cpp                                           */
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

TEST_FORCE_LINK(test_visbuf_cluster_dag)

#ifdef RD_ENABLED

#include "core/templates/hash_map.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"

#include <cmath>
#include <cstring>

namespace TestVisbufClusterDag {

using RendererRD::VisbufClusterDag;
using RendererRD::VisbufRangeList;
using RendererRD::VisbufResidentVertexGpu;

static void _build_uv_sphere(uint32_t p_rings, uint32_t p_sectors, float p_radius,
		LocalVector<VisbufResidentVertexGpu> &r_verts, LocalVector<uint32_t> &r_indices) {
	r_verts.clear();
	r_indices.clear();
	for (uint32_t r = 0; r <= p_rings; r++) {
		const float v = float(r) / float(p_rings);
		const float phi = v * float(Math::PI);
		const float sin_phi = std::sin(phi);
		const float cos_phi = std::cos(phi);
		for (uint32_t s = 0; s <= p_sectors; s++) {
			const float u = float(s) / float(p_sectors);
			const float theta = u * 2.0f * float(Math::PI);
			const float nx = sin_phi * std::cos(theta);
			const float ny = cos_phi;
			const float nz = sin_phi * std::sin(theta);

			VisbufResidentVertexGpu rv = {};
			rv.px = nx * p_radius;
			rv.py = ny * p_radius;
			rv.pz = nz * p_radius;
			const float l1 = std::abs(nx) + std::abs(ny) + std::abs(nz);
			float ox = l1 > 1e-6f ? nx / l1 : 0.0f;
			float oy = l1 > 1e-6f ? ny / l1 : 0.0f;
			if (nz < 0.0f) {
				const float tx = (1.0f - std::abs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
				const float ty = (1.0f - std::abs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
				ox = tx;
				oy = ty;
			}
			const int16_t qx = int16_t(Math::round(CLAMP(ox, -1.0f, 1.0f) * 32767.0f));
			const int16_t qy = int16_t(Math::round(CLAMP(oy, -1.0f, 1.0f) * 32767.0f));
			rv.normal_oct = uint32_t(uint16_t(qx)) | (uint32_t(uint16_t(qy)) << 16u);
			rv.u = u;
			rv.v = v;
			rv.tangent_oct_sign = 0x80000000u | 32766u | (16383u << 15u);
			rv.color_rgba8 = 0xFFFFFFFFu;
			r_verts.push_back(rv);
		}
	}

	const uint32_t stride = p_sectors + 1u;
	for (uint32_t r = 0; r < p_rings; r++) {
		for (uint32_t s = 0; s < p_sectors; s++) {
			const uint32_t i0 = r * stride + s;
			const uint32_t i1 = i0 + 1u;
			const uint32_t i2 = i0 + stride;
			const uint32_t i3 = i2 + 1u;
			if (r > 0) {
				r_indices.push_back(i0);
				r_indices.push_back(i2);
				r_indices.push_back(i1);
			}
			if (r + 1u < p_rings) {
				r_indices.push_back(i1);
				r_indices.push_back(i2);
				r_indices.push_back(i3);
			}
		}
	}
}

TEST_CASE("[VisbufClusterDag] Single-cluster fast path") {
	LocalVector<VisbufResidentVertexGpu> verts;
	verts.resize(4);
	memset(verts.ptr(), 0, 4 * sizeof(VisbufResidentVertexGpu));
	verts[0].px = 0.0f;
	verts[1].px = 1.0f;
	verts[2].px = 1.0f;
	verts[2].py = 1.0f;
	verts[3].py = 1.0f;
	const uint32_t idx[6] = { 0, 1, 2, 0, 2, 3 };

	VisbufClusterDag::Result dag;
	CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), idx, 6, dag));
	CHECK(dag.level_count == 1u);
	CHECK(dag.lod0_count == 1u);
	CHECK(dag.root_count == 1u);
	CHECK(dag.clusters.size() == 1u);
	CHECK(dag.clusters[0].lod_error == 0.0f);
	CHECK(dag.clusters[0].parent_error >= VisbufClusterDag::ROOT_PARENT_ERROR * 0.5f);
}

TEST_CASE("[VisbufClusterDag] Multi-level DAG monotonicity, shared group bounds, and exact crack-free cut") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	_build_uv_sphere(36u, 56u, 5.0f, verts, indices);

	VisbufClusterDag::Result dag;
	CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag));

	CHECK(dag.level_count >= 3u);
	CHECK(dag.lod0_count > dag.root_count);
	CHECK(dag.root_count >= 1u);

	HashMap<uint32_t, uint32_t> group_rep;
	HashMap<uint32_t, LocalVector<uint32_t>> group_parents;
	for (uint32_t i = 0; i < dag.clusters.size(); i++) {
		const VisbufClusterDag::Cluster &c = dag.clusters[i];
		CHECK(c.vertices.size() >= 3u);
		CHECK(c.vertices.size() <= 64u);
		CHECK(c.triangles.size() >= 3u);
		CHECK(c.triangles.size() <= 124u * 3u);
		CHECK(c.parent_error > c.lod_error);
		if (c.lod_level == 0u) {
			CHECK(c.lod_error == 0.0f);
		} else {
			CHECK(c.lod_error > 0.0f);
			group_parents[c.group_id].push_back(i);
		}
		if (c.parent_group_id != UINT32_MAX) {
			if (const uint32_t *rep = group_rep.getptr(c.parent_group_id)) {
				const VisbufClusterDag::Cluster &r = dag.clusters[*rep];
				CHECK(c.parent_error == r.parent_error);
				for (int k = 0; k < 4; k++) {
					CHECK(c.parent_lod_bounds[k] == r.parent_lod_bounds[k]);
				}
			} else {
				group_rep.insert(c.parent_group_id, i);
			}
		}
	}

	for (const KeyValue<uint32_t, uint32_t> &kv : group_rep) {
		const VisbufClusterDag::Cluster &child = dag.clusters[kv.value];
		const LocalVector<uint32_t> *parents = group_parents.getptr(kv.key);
		REQUIRE(parents != nullptr);
		CHECK(!parents->is_empty());
		for (uint32_t pi = 0; pi < parents->size(); pi++) {
			const VisbufClusterDag::Cluster &p = dag.clusters[(*parents)[pi]];
			CHECK(p.lod_error == child.parent_error);
			for (int k = 0; k < 4; k++) {
				CHECK(p.lod_bounds[k] == child.parent_lod_bounds[k]);
			}
		}
	}

	const float proj_scale_y = 703.74f;
	const float lod_error_px = 1.0f;
	const float distances[20] = {
		0.5f, 2.0f, 6.0f, 10.0f, 15.0f, 22.0f, 30.0f, 45.0f, 65.0f, 90.0f,
		130.0f, 180.0f, 260.0f, 380.0f, 550.0f, 800.0f, 1200.0f, 2000.0f, 3500.0f, 10000.0f
	};

	uint32_t near_active = 0u;
	uint32_t far_active = 0u;
	for (int di = 0; di < 20; di++) {
		const float cam[3] = { 0.0f, 0.0f, distances[di] };
		LocalVector<bool> active;
		active.resize(dag.clusters.size());
		uint32_t active_count = 0u;
		for (uint32_t i = 0; i < dag.clusters.size(); i++) {
			active[i] = VisbufClusterDag::is_cluster_active(dag.clusters[i], cam, proj_scale_y, lod_error_px);
			if (active[i]) {
				active_count++;
			}
		}
		if (di == 0) {
			near_active = active_count;
			CHECK(near_active == dag.lod0_count);
		}
		if (di == 19) {
			far_active = active_count;
			CHECK(far_active == dag.root_count);
		}

		for (uint32_t leaf = 0; leaf < dag.lod0_count; leaf++) {
			uint32_t hits = active[leaf] ? 1u : 0u;
			uint32_t pg = dag.clusters[leaf].parent_group_id;
			while (pg != UINT32_MAX) {
				const LocalVector<uint32_t> *parents = group_parents.getptr(pg);
				REQUIRE(parents != nullptr);
				const uint32_t p0 = (*parents)[0];
				if (active[p0]) {
					hits++;
				}
				pg = dag.clusters[p0].parent_group_id;
			}
			CHECK(hits == 1u);
		}
	}
	CHECK(far_active < near_active);
}

TEST_CASE("[VisbufClusterDag] A large surface still gets coarse levels") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	_build_uv_sphere(200u, 300u, 5.0f, verts, indices);

	VisbufClusterDag::Result dag;
	CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag));
	CHECK(dag.lod0_count > 512u);
	uint32_t root_triangles = 0;
	for (const VisbufClusterDag::Cluster &c : dag.clusters) {
		if (c.parent_error >= VisbufClusterDag::ROOT_PARENT_ERROR) {
			root_triangles += c.triangles.size() / 3u;
		}
	}
	CHECK(root_triangles * 50u < indices.size() / 3u);
}

TEST_CASE("[VisbufClusterDag] Free ranges are joined and used again") {
	VisbufRangeList ranges;
	const uint32_t a = ranges.take(100u, 1000u);
	const uint32_t b = ranges.take(50u, 1000u);
	const uint32_t c = ranges.take(30u, 1000u);
	const uint32_t d = ranges.take(20u, 1000u);
	CHECK(a == 0u);
	CHECK(b == 100u);
	CHECK(c == 150u);
	CHECK(d == 180u);
	CHECK(ranges.get_end() == 200u);

	ranges.give_back(a, 100u);
	ranges.give_back(c, 30u);
	CHECK(ranges.get_hole_count() == 2u);
	CHECK(ranges.take(25u, 1000u) == c);
	ranges.give_back(c, 25u);
	CHECK(ranges.get_hole_count() == 2u);
	ranges.give_back(b, 50u);
	CHECK(ranges.get_hole_count() == 1u);
	CHECK(ranges.get_used() == 20u);
	CHECK(ranges.take(180u, 1000u) == 0u);
	CHECK(ranges.get_hole_count() == 0u);
	CHECK(ranges.take(801u, 1000u) == UINT32_MAX);
	CHECK(ranges.get_end() == 200u);

	ranges.give_back(d, 20u);
	CHECK(ranges.get_end() == 180u);
	ranges.give_back(0u, 180u);
	CHECK(ranges.get_end() == 0u);
	CHECK(ranges.get_used() == 0u);
	CHECK(ranges.get_hole_count() == 0u);
}

TEST_CASE("[VisbufClusterDag] Many mixed takes and returns never overlap") {
	VisbufRangeList ranges;
	LocalVector<uint8_t> taken;
	taken.resize_initialized(20000u);
	struct Held {
		uint32_t from;
		uint32_t count;
	};
	LocalVector<Held> held;
	uint32_t seed = 12345u;
	uint32_t overlaps = 0u;
	uint32_t expected_used = 0u;
	for (uint32_t step = 0; step < 20000u; step++) {
		seed = seed * 1664525u + 1013904223u;
		const uint32_t pick = seed >> 8u;
		if (held.size() < 200u && ((pick & 1u) != 0u || held.is_empty())) {
			const uint32_t count = 1u + (pick >> 1u) % 90u;
			const uint32_t from = ranges.take(count, taken.size());
			if (from == UINT32_MAX) {
				continue;
			}
			for (uint32_t i = from; i < from + count; i++) {
				overlaps += taken[i];
				taken[i] = 1u;
			}
			held.push_back({ from, count });
			expected_used += count;
		} else {
			const uint32_t index = (pick >> 1u) % held.size();
			const Held h = held[index];
			for (uint32_t i = h.from; i < h.from + h.count; i++) {
				taken[i] = 0u;
			}
			ranges.give_back(h.from, h.count);
			held.remove_at_unordered(index);
			expected_used -= h.count;
		}
	}
	CHECK(overlaps == 0u);
	CHECK(ranges.get_used() == expected_used);
	for (const Held &h : held) {
		ranges.give_back(h.from, h.count);
	}
	CHECK(ranges.get_end() == 0u);
	CHECK(ranges.get_hole_count() == 0u);
}

} // namespace TestVisbufClusterDag

#endif
