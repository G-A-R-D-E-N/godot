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

#include "core/math/math_defs.h"
#include "core/math/math_funcs.h"
#include "core/typedefs.h"

#include <cmath>

struct Vector2 {
	real_t x = 0;
	real_t y = 0;

	constexpr Vector2() = default;
	constexpr Vector2(real_t p_x, real_t p_y) :
			x(p_x), y(p_y) {}

	real_t length_squared() const { return x * x + y * y; }
	real_t length() const { return std::sqrt(length_squared()); }
	real_t dot(const Vector2 &p_o) const { return x * p_o.x + y * p_o.y; }
	bool is_finite() const { return std::isfinite(x) && std::isfinite(y); }
	bool is_zero_approx() const { return std::fabs(x) < static_cast<real_t>(CMP_EPSILON) && std::fabs(y) < static_cast<real_t>(CMP_EPSILON); }
	Vector2 normalized() const {
		const real_t l = length();
		return l > 0 ? Vector2(x / l, y / l) : Vector2();
	}
	Vector2 lerp(const Vector2 &p_to, real_t p_w) const {
		return Vector2(x + (p_to.x - x) * p_w, y + (p_to.y - y) * p_w);
	}
	Vector2 min(const Vector2 &p_o) const { return Vector2(MIN(x, p_o.x), MIN(y, p_o.y)); }
	Vector2 max(const Vector2 &p_o) const { return Vector2(MAX(x, p_o.x), MAX(y, p_o.y)); }

	Vector2 operator+(const Vector2 &p_o) const { return Vector2(x + p_o.x, y + p_o.y); }
	Vector2 operator-(const Vector2 &p_o) const { return Vector2(x - p_o.x, y - p_o.y); }
	Vector2 operator-() const { return Vector2(-x, -y); }
	Vector2 operator*(real_t p_s) const { return Vector2(x * p_s, y * p_s); }
	Vector2 operator/(real_t p_s) const { return Vector2(x / p_s, y / p_s); }
	Vector2 &operator+=(const Vector2 &p_o) {
		x += p_o.x;
		y += p_o.y;
		return *this;
	}
	Vector2 &operator-=(const Vector2 &p_o) {
		x -= p_o.x;
		y -= p_o.y;
		return *this;
	}
	Vector2 &operator*=(real_t p_s) {
		x *= p_s;
		y *= p_s;
		return *this;
	}
	Vector2 &operator/=(real_t p_s) {
		x /= p_s;
		y /= p_s;
		return *this;
	}
	bool operator==(const Vector2 &p_o) const { return x == p_o.x && y == p_o.y; }
	bool operator!=(const Vector2 &p_o) const { return !(*this == p_o); }
};

struct Vector2i {
	int32_t x = 0;
	int32_t y = 0;

	constexpr Vector2i() = default;
	constexpr Vector2i(int32_t p_x, int32_t p_y) :
			x(p_x), y(p_y) {}

	bool operator==(const Vector2i &p_o) const { return x == p_o.x && y == p_o.y; }
	bool operator!=(const Vector2i &p_o) const { return !(*this == p_o); }
};

struct Rect2 {
	Vector2 position;
	Vector2 size;

	constexpr Rect2() = default;
	constexpr Rect2(const Vector2 &p_pos, const Vector2 &p_size) :
			position(p_pos), size(p_size) {}

	bool operator==(const Rect2 &p_o) const { return position == p_o.position && size == p_o.size; }
	bool operator!=(const Rect2 &p_o) const { return !(*this == p_o); }
};

struct Rect2i {
	Vector2i position;
	Vector2i size;

	constexpr Rect2i() = default;
	constexpr Rect2i(const Vector2i &p_pos, const Vector2i &p_size) :
			position(p_pos), size(p_size) {}

	bool operator==(const Rect2i &p_o) const { return position == p_o.position && size == p_o.size; }
	bool operator!=(const Rect2i &p_o) const { return !(*this == p_o); }
};

struct Vector3 {
	real_t x = 0;
	real_t y = 0;
	real_t z = 0;

	constexpr Vector3() = default;
	constexpr Vector3(real_t p_x, real_t p_y, real_t p_z) :
			x(p_x), y(p_y), z(p_z) {}

