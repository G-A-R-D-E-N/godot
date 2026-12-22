/**************************************************************************/
/*  media_screen_rect.cpp                                                 */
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

#include "media_screen_rect.h"

#include "core/math/vector4.h"

bool project_media_screen_rect(
		const Transform3D &p_box_to_view,
		const AABB &p_box_view,
		const Vector3 &p_size,
		const Projection &p_proj,
		float p_z_near,
		float r_rect[4]) {
	r_rect[0] = 0.0f;
	r_rect[1] = 0.0f;
	r_rect[2] = 1.0f;
	r_rect[3] = 1.0f;

	if (p_box_view.get_end().z >= -p_z_near) {
		return true;
	}

	const Vector3 o = p_box_to_view.origin;
	const Vector3 ax = p_box_to_view.basis.get_column(0) * p_size.x;
	const Vector3 ay = p_box_to_view.basis.get_column(1) * p_size.y;
	const Vector3 az = p_box_to_view.basis.get_column(2) * p_size.z;

	const auto proj_xyw = [&p_proj](const Vector3 &p_v, float p_w) -> Vector3 {
		return Vector3(
				p_proj.columns[0][0] * p_v.x + p_proj.columns[1][0] * p_v.y + p_proj.columns[2][0] * p_v.z + p_proj.columns[3][0] * p_w,
				p_proj.columns[0][1] * p_v.x + p_proj.columns[1][1] * p_v.y + p_proj.columns[2][1] * p_v.z + p_proj.columns[3][1] * p_w,
				p_proj.columns[0][3] * p_v.x + p_proj.columns[1][3] * p_v.y + p_proj.columns[2][3] * p_v.z + p_proj.columns[3][3] * p_w);
	};

	const Vector3 c000 = proj_xyw(o, 1.0f);
	const Vector3 dx = proj_xyw(ax, 0.0f);
	const Vector3 dy = proj_xyw(ay, 0.0f);
	const Vector3 dz = proj_xyw(az, 0.0f);

	const Vector3 corners[8] = {
		c000,
		c000 + dx,
		c000 + dy,
		c000 + dx + dy,
		c000 + dz,
		c000 + dx + dz,
		c000 + dy + dz,
		c000 + dx + dy + dz,
	};

	float min_nx = 1.0e9f;
	float min_ny = 1.0e9f;
	float max_nx = -1.0e9f;
	float max_ny = -1.0e9f;

	for (int c = 0; c < 8; c++) {
		const float w = corners[c].z;
		if (w <= 1.0e-4f) {
			return true;
		}
		const float inv_w = 1.0f / w;
		const float nx = corners[c].x * inv_w;
		const float ny = corners[c].y * inv_w;
		min_nx = MIN(min_nx, nx);
		min_ny = MIN(min_ny, ny);
		max_nx = MAX(max_nx, nx);
		max_ny = MAX(max_ny, ny);
	}

	const float min_u = min_nx * 0.5f + 0.5f;
	const float min_v = min_ny * 0.5f + 0.5f;
	const float max_u = max_nx * 0.5f + 0.5f;
	const float max_v = max_ny * 0.5f + 0.5f;

	if (max_u < 0.0f || min_u > 1.0f || max_v < 0.0f || min_v > 1.0f) {
		return false;
	}

	r_rect[0] = CLAMP(min_u, 0.0f, 1.0f);
	r_rect[1] = CLAMP(min_v, 0.0f, 1.0f);
	r_rect[2] = CLAMP(max_u, 0.0f, 1.0f);
	r_rect[3] = CLAMP(max_v, 0.0f, 1.0f);
	return true;
}
