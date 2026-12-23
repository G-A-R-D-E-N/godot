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
#include "servers/rendering/renderer_rd/vgeo/visbuf_layer_merge.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_tree_file.h"

#include <cmath>
#include <cstring>

namespace TestVisbufClusterDag {

using RendererRD::VisbufClusterDag;
using RendererRD::VisbufLayerMerge;
using RendererRD::VisbufRangeList;
using RendererRD::VisbufResidentVertexGpu;
using RendererRD::VisbufTreeCluster;
using RendererRD::VisbufTreeFile;
using RendererRD::VisbufTreeHead;
using RendererRD::VisbufTreePackEntry;
using RendererRD::VisbufTreePackHead;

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

static void _build_loose_triangles(uint32_t p_count, float p_spread, float p_size, LocalVector<VisbufResidentVertexGpu> &r_verts, LocalVector<uint32_t> &r_indices) {
	r_verts.resize_initialized(p_count * 3u);
	r_indices.resize(p_count * 3u);
	uint32_t seed = 1u;
	const auto next = [&seed]() {
		seed = seed * 1664525u + 1013904223u;
		return float(seed >> 8u) / 16777216.0f;
	};
	for (uint32_t t = 0; t < p_count; t++) {
		const float centre[3] = { next() * p_spread, next() * p_spread, next() * p_spread };
		for (uint32_t k = 0; k < 3u; k++) {
			VisbufResidentVertexGpu &v = r_verts[t * 3u + k];
			v.px = centre[0] + (k == 1u ? p_size : 0.0f);
			v.py = centre[1] + (k == 2u ? p_size : 0.0f);
			v.pz = centre[2];
			r_indices[t * 3u + k] = t * 3u + k;
		}
	}
}

static uint32_t _count_full_detail_triangles(const VisbufClusterDag::Result &p_dag) {
	uint32_t count = 0u;
	for (const VisbufClusterDag::Cluster &c : p_dag.clusters) {
		count += c.lod_error == 0.0f ? c.triangles.size() / 3u : 0u;
	}
	return count;
}

TEST_CASE("[VisbufClusterDag] Triangles that are a single point end the build at once") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	_build_loose_triangles(700000u, 0.0f, 0.0f, verts, indices);

	VisbufClusterDag::Result dag;
	CHECK_FALSE(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag));
	CHECK(dag.fault != nullptr);
	CHECK(dag.dropped_triangles == 700000u);
	CHECK(dag.clusters.is_empty());
}

TEST_CASE("[VisbufClusterDag] A corner that is far away or no number") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	_build_loose_triangles(1000u, 10.0f, 0.1f, verts, indices);

	VisbufClusterDag::Result dag;
	for (const float bad : { float(NAN), float(INFINITY), float(-INFINITY) }) {
		verts[300].py = bad;
		CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag));
		CHECK(dag.fault == nullptr);
		CHECK(dag.dropped_triangles == 1u);
		CHECK(_count_full_detail_triangles(dag) == 999u);
	}

	verts[300].py = verts[301].py;
	verts[302] = verts[301];
	CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag));
	CHECK(dag.dropped_triangles == 0u);
	CHECK(_count_full_detail_triangles(dag) == 1000u);
	verts[300] = verts[301];
	CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag));
	CHECK(dag.dropped_triangles == 1u);

	verts[300].py = 1e18f;
	CHECK_FALSE(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag));
	CHECK(dag.fault != nullptr);
	CHECK(dag.clusters.is_empty());

	verts[300].py = 0.0f;
	indices[5] = verts.size();
	CHECK_FALSE(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag));
	CHECK(dag.fault != nullptr);
}

