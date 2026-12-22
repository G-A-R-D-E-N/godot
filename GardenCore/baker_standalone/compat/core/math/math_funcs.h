/**************************************************************************/
/*  math_funcs.h                                                          */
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
#include "core/typedefs.h"

#include <cmath>
#include <cstdint>

namespace Math {

_FORCE_INLINE_ bool is_nan(double p_val) { return std::isnan(p_val); }
_FORCE_INLINE_ bool is_nan(float p_val) { return std::isnan(p_val); }

_FORCE_INLINE_ bool is_inf(double p_val) { return std::isinf(p_val); }
_FORCE_INLINE_ bool is_inf(float p_val) { return std::isinf(p_val); }

_FORCE_INLINE_ bool is_finite(double p_val) { return std::isfinite(p_val); }
_FORCE_INLINE_ bool is_finite(float p_val) { return std::isfinite(p_val); }

_FORCE_INLINE_ double abs(double p_val) { return p_val < 0.0 ? -p_val : p_val; }
_FORCE_INLINE_ float abs(float p_val) { return p_val < 0.0f ? -p_val : p_val; }
_FORCE_INLINE_ int32_t abs(int32_t p_val) { return p_val < 0 ? -p_val : p_val; }
_FORCE_INLINE_ int64_t abs(int64_t p_val) { return p_val < 0 ? -p_val : p_val; }

_FORCE_INLINE_ double sqrt(double p_val) { return std::sqrt(p_val); }
_FORCE_INLINE_ float sqrt(float p_val) { return std::sqrt(p_val); }

_FORCE_INLINE_ double sin(double p_val) { return std::sin(p_val); }
_FORCE_INLINE_ float sin(float p_val) { return std::sin(p_val); }

_FORCE_INLINE_ double cos(double p_val) { return std::cos(p_val); }
_FORCE_INLINE_ float cos(float p_val) { return std::cos(p_val); }

_FORCE_INLINE_ double floor(double p_val) { return std::floor(p_val); }
_FORCE_INLINE_ float floor(float p_val) { return std::floor(p_val); }

_FORCE_INLINE_ double ceil(double p_val) { return std::ceil(p_val); }
_FORCE_INLINE_ float ceil(float p_val) { return std::ceil(p_val); }

_FORCE_INLINE_ double round(double p_val) { return std::round(p_val); }
_FORCE_INLINE_ float round(float p_val) { return std::round(p_val); }

_FORCE_INLINE_ double lerp(double p_from, double p_to, double p_weight) {
	return p_from + (p_to - p_from) * p_weight;
}
_FORCE_INLINE_ float lerp(float p_from, float p_to, float p_weight) {
	return p_from + (p_to - p_from) * p_weight;
}

template <typename T>
_FORCE_INLINE_ constexpr T clamp(T p_val, T p_min, T p_max) {
	return p_val < p_min ? p_min : (p_val > p_max ? p_max : p_val);
}

_FORCE_INLINE_ bool is_zero_approx(double p_val) {
	return abs(p_val) < CMP_EPSILON;
}
_FORCE_INLINE_ bool is_zero_approx(float p_val) {
	return abs(p_val) < static_cast<float>(CMP_EPSILON);
}

_FORCE_INLINE_ bool is_equal_approx(double p_left, double p_right, double p_tolerance) {
	if (p_left == p_right) {
		return true;
	}
	return abs(p_left - p_right) < p_tolerance;
}
_FORCE_INLINE_ bool is_equal_approx(float p_left, float p_right, float p_tolerance) {
	if (p_left == p_right) {
		return true;
	}
	return abs(p_left - p_right) < p_tolerance;
}
_FORCE_INLINE_ bool is_equal_approx(double p_left, double p_right) {
	if (p_left == p_right) {
		return true;
	}
	double tol = CMP_EPSILON * abs(p_left);
	if (tol < CMP_EPSILON) {
		tol = CMP_EPSILON;
	}
	return abs(p_left - p_right) < tol;
}
_FORCE_INLINE_ bool is_equal_approx(float p_left, float p_right) {
	if (p_left == p_right) {
		return true;
	}
	float tol = static_cast<float>(CMP_EPSILON) * abs(p_left);
	if (tol < static_cast<float>(CMP_EPSILON)) {
		tol = static_cast<float>(CMP_EPSILON);
	}
	return abs(p_left - p_right) < tol;
}

} // namespace Math
