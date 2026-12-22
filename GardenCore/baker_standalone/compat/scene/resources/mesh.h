/**************************************************************************/
/*  mesh.h                                                                */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/**************************************************************************/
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

#include "servers/rendering/rendering_server_enums.h"

// Standalone enum shim matching scene/resources/mesh.h values used by baker_nif_geom.h.
class Mesh {
public:
	enum PrimitiveType {
		PRIMITIVE_POINTS = RSE::PRIMITIVE_POINTS,
		PRIMITIVE_LINES = RSE::PRIMITIVE_LINES,
		PRIMITIVE_LINE_STRIP = RSE::PRIMITIVE_LINE_STRIP,
		PRIMITIVE_TRIANGLES = RSE::PRIMITIVE_TRIANGLES,
		PRIMITIVE_TRIANGLE_STRIP = RSE::PRIMITIVE_TRIANGLE_STRIP,
		PRIMITIVE_MAX = RSE::PRIMITIVE_MAX,
	};

	enum ArrayType {
		ARRAY_VERTEX = RSE::ARRAY_VERTEX,
		ARRAY_NORMAL = RSE::ARRAY_NORMAL,
		ARRAY_TANGENT = RSE::ARRAY_TANGENT,
		ARRAY_COLOR = RSE::ARRAY_COLOR,
		ARRAY_TEX_UV = RSE::ARRAY_TEX_UV,
		ARRAY_TEX_UV2 = RSE::ARRAY_TEX_UV2,
		ARRAY_CUSTOM0 = RSE::ARRAY_CUSTOM0,
		ARRAY_CUSTOM1 = RSE::ARRAY_CUSTOM1,
		ARRAY_CUSTOM2 = RSE::ARRAY_CUSTOM2,
		ARRAY_CUSTOM3 = RSE::ARRAY_CUSTOM3,
		ARRAY_BONES = RSE::ARRAY_BONES,
		ARRAY_WEIGHTS = RSE::ARRAY_WEIGHTS,
		ARRAY_INDEX = RSE::ARRAY_INDEX,
		ARRAY_MAX = RSE::ARRAY_MAX,
	};
};
