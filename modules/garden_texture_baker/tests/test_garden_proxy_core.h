/**************************************************************************/
/*  test_garden_proxy_core.h                                              */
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

#include "modules/garden_texture_baker/baker_proxy_bake.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <vector>

// Invariant: these call the bake core directly, so they need nothing from the engine but doctest.
namespace TestGardenProxyCore {

using namespace GardenScenery;

constexpr int SIZE = 4;

// Invariant: one leaf holding every triangle; pointers stay valid until the next add.
struct Tree {
	std::vector<double> triangles;
	std::vector<int32_t> ids;
	BvhNode node{};

	void add(const double (&p_triangle)[9], int p_id) {
		triangles.insert(triangles.end(), p_triangle, p_triangle + 9);
		ids.push_back(p_id);
	}

	Bvh view() {
		Bvh bvh;
		if (ids.empty()) {
			return bvh;
		}
		float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };
		for (size_t i = 0; i < triangles.size(); i++) {
			lo[i % 3] = std::min(lo[i % 3], static_cast<float>(triangles[i]) - 1e-4f);
			hi[i % 3] = std::max(hi[i % 3], static_cast<float>(triangles[i]) + 1e-4f);
		}
		node = { lo[0], lo[1], lo[2], 0, hi[0], hi[1], hi[2], static_cast<int32_t>(ids.size()) };
		bvh.nodes = &node;
		bvh.triangles = triangles.data();
		bvh.ids = ids.data();
		bvh.node_count = 1;
		bvh.triangle_count = static_cast<int32_t>(ids.size());
		return bvh;
	}
};

struct Scene {
	Tree surface, occluders;
	std::vector<float> uvs, normals, tangents, colours, srgb;
	std::vector<int32_t> materials;
	std::vector<ProxyMaterial> table;
	std::deque<std::vector<uint8_t>> texels;

	Scene() {
		for (int i = 0; i < 256; i++) {
			srgb.push_back(i / 255.0f);
		}
	}

	ProxyTexture solid(uint8_t p_r, uint8_t p_g, uint8_t p_b, uint8_t p_a = 255) {
		texels.push_back({ p_r, p_g, p_b, p_a });
		return { texels.back().data(), 1, 1 };
	}

	int material(uint8_t p_r, uint8_t p_g, uint8_t p_b, uint8_t p_a = 255, uint32_t p_flags = 0) {
		ProxyMaterial m;
		m.albedo = solid(p_r, p_g, p_b, p_a);
		m.base_weight = 1;
		m.overlay_row = 1;
		m.alpha_threshold = 0.5f;
		m.flags = p_flags;
		table.push_back(m);
		return static_cast<int>(table.size()) - 1;
	}

	void triangle(const double (&p_points)[9], int p_material) {
		surface.add(p_points, static_cast<int>(materials.size()));
		materials.push_back(p_material);
		for (int i = 0; i < 3; i++) {
			uvs.insert(uvs.end(), { 0.5f, 0.5f });
			normals.insert(normals.end(), { 0, 0, 1 });
			tangents.insert(tangents.end(), { 1, 0, 0, 1 });
			colours.insert(colours.end(), { 1, 1, 1, 1 });
		}
	}

	// Invariant: the front faces +z (clockwise seen from there, as the engine draws) unless p_away.
	void quad(double p_z, int p_material, double p_x0 = 0, double p_x1 = 1, bool p_away = false) {
		const double a[9] = { p_x0, 0, p_z, p_x1, 1, p_z, p_x1, 0, p_z };
		const double b[9] = { p_x0, 0, p_z, p_x0, 1, p_z, p_x1, 1, p_z };
		const double c[9] = { p_x0, 0, p_z, p_x1, 0, p_z, p_x1, 1, p_z };
		const double d[9] = { p_x0, 0, p_z, p_x1, 1, p_z, p_x0, 1, p_z };
		triangle(p_away ? c : a, p_material);
		triangle(p_away ? d : b, p_material);
	}

	// A quad at height p_z that the floor below it sees from its front.
	void ceiling(double p_z) {
		const double a[9] = { -10, -10, p_z, 10, -10, p_z, 10, 10, p_z };
		const double b[9] = { -10, -10, p_z, 10, 10, p_z, -10, 10, p_z };
		occluders.add(a, 0);
		occluders.add(b, 1);
	}

	ProxySource source() {
		ProxySource s;
		s.triangles = surface.triangles.data();
		s.uvs = uvs.data();
		s.normals = normals.data();
		s.tangents = tangents.data();
		s.colours = colours.data();
		s.materials = materials.data();
		s.material_table = table.data();
		s.srgb_to_linear = srgb.data();
		s.surface = surface.view();
		s.occluders = occluders.view();
		s.triangle_count = static_cast<int32_t>(materials.size());
		s.material_count = static_cast<int32_t>(table.size());
		return s;
	}
};