TEST_CASE("[VisbufClusterDag] A surface over the part size keeps every triangle") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	const uint32_t count = VisbufClusterDag::MAX_SLICE_TRIANGLES * 2u + 100u;
	_build_loose_triangles(count, 50.0f, 0.1f, verts, indices);

	VisbufClusterDag::Result dag;
	CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag));
	CHECK(dag.fault == nullptr);
	CHECK(dag.dropped_triangles == 0u);
	CHECK(_count_full_detail_triangles(dag) == count);

	LocalVector<uint8_t> uses;
	uses.resize_initialized(verts.size());
	for (const VisbufClusterDag::Cluster &c : dag.clusters) {
		for (uint32_t t = 0; t < c.triangles.size() && c.lod_error == 0.0f; t++) {
			uses[c.vertices[c.triangles[t]]]++;
		}
	}
	uint32_t wrong = 0u;
	for (const uint8_t use : uses) {
		wrong += use != 1u ? 1u : 0u;
	}
	CHECK(wrong == 0u);
}

TEST_CASE("[VisbufClusterDag] A build stops when it is told to") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	_build_uv_sphere(60u, 60u, 5.0f, verts, indices);

	std::atomic<bool> stop = true;
	VisbufClusterDag::Config config;
	config.stop = &stop;
	VisbufClusterDag::Result dag;
	CHECK_FALSE(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag, config));
	CHECK(dag.fault != nullptr);
	CHECK(dag.clusters.is_empty());

	stop = false;
	CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag, config));
	CHECK(dag.fault == nullptr);
}

static uint32_t _count_open_edges(const VisbufResidentVertexGpu *p_verts, const VisbufClusterDag::Result &p_dag, float p_error, HashMap<uint64_t, uint32_t> &r_uses, HashMap<uint64_t, uint32_t> &r_positions) {
	for (const VisbufClusterDag::Cluster &c : p_dag.clusters) {
		if (c.lod_error > p_error || c.parent_error <= p_error) {
			continue;
		}
		for (uint32_t t = 0; t < c.triangles.size(); t += 3u) {
			uint32_t corner[3];
			for (uint32_t k = 0; k < 3u; k++) {
				const VisbufResidentVertexGpu &v = p_verts[c.vertices[c.triangles[t + k]]];
				const uint64_t key = uint64_t(uint32_t(Math::round(v.px * 10000.0f) + 100000)) |
						(uint64_t(uint32_t(Math::round(v.py * 10000.0f) + 100000)) << 20u) |
						(uint64_t(uint32_t(Math::round(v.pz * 10000.0f) + 100000)) << 40u);
				const uint32_t *known = r_positions.getptr(key);
				corner[k] = known ? *known : r_positions.size();
				if (!known) {
					r_positions.insert(key, corner[k]);
				}
			}
			for (uint32_t k = 0; k < 3u; k++) {
				const uint32_t a = corner[k];
				const uint32_t b = corner[(k + 1u) % 3u];
				if (a != b) {
					const uint64_t edge = (uint64_t(MIN(a, b)) << 32u) | MAX(a, b);
					const uint32_t *uses = r_uses.getptr(edge);
					r_uses.insert(edge, uses ? *uses + 1u : 1u);
				}
			}
		}
	}
	uint32_t open = 0u;
	for (const KeyValue<uint64_t, uint32_t> &kv : r_uses) {
		open += kv.value == 1u ? 1u : 0u;
	}
	return open;
}

