/**************************************************************************/
/*  test_garden_impostor_baker.h                                          */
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

#include "modules/garden_texture_baker/baker_impostor_api.h"
#include "modules/garden_texture_baker/tests/test_garden_scenery_baker.h"

#include <cmath>

namespace TestGardenImpostorBaker {

static Dictionary source_with(const StringName &p_key, const Variant &p_value) {
	Dictionary source = TestGardenSceneryBaker::quad_source();
	Array table = source["material_table"];
	Dictionary material = table[0];
	material["specular"] = 1.0;
	material["smoothness"] = 0.5;
	material[p_key] = p_value;
	return source;
}

// A head-on card twice as wide as the unit quad, so only the two middle columns of a 4x4 atlas hit it.
static Array card_view(int p_owner) {
	PackedFloat64Array jitter;
	jitter.resize(32);
	jitter.fill(0.5);
	Dictionary view;
	view["width"] = 4;
	view["height"] = 4;
	view["basis"] = PackedFloat64Array({ 0.5, 0.5, 0.5, 1, 0, 0, 0, 1, 0, 0, 0, 1 });
	view["half_u"] = 1.0;
	view["half_v"] = 0.5;
	view["reach"] = 2.0;
	view["owner"] = p_owner;
	view["jitter"] = jitter;
	return Array{ view };
}

static Dictionary settings() {
	Dictionary out;
	out["size"] = 4;
	out["rays_per_axis"] = 1;
	out["plane_points"] = PackedFloat64Array({ 0, 0, 0, 10, 0, 0 });
	out["plane_normals"] = PackedFloat64Array({ 1, 0, 0, 1, 0, 0 });
	return out;
}

static Dictionary texture(int p_width, int p_height, const PackedByteArray &p_rgba) {
	Dictionary out;
	out["width"] = p_width;
	out["height"] = p_height;
	out["rgba"] = p_rgba;
	return out;
}

static Dictionary material_of(const Dictionary &p_source) {
	return Array(p_source["material_table"])[0];
}

// UVs equal the quad's x and y, so a ray's model position names the texel it reads.
static Dictionary mapped_source(const StringName &p_key, const Variant &p_value) {
	Dictionary source = source_with(p_key, p_value);
	source["uvs"] = PackedFloat32Array({ 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1 });
	return source;
}

static PackedFloat32Array srgb_table() {
	PackedFloat32Array table;
	for (int i = 0; i < 256; i++) {
		const float c = i / 255.0f;
		table.push_back(c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f));
	}
	return table;
}

static float to_srgb(float p_linear) {
	return p_linear <= 0.0031308f ? p_linear * 12.92f : 1.055f * std::pow(p_linear, 1.0f / 2.4f) - 0.055f;
}

// A head-on view that exactly covers the unit quad.
static Dictionary quad_view(int p_x, int p_y, int p_side, int p_rays) {
	PackedFloat64Array jitter;
	jitter.resize(p_side * p_side * p_rays * p_rays * 2);
	jitter.fill(0.5);
	Dictionary view;
	view["x"] = p_x;
	view["y"] = p_y;
	view["width"] = p_side;
	view["height"] = p_side;
	view["basis"] = PackedFloat64Array({ 0.5, 0.5, 0.5, 1, 0, 0, 0, 1, 0, 0, 0, 1 });
	view["half_u"] = 0.5;
	view["half_v"] = 0.5;
	view["radius"] = 0.5;
	view["reach"] = 2.0;
	view["jitter"] = jitter;
	return view;
}

static Dictionary settings_of(int p_size, int p_rays, bool p_framed = false) {
	Dictionary out = settings();
	out["size"] = p_size;
	out["rays_per_axis"] = p_rays;
	out["framed"] = p_framed;
	return out;
}

static Dictionary quadrant_albedo() {
	return texture(2, 2, PackedByteArray({ 0, 0, 255, 255, 255, 255, 255, 255, 255, 0, 0, 255, 0, 255, 0, 255 }));
}

