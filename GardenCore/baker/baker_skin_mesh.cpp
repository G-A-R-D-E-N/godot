/**************************************************************************/
/*  baker_skin_mesh.cpp                                                   */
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

#include "baker_skin_mesh.h"

#include "baker_nif_math.h"
#include "garden_texture_baker.h"

#include "core/variant/variant.h"

namespace GardenBaker {
namespace {

struct SkinMeshPartInput {
	PackedFloat32Array positions;
	PackedInt32Array indices;
	PackedFloat32Array normals;
	PackedFloat32Array tangents;
	PackedFloat32Array uv0;
	PackedFloat32Array colors;
};

bool read_float_array(const Dictionary &p_dict, const char *p_key, PackedFloat32Array &r_out) {
	if (!p_dict.has(p_key)) {
		return true;
	}
	const Variant v = p_dict[p_key];
	if (v.get_type() != Variant::PACKED_FLOAT32_ARRAY) {
		return false;
	}
	r_out = v;
	return true;
}

bool parse_part(const Dictionary &p_dict, SkinMeshPartInput &r_part) {
	if (!read_float_array(p_dict, "positions", r_part.positions) || !read_float_array(p_dict, "normals", r_part.normals) ||
			!read_float_array(p_dict, "tangents", r_part.tangents) || !read_float_array(p_dict, "uv0", r_part.uv0) ||
			!read_float_array(p_dict, "colors", r_part.colors)) {
		return false;
	}
	if (p_dict.has("indices")) {
		const Variant v = p_dict["indices"];
		if (v.get_type() != Variant::PACKED_INT32_ARRAY) {
			return false;
		}
		r_part.indices = v;
	}
	const int64_t vc = r_part.positions.size() / 3;
	for (const int32_t idx : r_part.indices) {
		if (idx < 0 || idx >= vc) {
			return false;
		}
	}
	return r_part.positions.size() % 3 == 0 &&
			(r_part.tangents.is_empty() || r_part.tangents.size() == vc * 4) &&
			(r_part.normals.is_empty() || r_part.normals.size() >= vc * 3) &&
			(r_part.uv0.is_empty() || r_part.uv0.size() >= vc * 2) &&
			(r_part.colors.is_empty() || r_part.colors.size() >= vc * 4);
}

void swap_winding(const PackedInt32Array &p_nif, PackedInt32Array &r_tris) {
	r_tris.resize(p_nif.size() / 3 * 3);
	const int32_t *src = p_nif.ptr();
	int32_t *dst = r_tris.ptrw();
	for (int64_t i = 0; i + 2 < p_nif.size(); i += 3) {
		dst[i] = src[i];
		dst[i + 1] = src[i + 2];
		dst[i + 2] = src[i + 1];
	}
}

PackedFloat32Array build_tangents(const PackedFloat32Array &p_normals, const PackedFloat32Array &p_raw, int64_t p_vc) {
	if (p_normals.is_empty()) {
		return p_raw;
	}
	PackedFloat32Array out;
	out.resize(p_raw.size());
	const float *raw = p_raw.ptr();
	const float *nrm = p_normals.ptr();
	float *dst = out.ptrw();
	for (int64_t i = 0; i < p_vc; i++) {
		const float tx = raw[i * 4], ty = raw[i * 4 + 1], tz = raw[i * 4 + 2], w = raw[i * 4 + 3];
		const Vector3 n(nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2]);
		const Vector3 t(tx, ty, tz);
		const Vector3 b(w * (n.y * tz - n.z * ty), w * (n.z * tx - n.x * tz), w * (n.x * ty - n.y * tx));
		Vector3 tg;
		float sign = 1.0f;
		fo4_tangent_from_nif(n, t, b, true, tg, sign);
		dst[i * 4] = static_cast<float>(tg.x);
		dst[i * 4 + 1] = static_cast<float>(tg.y);
		dst[i * 4 + 2] = static_cast<float>(tg.z);
		dst[i * 4 + 3] = sign;
	}
	return out;
}

Dictionary build_part(const SkinMeshPartInput &p_in) {
	const int64_t vc = p_in.positions.size() / 3;
	Dictionary out;

	PackedVector3Array verts;
	verts.resize(vc);
	Vector3 *vp = verts.ptrw();
	const float *pos = p_in.positions.ptr();
	for (int64_t i = 0; i < vc; i++) {
		vp[i] = Vector3(pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]);
	}
	out["vertices"] = verts;

	PackedInt32Array tris;
	swap_winding(p_in.indices, tris);
	out["tris"] = tris;

	if (!p_in.normals.is_empty()) {
		PackedVector3Array normals;
		normals.resize(vc);
		Vector3 *np = normals.ptrw();
		const float *src = p_in.normals.ptr();
		for (int64_t i = 0; i < vc; i++) {
			np[i] = Vector3(src[i * 3], src[i * 3 + 1], src[i * 3 + 2]);
		}
		out["normals"] = normals;
	}
	if (!p_in.tangents.is_empty()) {
		out["tangents"] = build_tangents(p_in.normals, p_in.tangents, vc);
	}
	if (!p_in.uv0.is_empty()) {
		PackedVector2Array uvs;
		uvs.resize(vc);
		Vector2 *up = uvs.ptrw();
		const float *src = p_in.uv0.ptr();
		for (int64_t i = 0; i < vc; i++) {
			up[i] = Vector2(src[i * 2], src[i * 2 + 1]);
		}
		out["uvs"] = uvs;
	}
	if (!p_in.colors.is_empty()) {
		PackedColorArray colors;
		colors.resize(vc);
		Color *cp = colors.ptrw();
		const float *src = p_in.colors.ptr();
		for (int64_t i = 0; i < vc; i++) {
			cp[i] = Color(src[i * 4], src[i * 4 + 1], src[i * 4 + 2], src[i * 4 + 3]);
		}
		out["colors"] = colors;
	}
	return out;
}

} // namespace

Dictionary build_skinned_parts_v1(const Dictionary &p_spec) {
	Dictionary result;
	result["ok"] = false;
	if (!p_spec.has("parts") || p_spec["parts"].get_type() != Variant::ARRAY) {
		return result;
	}
	const Array parts = p_spec["parts"];
	Array built;
	for (int i = 0; i < parts.size(); i++) {
		if (parts[i].get_type() != Variant::DICTIONARY) {
			return result;
		}
		const Dictionary entry = parts[i];
		if (entry.is_empty()) {
			built.push_back(Dictionary());
			continue;
		}
		SkinMeshPartInput in;
		if (!parse_part(entry, in)) {
			return result;
		}
		built.push_back(build_part(in));
	}
	result["parts"] = built;
	result["ok"] = true;
	return result;
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::build_skinned_parts_v1(const Dictionary &p_spec) {
	return GardenBaker::build_skinned_parts_v1(p_spec);
}
