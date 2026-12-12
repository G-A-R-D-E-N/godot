/**************************************************************************/
/*  test_ray_omm.cpp                                                      */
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

TEST_FORCE_LINK(test_ray_omm)

#ifdef RD_ENABLED

#include "core/templates/hash_set.h"
#include "servers/rendering/renderer_rd/environment/ray_omm.h"

#include <limits>

namespace TestRayOmm {

using RendererRD::RayOmm;

static RayOmm::AlphaSource make_half_alpha_source(uint32_t p_w, uint32_t p_h, bool p_invert = false) {
	RayOmm::AlphaSource src;
	src.width = p_w;
	src.height = p_h;
	src.alpha_cut = 0.5f;
	src.invert_alpha = p_invert;
	src.alpha_bytes.resize(int64_t(p_w * p_h));
	uint8_t *dst = src.alpha_bytes.ptrw();
	for (uint32_t y = 0; y < p_h; y++) {
		for (uint32_t x = 0; x < p_w; x++) {
			dst[y * p_w + x] = (x < p_w / 2u) ? 255u : 0u;
		}
	}
	return src;
}

TEST_CASE("[RayOmm] CPU baker classifies opaque, transparent, cutout, and invalid triangles in 4-state and 2-state") {
	RayOmm::AlphaSource src = make_half_alpha_source(16, 16);
	const float uvs[24] = {
		0.05f,
		0.05f,
		0.40f,
		0.05f,
		0.05f,
		0.90f,
		0.60f,
		0.05f,
		0.95f,
		0.05f,
		0.60f,
		0.90f,
		0.05f,
		0.05f,
		0.95f,
		0.05f,
		0.05f,
		0.95f,
		0.05f,
		0.05f,
		0.95f,
		0.05f,
		0.05f,
		0.95f,
	};
	const uint32_t alpha_ids[4] = { 0u, 0u, 0u, RayOmm::INVALID_ALPHA_SOURCE };

	RayOmm::BakeInput input;
	input.triangle_uvs = uvs;
	input.triangle_alpha_ids = alpha_ids;
	input.alpha_sources = &src;
	input.alpha_source_count = 1;
	input.triangle_count = 4;
	input.subdivision_level = 2;
	input.format = RayOmm::FORMAT_4_STATE;

	RayOmm::CpuBake bake4;
	CHECK(RayOmm::bake_cpu_data(input, bake4));
	CHECK(bake4.opaque_triangles == 1u);
	CHECK(bake4.transparent_triangles == 1u);
	CHECK(bake4.encoded_triangles == 1u);
	CHECK(bake4.unknown_triangles == 1u);
	CHECK(bake4.tri_indices[0] == RayOmm::SPECIAL_OPAQUE);
	CHECK(bake4.tri_indices[1] == RayOmm::SPECIAL_TRANSPARENT);
	CHECK(bake4.tri_indices[2] == 0);
	CHECK(bake4.tri_indices[3] == RayOmm::SPECIAL_UNKNOWN_OPAQUE);
	CHECK(bake4.descriptors.size() == 1u);
	CHECK(bake4.data_bytes.size() == 4u);

	input.format = RayOmm::FORMAT_2_STATE;
	RayOmm::CpuBake bake2;
	CHECK(RayOmm::bake_cpu_data(input, bake2));
	CHECK(bake2.opaque_triangles == 1u);
	CHECK(bake2.transparent_triangles == 1u);
	CHECK(bake2.encoded_triangles == 1u);
	CHECK(bake2.unknown_triangles == 1u);
	CHECK(bake2.data_bytes.size() == 2u);
}

TEST_CASE("[RayOmm] COW alpha_bytes survives backing cache eviction and handles non-finite UVs safely") {
	RayOmm::AlphaCache::Entry cached = {};
	cached.width = 8;
	cached.height = 8;
	cached.valid = true;
	cached.alpha_bytes.resize(64);
	memset(cached.alpha_bytes.ptrw(), 0, 64);

	RayOmm::AlphaSource snapshot;
	snapshot.width = cached.width;
	snapshot.height = cached.height;
	snapshot.alpha_bytes = cached.alpha_bytes;
	snapshot.alpha_cut = 0.5f;

	cached.alpha_bytes.clear();
	CHECK(cached.alpha_bytes.is_empty());
	CHECK(snapshot.alpha_bytes.size() == 64);

	const float nan_val = std::numeric_limits<float>::quiet_NaN();
	const float uvs[12] = {
		0.1f,
		0.1f,
		0.9f,
		0.1f,
		0.1f,
		0.9f,
		nan_val,
		0.0f,
		0.5f,
		0.5f,
		0.2f,
		0.8f,
	};
	const uint32_t alpha_ids[2] = { 0u, 0u };

	RayOmm::BakeInput input;
	input.triangle_uvs = uvs;
	input.triangle_alpha_ids = alpha_ids;
	input.alpha_sources = &snapshot;
	input.alpha_source_count = 1;
	input.triangle_count = 2;
	input.subdivision_level = 1;
	input.format = RayOmm::FORMAT_4_STATE;

	RayOmm::CpuBake bake;
	CHECK(RayOmm::bake_cpu_data(input, bake));
	CHECK(bake.transparent_triangles == 1u);
	CHECK(bake.tri_indices[0] == RayOmm::SPECIAL_TRANSPARENT);
}

TEST_CASE("[RayOmm] bary_from_index follows VK_EXT_opacity_micromap recursive 4-way subdivision for levels 0..5") {
	for (uint32_t subdiv = 0u; subdiv <= 5u; subdiv++) {
		const uint32_t count = 1u << (2u * subdiv);
		const double expected_area = 0.5 / double(count);
		double total_area = 0.0;
		HashSet<uint64_t> centroids;
		for (uint32_t m = 0u; m < count; m++) {
			const RayOmm::BaryTri tri = RayOmm::bary_from_index(m, subdiv);
			for (uint32_t k = 0u; k < 3u; k++) {
				CHECK(tri.u[k] >= -1e-6f);
				CHECK(tri.v[k] >= -1e-6f);
				CHECK(tri.u[k] + tri.v[k] <= 1.0f + 1e-6f);
			}
			const double du1 = double(tri.u[1]) - double(tri.u[0]);
			const double dv1 = double(tri.v[1]) - double(tri.v[0]);
			const double du2 = double(tri.u[2]) - double(tri.u[0]);
			const double dv2 = double(tri.v[2]) - double(tri.v[0]);
			const double area = 0.5 * (du1 * dv2 - dv1 * du2);
			CHECK(area == doctest::Approx(expected_area).epsilon(1e-6));
			total_area += area;
			const uint32_t cu = uint32_t((tri.u[0] + tri.u[1] + tri.u[2]) * float(1u << subdiv) + 0.5f);
			const uint32_t cv = uint32_t((tri.v[0] + tri.v[1] + tri.v[2]) * float(1u << subdiv) + 0.5f);
			const uint64_t key = (uint64_t(cu) << 32u) | uint64_t(cv);
			CHECK(!centroids.has(key));
			centroids.insert(key);
		}
		CHECK(total_area == doctest::Approx(0.5).epsilon(1e-5));
		CHECK(centroids.size() == count);
	}

	const RayOmm::BaryTri l1_0 = RayOmm::bary_from_index(0u, 1u);
	CHECK(l1_0.u[0] == doctest::Approx(0.0f));
	CHECK(l1_0.v[0] == doctest::Approx(0.0f));
	const RayOmm::BaryTri l1_1 = RayOmm::bary_from_index(1u, 1u);
	CHECK(l1_1.u[0] == doctest::Approx(0.5f));
	CHECK(l1_1.v[0] == doctest::Approx(0.5f));
	const RayOmm::BaryTri l1_2 = RayOmm::bary_from_index(2u, 1u);
	CHECK(l1_2.u[1] == doctest::Approx(1.0f));
	CHECK(l1_2.v[1] == doctest::Approx(0.0f));
	const RayOmm::BaryTri l1_3 = RayOmm::bary_from_index(3u, 1u);
	CHECK(l1_3.u[2] == doctest::Approx(0.0f));
	CHECK(l1_3.v[2] == doctest::Approx(1.0f));
}

} // namespace TestRayOmm

#endif