// Atlas texels in reading order must show the model's top-left, top-right, bottom-left and bottom-right.
static void check_quadrants(const PackedFloat32Array &p_albedo, int p_size, int p_x, int p_y) {
	const Vector3 expected[4] = { Vector3(1, 0, 0), Vector3(0, 1, 0), Vector3(0, 0, 1), Vector3(1, 1, 1) };
	for (int i = 0; i < 4; i++) {
		const int o = ((p_y + i / 2) * p_size + p_x + i % 2) * 4;
		for (int c = 0; c < 3; c++) {
			CHECK(p_albedo[o + c] == doctest::Approx(expected[i][c]));
		}
		CHECK(p_albedo[o + 3] == 1.0f);
	}
}

} // namespace TestGardenImpostorBaker

TEST_CASE("[GardenTextureBaker] Impostor bake resolves coverage, maps and empty texels") {
	using namespace TestGardenImpostorBaker;
	const Dictionary baked = GardenImpostorBaker::bake(source_with("flags", 0), card_view(0), settings());
	REQUIRE_FALSE(baked.has("error"));
	CHECK(int64_t(baked["rays"]) == 16);
	CHECK(int64_t(baked["hits"]) == 8);
	const PackedFloat32Array albedo = baked["albedo"];
	const PackedFloat32Array normal = baked["normal"];
	const PackedFloat32Array smooth_spec = baked["smooth_spec"];
	for (int p = 0; p < 16; p++) {
		const bool inside = p % 4 == 1 || p % 4 == 2;
		CHECK(albedo[p * 4] == doctest::Approx(1));
		CHECK(albedo[p * 4 + 1] == doctest::Approx(0));
		CHECK(albedo[p * 4 + 3] == (inside ? 1.0f : 0.0f));
		CHECK(normal[p * 4] == doctest::Approx(0.5));
		CHECK(normal[p * 4 + 2] == doctest::Approx(1));
		CHECK(smooth_spec[p * 4] == doctest::Approx(0.5));
		CHECK(smooth_spec[p * 4 + 1] == doctest::Approx(0.5));
	}
}

TEST_CASE("[GardenTextureBaker] Impostor rays skip other cards' points and alpha holes") {
	using namespace TestGardenImpostorBaker;
	const Dictionary other_card = GardenImpostorBaker::bake(source_with("flags", 0), card_view(1), settings());
	CHECK(int64_t(other_card["hits"]) == 0);

	const Dictionary hole = GardenImpostorBaker::bake(source_with("alpha_threshold", 2.0), card_view(0), settings());
	CHECK(int64_t(hole["hits"]) == 8);
	Dictionary source = source_with("alpha_threshold", 2.0);
	Dictionary material = Array(source["material_table"])[0];
	material["flags"] = 1;
	const Dictionary tested = GardenImpostorBaker::bake(source, card_view(0), settings());
	CHECK(int64_t(tested["hits"]) == 0);
}

TEST_CASE("[GardenTextureBaker] Impostor bake rejects a view with missing jitter") {
	using namespace TestGardenImpostorBaker;
	Array views = card_view(0);
	Dictionary view = views[0];
	view["jitter"] = PackedFloat64Array({ 0.5 });
	CHECK(GardenImpostorBaker::bake(source_with("flags", 0), views, settings()).has("error"));
}

TEST_CASE("[GardenTextureBaker] Impostor atlas starts top-left with U right and V up") {
	using namespace TestGardenImpostorBaker;
	const Dictionary baked = GardenImpostorBaker::bake(mapped_source("albedo", quadrant_albedo()), Array{ quad_view(2, 0, 2, 1) }, settings_of(4, 1));
	REQUIRE_FALSE(baked.has("error"));
	CHECK(int64_t(baked["hits"]) == 4);
	const PackedFloat32Array albedo = baked["albedo"];
	check_quadrants(albedo, 4, 2, 0);
	for (int p = 0; p < 16; p++) {
		if (p % 4 < 2 || p / 4 >= 2) {
			CHECK(albedo[p * 4 + 3] == 0.0f);
		}
	}
}

