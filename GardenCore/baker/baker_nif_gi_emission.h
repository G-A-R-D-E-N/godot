/**************************************************************************/
/*  baker_nif_gi_emission.h                                               */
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

#include "baker_gi_emission.h"

#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/variant/variant.h"

#include <vector>

namespace GardenBaker {

struct GiEmissionHint {
	bool present = false;
	int width = 0;
	int height = 0;
	PackedByteArray rgba8;
	Vector2 uv_scale = Vector2(1, 1);
	Vector2 uv_offset = Vector2(0, 0);
	Vector3 tint_linear = Vector3(1, 1, 1);
	float range_low = 0.0f;
	float range_high = 1000.0f;
};

// Same arithmetic as GiEmission.MaskRadiance in C#: tint * (low * m1 + (high - low) * m2), with m1 / m2 narrowed to float.
inline bool compute_surface_gi_emission(const GiEmissionHint &p_hint, const PackedVector3Array &p_verts,
		const PackedInt32Array &p_tris, const PackedVector2Array &p_uvs, Vector3 &r_radiance) {
	if (!p_hint.present || p_uvs.is_empty() || p_tris.is_empty()) {
		return false;
	}
	std::vector<float> positions;
	positions.reserve(static_cast<size_t>(p_verts.size()) * 3);
	for (int64_t i = 0; i < p_verts.size(); i++) {
		positions.push_back(static_cast<float>(p_verts[i].x));
		positions.push_back(static_cast<float>(p_verts[i].y));
		positions.push_back(static_cast<float>(p_verts[i].z));
	}
	std::vector<float> uvs;
	uvs.reserve(static_cast<size_t>(p_uvs.size()) * 2);
	for (int64_t i = 0; i < p_uvs.size(); i++) {
		uvs.push_back(static_cast<float>(p_uvs[i].x));
		uvs.push_back(static_cast<float>(p_uvs[i].y));
	}
	double m[6];
	const EmissionMask mask{ p_hint.rgba8.ptr(), p_hint.rgba8.size(), p_hint.width, p_hint.height };
	const SurfaceGeometry geometry{ positions.data(), static_cast<int64_t>(positions.size()), uvs.data(), static_cast<int64_t>(uvs.size()), p_tris.ptr(), p_tris.size() };
	const UvTransform uv_xf{ p_hint.uv_scale.x, p_hint.uv_scale.y, p_hint.uv_offset.x, p_hint.uv_offset.y };
	if (!emission_surface_moments(mask, geometry, uv_xf, m)) {
		return false;
	}
	const float low = p_hint.range_low;
	const float span = p_hint.range_high - p_hint.range_low;
	const float m1[3] = { static_cast<float>(m[0]), static_cast<float>(m[1]), static_cast<float>(m[2]) };
	const float m2[3] = { static_cast<float>(m[3]), static_cast<float>(m[4]), static_cast<float>(m[5]) };
	r_radiance = Vector3(
			static_cast<real_t>(static_cast<float>(p_hint.tint_linear.x) * (low * m1[0] + span * m2[0])),
			static_cast<real_t>(static_cast<float>(p_hint.tint_linear.y) * (low * m1[1] + span * m2[1])),
			static_cast<real_t>(static_cast<float>(p_hint.tint_linear.z) * (low * m1[2] + span * m2[2])));
	return true;
}

} // namespace GardenBaker
