#pragma once

#include "tests/test_macros.h"

#include "modules/garden_texture_baker/baker_impostor_api.h"
#include "modules/garden_texture_baker/tests/test_garden_scenery_baker.h"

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