TEST_CASE("[GardenTextureBaker] Impostor framed views span the radius and leave the gutter uncovered") {
	using namespace TestGardenImpostorBaker;
	Dictionary view = quad_view(2, 2, 4, 1);
	view["radius"] = 1.0;
	view["half_u"] = 1.0;
	const Dictionary baked = GardenImpostorBaker::bake(mapped_source("albedo", quadrant_albedo()), Array{ view }, settings_of(8, 1, true));
	REQUIRE_FALSE(baked.has("error"));
	CHECK(int64_t(baked["rays"]) == 16);
	CHECK(int64_t(baked["hits"]) == 4);
	const PackedFloat32Array albedo = baked["albedo"];
	check_quadrants(albedo, 8, 3, 3);
	for (int p = 0; p < 64; p++) {
		const bool inside = (p % 8 == 3 || p % 8 == 4) && (p / 8 == 3 || p / 8 == 4);
		CHECK(albedo[p * 4 + 3] == (inside ? 1.0f : 0.0f));
	}
}

TEST_CASE("[GardenTextureBaker] Impostor normals decode into the view frame and mirror on back faces") {
	using namespace TestGardenImpostorBaker;
	const Dictionary source = source_with("normal", texture(1, 1, PackedByteArray({ 204, 179, 255, 255 })));
	const double nx = 204 / 255.0 * 2 - 1;
	const double ny = 179 / 255.0 * 2 - 1;
	const double nz = std::sqrt(1 - nx * nx - ny * ny);
	const auto check_normal = [&](const Array &p_views, double p_x, double p_y, double p_z) {
		const Dictionary baked = GardenImpostorBaker::bake(source, p_views, settings_of(1, 1));
		REQUIRE_FALSE(baked.has("error"));
		const PackedFloat32Array normal = baked["normal"];
		CHECK(normal[0] == doctest::Approx(p_x * 0.5 + 0.5).epsilon(1e-4));
		CHECK(normal[1] == doctest::Approx(p_y * 0.5 + 0.5).epsilon(1e-4));
		CHECK(normal[2] == doctest::Approx(p_z * 0.5 + 0.5).epsilon(1e-4));
	};

	const Dictionary front = quad_view(0, 0, 1, 1);
	check_normal(Array{ front }, nx, ny, nz);

	Dictionary rolled = quad_view(0, 0, 1, 1);
	rolled["basis"] = PackedFloat64Array({ 0.5, 0.5, 0.5, 0, 1, 0, -1, 0, 0, 0, 0, 1 });
	check_normal(Array{ rolled }, ny, -nx, nz);

	Dictionary back = quad_view(0, 0, 1, 1);
	back["basis"] = PackedFloat64Array({ 0.5, 0.5, 0.5, -1, 0, 0, 0, 1, 0, 0, 0, -1 });
	check_normal(Array{ back }, -nx, ny, nz);

	// Without the mirror the two sides' depth would cancel in the shared texel.
	const double length = std::sqrt(ny * ny + nz * nz);
	check_normal(Array{ front, back }, 0, ny / length, nz / length);
}

TEST_CASE("[GardenTextureBaker] Impostor albedo is linear texture times vertex colour, encoded to sRGB") {
	using namespace TestGardenImpostorBaker;
	const float grey = 128 / 255.0f;
	const float expected[3] = { to_srgb(srgb_table()[200] * grey), to_srgb(srgb_table()[120] * grey), to_srgb(srgb_table()[60] * grey) };

	Dictionary source = source_with("albedo", texture(1, 1, PackedByteArray({ 200, 120, 60, 255 })));
	source["srgb_to_linear"] = srgb_table();
	source["colours"] = TestGardenSceneryBaker::repeat({ grey, grey, grey, 1 }, 6);
	const Dictionary baked = GardenImpostorBaker::bake(source, card_view(0), settings());
	REQUIRE_FALSE(baked.has("error"));
	const PackedFloat32Array albedo = baked["albedo"];
	for (int c = 0; c < 3; c++) {
		CHECK(albedo[4 + c] == doctest::Approx(expected[c]).epsilon(1e-4));
		CHECK(albedo[c] == doctest::Approx(expected[c]).epsilon(1e-4));
	}
	CHECK(albedo[3] == 0.0f);

	// The right half of the mask is transparent, so its colour must not reach the average.
	Dictionary masked = mapped_source("albedo", texture(2, 1, PackedByteArray({ 200, 120, 60, 255, 10, 250, 250, 0 })));
	masked["srgb_to_linear"] = srgb_table();
	masked["colours"] = TestGardenSceneryBaker::repeat({ grey, grey, grey, 1 }, 6);
	Dictionary material = material_of(masked);
	material["flags"] = 1;
	material["alpha_threshold"] = 0.5;
	const Dictionary partial = GardenImpostorBaker::bake(masked, Array{ quad_view(0, 0, 1, 2) }, settings_of(1, 2));
	REQUIRE_FALSE(partial.has("error"));
	CHECK(int64_t(partial["rays"]) == 4);
	CHECK(int64_t(partial["hits"]) == 2);
	const PackedFloat32Array covered = partial["albedo"];
	for (int c = 0; c < 3; c++) {
		CHECK(covered[c] == doctest::Approx(expected[c]).epsilon(1e-4));
	}
	CHECK(covered[3] == 0.5f);
}

