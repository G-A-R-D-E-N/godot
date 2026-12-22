/**************************************************************************/
/*  math_types.h                                                          */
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

#include "core/typedefs.h"

struct Vector2 {
	real_t x = 0;
	real_t y = 0;
	bool operator==(const Vector2 &p_o) const { return x == p_o.x && y == p_o.y; }
};

struct Vector2i {
	int32_t x = 0;
	int32_t y = 0;
	bool operator==(const Vector2i &p_o) const { return x == p_o.x && y == p_o.y; }
};

struct Rect2 {
	Vector2 position;
	Vector2 size;
	bool operator==(const Rect2 &p_o) const { return position == p_o.position && size == p_o.size; }
};

struct Rect2i {
	Vector2i position;
	Vector2i size;
	bool operator==(const Rect2i &p_o) const { return position == p_o.position && size == p_o.size; }
};

struct Vector3 {
	real_t x = 0;
	real_t y = 0;
	real_t z = 0;
	bool operator==(const Vector3 &p_o) const { return x == p_o.x && y == p_o.y && z == p_o.z; }
};

struct Vector3i {
	int32_t x = 0;
	int32_t y = 0;
	int32_t z = 0;
	bool operator==(const Vector3i &p_o) const { return x == p_o.x && y == p_o.y && z == p_o.z; }
};

struct Vector4 {
	real_t x = 0;
	real_t y = 0;
	real_t z = 0;
	real_t w = 0;
	bool operator==(const Vector4 &p_o) const { return x == p_o.x && y == p_o.y && z == p_o.z && w == p_o.w; }
};

struct Vector4i {
	int32_t x = 0;
	int32_t y = 0;
	int32_t z = 0;
	int32_t w = 0;
	bool operator==(const Vector4i &p_o) const { return x == p_o.x && y == p_o.y && z == p_o.z && w == p_o.w; }
};

struct Color {
	float r = 0.0f;
	float g = 0.0f;
	float b = 0.0f;
	float a = 1.0f;
	bool operator==(const Color &p_o) const { return r == p_o.r && g == p_o.g && b == p_o.b && a == p_o.a; }
};

struct Plane {
	Vector3 normal;
	real_t d = 0;
	bool operator==(const Plane &p_o) const { return normal == p_o.normal && d == p_o.d; }
};

struct Quaternion {
	real_t x = 0;
	real_t y = 0;
	real_t z = 0;
	real_t w = 1;
	bool operator==(const Quaternion &p_o) const { return x == p_o.x && y == p_o.y && z == p_o.z && w == p_o.w; }
};

struct AABB {
	Vector3 position;
	Vector3 size;
	bool operator==(const AABB &p_o) const { return position == p_o.position && size == p_o.size; }
};

struct Transform2D {
	Vector2 columns[3] = { { 1, 0 }, { 0, 1 }, { 0, 0 } };
	bool operator==(const Transform2D &p_o) const {
		return columns[0] == p_o.columns[0] && columns[1] == p_o.columns[1] && columns[2] == p_o.columns[2];
	}
};

struct Basis {
	Vector3 rows[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
	bool operator==(const Basis &p_o) const {
		return rows[0] == p_o.rows[0] && rows[1] == p_o.rows[1] && rows[2] == p_o.rows[2];
	}
};

struct Transform3D {
	Basis basis;
	Vector3 origin;
	bool operator==(const Transform3D &p_o) const { return basis == p_o.basis && origin == p_o.origin; }
};

struct Projection {
	Vector4 columns[4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
	bool operator==(const Projection &p_o) const {
		return columns[0] == p_o.columns[0] && columns[1] == p_o.columns[1] &&
				columns[2] == p_o.columns[2] && columns[3] == p_o.columns[3];
	}
};