TEST_CASE("[VisbufClusterDag] Two materials in one tree keep their seam closed") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	_build_uv_sphere(36u, 56u, 5.0f, verts, indices);
	for (uint32_t r = 0; r <= 36u; r++) {
		VisbufResidentVertexGpu *ring = &verts[r * 57u];
		for (uint32_t s = 0; s <= 56u; s++) {
			ring[s].px = (r % 36u == 0u) ? 0.0f : ring[s % 56u].px;
			ring[s].pz = (r % 36u == 0u) ? 0.0f : ring[s % 56u].pz;
		}
	}
	const uint32_t single_count = verts.size();
	LocalVector<uint32_t> surface;
	surface.resize(single_count * 2u);
	for (uint32_t v = 0; v < single_count; v++) {
		const VisbufResidentVertexGpu copy = verts[v];
		verts.push_back(copy);
		surface[v] = 0u;
		surface[single_count + v] = 1u;
	}
	LocalVector<uint32_t> halves[2];
	for (uint32_t i = 0; i < indices.size(); i += 3u) {
		const float height = verts[indices[i]].py + verts[indices[i + 1u]].py + verts[indices[i + 2u]].py;
		const uint32_t half = height > 0.0f ? 0u : 1u;
		for (uint32_t k = 0; k < 3u; k++) {
			indices[i + k] += half * single_count;
			halves[half].push_back(indices[i + k]);
		}
	}

	VisbufClusterDag::Config config;
	config.lock_open_edges = false;
	VisbufClusterDag::Result apart[2];
	for (uint32_t half = 0; half < 2u; half++) {
		CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), halves[half].ptr(), halves[half].size(), apart[half], config));
	}
	config.lost_area_weight = 1.0f;
	config.vertex_surface = surface.ptr();
	VisbufClusterDag::Result dag;
	CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag, config));
	CHECK(dag.level_count >= 3u);

	uint32_t mixed = 0u;
	for (const VisbufClusterDag::Cluster &c : dag.clusters) {
		for (uint32_t v = 0; v < c.vertices.size(); v++) {
			mixed += surface[c.vertices[v]] != c.surface ? 1u : 0u;
		}
	}
	CHECK(mixed == 0u);

	uint32_t open_apart = 0u;
	for (const float error : { 0.0f, 0.02f, 0.05f, 0.2f, 0.5f, 1.0f, 3.0f }) {
		HashMap<uint64_t, uint32_t> uses;
		HashMap<uint64_t, uint32_t> positions;
		CHECK(_count_open_edges(verts.ptr(), dag, error, uses, positions) == 0u);
		HashMap<uint64_t, uint32_t> uses_apart;
		HashMap<uint64_t, uint32_t> positions_apart;
		_count_open_edges(verts.ptr(), apart[0], error, uses_apart, positions_apart);
		open_apart += _count_open_edges(verts.ptr(), apart[1], error, uses_apart, positions_apart);
	}
	CHECK(open_apart > 0u);
}

static float _find_smallest_step(const VisbufClusterDag::Result &p_dag) {
	float smallest = VisbufClusterDag::ROOT_PARENT_ERROR;
	for (const VisbufClusterDag::Cluster &c : p_dag.clusters) {
		smallest = c.lod_error > 0.0f ? MIN(smallest, c.lod_error) : smallest;
	}
	return smallest;
}

static uint32_t _build_sphere_with_skin(LocalVector<VisbufResidentVertexGpu> &r_verts, LocalVector<uint32_t> &r_indices, LocalVector<uint32_t> &r_surface) {
	_build_uv_sphere(36u, 56u, 5.0f, r_verts, r_indices);
	for (uint32_t r = 0; r <= 36u; r++) {
		VisbufResidentVertexGpu *ring = &r_verts[r * 57u];
		for (uint32_t s = 0; s <= 56u; s++) {
			ring[s].px = (r % 36u == 0u) ? 0.0f : ring[s % 56u].px;
			ring[s].pz = (r % 36u == 0u) ? 0.0f : ring[s % 56u].pz;
		}
	}
	const uint32_t body_verts = r_verts.size();
	const uint32_t body_indices = r_indices.size();
	r_surface.resize(body_verts * 2u);
	for (uint32_t v = 0; v < body_verts; v++) {
		VisbufResidentVertexGpu skin = r_verts[v];
		skin.u = skin.u * 3.0f + 0.25f;
		skin.v *= 2.0f;
		r_verts.push_back(skin);
		r_surface[v] = 0u;
		r_surface[body_verts + v] = 1u;
	}
	for (uint32_t i = 0; i < body_indices; i += 3u) {
		if (r_verts[r_indices[i]].py + r_verts[r_indices[i + 1u]].py + r_verts[r_indices[i + 2u]].py > 0.0f) {
			for (const uint32_t turn : { 1u, 2u, 0u }) {
				r_indices.push_back(r_indices[i + turn] + body_verts);
			}
		}
	}
	return body_indices / 3u;
}

