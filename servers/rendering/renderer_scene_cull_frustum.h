/**************************************************************************/
/*  renderer_scene_cull_frustum.h                                         */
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

#include "core/math/math_funcs.h"
#include "core/math/plane.h"

#include <cstring>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define RSC_USE_SSE2_FRUSTUM 1
#else
#define RSC_USE_SSE2_FRUSTUM 0
#endif

struct RendererSceneCullSimdFrustum {
#if RSC_USE_SSE2_FRUSTUM
	bool valid = false;
	alignas(16) float nx[8] = {};
	alignas(16) float ny[8] = {};
	alignas(16) float nz[8] = {};
	alignas(16) float d[8] = {};
	alignas(16) float anx[8] = {};
	alignas(16) float any[8] = {};
	alignas(16) float anz[8] = {};
	alignas(16) float eps[8] = {};
#endif

	_ALWAYS_INLINE_ void copy_from(const RendererSceneCullSimdFrustum &p_other) {
#if RSC_USE_SSE2_FRUSTUM
		valid = p_other.valid;
		if (!valid) {
			return;
		}
		memcpy(nx, p_other.nx, sizeof(nx));
		memcpy(ny, p_other.ny, sizeof(ny));
		memcpy(nz, p_other.nz, sizeof(nz));
		memcpy(d, p_other.d, sizeof(d));
		memcpy(anx, p_other.anx, sizeof(anx));
		memcpy(any, p_other.any, sizeof(any));
		memcpy(anz, p_other.anz, sizeof(anz));
		memcpy(eps, p_other.eps, sizeof(eps));
#endif
	}

	_ALWAYS_INLINE_ void init_from_planes(const Plane *p_planes, uint32_t p_plane_count) {
#if RSC_USE_SSE2_FRUSTUM
		bool ok = (p_plane_count > 0 && p_plane_count <= 8);
		for (uint32_t i = 0; ok && i < p_plane_count; i++) {
			const Plane &pl = p_planes[i];
			if (!Math::is_finite(pl.normal.x) || !Math::is_finite(pl.normal.y) || !Math::is_finite(pl.normal.z) || !Math::is_finite(pl.d) ||
					Math::abs(pl.normal.x) >= 1e30 || Math::abs(pl.normal.y) >= 1e30 || Math::abs(pl.normal.z) >= 1e30 || Math::abs(pl.d) >= 1e30) {
				ok = false;
				break;
			}
			float fnx = float(pl.normal.x);
			float fny = float(pl.normal.y);
			float fnz = float(pl.normal.z);
			float fd = float(pl.d);
			nx[i] = fnx;
			ny[i] = fny;
			nz[i] = fnz;
			d[i] = fd;
			anx[i] = Math::abs(fnx);
			any[i] = Math::abs(fny);
			anz[i] = Math::abs(fnz);
			eps[i] = 1.0e-4f + Math::abs(fd) * 2.0e-6f;
		}
		valid = ok;
		if (ok) {
			for (uint32_t i = p_plane_count; i < 8; i++) {
				nx[i] = 0.0f;
				ny[i] = 0.0f;
				nz[i] = 0.0f;
				d[i] = 1.0f;
				anx[i] = 0.0f;
				any[i] = 0.0f;
				anz[i] = 0.0f;
				eps[i] = 0.0f;
			}
		}
#endif
	}

	_ALWAYS_INLINE_ bool in_frustum(const real_t p_bounds[6], uint32_t p_plane_count, bool &r_handled) const {
#if RSC_USE_SSE2_FRUSTUM
		if (likely(valid)) {
#ifdef REAL_T_IS_DOUBLE
			const double bsum = Math::abs(p_bounds[0]) + Math::abs(p_bounds[1]) + Math::abs(p_bounds[2]) +
					Math::abs(p_bounds[3]) + Math::abs(p_bounds[4]) + Math::abs(p_bounds[5]);
			if (likely(bsum < 1e30)) {
				r_handled = true;
				const float cx = float(0.5 * (p_bounds[0] + p_bounds[3]));
				const float cy = float(0.5 * (p_bounds[1] + p_bounds[4]));
				const float cz = float(0.5 * (p_bounds[2] + p_bounds[5]));
				const float ex0 = float(0.5 * (p_bounds[3] - p_bounds[0]));
				const float ey0 = float(0.5 * (p_bounds[4] - p_bounds[1]));
				const float ez0 = float(0.5 * (p_bounds[5] - p_bounds[2]));
#else
			const float bsum = Math::abs(p_bounds[0]) + Math::abs(p_bounds[1]) + Math::abs(p_bounds[2]) +
					Math::abs(p_bounds[3]) + Math::abs(p_bounds[4]) + Math::abs(p_bounds[5]);
			if (likely(bsum < 1e30f)) {
				r_handled = true;
				const float cx = 0.5f * (p_bounds[0] + p_bounds[3]);
				const float cy = 0.5f * (p_bounds[1] + p_bounds[4]);
				const float cz = 0.5f * (p_bounds[2] + p_bounds[5]);
				const float ex0 = 0.5f * (p_bounds[3] - p_bounds[0]);
				const float ey0 = 0.5f * (p_bounds[4] - p_bounds[1]);
				const float ez0 = 0.5f * (p_bounds[5] - p_bounds[2]);
#endif
				const float ex = ex0 + (Math::abs(cx) + ex0) * 2.0e-6f + 1.0e-4f;
				const float ey = ey0 + (Math::abs(cy) + ey0) * 2.0e-6f + 1.0e-4f;
				const float ez = ez0 + (Math::abs(cz) + ez0) * 2.0e-6f + 1.0e-4f;
				const __m128 vcx = _mm_set1_ps(cx);
				const __m128 vcy = _mm_set1_ps(cy);
				const __m128 vcz = _mm_set1_ps(cz);
				const __m128 vex = _mm_set1_ps(ex);
				const __m128 vey = _mm_set1_ps(ey);
				const __m128 vez = _mm_set1_ps(ez);
				const __m128 zero = _mm_setzero_ps();

				__m128 dot0 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_load_ps(nx), vcx), _mm_mul_ps(_mm_load_ps(ny), vcy)), _mm_mul_ps(_mm_load_ps(nz), vcz));
				__m128 rad0 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_load_ps(anx), vex), _mm_mul_ps(_mm_load_ps(any), vey)), _mm_mul_ps(_mm_load_ps(anz), vez));
				__m128 dist0 = _mm_sub_ps(_mm_sub_ps(_mm_sub_ps(dot0, rad0), _mm_load_ps(d)), _mm_load_ps(eps));
				if (_mm_movemask_ps(_mm_cmpge_ps(dist0, zero)) != 0) {
					return false;
				}
				if (p_plane_count > 4) {
					__m128 dot1 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_load_ps(nx + 4), vcx), _mm_mul_ps(_mm_load_ps(ny + 4), vcy)), _mm_mul_ps(_mm_load_ps(nz + 4), vcz));
					__m128 rad1 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_load_ps(anx + 4), vex), _mm_mul_ps(_mm_load_ps(any + 4), vey)), _mm_mul_ps(_mm_load_ps(anz + 4), vez));
					__m128 dist1 = _mm_sub_ps(_mm_sub_ps(_mm_sub_ps(dot1, rad1), _mm_load_ps(d + 4)), _mm_load_ps(eps + 4));
					if (_mm_movemask_ps(_mm_cmpge_ps(dist1, zero)) != 0) {
						return false;
					}
				}
				return true;
			}
		}
#endif
		r_handled = false;
		return true;
	}
};