	real_t length_squared() const { return x * x + y * y + z * z; }
	real_t length() const { return std::sqrt(length_squared()); }
	real_t dot(const Vector3 &p_o) const { return x * p_o.x + y * p_o.y + z * p_o.z; }
	Vector3 cross(const Vector3 &p_o) const {
		return Vector3(
				y * p_o.z - z * p_o.y,
				z * p_o.x - x * p_o.z,
				x * p_o.y - y * p_o.x);
	}
	Vector3 normalized() const {
		const real_t l = length();
		return l > 0 ? Vector3(x / l, y / l, z / l) : Vector3();
	}
	void normalize() { *this = normalized(); }
	Vector3 lerp(const Vector3 &p_to, real_t p_w) const {
		return Vector3(x + (p_to.x - x) * p_w, y + (p_to.y - y) * p_w, z + (p_to.z - z) * p_w);
	}
	Vector3 min(const Vector3 &p_o) const { return Vector3(MIN(x, p_o.x), MIN(y, p_o.y), MIN(z, p_o.z)); }
	Vector3 max(const Vector3 &p_o) const { return Vector3(MAX(x, p_o.x), MAX(y, p_o.y), MAX(z, p_o.z)); }
	bool is_finite() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
	bool is_zero_approx() const {
		const real_t eps = static_cast<real_t>(CMP_EPSILON);
		return std::fabs(x) < eps && std::fabs(y) < eps && std::fabs(z) < eps;
	}
	Vector2 octahedron_encode() const {
		Vector3 n = *this;
		n /= std::fabs(n.x) + std::fabs(n.y) + std::fabs(n.z);
		Vector2 o;
		if (n.z >= static_cast<real_t>(0)) {
			o.x = n.x;
			o.y = n.y;
		} else {
			o.x = (static_cast<real_t>(1) - std::fabs(n.y)) * (n.x >= static_cast<real_t>(0) ? static_cast<real_t>(1) : static_cast<real_t>(-1));
			o.y = (static_cast<real_t>(1) - std::fabs(n.x)) * (n.y >= static_cast<real_t>(0) ? static_cast<real_t>(1) : static_cast<real_t>(-1));
		}
		o.x = o.x * static_cast<real_t>(0.5) + static_cast<real_t>(0.5);
		o.y = o.y * static_cast<real_t>(0.5) + static_cast<real_t>(0.5);
		return o;
	}
	Vector2 octahedron_tangent_encode(float p_sign) const {
		const real_t bias = static_cast<real_t>(1.0f / 32767.0f);
		Vector2 res = octahedron_encode();
		res.y = MAX(res.y, bias);
		res.y = res.y * static_cast<real_t>(0.5) + static_cast<real_t>(0.5);
		res.y = p_sign >= 0.0f ? res.y : (static_cast<real_t>(1) - res.y);
		return res;
	}

	Vector3 operator+(const Vector3 &p_o) const { return Vector3(x + p_o.x, y + p_o.y, z + p_o.z); }
	Vector3 operator-(const Vector3 &p_o) const { return Vector3(x - p_o.x, y - p_o.y, z - p_o.z); }
	Vector3 operator-() const { return Vector3(-x, -y, -z); }
	Vector3 operator*(real_t p_s) const { return Vector3(x * p_s, y * p_s, z * p_s); }
	Vector3 operator/(real_t p_s) const { return Vector3(x / p_s, y / p_s, z / p_s); }
	Vector3 &operator+=(const Vector3 &p_o) {
		x += p_o.x;
		y += p_o.y;
		z += p_o.z;
		return *this;
	}
	Vector3 &operator-=(const Vector3 &p_o) {
		x -= p_o.x;
		y -= p_o.y;
		z -= p_o.z;
		return *this;
	}
	Vector3 &operator*=(real_t p_s) {
		x *= p_s;
		y *= p_s;
		z *= p_s;
		return *this;
	}
	Vector3 &operator/=(real_t p_s) {
		x /= p_s;
		y /= p_s;
		z /= p_s;
		return *this;
	}
	bool operator==(const Vector3 &p_o) const { return x == p_o.x && y == p_o.y && z == p_o.z; }
	bool operator!=(const Vector3 &p_o) const { return !(*this == p_o); }
	real_t &operator[](int p_axis) { return p_axis == 0 ? x : (p_axis == 1 ? y : z); }
	const real_t &operator[](int p_axis) const { return p_axis == 0 ? x : (p_axis == 1 ? y : z); }
};

inline Vector3 operator*(real_t p_s, const Vector3 &p_v) {
	return p_v * p_s;
}