static uint64_t _get_place_key(const VisbufResidentVertexGpu *p_verts, const VisbufClusterDag::Cluster &p_cluster, uint32_t p_first) {
	uint64_t keys[3];
	for (uint32_t k = 0; k < 3u; k++) {
		keys[k] = 14695981039346656037ull;
		uint32_t words[3];
		memcpy(words, &p_verts[p_cluster.vertices[p_cluster.triangles[p_first + k]]].px, sizeof(words));
		for (const uint32_t word : words) {
			keys[k] = (keys[k] ^ word) * 1099511628211ull;
			keys[k] ^= keys[k] >> 29u;
		}
	}
	const uint32_t first = keys[0] < keys[1] ? (keys[0] < keys[2] ? 0u : 2u) : (keys[1] < keys[2] ? 1u : 2u);
	return (keys[first] * 31u + keys[(first + 1u) % 3u]) * 1099511628211ull + keys[(first + 2u) % 3u];
}

TEST_CASE("[VisbufLayerMerge] A skin on top of a body shrinks with it and stays on it") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	LocalVector<uint32_t> surface;
	const uint32_t body_triangles = _build_sphere_with_skin(verts, indices, surface);
	VisbufClusterDag::Config config;
	config.lock_open_edges = false;
	config.lost_area_weight = 1.0f;
	config.vertex_surface = surface.ptr();
	VisbufClusterDag::Result apart;
	VisbufClusterDag::Result dag;
	CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), apart, config));
	CHECK(VisbufLayerMerge::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag, config));
	CHECK(_count_full_detail_triangles(dag) == indices.size() / 3u);

	uint32_t mixed = 0u;
	uint32_t twice = 0u;
	uint32_t roots[2] = {};
	for (const VisbufClusterDag::Cluster &c : dag.clusters) {
		for (uint32_t v = 0; v < c.vertices.size(); v++) {
			mixed += surface[c.vertices[v]] != c.surface ? 1u : 0u;
			for (uint32_t w = 0; w < v; w++) {
				twice += c.vertices[v] == c.vertices[w] ? 1u : 0u;
			}
		}
		roots[0] += c.parent_error >= VisbufClusterDag::ROOT_PARENT_ERROR ? c.triangles.size() / 3u : 0u;
	}
	for (const VisbufClusterDag::Cluster &c : apart.clusters) {
		roots[1] += c.parent_error >= VisbufClusterDag::ROOT_PARENT_ERROR ? c.triangles.size() / 3u : 0u;
	}
	CHECK(mixed == 0u);
	CHECK(twice == 0u);
	CHECK(roots[0] * 4u < roots[1]);

	for (const float error : { 0.0f, 0.02f, 0.05f, 0.2f, 0.5f, 1.0f, 3.0f }) {
		HashMap<uint64_t, uint32_t> body;
		uint32_t body_count = 0u;
		uint32_t skin_count = 0u;
		uint32_t loose = 0u;
		for (const uint32_t wanted : { 0u, 1u }) {
			for (const VisbufClusterDag::Cluster &c : dag.clusters) {
				if (c.surface != wanted || c.lod_error > error || c.parent_error <= error) {
					continue;
				}
				for (uint32_t t = 0; t < c.triangles.size(); t += 3u) {
					const uint64_t key = _get_place_key(verts.ptr(), c, t);
					if (wanted == 0u) {
						body.insert(key, 1u);
						body_count++;
					} else {
						loose += body.has(key) ? 0u : 1u;
						skin_count++;
					}
				}
			}
		}
		CHECK(loose == 0u);
		CHECK(skin_count > 0u);
		CHECK(skin_count < body_count);
		CHECK(body_count <= body_triangles);
	}
}

