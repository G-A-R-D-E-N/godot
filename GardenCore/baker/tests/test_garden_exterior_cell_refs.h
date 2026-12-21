/**************************************************************************/
/*  test_garden_exterior_cell_refs.h                                      */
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


#pragma once

#include "GardenCore/baker/baker_exterior_cell_refs.h"

#include "tests/test_macros.h"

#include <cstring>

namespace TestGardenExteriorCellRefs {

TEST_CASE("[GardenTextureBaker] Cell reference form keys print as zero padded hex then plugin") {
	const GardenBaker::radicle_form_key key{ "Fallout4.esm", 0x1A2Bu };
	CHECK(GardenBaker::format_form_key(key) == "001A2B:Fallout4.esm");
	const GardenBaker::radicle_form_key none{ nullptr, 0u };
	CHECK(GardenBaker::format_form_key(none) == "000000:");
	const GardenBaker::radicle_form_key letter_leading{ "Fallout4.esm", 0xABu };
	CHECK(GardenBaker::format_form_key(letter_leading) == "0000AB:Fallout4.esm");
}

TEST_CASE("[GardenTextureBaker] Cell reference converts to a dictionary") {
	GardenBaker::radicle_base_object_info base_info{};
	base_info.key = { "Fallout4.esm", 0x10u };
	std::memcpy(base_info.signature, "STAT", 5);
	base_info.editor_id = "Base";
	base_info.type_name = "Static";
	base_info.model_path = "Architecture\\Wall.nif";
	GardenBaker::radicle_cell_reference ref{};
	ref.key = { "Fallout4.esm", 0x20u };
	ref.record_type = "REFR";
	ref.editor_id = "WallRef";
	ref.has_base = 1;
	ref.base = { "Fallout4.esm", 0x10u };
	ref.base_info = &base_info;
	ref.position[0] = 1.5f;
	ref.position[1] = -2.0f;
	ref.position[2] = 3.0f;
	ref.rotation[2] = 0.25f;
	ref.scale = 2.0f;
	ref.persistent = 1;

	const Dictionary entry = GardenBaker::cell_reference_to_dict(ref);
	CHECK(String(entry["key"]) == "000020:Fallout4.esm");
	CHECK(String(entry["base_key"]) == "000010:Fallout4.esm");
	CHECK(String(entry["record_type"]) == "REFR");
	CHECK(String(entry["model_path"]) == "Architecture\\Wall.nif");
	const Vector3 position = entry["position"];
	const Vector3 rotation = entry["rotation"];
	CHECK(position == Vector3(1.5f, -2.0f, 3.0f));
	CHECK(rotation == Vector3(0.0f, 0.0f, 0.25f));
	CHECK(float(entry["scale"]) == 2.0f);
	CHECK(bool(entry["persistent"]));
	CHECK_FALSE(bool(entry["initially_disabled"]));

	ref.has_base = 0;
	ref.base_info = nullptr;
	const Dictionary bare = GardenBaker::cell_reference_to_dict(ref);
	CHECK(String(bare["base_key"]).is_empty());
	CHECK(String(bare["model_path"]).is_empty());
}

TEST_CASE("[GardenTextureBaker] Exterior cell refs reject bad specs before touching Radicle") {
	CHECK_FALSE(bool(GardenBaker::read_exterior_cell_refs_v1(Dictionary())["ok"]));

	Dictionary spec;
	spec["env_handle"] = int64_t(0);
	spec["worldspace_plugin"] = "Fallout4.esm";
	spec["worldspace_local_id"] = 0x3C;
	spec["grid_x"] = 0;
	spec["grid_y"] = 0;
	CHECK_FALSE(bool(GardenBaker::read_exterior_cell_refs_v1(spec)["ok"]));

	spec["env_handle"] = int64_t(8);
	spec["worldspace_local_id"] = int64_t(-1);
	CHECK_FALSE(bool(GardenBaker::read_exterior_cell_refs_v1(spec)["ok"]));

	spec["worldspace_local_id"] = 0x3C;
	spec["grid_x"] = int64_t(4294967299);
	const Dictionary wide_grid = GardenBaker::read_exterior_cell_refs_v1(spec);
	CHECK_FALSE(bool(wide_grid["ok"]));
	CHECK(String(wide_grid["error"]).contains("32-bit"));
	spec["grid_x"] = 0;
	const Dictionary no_library = GardenBaker::read_exterior_cell_refs_v1(spec);
	CHECK_FALSE(bool(no_library["ok"]));
	CHECK(String(no_library["error"]).contains("radicle_lib_path"));
}

} // namespace TestGardenExteriorCellRefs
