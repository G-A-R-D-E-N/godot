/**************************************************************************/
/*  baker_proxy_math.h                                                    */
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

#include <cmath>
#include <cstdint>
#include <limits>

// Invariant: every expression keeps the source baker's operation order and widths, so both produce the same bits.
namespace GardenScenery {

struct Vec {
	double x{ 0 }, y{ 0 }, z{ 0 };
};

inline Vec operator+(Vec a, Vec b) {
	return { a.x + b.x, a.y + b.y, a.z + b.z };
}
inline Vec operator-(Vec a, Vec b) {
	return { a.x - b.x, a.y - b.y, a.z - b.z };
}
inline Vec operator*(Vec a, double s) {
	return { a.x * s, a.y * s, a.z * s };
}
inline double dot(Vec a, Vec b) {
	return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Vec cross(Vec a, Vec b) {
	return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
inline double length(Vec a) {
	return std::sqrt(dot(a, a));
}
inline Vec normalized(Vec a) {
	const double l = length(a);
	return l > 0 ? a * (1.0 / l) : a;
}
inline Vec perpendicular(Vec n) {
	return normalized(std::abs(n.y) < 0.9 ? cross(Vec{ 0, 1, 0 }, n) : cross(Vec{ 1, 0, 0 }, n));
}

struct Hit {
	double t{ std::numeric_limits<double>::infinity() };
	double u{ 0 }, v{ 0 };
	int32_t tri{ -1 };
	bool back{ false };
};

// Constraint: an out-of-range float to integer cast is undefined here and saturating in the source baker.
inline int64_t to_integer(double v) {
	if (std::isnan(v)) {
		return 0;
	}
	// Exact 2^63 thresholds: values below them are representable and must not be replaced by a limit.
	if (v >= 9223372036854775808.0) {
		return std::numeric_limits<int64_t>::max();
	}
	if (v <= -9223372036854775808.0) {
		return std::numeric_limits<int64_t>::min();
	}
	return static_cast<int64_t>(v);
}

inline bool intersect_triangle(const double *p, Vec o, Vec d, double &u, double &v) {
	const double ax = p[0], ay = p[1], az = p[2];
	const double e1x = p[3] - ax, e1y = p[4] - ay, e1z = p[5] - az;
	const double e2x = p[6] - ax, e2y = p[7] - ay, e2z = p[8] - az;
	const double px = d.y * e2z - d.z * e2y, py = d.z * e2x - d.x * e2z, pz = d.x * e2y - d.y * e2x;
	const double det = e1x * px + e1y * py + e1z * pz;
	if (std::abs(det) < 1e-12) {
		return false;
	}
	const double inv = 1 / det;
	const double sx = o.x - ax, sy = o.y - ay, sz = o.z - az;
	u = (sx * px + sy * py + sz * pz) * inv;
	if (u < 0 || u > 1) {
		return false;
	}
	const double qx = sy * e1z - sz * e1y, qy = sz * e1x - sx * e1z, qz = sx * e1y - sy * e1x;
	v = (d.x * qx + d.y * qy + d.z * qz) * inv;
	if (v < 0 || u + v > 1) {
		return false;
	}
	const double dist = (e2x * qx + e2y * qy + e2z * qz) * inv;
	constexpr double inf = std::numeric_limits<double>::infinity();
	return dist > -inf && dist <= inf;
}

} // namespace GardenScenery
