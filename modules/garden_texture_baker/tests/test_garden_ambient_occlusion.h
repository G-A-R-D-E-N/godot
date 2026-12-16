/**************************************************************************/
/*  test_garden_ambient_occlusion.h                                       */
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

#include "core/math/math_defs.h"
#include "tests/test_macros.h"

#include "modules/garden_texture_baker/baker_ao_api.h"

namespace TestGardenAmbientOcclusion {

static Dictionary empty_scene() {
	Dictionary tree;
	tree["nodes"] = PackedByteArray();
	tree["triangles"] = PackedFloat64Array();
	tree["ids"] = PackedInt32Array();
	Dictionary scene;
	scene["occluders"] = tree;
	return scene;
}

static Dictionary ao_params(int p_rays) {
	Dictionary params;
	params["radius"] = 60.0;
	params["bias"] = 0.05;
	params["enclosed_distance"] = 0.5;
	params["rays"] = p_rays;
	params["ignore_own"] = false;
	params["golden"] = 2.399963229728653;
	params["pi"] = Math::PI;
	params["ground_lift"] = 0.1;
	params["alpha_opacity"] = 0.5;
	params["alpha_skip"] = 1e-3;
	params["back_face_tolerance"] = 0.2;
	params["escape_tolerance"] = 0.25;
	params["enclosed_fraction"] = 0.6;
	params["coplanar_slack"] = 1e-3;
	params["max_alpha_layers"] = 6;
	params["terrain_steps"] = 8;
	return params;
}

static Dictionary one_point() {
	Dictionary points;
	points["positions"] = PackedFloat64Array({ 0, 0, 0 });
	points["normals"] = PackedFloat64Array({ 0, 1, 0 });
	points["receiver_objects"] = PackedInt32Array({ -1 });
	points["receiver_alpha"] = PackedByteArray({ 0 });
	points["skyward"] = PackedByteArray({ 0 });
	return points;
}

static String sample_error(const Ref<GardenAmbientOcclusion> &p_scene, const Dictionary &p_params, const Dictionary &p_points) {
	return p_scene->sample(p_params, p_points).get("error", String());
}

static Dictionary lattice_scene(int p_heights) {
	PackedFloat32Array heights;
	heights.resize_initialized(p_heights);
	PackedFloat32Array block_max;
	block_max.resize_initialized(2);
	Dictionary lattice;
	lattice["lattice"] = heights;
	lattice["block_max"] = block_max;
	lattice["columns"] = 2;
	lattice["rows"] = 2;
	lattice["blocks_x"] = 2;
	lattice["blocks_y"] = 1;
	lattice["block_samples"] = 16;
	lattice["spacing"] = 1.0;
	lattice["scale"] = 1.0;
	Dictionary scene = empty_scene();
	scene["lattice"] = lattice;
	return scene;
}

TEST_CASE("[GardenAmbientOcclusion] missing scene and mismatched arrays are rejected") {
	Ref<GardenAmbientOcclusion> scene;
	scene.instantiate();
	CHECK(sample_error(scene, ao_params(16), one_point()).contains("not created"));
	CHECK_FALSE(scene->create_scene(Dictionary()).is_empty());
	REQUIRE(scene->create_scene(empty_scene()).is_empty());

	Dictionary short_normals = one_point();
	short_normals["normals"] = PackedFloat64Array({ 0, 1 });
	CHECK(sample_error(scene, ao_params(16), short_normals).contains("3 position"));

	Dictionary extra_receiver = one_point();
	extra_receiver["receiver_objects"] = PackedInt32Array({ -1, -1 });
	CHECK(sample_error(scene, ao_params(16), extra_receiver).contains("point count"));
}

TEST_CASE("[GardenAmbientOcclusion] an empty scene sees open sky") {
	Ref<GardenAmbientOcclusion> scene;
	scene.instantiate();
	REQUIRE(scene->create_scene(empty_scene()).is_empty());
	const Dictionary result = scene->sample(ao_params(16), one_point());
	REQUIRE_FALSE(result.has("error"));
	const PackedFloat64Array values = result["values"];
	const PackedByteArray flags = result["flags"];
	const PackedInt32Array counts = result["counts"];
	REQUIRE(values.size() == 1);
	REQUIRE(flags.size() == 1);
	REQUIRE(counts.size() == 3);
	CHECK(values[0] == doctest::Approx(1.0));
	CHECK(flags[0] == GardenAmbientOcclusion::SAMPLE_VALID);
	CHECK(counts[0] == 0);
	CHECK(counts[1] == 0);
	CHECK(counts[2] == 16);
}

TEST_CASE("[GardenAmbientOcclusion] bad ray counts and lattices are rejected") {
	Ref<GardenAmbientOcclusion> scene;
	scene.instantiate();
	CHECK(scene->create_scene(lattice_scene(4)).contains("malformed"));
	CHECK(scene->create_scene(lattice_scene(3)).contains("disagree"));
	REQUIRE(scene->create_scene(empty_scene()).is_empty());
	CHECK(sample_error(scene, ao_params(0), one_point()).contains("ray count"));
}

} // namespace TestGardenAmbientOcclusion
