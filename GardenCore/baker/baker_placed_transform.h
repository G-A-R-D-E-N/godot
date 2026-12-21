/**************************************************************************/
/*  baker_placed_transform.h                                              */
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

#include "core/variant/dictionary.h"

#include <string>

namespace GardenBaker {

constexpr int PLACED_TRANSFORM_VERSION = 1;
constexpr int PLACED_MODE_REFERENCE = 0;
constexpr int PLACED_MODE_MEMBER = 1;
constexpr double PLACED_UNITS_PER_METER = 69.99125;
constexpr float PLACED_FO4_TO_GODOT = 1.0f / static_cast<float>(PLACED_UNITS_PER_METER);

void placed_matrix_rows(double p_rx, double p_ry, double p_rz, float p_scale, double r_rows[9]);
void placed_reference_origin(const float p_position[3], float p_origin_x, float p_origin_y, double r_origin[3]);
void placed_member_origin(const float p_position[3], double r_origin[3]);
void append_dotnet_double(std::string &r_out, double p_value);
void append_placed_transform(std::string &r_out, const double p_rows[9], const double p_origin[3]);

Dictionary format_placed_transforms_v1(const Dictionary &p_spec);

} // namespace GardenBaker
