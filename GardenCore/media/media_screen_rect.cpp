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

	float min_u = 1.0e9f;
	float min_v = 1.0e9f;
	float max_u = -1.0e9f;
	float max_v = -1.0e9f;

	for (int c = 0; c < 8; c++) {
		const Vector3 local_corner(
				(c & 1) ? p_size.x : 0.0,
				(c & 2) ? p_size.y : 0.0,
				(c & 4) ? p_size.z : 0.0);
		const Vector3 view_corner = p_box_to_view.xform(local_corner);
		const Vector4 clip = p_proj.xform(Vector4(view_corner.x, view_corner.y, view_corner.z, 1.0f));
		if (clip.w <= 1.0e-4f) {
			return true;
		}
		const float u = (clip.x / clip.w) * 0.5f + 0.5f;
		const float v = (clip.y / clip.w) * 0.5f + 0.5f;
		min_u = MIN(min_u, u);
		min_v = MIN(min_v, v);
		max_u = MAX(max_u, u);
		max_v = MAX(max_v, v);
	}

	if (max_u < 0.0f || min_u > 1.0f || max_v < 0.0f || min_v > 1.0f) {
		return false;
	}

	r_rect[0] = CLAMP(min_u, 0.0f, 1.0f);
	r_rect[1] = CLAMP(min_v, 0.0f, 1.0f);
	r_rect[2] = CLAMP(max_u, 0.0f, 1.0f);
	r_rect[3] = CLAMP(max_v, 0.0f, 1.0f);
	return true;
}
