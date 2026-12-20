/**************************************************************************/
/*  test_air_pockets.h                                                    */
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

#include "GardenCore/baker/baker_air_pockets.h"
#include "GardenCore/baker/baker_ground_occlusion_internal.h"

#include <cmath>
#include <vector>

namespace TestGardenAirPockets {

using GardenBaker::gocc_detail::Vec3f;

struct Scene {
	std::vector<Vec3f> corners;
	std::vector<uint8_t> flags;
	std::vector<uint8_t> opacity;
};

static void add_quad(Scene &r_scene, Vec3f p_origin, Vec3f p_u, Vec3f p_v, int p_steps, uint8_t p_flag, uint8_t p_opacity) {
	const float n = static_cast<float>(p_steps);
	for (int i = 0; i < p_steps; i++) {
		for (int j = 0; j < p_steps; j++) {
			const float i0 = static_cast<float>(i) / n;
			const float i1 = static_cast<float>(i + 1) / n;
			const float j0 = static_cast<float>(j) / n;
			const float j1 = static_cast<float>(j + 1) / n;
			const Vec3f p00 = p_origin + p_u * i0 + p_v * j0;
			const Vec3f p10 = p_origin + p_u * i1 + p_v * j0;
			const Vec3f p01 = p_origin + p_u * i0 + p_v * j1;
			const Vec3f p11 = p_origin + p_u * i1 + p_v * j1;
			for (const Vec3f &c : { p00, p10, p11, p00, p11, p01 }) {
				r_scene.corners.push_back(c);
			}
			for (int k = 0; k < 2; k++) {
				r_scene.flags.push_back(p_flag);
				r_scene.opacity.push_back(p_opacity);
			}
		}
	}
}

static void add_room(Scene &r_scene, Vec3f p_o, float p_w, float p_h, float p_d, int p_steps) {
	const Vec3f ux = { p_w, 0, 0 };
	const Vec3f uy = { 0, p_h, 0 };
	const Vec3f uz = { 0, 0, p_d };
	add_quad(r_scene, p_o, ux, uz, p_steps, 2, 255);
	add_quad(r_scene, p_o + uy, ux, uz, p_steps, 2, 255);
	add_quad(r_scene, p_o, ux, uy, p_steps, 2, 255);
	add_quad(r_scene, p_o + uz, ux, uy, p_steps, 2, 255);
	add_quad(r_scene, p_o, uz, uy, p_steps, 2, 255);
	add_quad(r_scene, p_o + ux, uz, uy, p_steps, 2, 255);
}

static Dictionary spec_for(const Scene &p_scene, Vector3 p_min, Vector3 p_max) {
	PackedVector3Array corners;
	for (const Vec3f &c : p_scene.corners) {
		corners.push_back(Vector3(c.x, c.y, c.z));
	}
	PackedByteArray flags;
	PackedByteArray opacity;
	for (size_t i = 0; i < p_scene.flags.size(); i++) {
		flags.push_back(p_scene.flags[i]);
		opacity.push_back(p_scene.opacity[i]);
	}
	Dictionary spec;
	spec["corners"] = corners;
	spec["flags"] = flags;
	spec["opacity"] = opacity;
	spec["min"] = p_min;
	spec["max"] = p_max;
	spec["keep_cells"] = true;
	spec["max_threads"] = 1;
	return spec;
}

static uint64_t cells_hash(const PackedByteArray &p_cells) {
	uint64_t h = 1469598103934665603ULL;
	for (int64_t i = 0; i < p_cells.size(); i++) {
		h ^= p_cells[i];
		h *= 1099511628211ULL;
	}
	return h;
}

struct Golden {
	double center[3];
	double size[3];
	double air_volume;
	double fill;
	int open;
	int wall_faces;
	double closure;
};

static void check_pocket(const Dictionary &p_out, int p_index, const Golden &p_g) {
	const PackedFloat64Array pockets = p_out["pockets"];
	const PackedInt32Array open = p_out["pocket_open"];
	const PackedInt32Array walls = p_out["pocket_wall_faces"];
	const double *v = pockets.ptr() + p_index * GardenBaker::AIR_POCKETS_STRIDE;
	for (int k = 0; k < 3; k++) {
		CHECK(std::fabs(v[k] - p_g.center[k]) < 1e-5);
		CHECK(std::fabs(v[9 + k] - p_g.size[k]) < 1e-5);
	}
	CHECK(std::fabs(v[3] - 1.0) < 1e-6);
	CHECK(std::fabs(v[8] - 1.0) < 1e-6);
	CHECK(std::fabs(v[12] - 0.1) < 1e-9);
	CHECK(std::fabs(v[13] - p_g.air_volume) < 1e-9);
	CHECK(std::fabs(v[14] - p_g.fill) < 1e-9);
	CHECK(std::fabs(v[15] - p_g.closure) < 1e-6);
	CHECK(open[p_index] == p_g.open);
	CHECK(walls[p_index] == p_g.wall_faces);
}

TEST_CASE("[GardenTextureBaker] Air pockets match the managed finder on two rooms") {
	Scene scene;
	add_room(scene, { 0, 0, 0 }, 5, 3.5f, 5, 5);
	add_room(scene, { 12, 0, 0 }, 7, 4.5f, 6, 5);
	Dictionary out = GardenBaker::find_air_pockets_v1(spec_for(scene, Vector3(-2, -1, -2), Vector3(21, 6, 8)));
	REQUIRE(bool(out["ok"]));
	CHECK(int(out["nx"]) == 92);
	CHECK(int(out["ny"]) == 28);
	CHECK(int(out["nz"]) == 40);
	CHECK(cells_hash(out["cells"]) == 17443743299620925715ULL);
	REQUIRE(int(out["pocket_count"]) == 2);
	check_pocket(out, 0, { { 2.5, 1.75, 2.5 }, { 5.2, 3.7, 5.2 }, 29.046875, 1.0, 0, 6, 1.0 });
	check_pocket(out, 1, { { 15.5, 2.25, 3.0 }, { 7.2, 4.7, 6.2 }, 83.671875, 1.0, 0, 6, 1.0 });
}

TEST_CASE("[GardenTextureBaker] Air pockets use the ground grid and glass opacity like the managed finder") {
	Scene scene;
	add_room(scene, { 0, 0, 0 }, 6, 4, 6, 6);
	Dictionary spec = spec_for(scene, Vector3(-2, -1, -2), Vector3(8, 6, 8));
	PackedFloat32Array heights;
	heights.resize(4);
	heights.fill(0.0f);
	spec["ground_heights"] = heights;
	spec["ground_quads"] = 1;
	spec["ground_step"] = 10.0;
	Dictionary out = GardenBaker::find_air_pockets_v1(spec);
	REQUIRE(bool(out["ok"]));
	CHECK(cells_hash(out["cells"]) == 16134538905619378055ULL);
	REQUIRE(int(out["pocket_count"]) == 1);
	check_pocket(out, 0, { { 3.0, 2.0, 3.0 }, { 6.2, 4.2, 6.2 }, 58.703125, 1.0, 0, 6, 1.0 });

	Scene glass;
	add_quad(glass, { 0, 0, 0 }, { 5, 0, 0 }, { 0, 0, 5 }, 5, 2, 255);
	add_quad(glass, { 0, 3, 0 }, { 5, 0, 0 }, { 0, 0, 5 }, 5, 2, 255);
	add_quad(glass, { 0, 0, 0 }, { 0, 0, 5 }, { 0, 3, 0 }, 5, 2, 255);
	add_quad(glass, { 5, 0, 0 }, { 0, 0, 5 }, { 0, 3, 0 }, 5, 2, 255);
	add_quad(glass, { 0, 0, 0 }, { 5, 0, 0 }, { 0, 3, 0 }, 5, 2, 255);
	add_quad(glass, { 0, 0, 5 }, { 5, 0, 0 }, { 0, 3, 0 }, 5, 6, 100);
	Dictionary glass_spec = spec_for(glass, Vector3(-2, -1, -2), Vector3(7, 5, 7));
	glass_spec["min_closure"] = 0.3;
	Dictionary glass_out = GardenBaker::find_air_pockets_v1(glass_spec);
	REQUIRE(bool(glass_out["ok"]));
	CHECK(cells_hash(glass_out["cells"]) == 4107726249314773055ULL);
	REQUIRE(int(glass_out["pocket_count"]) == 1);
	check_pocket(glass_out, 0, { { 2.5, 1.5, 2.5 }, { 5.2, 3.2, 5.2 }, 23.765625, 1.0, 0, 6, 0.9303513079260787 });
}

TEST_CASE("[GardenTextureBaker] Air pockets reject malformed specs") {
	Dictionary spec;
	CHECK_FALSE(bool(GardenBaker::find_air_pockets_v1(spec)["ok"]));
	Scene scene;
	add_room(scene, { 0, 0, 0 }, 5, 3.5f, 5, 2);
	Dictionary bad = spec_for(scene, Vector3(-2, -1, -2), Vector3(8, 6, 8));
	bad["cell_size"] = 0.0;
	CHECK_FALSE(bool(GardenBaker::find_air_pockets_v1(bad)["ok"]));
	Dictionary lengths = spec_for(scene, Vector3(-2, -1, -2), Vector3(8, 6, 8));
	PackedByteArray short_flags;
	short_flags.push_back(1);
	lengths["flags"] = short_flags;
	CHECK_FALSE(bool(GardenBaker::find_air_pockets_v1(lengths)["ok"]));
	Dictionary ground = spec_for(scene, Vector3(-2, -1, -2), Vector3(8, 6, 8));
	PackedFloat32Array heights;
	heights.resize(3);
	ground["ground_heights"] = heights;
	ground["ground_quads"] = 1;
	ground["ground_step"] = 1.0;
	CHECK_FALSE(bool(GardenBaker::find_air_pockets_v1(ground)["ok"]));
	ground["ground_quads"] = 1e30;
	CHECK_FALSE(bool(GardenBaker::find_air_pockets_v1(ground)["ok"]));
	Dictionary huge = spec_for(scene, Vector3(-3e38f, -1, -2), Vector3(3e38f, 6, 8));
	CHECK_FALSE(bool(GardenBaker::find_air_pockets_v1(huge)["ok"]));
}

} // namespace TestGardenAirPockets