struct Bake {
	std::vector<float> positions{ 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0 };
	std::vector<float> normals{ 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1 };
	std::vector<float> tangents{ 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1 };
	std::vector<float> uvs{ 0, 0, 1, 0, 1, 1, 0, 1 };
	std::vector<int32_t> indices{ 0, 2, 1, 0, 3, 2 };
	ProxyParams params;
	std::vector<double> sums, ao_sums, cover, emission;
	std::vector<int32_t> hits, ao_counts, samples;
	ProxyOutput out;

	Bake() {
		params.size = SIZE;
		params.reach = 0.05;
		params.span = 0.5;
		params.samples_per_axis = 1;
	}

	void run(Scene &p_scene) {
		const size_t count = static_cast<size_t>(params.size) * params.size;
		sums.assign(count * PROXY_CHANNELS, -1);
		ao_sums.assign(count, -1);
		cover.assign(count * 2, -1);
		emission.assign(count * 3, -1);
		hits.assign(count, -1);
		ao_counts.assign(count, -1);
		samples.assign(count, -1);
		out.sums = sums.data();
		out.hits = hits.data();
		out.ao_sums = ao_sums.data();
		out.ao_counts = ao_counts.data();
		out.cover = cover.data();
		out.samples = samples.data();
		out.emission = emission.data();
		ProxyMesh mesh;
		mesh.positions = positions.data();
		mesh.normals = normals.data();
		mesh.tangents = tangents.data();
		mesh.uvs = uvs.data();
		mesh.indices = indices.data();
		mesh.vertex_count = static_cast<int32_t>(positions.size() / 3);
		mesh.index_count = static_cast<int32_t>(indices.size());
		bake_proxy(p_scene.source(), mesh, params, out);
	}

	double sum(int p_channel, int p_texel = 5) const { return sums[p_texel * PROXY_CHANNELS + p_channel]; }
};

TEST_CASE("[GardenProxyCore] the surface nearest the viewer wins and misses stay empty") {
	Scene scene;
	const int red = scene.material(255, 0, 0), blue = scene.material(0, 0, 255);
	scene.quad(-0.01, blue, 0, 0.5);
	scene.quad(0.01, red, 0, 0.5);
	Bake bake;
	bake.run(scene);
	CHECK(bake.out.texels == 16);
	CHECK(bake.out.hit_texels == 8);
	CHECK(bake.sum(0) == doctest::Approx(1.0));
	CHECK(bake.sum(2) == doctest::Approx(0.0));
	CHECK(bake.hits[7] == 0);
	CHECK(bake.sum(0, 7) == doctest::Approx(0.0));
}

TEST_CASE("[GardenProxyCore] back faces are skipped only for one sided materials") {
	Scene scene;
	const int blue = scene.material(0, 0, 255);
	const int red = scene.material(255, 0, 0, 255, MATERIAL_CULL_BACK_BIT);
	scene.quad(0, blue);
	scene.quad(0.01, red, 0, 1, true);
	Bake bake;
	bake.run(scene);
	CHECK(bake.sum(2) == doctest::Approx(1.0));
	CHECK(bake.sum(0) == doctest::Approx(0.0));
	scene.table[red].flags = 0;
	bake.run(scene);
	CHECK(bake.sum(0) == doctest::Approx(1.0));
}

TEST_CASE("[GardenProxyCore] alpha tested holes show what is behind them") {
	Scene scene;
	const int blue = scene.material(0, 0, 255);
	const int hole = scene.material(255, 0, 0, 0, MATERIAL_ALPHA_TEST_BIT);
	scene.quad(0, blue);
	scene.quad(0.01, hole);
	Bake bake;
	bake.run(scene);
	CHECK(bake.sum(2) == doctest::Approx(1.0));
	CHECK(bake.sum(0) == doctest::Approx(0.0));
}

TEST_CASE("[GardenProxyCore] overlays blend over the wall behind and never stand alone") {
	const double alpha = 128 / 255.0;
	Scene scene;
	const int blue = scene.material(0, 0, 255);
	const int stain = scene.material(255, 0, 0, 128, MATERIAL_OVERLAY_BIT);
	scene.quad(0, blue);
	scene.quad(0.01, stain);
	Bake bake;
	bake.run(scene);
	CHECK(bake.sum(0) == doctest::Approx(alpha));
	CHECK(bake.sum(2) == doctest::Approx(1 - alpha));

	Scene alone;
	alone.quad(0.01, alone.material(255, 0, 0, 128, MATERIAL_OVERLAY_BIT));
	bake.run(alone);
	CHECK(bake.out.hit_texels == 0);
}

TEST_CASE("[GardenProxyCore] a lamp emits and glass in front lets through what its opacity leaves") {
	Scene scene;
	const int lamp = scene.material(255, 255, 255);
	scene.table[lamp].emission[0] = 5;
	scene.table[lamp].emission[1] = 2;
	scene.table[lamp].emission[2] = 1;
	scene.quad(0, lamp);
	Bake bake;
	bake.run(scene);
	CHECK(bake.emission[5 * 3] == doctest::Approx(5));
	CHECK(bake.emission[5 * 3 + 1] == doctest::Approx(2));
	CHECK(bake.emission[5 * 3 + 2] == doctest::Approx(1));

	scene.quad(0.01, scene.material(255, 255, 255, 128, MATERIAL_OVERLAY_BIT));
	bake.run(scene);
	CHECK(bake.emission[5 * 3] == doctest::Approx(5 * (1 - 128 / 255.0)));
}