TEST_CASE("[VisbufLayerMerge] Without layers the tree is the same as before") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	_build_uv_sphere(24u, 40u, 2.0f, verts, indices);
	LocalVector<uint32_t> surface;
	surface.resize(verts.size());
	for (uint32_t &number : surface) {
		number = 0u;
	}
	VisbufClusterDag::Config config;
	config.vertex_surface = surface.ptr();
	VisbufClusterDag::Result plain;
	VisbufClusterDag::Result dag;
	CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), plain, config));
	CHECK(VisbufLayerMerge::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag, config));
	REQUIRE(plain.clusters.size() == dag.clusters.size());
	uint32_t different = 0u;
	for (uint32_t i = 0; i < plain.clusters.size(); i++) {
		const VisbufClusterDag::Cluster &a = plain.clusters[i];
		const VisbufClusterDag::Cluster &b = dag.clusters[i];
		different += a.vertices.size() != b.vertices.size() || a.triangles.size() != b.triangles.size() || a.lod_error != b.lod_error || a.parent_error != b.parent_error ? 1u : 0u;
	}
	CHECK(different == 0u);
}

TEST_CASE("[VisbufClusterDag] Larger groups get further once a level is stuck") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	_build_uv_sphere(60u, 90u, 5.0f, verts, indices);
	LocalVector<uint32_t> surface;
	surface.resize(verts.size());
	for (uint32_t v = 0; v < verts.size(); v++) {
		surface[v] = v % 91u < 45u ? 0u : 1u;
	}
	LocalVector<uint32_t> kept;
	for (uint32_t i = 0; i < indices.size(); i += 3u) {
		if (surface[indices[i]] == surface[indices[i + 1u]] && surface[indices[i]] == surface[indices[i + 2u]]) {
			for (uint32_t k = 0; k < 3u; k++) {
				kept.push_back(indices[i + k]);
			}
		}
	}
	VisbufClusterDag::Config config;
	config.vertex_surface = surface.ptr();
	uint32_t roots[2] = {};
	for (const bool fills : { false, true }) {
		config.fills_groups = fills;
		VisbufClusterDag::Result dag;
		CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), kept.ptr(), kept.size(), dag, config));
		CHECK(_count_full_detail_triangles(dag) == kept.size() / 3u);
		for (const VisbufClusterDag::Cluster &c : dag.clusters) {
			CHECK(c.parent_error > c.lod_error);
			roots[fills ? 1 : 0] += c.parent_error >= VisbufClusterDag::ROOT_PARENT_ERROR ? c.triangles.size() / 3u : 0u;
		}
	}
	CHECK(roots[1] <= roots[0]);
}

TEST_CASE("[VisbufClusterDag] Smoothing a body costs less than losing whole pieces") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	_build_uv_sphere(60u, 90u, 5.0f, verts, indices);
	LocalVector<VisbufResidentVertexGpu> loose_verts;
	LocalVector<uint32_t> loose_indices;
	_build_loose_triangles(4000u, 5.0f, 0.3f, loose_verts, loose_indices);
	float body[2] = {};
	float loose[2] = {};
	for (const uint32_t shares : { 0u, 1u }) {
		VisbufClusterDag::Config config;
		config.lock_open_edges = false;
		config.lost_area_weight = 1.0f;
		config.lost_share_weight = shares == 0u ? 0.0f : 4.0f;
		VisbufClusterDag::Result dag;
		CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag, config));
		body[shares] = _find_smallest_step(dag);
		VisbufClusterDag::Result pieces;
		CHECK(VisbufClusterDag::build(loose_verts.ptr(), loose_verts.size(), loose_indices.ptr(), loose_indices.size(), pieces, config));
		loose[shares] = _find_smallest_step(pieces);
	}
	CHECK(body[1] < body[0] * 0.5f);
	CHECK(loose[1] > loose[0] * 0.8f);
}