struct Vector3i {
	int32_t x = 0;
	int32_t y = 0;
	int32_t z = 0;

	constexpr Vector3i() = default;
	constexpr Vector3i(int32_t p_x, int32_t p_y, int32_t p_z) :
			x(p_x), y(p_y), z(p_z) {}

	bool operator==(const Vector3i &p_o) const { return x == p_o.x && y == p_o.y && z == p_o.z; }
	bool operator!=(const Vector3i &p_o) const { return !(*this == p_o); }
};

struct Vector4 {
	real_t x = 0;
	real_t y = 0;
	real_t z = 0;
	real_t w = 0;

	constexpr Vector4() = default;
	constexpr Vector4(real_t p_x, real_t p_y, real_t p_z, real_t p_w) :
			x(p_x), y(p_y), z(p_z), w(p_w) {}

	bool operator==(const Vector4 &p_o) const { return x == p_o.x && y == p_o.y && z == p_o.z && w == p_o.w; }
	bool operator!=(const Vector4 &p_o) const { return !(*this == p_o); }
};

struct Vector4i {
	int32_t x = 0;
	int32_t y = 0;
	int32_t z = 0;
	int32_t w = 0;

	constexpr Vector4i() = default;
	constexpr Vector4i(int32_t p_x, int32_t p_y, int32_t p_z, int32_t p_w) :
			x(p_x), y(p_y), z(p_z), w(p_w) {}

	bool operator==(const Vector4i &p_o) const { return x == p_o.x && y == p_o.y && z == p_o.z && w == p_o.w; }
	bool operator!=(const Vector4i &p_o) const { return !(*this == p_o); }
};

struct Color {
	float r = 0.0f;
	float g = 0.0f;
	float b = 0.0f;
	float a = 1.0f;

	constexpr Color() = default;
	constexpr Color(float p_r, float p_g, float p_b, float p_a = 1.0f) :
			r(p_r), g(p_g), b(p_b), a(p_a) {}

	Color srgb_to_linear() const {
		return Color(
				r < 0.04045f ? r * (1.0f / 12.92f) : std::pow((r + 0.055f) * (1.0f / 1.055f), 2.4f),
				g < 0.04045f ? g * (1.0f / 12.92f) : std::pow((g + 0.055f) * (1.0f / 1.055f), 2.4f),
				b < 0.04045f ? b * (1.0f / 12.92f) : std::pow((b + 0.055f) * (1.0f / 1.055f), 2.4f),
				a);
	}

	bool operator==(const Color &p_o) const { return r == p_o.r && g == p_o.g && b == p_o.b && a == p_o.a; }
	bool operator!=(const Color &p_o) const { return !(*this == p_o); }
};

struct Plane {
	Vector3 normal;
	real_t d = 0;

	constexpr Plane() = default;
	constexpr Plane(const Vector3 &p_normal, real_t p_d) :
			normal(p_normal), d(p_d) {}
	constexpr Plane(real_t p_a, real_t p_b, real_t p_c, real_t p_d) :
			normal(p_a, p_b, p_c), d(p_d) {}

	bool operator==(const Plane &p_o) const { return normal == p_o.normal && d == p_o.d; }
	bool operator!=(const Plane &p_o) const { return !(*this == p_o); }
};

struct Quaternion {
	real_t x = 0;
	real_t y = 0;
	real_t z = 0;
	real_t w = 1;

	constexpr Quaternion() = default;
	constexpr Quaternion(real_t p_x, real_t p_y, real_t p_z, real_t p_w) :
			x(p_x), y(p_y), z(p_z), w(p_w) {}
	Quaternion(const Vector3 &p_arc_from, const Vector3 &p_arc_to) {
		const real_t from_len = p_arc_from.length();
		const real_t to_len = p_arc_to.length();
		if (from_len <= static_cast<real_t>(0) || to_len <= static_cast<real_t>(0)) {
			x = 0;
			y = 0;
			z = 0;
			w = 1;
			return;
		}
		const Vector3 from = p_arc_from / from_len;
		const Vector3 to = p_arc_to / to_len;
		const Vector3 c = from.cross(to);
		const real_t d = from.dot(to);
		if (d < static_cast<real_t>(-1.0) + static_cast<real_t>(CMP_EPSILON)) {
			const Vector3 ortho = std::fabs(from.x) < static_cast<real_t>(0.9) ? Vector3(1, 0, 0) : Vector3(0, 1, 0);
			const Vector3 axis = from.cross(ortho).normalized();
			x = axis.x;
			y = axis.y;
			z = axis.z;
			w = 0;
		} else {
			const real_t s = std::sqrt((static_cast<real_t>(1.0) + d) * static_cast<real_t>(2.0));
			const real_t rs = static_cast<real_t>(1.0) / s;
			x = c.x * rs;
			y = c.y * rs;
			z = c.z * rs;
			w = s * static_cast<real_t>(0.5);
		}
	}

