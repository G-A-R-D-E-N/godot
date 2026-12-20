/**************************************************************************/
/*  baker_ground_occlusion.h                                              */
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

#include <cstdint>

namespace GardenBaker {

constexpr int GROUND_OCC_DEFAULT_QUADS = 32;
constexpr int GROUND_OCC_DEFAULT_SAMPLES_PER_QUAD = 4;
constexpr int GROUND_OCC_DEFAULT_RAYS = 24;
constexpr int GROUND_OCC_VERSION = 3;
constexpr double GROUND_OCC_DEFAULT_RADIUS = 10.0;

constexpr uint8_t GROUND_OCC_FLAG_ALPHA_TESTED = 1;
constexpr uint8_t GROUND_OCC_FLAG_TWO_SIDED = 2;
constexpr uint8_t GROUND_OCC_FLAG_TRANSMISSIVE = 4;
constexpr uint8_t GROUND_OCC_OPAQUE_BYTE = 255;

Dictionary bake_ground_occlusion_v1(const Dictionary &p_spec);

} // namespace GardenBaker
