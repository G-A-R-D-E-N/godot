/**************************************************************************/
/*  test_visbuf_tree_steps.cpp                                            */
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

TEST_FORCE_LINK(test_visbuf_tree_steps)

#ifdef RD_ENABLED

#include "core/math/aabb.h"
#include "core/math/math_funcs.h"
#include "core/templates/sort_array.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_tree_steps.h"

#include <cstring>

namespace TestVisbufTreeSteps {

using RendererRD::VisbufClusterDag;
using RendererRD::VisbufCompactGeometry;
using RendererRD::VisbufCompactMeshletGpu;
using RendererRD::VisbufGeometryPool;
using RendererRD::VisbufMeshletDescGpu;
using RendererRD::VisbufResidentVertexGpu;
using RendererRD::VisbufStepsPackEntry;
using RendererRD::VisbufStepsHead;
using RendererRD::VisbufStepsPart;
using RendererRD::VisbufStepsStep;
using RendererRD::VisbufTreeSteps;

struct CoarseFirst {
	bool operator()(const VisbufClusterDag::Cluster *p_a, const VisbufClusterDag::Cluster *p_b) const { return p_a->parent_error > p_b->parent_error; }
};

struct Written {
	LocalVector<uint8_t> front;
	LocalVector<uint8_t> back;
	VisbufTreeSteps::View view;
};

static VisbufTreeSteps::Surface _make_hills(uint32_t p_side, float p_step, float p_height) {
	LocalVector<VisbufResidentVertexGpu> vertices;
	LocalVector<uint32_t> indices;
	for (uint32_t z = 0; z <= p_side; z++) {
		for (uint32_t x = 0; x <= p_side; x++) {
			VisbufResidentVertexGpu vertex = {};
			vertex.px = float(x) * p_step;
			vertex.py = p_height * float(Math::sin(double(x) * 0.31) * Math::cos(double(z) * 0.23) + 0.2 * Math::sin(double(x * z) * 0.7));
			vertex.pz = float(z) * p_step;
			vertex.normal_oct = 32767u << 16u;
			vertex.u = float(x) / float(p_side);
			vertex.v = float(z) / float(p_side);
			vertex.tangent_oct_sign = 0x80000000u | 32766u | (16383u << 15u);
			vertex.color_rgba8 = 0xFFFFFFFFu;
			vertices.push_back(vertex);
		}
	}
	for (uint32_t z = 0; z < p_side; z++) {
		for (uint32_t x = 0; x < p_side; x++) {
			const uint32_t a = z * (p_side + 1u) + x;
			const uint32_t b = a + p_side + 1u;
			for (uint32_t index : { a, a + 1u, b, a + 1u, b + 1u, b }) {
				indices.push_back(index);
			}
		}
	}
	VisbufClusterDag::Result dag;
	REQUIRE(VisbufClusterDag::build(vertices.ptr(), vertices.size(), indices.ptr(), indices.size(), dag));
	LocalVector<const VisbufClusterDag::Cluster *> order;
	for (const VisbufClusterDag::Cluster &cluster : dag.clusters) {
		order.push_back(&cluster);
	}
	SortArray<const VisbufClusterDag::Cluster *, CoarseFirst> sorter;
	sorter.sort(order.ptr(), order.size());

	LocalVector<uint32_t> numbers;
	LocalVector<uint8_t> triangles;
	LocalVector<VisbufMeshletDescGpu> meshlets;
	for (const VisbufClusterDag::Cluster *cluster : order) {
		VisbufMeshletDescGpu desc = {};
		memcpy(desc.bound_sphere, cluster->bound_sphere, sizeof(desc.bound_sphere));
		memcpy(desc.lod_bounds, cluster->lod_bounds, sizeof(desc.lod_bounds));
		memcpy(desc.parent_lod_bounds, cluster->parent_lod_bounds, sizeof(desc.parent_lod_bounds));
		desc.lod_error = cluster->lod_error;
		desc.parent_error = cluster->parent_error;
		desc.vertex_offset = numbers.size();
		desc.triangle_offset = triangles.size();
		desc.vertex_count = cluster->vertices.size();
		desc.triangle_count = cluster->triangles.size() / 3u;
		for (uint32_t number : cluster->vertices) {
			numbers.push_back(number);
		}
		for (uint8_t corner : cluster->triangles) {
			triangles.push_back(corner);
		}
		triangles.resize_initialized((triangles.size() + 3u) & ~3u);
		meshlets.push_back(desc);
	}
	const float size = float(p_side) * p_step;
	VisbufTreeSteps::Surface surface;
	surface.about.source_vertices = vertices.size();
	surface.about.source_triangles = indices.size() / 3u;
	VisbufCompactGeometry::pack(vertices, numbers, triangles, meshlets, AABB(Vector3(0, -p_height * 1.2f, 0), Vector3(size, p_height * 2.4f, size)), surface.data);
	return surface;
}

static Written _write(const LocalVector<VisbufTreeSteps::Surface> &p_surfaces) {
	const uint8_t set_hash[16] = { 1, 2, 3 };
	Written written;
	REQUIRE(VisbufTreeSteps::write_set(p_surfaces, set_hash, 77u, written.front, written.back));
	REQUIRE(VisbufTreeSteps::open_front(written.front.ptr(), written.front.size(), written.view));
	return written;
}

template <typename T>
static bool _is_front_part(const LocalVector<T> &p_part, const LocalVector<T> &p_whole) {
	return p_part.size() <= p_whole.size() && (p_part.is_empty() || memcmp(p_part.ptr(), p_whole.ptr(), p_part.size() * sizeof(T)) == 0);
}

TEST_CASE("[VisbufTreeSteps] Every step is a closed front part and all steps give the whole model") {
	LocalVector<VisbufTreeSteps::Surface> surfaces;
	surfaces.push_back(_make_hills(150u, 0.5f, 3.0f));
	surfaces.push_back(_make_hills(40u, 0.5f, 1.0f));
	const Written written = _write(surfaces);
	const VisbufTreeSteps::View &view = written.view;
	REQUIRE(view.head->step_count > 2u);
	CHECK(view.head->back_bytes == written.back.size());
	CHECK(view.head->settings_hash == 77u);
	CHECK(VisbufTreeSteps::check_set(view, written.front.ptr(), written.back.ptr()) == nullptr);

	for (uint32_t step = 0; step < view.head->step_count; step++) {
		const float limit = view.steps[step].error;
		LocalVector<VisbufCompactGeometry::Packed> loaded;
		REQUIRE(VisbufTreeSteps::join_steps(view, written.front.ptr(), written.back.ptr(), step + 1u, loaded));
		uint32_t wrong_corners = 0;
		uint32_t wrong_choices = 0;
		for (uint32_t s = 0; s < surfaces.size(); s++) {
			const VisbufCompactGeometry::Packed &part = loaded[s];
			const VisbufCompactGeometry::Packed &whole = surfaces[s].data;
			CHECK(_is_front_part(part.meshlets, whole.meshlets));
			CHECK(_is_front_part(part.vertex_words, whole.vertex_words));
			CHECK(_is_front_part(part.triangle_words, whole.triangle_words));
			for (uint32_t m = 0; m < whole.meshlets.size(); m++) {
				const VisbufCompactMeshletGpu &meshlet = whole.meshlets[m];
				const bool is_loaded = m < part.meshlets.size();
				wrong_choices += meshlet.lod_error <= limit && meshlet.parent_error > limit && !is_loaded ? 1u : 0u;
				for (uint32_t i = 0; i < VisbufCompactGeometry::get_vertex_count(meshlet) && is_loaded; i++) {
					wrong_corners += VisbufCompactGeometry::find_vertex(part.triangle_words.ptr(), meshlet, i) + 4u > part.vertex_words.size() ? 1u : 0u;
				}
			}
			if (step + 1u == view.head->step_count) {
				CHECK(part.meshlets.size() == whole.meshlets.size());
				CHECK(part.vertex_words.size() == whole.vertex_words.size());
				CHECK(part.triangle_words.size() == whole.triangle_words.size());
			}
		}
		CHECK(wrong_corners == 0u);
		CHECK(wrong_choices == 0u);
	}
	CHECK(view.steps[0].byte_count * 4u < written.back.size());
}

static bool _is_fine_enough(const float p_bounds[4], float p_error, float p_tree_error, const Vector3 &p_camera, float p_error_per_meter) {
	if (p_error <= p_tree_error) {
		return true;
	}
	const double distance = (Vector3(p_bounds[0], p_bounds[1], p_bounds[2]) - p_camera).length() - p_bounds[3];
	return p_error < 5e29f && distance > 1e-4 && p_error <= p_error_per_meter * distance;
}

TEST_CASE("[VisbufTreeSteps] With some steps loaded the choice still covers the whole model once") {
	LocalVector<VisbufTreeSteps::Surface> surfaces;
	surfaces.push_back(_make_hills(150u, 0.5f, 3.0f));
	const Written written = _write(surfaces);
	const uint32_t step_count = written.view.head->step_count;
	REQUIRE(step_count > 2u);
	uint32_t covered_badly = 0;
	uint32_t coarse_triangles = 0;
	uint32_t fine_triangles = 0;
	for (uint32_t step = 0; step < step_count; step++) {
		const float tree_error = written.view.steps[step].error;
		LocalVector<VisbufCompactGeometry::Packed> loaded;
		REQUIRE(VisbufTreeSteps::join_steps(written.view, written.front.ptr(), written.back.ptr(), step + 1u, loaded));
		const VisbufCompactGeometry::Packed &part = loaded[0];
		for (float error_per_meter : { 0.0f, 0.0005f, 0.004f, 0.03f }) {
			for (const Vector3 &camera : { Vector3(10, 4, 10), Vector3(-60, 20, 30), Vector3(900, 50, 900) }) {
				double area = 0.0;
				uint32_t triangles = 0;
				for (const VisbufCompactMeshletGpu &meshlet : part.meshlets) {
					if (!_is_fine_enough(meshlet.lod_bounds, meshlet.lod_error, tree_error, camera, error_per_meter) || _is_fine_enough(meshlet.parent_lod_bounds, meshlet.parent_error, tree_error, camera, error_per_meter)) {
						continue;
					}
					for (uint32_t t = 0; t < VisbufCompactGeometry::get_triangle_count(meshlet); t++) {
						float corners[3][3];
						for (uint32_t c = 0; c < 3u; c++) {
							memcpy(corners[c], VisbufCompactGeometry::unpack_vertex(part, meshlet, VisbufCompactGeometry::unpack_corner(part.triangle_words.ptr(), meshlet, t, c)).position, sizeof(corners[c]));
						}
						area += 0.5 * (double(corners[1][0] - corners[0][0]) * double(corners[2][2] - corners[0][2]) - double(corners[2][0] - corners[0][0]) * double(corners[1][2] - corners[0][2]));
						triangles++;
					}
				}
				covered_badly += Math::abs(area - 75.0 * 75.0) > 0.5 ? 1u : 0u;
				if (error_per_meter == 0.0f) {
					coarse_triangles = step == 0u ? triangles : coarse_triangles;
					fine_triangles = triangles;
				}
			}
		}
	}
	CHECK(covered_badly == 0u);
	CHECK(fine_triangles == 45000u);
	CHECK(coarse_triangles * 4u < fine_triangles);
}

TEST_CASE("[VisbufTreeSteps] A small model is one piece") {
	LocalVector<VisbufTreeSteps::Surface> surfaces;
	surfaces.push_back(_make_hills(20u, 0.5f, 1.0f));
	const Written written = _write(surfaces);
	CHECK(written.view.head->step_count == 1u);
	CHECK(written.view.steps[0].error == 0.0f);
	CHECK(written.back.is_empty());
	CHECK(VisbufTreeSteps::check_set(written.view, written.front.ptr(), written.back.ptr()) == nullptr);
}

TEST_CASE("[VisbufTreeSteps] Damaged data is refused") {
	LocalVector<VisbufTreeSteps::Surface> surfaces;
	surfaces.push_back(_make_hills(100u, 0.5f, 3.0f));
	Written written = _write(surfaces);
	VisbufTreeSteps::View view;
	CHECK_FALSE(VisbufTreeSteps::open_front(written.front.ptr(), written.front.size() - 16u, view));
	CHECK_FALSE(VisbufTreeSteps::open_front(written.front.ptr(), 16u, view));
	written.front[4] ^= 1u;
	CHECK_FALSE(VisbufTreeSteps::open_front(written.front.ptr(), written.front.size(), view));
	written.front[4] ^= 1u;
	REQUIRE(VisbufTreeSteps::open_front(written.front.ptr(), written.front.size(), view));

	VisbufStepsPart &part = const_cast<VisbufStepsPart &>(view.parts[view.head->part_count - 1u]);
	part.start += 16u;
	CHECK_FALSE(VisbufTreeSteps::open_front(written.front.ptr(), written.front.size(), view));
	part.start -= 16u;
	part.first_meshlet++;
	CHECK_FALSE(VisbufTreeSteps::open_front(written.front.ptr(), written.front.size(), view));
	part.first_meshlet--;

	REQUIRE(view.head->step_count > 1u);
	VisbufStepsHead &head = const_cast<VisbufStepsHead &>(*view.head);
	VisbufStepsStep &step = const_cast<VisbufStepsStep &>(view.steps[head.step_count - 1u]);
	const auto move_last_step = [&](uint64_t p_bytes) {
		head.back_bytes += p_bytes;
		step.start += p_bytes;
		for (uint32_t p = step.first_part; p < head.part_count; p++) {
			const_cast<VisbufStepsPart &>(view.parts[p]).start += p_bytes;
		}
	};
	move_last_step(16u);
	CHECK_FALSE(VisbufTreeSteps::open_front(written.front.ptr(), written.front.size(), view));
	move_last_step(uint64_t(0) - 16u);
	REQUIRE(VisbufTreeSteps::open_front(written.front.ptr(), written.front.size(), view));

	const VisbufCompactMeshletGpu &meshlet = *VisbufTreeSteps::get_meshlets(written.back.ptr() + part.start);
	const_cast<VisbufCompactMeshletGpu &>(meshlet).parent_error = 100.0f;
	CHECK(VisbufTreeSteps::check_set(view, written.front.ptr(), written.back.ptr()) != nullptr);
}

TEST_CASE("[VisbufTreeSteps] Clusters out of order are not written") {
	LocalVector<VisbufTreeSteps::Surface> surfaces;
	surfaces.push_back(_make_hills(40u, 0.5f, 1.0f));
	LocalVector<VisbufCompactMeshletGpu> &meshlets = surfaces[0].data.meshlets;
	SWAP(meshlets[0], meshlets[meshlets.size() - 1u]);
	const uint8_t set_hash[16] = {};
	LocalVector<uint8_t> front;
	LocalVector<uint8_t> back;
	CHECK_FALSE(VisbufTreeSteps::write_set(surfaces, set_hash, 0u, front, back));
}

TEST_CASE("[VisbufTreeSteps] Names are found in the sorted list") {
	LocalVector<VisbufStepsPackEntry> entries;
	for (uint32_t i = 0; i < 300u; i++) {
		VisbufStepsPackEntry entry = {};
		entry.mesh_key[0] = uint8_t(i * 37u);
		entry.mesh_key[1] = uint8_t(i >> 8u);
		entry.front = i;
		entries.push_back(entry);
	}
	VisbufTreeSteps::sort_names(entries);
	uint32_t wrong = 0;
	for (const VisbufStepsPackEntry &entry : entries) {
		wrong += VisbufTreeSteps::find_set(entries.ptr(), entries.size(), entry.mesh_key) != &entry ? 1u : 0u;
	}
	CHECK(wrong == 0u);
	const uint8_t missing[16] = { 5, 200 };
	CHECK(VisbufTreeSteps::find_set(entries.ptr(), entries.size(), missing) == nullptr);
}

TEST_CASE("[VisbufGeometryPool] A long frame does not let the next one catch up at once") {
	CHECK(VisbufGeometryPool::get_spread_usec(1600, 1600) == 1600);
	CHECK(VisbufGeometryPool::get_spread_usec(23000, 1600) == 3200);
	CHECK(VisbufGeometryPool::get_spread_usec(1600, 3200) == 1600);
	uint64_t usec = 0;
	int frames = 0;
	while (usec < 100000 && frames < 100) {
		usec = VisbufGeometryPool::get_spread_usec(100000, usec);
		frames++;
	}
	CHECK(frames == 8);
}

} // namespace TestVisbufTreeSteps

#endif