TEST_CASE("[GardenProxyCore] a decal just behind its wall wins and one past the reach stays hidden") {
	Scene scene;
	const int blue = scene.material(0, 0, 255);
	const int decal = scene.material(255, 0, 0, 255, MATERIAL_DECAL_BIT);
	scene.quad(0, blue);
	scene.quad(-0.01, decal);
	Bake bake;
	bake.run(scene);
	CHECK(bake.sum(0) == doctest::Approx(1.0));
	CHECK(bake.out.decal_hits == 16);

	scene.table[decal].flags = 0;
	bake.run(scene);
	CHECK(bake.sum(2) == doctest::Approx(1.0));
	CHECK(bake.out.decal_hits == 0);

	Scene far_decal;
	const int wall = far_decal.material(0, 0, 255);
	far_decal.quad(0, wall);
	far_decal.quad(-0.03, far_decal.material(255, 0, 0, 255, MATERIAL_DECAL_BIT));
	bake.run(far_decal);
	CHECK(bake.sum(2) == doctest::Approx(1.0));
	CHECK(bake.out.decal_hits == 0);
}

TEST_CASE("[GardenProxyCore] specular is clamped per sample and a second bake gives the same bytes") {
	Scene scene;
	const int wall = scene.material(90, 160, 40);
	scene.table[wall].specular = 5;
	scene.table[wall].smoothness = 0.25f;
	scene.quad(0, wall);
	Bake bake;
	bake.params.samples_per_axis = 3;
	bake.run(scene);
	CHECK(bake.sum(7) == doctest::Approx(2.0 * bake.hits[5]));
	CHECK(bake.sum(6) == doctest::Approx(0.25 * bake.hits[5]));
	CHECK(bake.hits[5] == 9);
	const std::vector<double> first = bake.sums;
	bake.run(scene);
	CHECK(bake.sums == first);
}

TEST_CASE("[GardenProxyCore] cover lines see a one sided surface from one side within the span") {
	Scene scene;
	const int wall = scene.material(255, 255, 255, 255, MATERIAL_CULL_BACK_BIT);
	scene.quad(0.1, wall);
	Bake bake;
	bake.params.flags = BAKE_COVERAGE_BIT;
	bake.run(scene);
	CHECK(bake.samples[5] == 1);
	CHECK(bake.cover[5 * 2] == 1);
	CHECK(bake.cover[5 * 2 + 1] == 0);

	scene.table[wall].flags = 0;
	bake.run(scene);
	CHECK(bake.cover[5 * 2] == 1);
	CHECK(bake.cover[5 * 2 + 1] == 1);

	bake.params.span = 0.05;
	bake.run(scene);
	CHECK(bake.cover[5 * 2] == 0);
	CHECK(bake.cover[5 * 2 + 1] == 0);
}

TEST_CASE("[GardenProxyCore] the far view turns a down tilted face to the wall instead of the soffit") {
	Scene scene;
	const int wall = scene.material(0, 0, 255);
	const int soffit = scene.material(255, 0, 0);
	scene.quad(0, wall);
	const double a[9] = { 0, 0.496, -0.05, 1, 0.496, -0.05, 1, 0.496, 0.05 };
	const double b[9] = { 0, 0.496, -0.05, 1, 0.496, 0.05, 0, 0.496, 0.05 };
	scene.triangle(a, soffit);
	scene.triangle(b, soffit);
	Bake bake;
	bake.params.size = 1;
	bake.params.reach = 0.01;
	bake.normals = { 0, -0.8f, 0.6f, 0, -0.8f, 0.6f, 0, -0.8f, 0.6f, 0, -0.8f, 0.6f };
	bake.run(scene);
	CHECK(bake.sum(0, 0) == doctest::Approx(1.0));
	bake.params.flags = BAKE_FAR_VIEW_BIT;
	bake.run(scene);
	CHECK(bake.sum(2, 0) == doctest::Approx(1.0));
	CHECK(bake.sum(0, 0) == doctest::Approx(0.0));
}

TEST_CASE("[GardenProxyCore] an open floor is unoccluded and a low ceiling darkens it") {
	Scene scene;
	scene.quad(0, scene.material(255, 255, 255));
	Bake bake;
	bake.params.ao_rays = 32;
	bake.params.ao_reach = 0.5;
	bake.params.ao_bias = 0.001;
	bake.run(scene);
	REQUIRE(bake.ao_counts[5] == 1);
	CHECK(bake.ao_sums[5] == doctest::Approx(1.0));
	CHECK(bake.out.ao_rays == 16 * 32);
	CHECK(bake.out.ao_invalid == 0);

	scene.ceiling(0.02);
	bake.run(scene);
	REQUIRE(bake.ao_counts[5] == 1);
	CHECK(bake.ao_sums[5] < 0.5);
}

} // namespace TestGardenProxyCore
