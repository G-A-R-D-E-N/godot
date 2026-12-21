/**************************************************************************/
/*  test_garden_placed_transform.h                                        */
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

#include "GardenCore/baker/baker_placed_transform.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <string>

namespace TestGardenPlacedTransform {

inline std::string dotnet_text(double p_value) {
	std::string text;
	GardenBaker::append_dotnet_double(text, p_value);
	return text;
}

inline bool parse_transform(const String &p_text, double r_values[12]) {
	const CharString utf8 = p_text.utf8();
	const char *s = utf8.get_data();
	if (std::strncmp(s, "Transform3D(", 12) != 0) {
		return false;
	}
	s += 12;
	for (int i = 0; i < 12; i++) {
		char *end = nullptr;
		r_values[i] = std::strtod(s, &end);
		if (end == s) {
			return false;
		}
		s = end;
		if (i < 11) {
			if (std::strncmp(s, ", ", 2) != 0) {
				return false;
			}
			s += 2;
		}
	}
	return std::strcmp(s, ")") == 0;
}

inline Dictionary spec_for(int p_mode, const Vector<float> &p_position, const Vector<float> &p_rotation, const Vector<float> &p_scale, float p_origin_x = 0.0f, float p_origin_y = 0.0f) {
	PackedFloat32Array position, rotation, scale;
	for (int i = 0; i < p_position.size(); i++) {
		position.push_back(p_position[i]);
	}
	for (int i = 0; i < p_rotation.size(); i++) {
		rotation.push_back(p_rotation[i]);
	}
	for (int i = 0; i < p_scale.size(); i++) {
		scale.push_back(p_scale[i]);
	}
	Dictionary spec;
	spec["mode"] = p_mode;
	spec["position"] = position;
	spec["rotation"] = rotation;
	spec["scale"] = scale;
	spec["origin_x"] = p_origin_x;
	spec["origin_y"] = p_origin_y;
	return spec;
}

inline Vector<float> floats(std::initializer_list<float> p_values) {
	Vector<float> out;
	for (float v : p_values) {
		out.push_back(v);
	}
	return out;
}

inline String one_transform(int p_mode, std::initializer_list<float> p_pos, std::initializer_list<float> p_rot, float p_scale, float p_ox = 0.0f, float p_oy = 0.0f) {
	Dictionary out = GardenBaker::format_placed_transforms_v1(spec_for(p_mode, floats(p_pos), floats(p_rot), floats({ p_scale }), p_ox, p_oy));
	REQUIRE(bool(out["ok"]));
	const PackedStringArray texts = out["transforms"];
	REQUIRE(texts.size() == 1);
	return texts[0];
}

TEST_CASE("[GardenTextureBaker] Placed transform numbers use the .NET round-trip layout") {
	// Expected strings are what .NET Core double.ToString("R", InvariantCulture) returns for the same value.
	CHECK(dotnet_text(0.0) == "0");
	CHECK(dotnet_text(-0.0) == "-0");
	CHECK(dotnet_text(1.0) == "1");
	CHECK(dotnet_text(0.1) == "0.1");
	CHECK(dotnet_text(100.0) == "100");
	CHECK(dotnet_text(1234.5) == "1234.5");
	CHECK(dotnet_text(100000.0) == "100000");
	CHECK(dotnet_text(0.30000000000000004) == "0.30000000000000004");
	CHECK(dotnet_text(-1.5707963267948966) == "-1.5707963267948966");
	CHECK(dotnet_text(100000000000000.0) == "100000000000000");
	CHECK(dotnet_text(1e15) == "1000000000000000");
	CHECK(dotnet_text(1e16) == "10000000000000000");
	CHECK(dotnet_text(1e17) == "1E+17");
	CHECK(dotnet_text(0.0001) == "0.0001");
	CHECK(dotnet_text(0.00001) == "1E-05");
	CHECK(dotnet_text(2.5e-7) == "2.5E-07");
	CHECK(dotnet_text(6.123233995736766e-17) == "6.123233995736766E-17");
	CHECK(dotnet_text(5e-324) == "5E-324");
	CHECK(dotnet_text(1.7976931348623157e308) == "1.7976931348623157E+308");
	CHECK(dotnet_text(14287500.642240047) == "14287500.642240047");
	CHECK(dotnet_text(std::numeric_limits<double>::quiet_NaN()) == "NaN");
	CHECK(dotnet_text(std::numeric_limits<double>::infinity()) == "Infinity");
	CHECK(dotnet_text(-std::numeric_limits<double>::infinity()) == "-Infinity");
}

TEST_CASE("[GardenTextureBaker] Placed reference transform without rotation matches the managed text") {
	CHECK(one_transform(GardenBaker::PLACED_MODE_REFERENCE, { 7000, 3500, 1750 }, { 0, 0, 0 }, 1.0f) == "Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 100.01250449568033, 25.003126123920083, -50.006252247840166)");
	CHECK(one_transform(GardenBaker::PLACED_MODE_REFERENCE, { 8192.5f, -4096.25f, 128 }, { 0, 0, 0 }, 2.0f, 4096.0f, -4096.0f) == "Transform3D(2, 0, 0, 0, 2, 0, 0, 0, 2, 58.528746380936354, 1.828800082206726, 0.003571875160560012)");
	CHECK(one_transform(GardenBaker::PLACED_MODE_REFERENCE, { 1e9f, 0, 0 }, { 0, 0, 0 }, 1.0f) == "Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 14287500.642240047, 0, -0)");
}

TEST_CASE("[GardenTextureBaker] Placed reference at the origin keeps the negative zero of the managed text") {
	CHECK(one_transform(GardenBaker::PLACED_MODE_REFERENCE, { 0, 0, 0 }, { 0, 0, 0 }, 1.0f) == "Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, -0)");
	CHECK(one_transform(GardenBaker::PLACED_MODE_MEMBER, { 0, 0, 0 }, { 0, 0, 0 }, 1.0f) == "Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, -0)");
}

TEST_CASE("[GardenTextureBaker] Placed transform treats a scale that is not finite and positive as one") {
	const String expected = "Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, -0)";
	CHECK(one_transform(GardenBaker::PLACED_MODE_REFERENCE, { 0, 0, 0 }, { 0, 0, 0 }, -2.0f) == expected);
	CHECK(one_transform(GardenBaker::PLACED_MODE_REFERENCE, { 0, 0, 0 }, { 0, 0, 0 }, 0.0f) == expected);
	CHECK(one_transform(GardenBaker::PLACED_MODE_REFERENCE, { 0, 0, 0 }, { 0, 0, 0 }, std::numeric_limits<float>::quiet_NaN()) == expected);
}

TEST_CASE("[GardenTextureBaker] Placed member transform without rotation matches the managed text") {
	CHECK(one_transform(GardenBaker::PLACED_MODE_MEMBER, { 70, 140, 210 }, { 0, 0, 0 }, 1.0f) == "Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 1.0001250449568033, 3.00037513487041, -2.0002500899136066)");
}

TEST_CASE("[GardenTextureBaker] Placed transform rotations match the managed matrices") {
	struct Case {
		int mode;
		float pos[3];
		float rot[3];
		float scale;
		double expected[12];
	};
	const Case cases[] = {
		{ GardenBaker::PLACED_MODE_REFERENCE, { 100, 200, 300 }, { 0.5f, 0, 0 }, 1.0f,
				{ 1, 0, 0, 0, 0.8775825618903728, 0.479425538604203, 0, -0.479425538604203, 0.8775825618903728, 1.4287500642240047, 4.286250192672014, -2.8575001284480095 } },
		{ GardenBaker::PLACED_MODE_REFERENCE, { 100, 200, 300 }, { 0, 0, 1.5707964f }, 1.5f,
				{ -6.556708500279362e-08, 0, -1.4999999999999984, 0, 1.5, 0, 1.4999999999999984, 0, -6.556708500279362e-08, 1.4287500642240047, 4.286250192672014, -2.8575001284480095 } },
		{ GardenBaker::PLACED_MODE_MEMBER, { 7, -14, 21 }, { 0, 1.0f, 0 }, 0.5f,
				{ 0.2701511529340699, -0.42073549240394825, 0, 0.42073549240394825, 0.2701511529340699, 0, 0, 0, 0.5, 0.10001250449568033, 0.300037513487041, 0.20002500899136066 } },
	};
	for (const Case &c : cases) {
		const String text = one_transform(c.mode, { c.pos[0], c.pos[1], c.pos[2] }, { c.rot[0], c.rot[1], c.rot[2] }, c.scale);
		double values[12];
		REQUIRE(parse_transform(text, values));
		for (int i = 0; i < 12; i++) {
			CHECK(std::fabs(values[i] - c.expected[i]) < 1e-12);
		}
	}
	const String combined = one_transform(GardenBaker::PLACED_MODE_REFERENCE, { -70, -140, 35 }, { 0.25f, -0.75f, 2.5f }, 1.25f, 16.0f, -32.0f);
	const double combined_expected[12] = { -0.7327348323312739, 0.8520484500291676, -0.5473692577148928, 0.8464728577746677, 0.8861780423490702, 0.24631723104394462, 0.5559526657362536, -0.22627840387730844, -1.0964555245879748, -1.228725055232644, 0.5000625224784017, 1.5430500693619251 };
	double combined_values[12];
	REQUIRE(parse_transform(combined, combined_values));
	for (int i = 0; i < 12; i++) {
		CHECK(std::fabs(combined_values[i] - combined_expected[i]) < 1e-12);
	}
}

TEST_CASE("[GardenTextureBaker] Placed transforms keep the entry order for several entries") {
	Dictionary out = GardenBaker::format_placed_transforms_v1(spec_for(GardenBaker::PLACED_MODE_MEMBER, floats({ 70, 140, 210, 0, 0, 0 }), floats({ 0, 0, 0, 0, 0, 0 }), floats({ 1.0f, 1.0f })));
	REQUIRE(bool(out["ok"]));
	CHECK(int(out["count"]) == 2);
	const PackedStringArray texts = out["transforms"];
	REQUIRE(texts.size() == 2);
	CHECK(texts[0] == "Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 1.0001250449568033, 3.00037513487041, -2.0002500899136066)");
	CHECK(texts[1] == "Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, -0)");
}

TEST_CASE("[GardenTextureBaker] Placed transforms reject a malformed spec") {
	Dictionary empty = GardenBaker::format_placed_transforms_v1(spec_for(GardenBaker::PLACED_MODE_REFERENCE, floats({}), floats({}), floats({})));
	CHECK(bool(empty["ok"]));
	CHECK(int(empty["count"]) == 0);

	Dictionary short_position = GardenBaker::format_placed_transforms_v1(spec_for(GardenBaker::PLACED_MODE_REFERENCE, floats({ 1, 2 }), floats({ 0, 0, 0 }), floats({ 1.0f })));
	CHECK_FALSE(bool(short_position["ok"]));

	Dictionary bad_mode = GardenBaker::format_placed_transforms_v1(spec_for(7, floats({ 1, 2, 3 }), floats({ 0, 0, 0 }), floats({ 1.0f })));
	CHECK_FALSE(bool(bad_mode["ok"]));

	Dictionary missing_spec;
	Dictionary missing = GardenBaker::format_placed_transforms_v1(missing_spec);
	CHECK_FALSE(bool(missing["ok"]));
}

} // namespace TestGardenPlacedTransform
