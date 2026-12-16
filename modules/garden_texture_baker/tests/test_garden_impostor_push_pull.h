/**************************************************************************/
/*  test_garden_impostor_push_pull.h                                      */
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

#include "modules/garden_texture_baker/baker_impostor_push_pull.h"

#include <vector>

TEST_CASE("[GardenTextureBaker] Impostor push-pull fills empty texels from the averaged coarse texel") {
	std::vector<double> values = { 1, 2, 3, 4, 5, 6, 7, 8 };
	const std::vector<double> weights = { 0, 1, 1, 0 };
	GardenBaker::impostor_push_pull(values.data(), weights.data(), 2, 2);
	const std::vector<double> expected = { 4, 5, 3, 4, 5, 6, 4, 5 };
	for (size_t i = 0; i < expected.size(); i++) {
		CHECK(values[i] == doctest::Approx(expected[i]));
	}
}

TEST_CASE("[GardenTextureBaker] Impostor push-pull fills odd-sized grids from the single coarse texel") {
	std::vector<double> values(9, 0.0);
	values[4] = 9;
	const std::vector<double> weights = { 0, 0, 0, 0, 1, 0, 0, 0, 0 };
	GardenBaker::impostor_push_pull(values.data(), weights.data(), 3, 1);
	for (double v : values) {
		CHECK(v == doctest::Approx(9));
	}
}
