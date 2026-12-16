/**************************************************************************/
/*  test_garden_scenery_baker.h                                           */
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

#include "modules/garden_texture_baker/baker_proxy_api.h"

#include <cstring>
#include <limits>

namespace TestGardenSceneryBaker {

static PackedByteArray nodes(std::initializer_list<Vector2i> p_first_count) {
	PackedByteArray bytes;
	bytes.resize(p_first_count.size() * sizeof(GardenScenery::BvhNode));
	int64_t at = 0;
	for (const Vector2i &entry : p_first_count) {
		const GardenScenery::BvhNode node = { -0.5f, -0.5f, 0.4f, entry.x, 1.5f, 1.5f, 0.6f, entry.y };
		memcpy(bytes.ptrw() + at, &node, sizeof(node));
		at += sizeof(node);
	}
	return bytes;
}

static PackedFloat32Array repeat(std::initializer_list<float> p_values, int p_times) {
	PackedFloat32Array out;
	for (int i = 0; i < p_times; i++) {
		for (const float value : p_values) {
			out.push_back(value);
		}
	}
	return out;
}

static PackedFloat64Array quad_triangles() {
	return { 0, 0, 0.5, 1, 0, 0.5, 1, 1, 0.5, 0, 0, 0.5, 1, 1, 0.5, 0, 1, 0.5 };
}

static Dictionary surface_tree(const PackedByteArray &p_nodes) {
	Dictionary tree;
	tree["nodes"] = p_nodes;
	tree["triangles"] = quad_triangles();
	tree["ids"] = PackedInt32Array({ 0, 1 });
	return tree;
}

static Dictionary quad_source() {
	Dictionary albedo;
	albedo["width"] = 1;
	albedo["height"] = 1;
	albedo["rgba"] = PackedByteArray({ 255, 0, 0, 255 });
	Dictionary material;
	material["albedo"] = albedo;
	material["base_weight"] = 1.0;

	PackedFloat32Array uvs;
	uvs.resize_initialized(12);
	PackedFloat32Array srgb;
	for (int i = 0; i < 256; i++) {
		srgb.push_back(i / 255.0f);
	}

	Dictionary source;
	source["triangles"] = quad_triangles();
	source["uvs"] = uvs;
	source["normals"] = repeat({ 0, 0, 1 }, 6);
	source["tangents"] = repeat({ 1, 0, 0, 1 }, 6);
	source["colours"] = repeat({ 1 }, 24);
	source["materials"] = PackedInt32Array({ 0, 0 });
	source["material_table"] = Array{ material };
	source["srgb_to_linear"] = srgb;
	source["surface"] = surface_tree(nodes({ Vector2i(0, 2) }));
	return source;
}

static Dictionary quad_mesh() {
	Dictionary mesh;
	mesh["positions"] = PackedFloat32Array({ 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0 });
	mesh["normals"] = repeat({ 0, 0, 1 }, 4);
	mesh["tangents"] = repeat({ 1, 0, 0, 1 }, 4);
	mesh["uvs"] = PackedFloat32Array({ 0, 0, 1, 0, 1, 1, 0, 1 });
	mesh["indices"] = PackedInt32Array({ 0, 1, 2, 0, 2, 3 });
	return mesh;
}

static Dictionary settings() {
	Dictionary out;
	out["size"] = 4;
	out["reach"] = 1.0;
	out["span"] = 1.0;
	out["samples_per_axis"] = 1;
	return out;
}

static String bake_error(const Dictionary &p_source, const Dictionary &p_mesh, const Dictionary &p_settings) {
	return GardenSceneryBaker::bake_proxy(p_source, p_mesh, p_settings).get("error", String());
}

static String settings_error(const Dictionary &p_overrides) {
	Dictionary changed = settings();
	changed.merge(p_overrides, true);
	return bake_error(quad_source(), quad_mesh(), changed);
}

TEST_CASE("[GardenSceneryBaker] empty and mismatched arrays are rejected") {
	CHECK_FALSE(bake_error(Dictionary(), Dictionary(), Dictionary()).is_empty());
	CHECK_FALSE(bake_error(Dictionary(), quad_mesh(), settings()).is_empty());

	Dictionary short_source = quad_source();
	short_source["uvs"] = repeat({ 0 }, 5);
	CHECK(bake_error(short_source, quad_mesh(), settings()).contains("disagree"));

	Dictionary short_mesh = quad_mesh();
	short_mesh["uvs"] = repeat({ 0 }, 6);
	CHECK(bake_error(quad_source(), short_mesh, settings()).contains("disagree"));

	Dictionary no_table = quad_source();
	no_table["material_table"] = Array();
	CHECK(bake_error(no_table, quad_mesh(), settings()).contains("incomplete"));
}

TEST_CASE("[GardenSceneryBaker] bad trees and mesh indices are rejected") {
	Dictionary bad_tree = quad_source();
	bad_tree["surface"] = surface_tree(nodes({ Vector2i(0, 5) }));
	CHECK(bake_error(bad_tree, quad_mesh(), settings()).contains("malformed"));

	Dictionary shared_child = quad_source();
	shared_child["surface"] = surface_tree(nodes({ Vector2i(1, 0), Vector2i(2, 0), Vector2i(0, 1), Vector2i(1, 1) }));
	CHECK(bake_error(shared_child, quad_mesh(), settings()).contains("malformed"));

	Dictionary bad_index = quad_mesh();
	bad_index["indices"] = PackedInt32Array({ 0, 1, 9 });
	CHECK(bake_error(quad_source(), bad_index, settings()).contains("out of range"));
}

TEST_CASE("[GardenSceneryBaker] distances are checked only when their feature is on") {
	Dictionary nan_reach;
	nan_reach["reach"] = std::numeric_limits<double>::quiet_NaN();
	CHECK(settings_error(nan_reach).contains("distance"));

	Dictionary negative_span;
	negative_span["flags"] = GardenSceneryBaker::BAKE_COVERAGE;
	negative_span["span"] = -1.0;
	CHECK(settings_error(negative_span).contains("distance"));

	Dictionary zero_ao_reach;
	zero_ao_reach["ao_rays"] = 1;
	zero_ao_reach["ao_reach"] = 0.0;
	CHECK(settings_error(zero_ao_reach).contains("distance"));

	Dictionary infinite_ao_bias;
	infinite_ao_bias["ao_rays"] = 1;
	infinite_ao_bias["ao_reach"] = 1.0;
	infinite_ao_bias["ao_bias"] = std::numeric_limits<double>::infinity();
	CHECK(settings_error(infinite_ao_bias).contains("distance"));

	Dictionary unused_ao_reach = settings();
	unused_ao_reach["ao_reach"] = 0.0;
	const Dictionary result = GardenSceneryBaker::bake_proxy(quad_source(), quad_mesh(), unused_ao_reach);
	CHECK(int(result.get("texels", 0)) == 16);
}

TEST_CASE("[GardenSceneryBaker] a quad facing a quad bakes one hit per texel with its albedo") {
	const Dictionary result = GardenSceneryBaker::bake_proxy(quad_source(), quad_mesh(), settings());
	REQUIRE_FALSE(result.has("error"));
	CHECK(int(result["texels"]) == 16);
	CHECK(int(result["hit_texels"]) == 16);
	CHECK(int64_t(result["rays"]) == 32);
	const PackedInt32Array hits = result["hits"];
	const PackedFloat64Array sums = result["sums"];
	REQUIRE(hits.size() == 16);
	REQUIRE(sums.size() == 128);
	for (int texel = 0; texel < 16; texel++) {
		CHECK(hits[texel] == 1);
		CHECK(sums[texel * 8] == doctest::Approx(1.0));
		CHECK(sums[texel * 8 + 1] == doctest::Approx(0.0));
		CHECK(sums[texel * 8 + 2] == doctest::Approx(0.0));
		CHECK(sums[texel * 8 + 5] == doctest::Approx(1.0));
	}
}

} // namespace TestGardenSceneryBaker