TEST_CASE("[VisbufClusterDag] Lost surface counts as error") {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	for (uint32_t strip = 0; strip < 40u; strip++) {
		for (uint32_t i = 0; i <= 12u; i++) {
			for (uint32_t side = 0; side < 2u; side++) {
				VisbufResidentVertexGpu v = {};
				v.px = float(i);
				v.py = float(strip) + 0.1f * float(side);
				v.color_rgba8 = 0xFFFFFFFFu;
				verts.push_back(v);
			}
			if (i < 12u) {
				const uint32_t base = strip * 26u + i * 2u;
				for (const uint32_t offset : { 0u, 2u, 1u, 1u, 2u, 3u }) {
					indices.push_back(base + offset);
				}
			}
		}
	}

	uint32_t too_small[2] = {};
	for (uint32_t weighted = 0; weighted < 2u; weighted++) {
		VisbufClusterDag::Config config;
		config.lock_open_edges = false;
		config.lost_area_weight = weighted ? 1.0f : 0.0f;
		VisbufClusterDag::Result dag;
		CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), dag, config));
		CHECK(dag.level_count >= 2u);
		HashMap<uint32_t, double> lost;
		HashMap<uint32_t, float> errors;
		for (const VisbufClusterDag::Cluster &c : dag.clusters) {
			if (c.lod_level == 0u) {
				continue;
			}
			double area = 0.0;
			for (uint32_t t = 0; t < c.triangles.size(); t += 3u) {
				const VisbufResidentVertexGpu &a = verts[c.vertices[c.triangles[t]]];
				const VisbufResidentVertexGpu &b = verts[c.vertices[c.triangles[t + 1u]]];
				const VisbufResidentVertexGpu &d = verts[c.vertices[c.triangles[t + 2u]]];
				area += 0.5 * Math::abs(double(b.px - a.px) * double(d.py - a.py) - double(d.px - a.px) * double(b.py - a.py));
			}
			const double *known = lost.getptr(c.group_id);
			lost.insert(c.group_id, (known ? *known : 0.0) + c.source_area - area);
			errors.insert(c.group_id, c.lod_error);
		}
		for (const KeyValue<uint32_t, double> &kv : lost) {
			const double error = *errors.getptr(kv.key);
			too_small[weighted] += kv.value > error * error + 1e-3 ? 1u : 0u;
		}
	}
	CHECK(too_small[0] > 0u);
	CHECK(too_small[1] == 0u);
}

static void _build_two_surface_tree(VisbufClusterDag::Result &r_dag, LocalVector<VisbufTreeFile::SetSurface> &r_surfaces, uint32_t &r_triangles) {
	LocalVector<VisbufResidentVertexGpu> verts;
	LocalVector<uint32_t> indices;
	_build_uv_sphere(36u, 56u, 5.0f, verts, indices);
	const uint32_t single_count = verts.size();
	LocalVector<uint32_t> surface;
	surface.resize(single_count * 2u);
	for (uint32_t v = 0; v < single_count; v++) {
		const VisbufResidentVertexGpu copy = verts[v];
		verts.push_back(copy);
		surface[v] = 0u;
		surface[single_count + v] = 1u;
	}
	for (uint32_t i = 0; i < indices.size(); i++) {
		indices[i] += (i / 3u) % 7u < 3u ? 0u : single_count;
	}
	VisbufClusterDag::Config config;
	config.lock_open_edges = false;
	config.lost_area_weight = 1.0f;
	config.vertex_surface = surface.ptr();
	CHECK(VisbufClusterDag::build(verts.ptr(), verts.size(), indices.ptr(), indices.size(), r_dag, config));
	r_surfaces.resize(2u);
	for (uint32_t s = 0; s < 2u; s++) {
		r_surfaces[s].mesh_surface = s * 3u;
		r_surfaces[s].source_vertices = single_count;
		r_surfaces[s].source_triangles = s + 1u;
		r_surfaces[s].first_vertex = s * single_count;
	}
	r_triangles = indices.size() / 3u;
}