	real_t length_squared() const { return x * x + y * y + z * z + w * w; }
	real_t length() const { return std::sqrt(length_squared()); }
	Quaternion normalized() const {
		const real_t l = length();
		return l > 0 ? Quaternion(x / l, y / l, z / l, w / l) : Quaternion();
	}

	bool operator==(const Quaternion &p_o) const { return x == p_o.x && y == p_o.y && z == p_o.z && w == p_o.w; }
	bool operator!=(const Quaternion &p_o) const { return !(*this == p_o); }
};

struct AABB {
	Vector3 position;
	Vector3 size;

	constexpr AABB() = default;
	constexpr AABB(const Vector3 &p_pos, const Vector3 &p_size) :
			position(p_pos), size(p_size) {}

	Vector3 get_end() const { return position + size; }
	void expand_to(const Vector3 &p_vector) {
		const Vector3 begin = position;
		const Vector3 end = position + size;
		const Vector3 nb = begin.min(p_vector);
		const Vector3 ne = end.max(p_vector);
		position = nb;
		size = ne - nb;
	}

	bool operator==(const AABB &p_o) const { return position == p_o.position && size == p_o.size; }
	bool operator!=(const AABB &p_o) const { return !(*this == p_o); }
};

struct Transform2D {
	Vector2 columns[3] = { { 1, 0 }, { 0, 1 }, { 0, 0 } };
	bool operator==(const Transform2D &p_o) const {
		return columns[0] == p_o.columns[0] && columns[1] == p_o.columns[1] && columns[2] == p_o.columns[2];
	}
	bool operator!=(const Transform2D &p_o) const { return !(*this == p_o); }
};

struct Basis {
	Vector3 rows[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };

	constexpr Basis() = default;
	constexpr Basis(real_t p_xx, real_t p_xy, real_t p_xz,
			real_t p_yx, real_t p_yy, real_t p_yz,
			real_t p_zx, real_t p_zy, real_t p_zz) :
			rows{ { p_xx, p_xy, p_xz }, { p_yx, p_yy, p_yz }, { p_zx, p_zy, p_zz } } {}
	constexpr Basis(const Vector3 &p_x_axis, const Vector3 &p_y_axis, const Vector3 &p_z_axis) :
			rows{
				{ p_x_axis.x, p_y_axis.x, p_z_axis.x },
				{ p_x_axis.y, p_y_axis.y, p_z_axis.y },
				{ p_x_axis.z, p_y_axis.z, p_z_axis.z },
			} {}
	explicit Basis(const Quaternion &p_q) { set_quaternion(p_q); }

	void set_quaternion(const Quaternion &p_q) {
		const real_t d = p_q.length_squared();
		if (d <= static_cast<real_t>(0)) {
			*this = Basis();
			return;
		}
		const real_t s = static_cast<real_t>(2.0) / d;
		const real_t xs = p_q.x * s, ys = p_q.y * s, zs = p_q.z * s;
		const real_t wx = p_q.w * xs, wy = p_q.w * ys, wz = p_q.w * zs;
		const real_t xx = p_q.x * xs, xy = p_q.x * ys, xz = p_q.x * zs;
		const real_t yy = p_q.y * ys, yz = p_q.y * zs, zz = p_q.z * zs;
		rows[0] = Vector3(static_cast<real_t>(1.0) - (yy + zz), xy - wz, xz + wy);
		rows[1] = Vector3(xy + wz, static_cast<real_t>(1.0) - (xx + zz), yz - wx);
		rows[2] = Vector3(xz - wy, yz + wx, static_cast<real_t>(1.0) - (xx + yy));
	}

