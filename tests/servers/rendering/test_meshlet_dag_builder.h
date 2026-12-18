/**************************************************************************/
/*  test_meshlet_dag_builder.h                                            */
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

#include "core/os/os.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "servers/rendering/vgeo/meshlet_dag_builder.h"
#include "servers/rendering/vgeo/meshlet_dag_cache.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

#include "modules/modules_enabled.gen.h"

#include <cfloat>
#include <cmath>
#include <cstring>

namespace TestMeshletDagBuilder {

struct TestMesh {
	LocalVector<float> positions;
	LocalVector<uint32_t> indices;
	uint32_t vertex_count = 0;

	VGeo::MeshletBuildInput as_input() const {
		VGeo::MeshletBuildInput in;
		in.positions = positions.ptr();
		in.vertex_count = vertex_count;
		in.position_stride = 3 * sizeof(float);
		in.indices = indices.ptr();
		in.index_count = indices.size();
		return in;
	}
};

static TestMesh make_watertight_torus(uint32_t p_major_segs, uint32_t p_minor_segs, float p_major_r = 2.0f, float p_minor_r = 0.6f) {
	TestMesh mesh;
	mesh.vertex_count = p_major_segs * p_minor_segs;
	mesh.positions.reserve(mesh.vertex_count * 3u);
	const float two_pi = 6.28318530717958647692f;

	for (uint32_t i = 0; i < p_major_segs; i++) {
		const float u = (float(i) / float(p_major_segs)) * two_pi;
		const float cu = std::cos(u);
		const float su = std::sin(u);
		for (uint32_t j = 0; j < p_minor_segs; j++) {
			const float v = (float(j) / float(p_minor_segs)) * two_pi;
			const float cv = std::cos(v);
			const float sv = std::sin(v);
			const float ring = p_major_r + p_minor_r * cv;
			mesh.positions.push_back(ring * cu);
			mesh.positions.push_back(p_minor_r * sv);
			mesh.positions.push_back(ring * su);
		}
	}

	mesh.indices.reserve(p_major_segs * p_minor_segs * 6u);
	for (uint32_t i = 0; i < p_major_segs; i++) {
		const uint32_t ni = (i + 1u) % p_major_segs;
		for (uint32_t j = 0; j < p_minor_segs; j++) {
			const uint32_t nj = (j + 1u) % p_minor_segs;
			const uint32_t a = i * p_minor_segs + j;
			const uint32_t b = ni * p_minor_segs + j;
			const uint32_t c = ni * p_minor_segs + nj;
			const uint32_t d = i * p_minor_segs + nj;
			mesh.indices.push_back(a);
			mesh.indices.push_back(b);
			mesh.indices.push_back(c);
			mesh.indices.push_back(a);
			mesh.indices.push_back(c);
			mesh.indices.push_back(d);
		}
	}
	return mesh;
}

static uint32_t count_open_boundary_edges(const VGeo::MeshletDagData &p_dag, const LocalVector<uint32_t> &p_cut_nodes) {
	HashMap<uint64_t, uint32_t> edge_counts;
	for (uint32_t ci = 0; ci < p_cut_nodes.size(); ci++) {
		const VGeo::MeshletNode &n = p_dag.nodes[p_cut_nodes[ci]];
		for (uint32_t t = 0; t < n.triangle_count; t++) {
			const uint32_t base = n.triangle_offset + t * 3u;
			const uint32_t tri[3] = {
				p_dag.meshlet_vertices[n.vertex_offset + p_dag.meshlet_triangles[base + 0]],
				p_dag.meshlet_vertices[n.vertex_offset + p_dag.meshlet_triangles[base + 1]],
				p_dag.meshlet_vertices[n.vertex_offset + p_dag.meshlet_triangles[base + 2]],
			};
			for (int e = 0; e < 3; e++) {
				const uint32_t u = tri[e];
				const uint32_t v = tri[(e + 1) % 3];
				const uint32_t lo = u < v ? u : v;
				const uint32_t hi = u < v ? v : u;
				const uint64_t key = (uint64_t(lo) << 32) | uint64_t(hi);
				uint32_t *cnt = edge_counts.getptr(key);
				if (cnt != nullptr) {
					(*cnt)++;
				} else {
					edge_counts[key] = 1u;
				}
			}
		}
	}

	uint32_t open_edges = 0;
	for (const KeyValue<uint64_t, uint32_t> &E : edge_counts) {
		if ((E.value & 1u) != 0u) {
			open_edges++;
		}
	}
	return open_edges;
}

static bool has_zero_degenerate_triangles(const TestMesh &p_mesh, const VGeo::MeshletDagData &p_dag) {
	for (uint32_t ni = 0; ni < p_dag.nodes.size(); ni++) {
		const VGeo::MeshletNode &n = p_dag.nodes[ni];
		for (uint32_t t = 0; t < n.triangle_count; t++) {
			const uint32_t base = n.triangle_offset + t * 3u;
			const uint8_t la = p_dag.meshlet_triangles[base + 0];
			const uint8_t lb = p_dag.meshlet_triangles[base + 1];
			const uint8_t lc = p_dag.meshlet_triangles[base + 2];
			if (la >= n.vertex_count || lb >= n.vertex_count || lc >= n.vertex_count) {
				return false;
			}
			const uint32_t a = p_dag.meshlet_vertices[n.vertex_offset + la];
			const uint32_t b = p_dag.meshlet_vertices[n.vertex_offset + lb];
			const uint32_t c = p_dag.meshlet_vertices[n.vertex_offset + lc];
			if (a >= p_mesh.vertex_count || b >= p_mesh.vertex_count || c >= p_mesh.vertex_count) {
				return false;
			}
			if (a == b || b == c || c == a) {
				return false;
			}
			const float *pa = p_mesh.positions.ptr() + a * 3u;
			const float *pb = p_mesh.positions.ptr() + b * 3u;
			const float *pc = p_mesh.positions.ptr() + c * 3u;
			const float abx = pb[0] - pa[0];
			const float aby = pb[1] - pa[1];
			const float abz = pb[2] - pa[2];
			const float acx = pc[0] - pa[0];
			const float acy = pc[1] - pa[1];
			const float acz = pc[2] - pa[2];
			const float cx = aby * acz - abz * acy;
			const float cy = abz * acx - abx * acz;
			const float cz = abx * acy - aby * acx;
			const float area_sq = cx * cx + cy * cy + cz * cz;
			if (!std::isfinite(area_sq) || area_sq <= 0.0f) {
				return false;
			}
		}
	}
	return true;
}

#ifdef MODULE_MESHOPTIMIZER_ENABLED

TEST_CASE("[MeshletDagBuilder] Cluster bounds, zero degenerates, and single root convergence") {
	TestMesh mesh = make_watertight_torus(40, 24);
	mesh.indices.push_back(0);
	mesh.indices.push_back(0);
	mesh.indices.push_back(1);
	mesh.indices.push_back(mesh.vertex_count + 5);
	mesh.indices.push_back(1);
	mesh.indices.push_back(2);

	VGeo::MeshletDagConfig cfg;
	cfg.max_vertices = 64u;
	cfg.max_triangles = 128u;
	cfg.target_group_size = 4u;
	cfg.cone_weight = 0.25f;

	VGeo::MeshletDagData dag;
	REQUIRE(VGeo::MeshletDagBuilder::build(mesh.as_input(), cfg, dag));
	REQUIRE(dag.is_valid());
	CHECK(dag.max_lod >= 2u);
	CHECK(dag.nodes.size() > 1u);

	uint32_t root_count = 0;
	for (uint32_t i = 0; i < dag.nodes.size(); i++) {
		const VGeo::MeshletNode &n = dag.nodes[i];
		CHECK(n.vertex_count >= 3u);
		CHECK(n.vertex_count <= 64u);
		CHECK(n.triangle_count >= 1u);
		CHECK(n.triangle_count <= 128u);
		CHECK(n.radius > 0.0f);
		CHECK(std::isfinite(n.radius));
		if (n.lod_level == dag.max_lod) {
			root_count++;
		}
	}
	CHECK(root_count == 1u);
	CHECK(dag.nodes[dag.root_node_index].lod_level == dag.max_lod);
	CHECK(dag.nodes[dag.root_node_index].parent_error >= FLT_MAX * 0.5f);
	CHECK(has_zero_degenerate_triangles(mesh, dag));
}

TEST_CASE("[MeshletDagBuilder] Strictly monotonic parent error and group consistency") {
	const TestMesh mesh = make_watertight_torus(48, 32);
	VGeo::MeshletDagConfig cfg;
	VGeo::MeshletDagData dag;
	REQUIRE(VGeo::MeshletDagBuilder::build(mesh.as_input(), cfg, dag));

	HashMap<uint32_t, float> group_errors;
	for (uint32_t i = 0; i < dag.nodes.size(); i++) {
		const VGeo::MeshletNode &n = dag.nodes[i];
		CHECK(n.self_error >= 0.0f);
		CHECK(n.parent_error > n.self_error);
		if (n.lod_level == 0u) {
			CHECK(n.self_error == 0.0f);
		} else {
			CHECK(n.self_error > 0.0f);
			CHECK(n.group_id != VGeo::MESHLET_INVALID_GROUP);
			float *existing = group_errors.getptr(n.group_id);
			if (existing != nullptr) {
				CHECK(*existing == n.self_error);
			} else {
				group_errors[n.group_id] = n.self_error;
			}
		}
	}

	for (uint32_t i = 0; i < dag.nodes.size(); i++) {
		const VGeo::MeshletNode &n = dag.nodes[i];
		if (n.parent_group_id != VGeo::MESHLET_INVALID_GROUP) {
			const float *grp_err = group_errors.getptr(n.parent_group_id);
			REQUIRE(grp_err != nullptr);
			CHECK(n.parent_error == *grp_err);
		}
	}
}

TEST_CASE("[MeshletDagBuilder] Watertight crack-free cuts across uniform and projected thresholds") {
	const TestMesh mesh = make_watertight_torus(48, 32);
	VGeo::MeshletDagConfig cfg;
	cfg.max_vertices = 64u;
	cfg.max_triangles = 128u;
	cfg.target_group_size = 4u;

	VGeo::MeshletDagData dag;
	REQUIRE(VGeo::MeshletDagBuilder::build(mesh.as_input(), cfg, dag));
	REQUIRE(dag.max_lod >= 2u);

	const float thresholds[] = { 0.0f, 1e-5f, 1e-3f, 5e-3f, 2e-2f, 8e-2f, 2.5e-1f, 1.0f, 1e6f };
	LocalVector<uint32_t> cut;
	for (float thresh : thresholds) {
		dag.evaluate_cut_uniform(thresh, cut);
		REQUIRE(!cut.is_empty());
		CHECK(count_open_boundary_edges(dag, cut) == 0u);
	}

	const float cameras[][3] = {
		{ 2.6f, 0.0f, 0.0f },
		{ 0.0f, 3.0f, 2.5f },
		{ -4.0f, -1.5f, 1.0f },
	};
	for (const auto &cam : cameras) {
		dag.evaluate_cut_projected(cam, 800.0f, 4.0f, cut);
		REQUIRE(!cut.is_empty());
		CHECK(count_open_boundary_edges(dag, cut) == 0u);
	}
}

TEST_CASE("[MeshletDagBuilder] Deterministic hash and round-trip binary serialization") {
	const TestMesh mesh = make_watertight_torus(32, 20);
	VGeo::MeshletDagConfig cfg;

	VGeo::MeshletDagData dag_a;
	VGeo::MeshletDagData dag_b;
	REQUIRE(VGeo::MeshletDagBuilder::build(mesh.as_input(), cfg, dag_a));
	REQUIRE(VGeo::MeshletDagBuilder::build(mesh.as_input(), cfg, dag_b));

	CHECK(dag_a.content_hash == dag_b.content_hash);
	CHECK(dag_a.content_hash != 0ULL);

	PackedByteArray blob_a;
	PackedByteArray blob_b;
	REQUIRE(dag_a.serialize(blob_a));
	REQUIRE(dag_b.serialize(blob_b));
	REQUIRE(blob_a.size() == blob_b.size());
	CHECK(std::memcmp(blob_a.ptr(), blob_b.ptr(), size_t(blob_a.size())) == 0);

	VGeo::MeshletDagData restored;
	REQUIRE(VGeo::MeshletDagData::deserialize(blob_a, restored));
	CHECK(restored.content_hash == dag_a.content_hash);
	CHECK(restored.nodes.size() == dag_a.nodes.size());
	CHECK(restored.meshlet_vertices.size() == dag_a.meshlet_vertices.size());
	CHECK(restored.meshlet_triangles.size() == dag_a.meshlet_triangles.size());
	CHECK(restored.root_node_index == dag_a.root_node_index);
	CHECK(restored.max_lod == dag_a.max_lod);

	PackedByteArray corrupt = blob_a;
	corrupt.set(corrupt.size() - 1, corrupt[corrupt.size() - 1] ^ 0xFF);
	VGeo::MeshletDagData bad;
	CHECK_FALSE(VGeo::MeshletDagData::deserialize(corrupt, bad));
}

TEST_CASE("[MeshletDagCache] Memory cache, disk cache, async worker build, and kill-switch") {
	const TestMesh mesh = make_watertight_torus(28, 16);
	PackedVector3Array pos;
	pos.resize(int64_t(mesh.vertex_count));
	for (uint32_t v = 0; v < mesh.vertex_count; v++) {
		pos.set(int64_t(v), Vector3(mesh.positions[v * 3 + 0], mesh.positions[v * 3 + 1], mesh.positions[v * 3 + 2]));
	}
	PackedInt32Array idx;
	idx.resize(int64_t(mesh.indices.size()));
	for (uint32_t i = 0; i < mesh.indices.size(); i++) {
		idx.set(int64_t(i), int32_t(mesh.indices[i]));
	}

	Ref<MeshletDagCache> cache;
	cache.instantiate();
	cache->set_cache_directory(TestUtils::get_temp_path("meshlet_dag_cache"));

	const PackedByteArray sync_blob = cache->build_sync(pos, idx, 64, 128);
	REQUIRE(!sync_blob.is_empty());
	CHECK(cache->get_memory_cache_count() == 1);

	const Dictionary stats = cache->get_blob_stats(sync_blob);
	CHECK(bool(stats["valid"]));
	CHECK(int64_t(stats["node_count"]) > 1);

	cache->clear_memory_cache();
	CHECK(cache->get_memory_cache_count() == 0);

	const int64_t job_id = cache->build_async(pos, idx, 64, 128);
	REQUIRE(job_id > 0);
	const PackedByteArray async_blob = cache->take_job_result(job_id);
	REQUIRE(async_blob.size() == sync_blob.size());
	CHECK(std::memcmp(async_blob.ptr(), sync_blob.ptr(), size_t(sync_blob.size())) == 0);
	CHECK(cache->get_memory_cache_count() == 1);

	const bool had_env = OS::get_singleton()->has_environment("OPENCW_MESHLET_DAG");
	const String prev_env = had_env ? OS::get_singleton()->get_environment("OPENCW_MESHLET_DAG") : String();
	OS::get_singleton()->set_environment("OPENCW_MESHLET_DAG", "0");
	CHECK_FALSE(MeshletDagCache::is_enabled());
	CHECK(cache->build_sync(pos, idx, 64, 128).is_empty());
	CHECK(cache->build_async(pos, idx, 64, 128) == -1);
	if (had_env) {
		OS::get_singleton()->set_environment("OPENCW_MESHLET_DAG", prev_env);
	} else {
		OS::get_singleton()->unset_environment("OPENCW_MESHLET_DAG");
	}
	CHECK(MeshletDagCache::is_enabled());
}

#endif

} // namespace TestMeshletDagBuilder