TEST_CASE("[GardenTextureBaker] Impostor specular clamps per sample and normal spread lowers smoothness") {
	using namespace TestGardenImpostorBaker;
	Dictionary striped = mapped_source("smooth_spec", texture(2, 1, PackedByteArray({ 255, 255, 0, 255, 0, 255, 0, 255 })));
	Dictionary material = material_of(striped);
	material["flags"] = 4;
	material["specular"] = 4.0;
	const Dictionary clamped = GardenImpostorBaker::bake(striped, Array{ quad_view(0, 0, 1, 2) }, settings_of(1, 2));
	REQUIRE_FALSE(clamped.has("error"));
	const PackedFloat32Array spec = clamped["smooth_spec"];
	// Samples are 4 and 0: clamping each to 2 averages to 1, stored halved.
	CHECK(spec[0] == doctest::Approx(0.5));
	CHECK(spec[1] == doctest::Approx(0.5));

	const Dictionary tilted = mapped_source("normal", texture(2, 1, PackedByteArray({ 204, 128, 255, 255, 51, 128, 255, 255 })));
	const Dictionary spread = GardenImpostorBaker::bake(tilted, Array{ quad_view(0, 0, 1, 2) }, settings_of(1, 2));
	REQUIRE_FALSE(spread.has("error"));
	const PackedFloat32Array widened = spread["smooth_spec"];
	// Roughness 0.5 widened by the variance cap 0.35.
	CHECK(widened[1] == doctest::Approx(1 - std::sqrt(0.25 + 0.35)).epsilon(1e-4));
	const PackedFloat32Array normal = spread["normal"];
	CHECK(normal[0] == doctest::Approx(0.5).epsilon(1e-4));
}

TEST_CASE("[GardenTextureBaker] Impostor bake is identical across two runs") {
	using namespace TestGardenImpostorBaker;
	const Dictionary source = mapped_source("normal", texture(2, 1, PackedByteArray({ 204, 179, 255, 255, 51, 77, 255, 255 })));
	Dictionary front = quad_view(0, 0, 4, 2);
	Dictionary back = quad_view(4, 4, 4, 2);
	back["basis"] = PackedFloat64Array({ 0.5, 0.5, 0.5, -1, 0, 0, 0, 1, 0, 0, 0, -1 });
	for (Dictionary view : { front, back }) {
		PackedFloat64Array jitter = view["jitter"];
		for (int i = 0; i < jitter.size(); i++) {
			jitter.set(i, (i * 7 % 16) / 16.0);
		}
		view["jitter"] = jitter;
		view["radius"] = 0.75;
	}
	const Array views{ front, back };
	const Dictionary first = GardenImpostorBaker::bake(source, views, settings_of(8, 2, true));
	const Dictionary second = GardenImpostorBaker::bake(source, views, settings_of(8, 2, true));
	REQUIRE_FALSE(first.has("error"));
	CHECK(int64_t(first["hits"]) > 0);
	CHECK(int64_t(first["hits"]) < int64_t(first["rays"]));
	CHECK(int64_t(first["hits"]) == int64_t(second["hits"]));
	for (const char *map : { "albedo", "normal", "smooth_spec" }) {
		const PackedFloat32Array once = first[map];
		const PackedFloat32Array again = second[map];
		CHECK(once == again);
	}
}