TEST_CASE("[VisbufTreeFile] A set is written, read back and passes its check") {
	VisbufClusterDag::Result dag;
	LocalVector<VisbufTreeFile::SetSurface> surfaces;
	uint32_t triangles = 0u;
	_build_two_surface_tree(dag, surfaces, triangles);
	const uint8_t set_hash[16] = { 1, 2, 3 };
	LocalVector<uint8_t> bytes;
	CHECK(VisbufTreeFile::write_set(dag, surfaces, set_hash, 77u, bytes));
	LocalVector<VisbufTreeFile::View> blocks;
	REQUIRE(VisbufTreeFile::open_set(bytes.ptr(), bytes.size(), blocks));
	REQUIRE(blocks.size() == 2u);
	CHECK(VisbufTreeFile::check_set(blocks) == nullptr);
	CHECK(blocks[1].head->mesh_surface == 3u);
	CHECK(blocks[1].head->source_triangles == 2u);
	CHECK(blocks[0].head->clusters + blocks[1].head->clusters == dag.clusters.size());
	uint32_t finest = 0u;
	for (const VisbufTreeFile::View &block : blocks) {
		for (uint32_t i = 0; i < block.head->clusters; i++) {
			finest += block.clusters[i].lod_error == 0.0f ? block.clusters[i].triangle_count : 0u;
		}
	}
	CHECK(finest == triangles);

	CHECK_FALSE(VisbufTreeFile::open_set(bytes.ptr(), bytes.size() - 16u, blocks));
	CHECK_FALSE(VisbufTreeFile::open_set(bytes.ptr(), reinterpret_cast<const VisbufTreeHead *>(bytes.ptr())->total_size, blocks));
	const LocalVector<uint8_t> good(bytes);
	reinterpret_cast<VisbufTreeHead *>(bytes.ptr())->version++;
	CHECK_FALSE(VisbufTreeFile::open_set(bytes.ptr(), bytes.size(), blocks));
	surfaces[1].first_vertex = 0u;
	LocalVector<uint8_t> refused;
	CHECK_FALSE(VisbufTreeFile::write_set(dag, surfaces, set_hash, 77u, refused));

	uint32_t found = 0u;
	for (uint32_t fault = 0; fault < 6u; fault++) {
		bytes = good;
		REQUIRE(VisbufTreeFile::open_set(bytes.ptr(), bytes.size(), blocks));
		VisbufTreeCluster *clusters = const_cast<VisbufTreeCluster *>(blocks[0].clusters);
		const uint32_t last = blocks[0].head->clusters - 1u;
		switch (fault) {
			case 0:
				clusters[last].parent_error *= 0.999f;
				break;
			case 1:
				clusters[last].parent_lod_bounds[0] += 0.001f;
				break;
			case 2:
				SWAP(clusters[0], clusters[last]);
				break;
			case 3:
				const_cast<uint8_t *>(blocks[0].triangles)[clusters[last].triangle_start] = 200u;
				break;
			case 4:
				clusters[0].vertex_start = blocks[0].head->vertex_numbers;
				break;
			case 5:
				memset(const_cast<uint8_t *>(blocks[0].vertex_numbers), 0xFF, 2u);
				break;
		}
		found += VisbufTreeFile::check_set(blocks) != nullptr ? 1u : 0u;
	}
	CHECK(found == 6u);
}

TEST_CASE("[VisbufTreeFile] The index finds every set and nothing else") {
	LocalVector<VisbufTreePackEntry> entries;
	for (uint32_t i = 0; i < 500u; i++) {
		VisbufTreePackEntry entry = {};
		const uint32_t mixed = i * 2654435761u;
		memcpy(entry.mesh_key, &mixed, sizeof(mixed));
		entry.start = i;
		entries.push_back(entry);
	}
	VisbufTreePackHead head;
	VisbufTreeFile::write_pack_index(entries, 32u, 99u, head);
	CHECK(head.set_count == 500u);
	uint32_t found = 0u;
	for (uint32_t i = 0; i < 600u; i++) {
		uint8_t key[16] = {};
		const uint32_t mixed = i * 2654435761u;
		memcpy(key, &mixed, sizeof(mixed));
		const VisbufTreePackEntry *entry = VisbufTreeFile::find_set(entries.ptr(), entries.size(), key);
		found += entry && entry->start == i ? 1u : 0u;
		if (i >= 500u) {
			CHECK(entry == nullptr);
		}
	}
	CHECK(found == 500u);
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