	Vector3 xform(const Vector3 &p_v) const {
		return Vector3(rows[0].dot(p_v), rows[1].dot(p_v), rows[2].dot(p_v));
	}
	Basis operator*(const Basis &p_matrix) const {
		const Vector3 c0(p_matrix.rows[0].x, p_matrix.rows[1].x, p_matrix.rows[2].x);
		const Vector3 c1(p_matrix.rows[0].y, p_matrix.rows[1].y, p_matrix.rows[2].y);
		const Vector3 c2(p_matrix.rows[0].z, p_matrix.rows[1].z, p_matrix.rows[2].z);
		return Basis(
				rows[0].dot(c0), rows[0].dot(c1), rows[0].dot(c2),
				rows[1].dot(c0), rows[1].dot(c1), rows[1].dot(c2),
				rows[2].dot(c0), rows[2].dot(c1), rows[2].dot(c2));
	}

	real_t determinant() const {
		return rows[0].x * (rows[1].y * rows[2].z - rows[2].y * rows[1].z) -
				rows[1].x * (rows[0].y * rows[2].z - rows[2].y * rows[0].z) +
				rows[2].x * (rows[0].y * rows[1].z - rows[1].y * rows[0].z);
	}

	void scale(const Vector3 &p_scale) {
		rows[0] *= p_scale.x;
		rows[1] *= p_scale.y;
		rows[2] *= p_scale.z;
	}

	Vector3 get_scale_abs() const {
		return Vector3(
				Vector3(rows[0].x, rows[1].x, rows[2].x).length(),
				Vector3(rows[0].y, rows[1].y, rows[2].y).length(),
				Vector3(rows[0].z, rows[1].z, rows[2].z).length());
	}

	Vector3 get_scale() const {
		const real_t det_sign = determinant() < static_cast<real_t>(0) ? static_cast<real_t>(-1) : static_cast<real_t>(1);
		return get_scale_abs() * det_sign;
	}

	Quaternion get_rotation_quaternion() const {
		Vector3 c0(rows[0].x, rows[1].x, rows[2].x);
		Vector3 c1(rows[0].y, rows[1].y, rows[2].y);
		Vector3 c2(rows[0].z, rows[1].z, rows[2].z);
		const real_t l0 = c0.length();
		c0 = (l0 > static_cast<real_t>(0)) ? (c0 / l0) : Vector3(1, 0, 0);
		c1 = c1 - c0 * c0.dot(c1);
		const real_t l1 = c1.length();
		c1 = (l1 > static_cast<real_t>(0)) ? (c1 / l1) : Vector3(0, 1, 0);
		c2 = c2 - c0 * c0.dot(c2) - c1 * c1.dot(c2);
		const real_t l2 = c2.length();
		c2 = (l2 > static_cast<real_t>(0)) ? (c2 / l2) : Vector3(0, 0, 1);
		if (determinant() < static_cast<real_t>(0)) {
			c0 = -c0;
			c1 = -c1;
			c2 = -c2;
		}
		const real_t m00 = c0.x, m01 = c1.x, m02 = c2.x;
		const real_t m10 = c0.y, m11 = c1.y, m12 = c2.y;
		const real_t m20 = c0.z, m21 = c1.z, m22 = c2.z;
		const real_t trace = m00 + m11 + m22;
		if (trace > static_cast<real_t>(0)) {
			const real_t s = std::sqrt(trace + static_cast<real_t>(1)) * static_cast<real_t>(2);
			return Quaternion((m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, s * static_cast<real_t>(0.25)).normalized();
		}
		if (m00 > m11 && m00 > m22) {
			const real_t s = std::sqrt(static_cast<real_t>(1) + m00 - m11 - m22) * static_cast<real_t>(2);
			return Quaternion(s * static_cast<real_t>(0.25), (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s).normalized();
		}
		if (m11 > m22) {
			const real_t s = std::sqrt(static_cast<real_t>(1) + m11 - m00 - m22) * static_cast<real_t>(2);
			return Quaternion((m01 + m10) / s, s * static_cast<real_t>(0.25), (m12 + m21) / s, (m02 - m20) / s).normalized();
		}
		const real_t s = std::sqrt(static_cast<real_t>(1) + m22 - m00 - m11) * static_cast<real_t>(2);
		return Quaternion((m02 + m20) / s, (m12 + m21) / s, s * static_cast<real_t>(0.25), (m10 - m01) / s).normalized();
	}

	real_t determinant() const {
		return rows[0].x * (rows[1].y * rows[2].z - rows[2].y * rows[1].z) -
				rows[1].x * (rows[0].y * rows[2].z - rows[2].y * rows[0].z) +
				rows[2].x * (rows[0].y * rows[1].z - rows[1].y * rows[0].z);
	}

	void scale(const Vector3 &p_scale) {
		rows[0] *= p_scale.x;
		rows[1] *= p_scale.y;
		rows[2] *= p_scale.z;
	}

	Vector3 get_scale_abs() const {
		return Vector3(
				Vector3(rows[0].x, rows[1].x, rows[2].x).length(),
				Vector3(rows[0].y, rows[1].y, rows[2].y).length(),
				Vector3(rows[0].z, rows[1].z, rows[2].z).length());
	}

	Vector3 get_scale() const {
		const real_t det_sign = determinant() < static_cast<real_t>(0) ? static_cast<real_t>(-1) : static_cast<real_t>(1);
		return get_scale_abs() * det_sign;
	}

	Quaternion get_rotation_quaternion() const {
		Vector3 c0(rows[0].x, rows[1].x, rows[2].x);
		Vector3 c1(rows[0].y, rows[1].y, rows[2].y);
		Vector3 c2(rows[0].z, rows[1].z, rows[2].z);
		const real_t l0 = c0.length();
		const real_t l1 = c1.length();
		const real_t l2 = c2.length();
		c0 = (l0 > static_cast<real_t>(0)) ? (c0 / l0) : Vector3(1, 0, 0);
		c1 = (l1 > static_cast<real_t>(0)) ? (c1 / l1) : Vector3(0, 1, 0);
		c2 = (l2 > static_cast<real_t>(0)) ? (c2 / l2) : Vector3(0, 0, 1);
		if (determinant() < static_cast<real_t>(0)) {
			c0 = -c0;
		}
		const real_t m00 = c0.x, m01 = c1.x, m02 = c2.x;
		const real_t m10 = c0.y, m11 = c1.y, m12 = c2.y;
		const real_t m20 = c0.z, m21 = c1.z, m22 = c2.z;
		const real_t trace = m00 + m11 + m22;
		if (trace > static_cast<real_t>(0)) {
			const real_t s = std::sqrt(trace + static_cast<real_t>(1)) * static_cast<real_t>(2);
			return Quaternion((m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, s * static_cast<real_t>(0.25)).normalized();
		}
		if (m00 > m11 && m00 > m22) {
			const real_t s = std::sqrt(static_cast<real_t>(1) + m00 - m11 - m22) * static_cast<real_t>(2);
			return Quaternion(s * static_cast<real_t>(0.25), (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s).normalized();
		}
		if (m11 > m22) {
			const real_t s = std::sqrt(static_cast<real_t>(1) + m11 - m00 - m22) * static_cast<real_t>(2);
			return Quaternion((m01 + m10) / s, s * static_cast<real_t>(0.25), (m12 + m21) / s, (m02 - m20) / s).normalized();
		}
		const real_t s = std::sqrt(static_cast<real_t>(1) + m22 - m00 - m11) * static_cast<real_t>(2);
		return Quaternion((m02 + m20) / s, (m12 + m21) / s, s * static_cast<real_t>(0.25), (m10 - m01) / s).normalized();
	}

	bool operator==(const Basis &p_o) const {
		return rows[0] == p_o.rows[0] && rows[1] == p_o.rows[1] && rows[2] == p_o.rows[2];
	}
	bool operator!=(const Basis &p_o) const { return !(*this == p_o); }
};

struct Transform3D {
	Basis basis;
	Vector3 origin;

	constexpr Transform3D() = default;
	constexpr Transform3D(const Basis &p_basis, const Vector3 &p_origin = Vector3()) :
			basis(p_basis), origin(p_origin) {}

	Vector3 xform(const Vector3 &p_v) const { return basis.xform(p_v) + origin; }
	Transform3D operator*(const Transform3D &p_transform) const {
		return Transform3D(basis * p_transform.basis, xform(p_transform.origin));
	}

	bool operator==(const Transform3D &p_o) const { return basis == p_o.basis && origin == p_o.origin; }
	bool operator!=(const Transform3D &p_o) const { return !(*this == p_o); }
};

struct Projection {
	Vector4 columns[4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
	bool operator==(const Projection &p_o) const {
		return columns[0] == p_o.columns[0] && columns[1] == p_o.columns[1] &&
				columns[2] == p_o.columns[2] && columns[3] == p_o.columns[3];
	}
	bool operator!=(const Projection &p_o) const { return !(*this == p_o); }
};
