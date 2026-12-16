/**************************************************************************/
/*  baker_nif_math.h                                                      */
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

#include "core/math/basis.h"
#include "core/math/quaternion.h"
#include "core/math/vector3.h"
#include "core/variant/variant.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_set>
#include <vector>

namespace GardenBaker {

constexpr float NIF_DEFAULT_UNITS_PER_METRE = 69.99125f;
constexpr uint32_t NIF_DEFAULT_NON_COLLIDABLE_LAYER = 15u;
constexpr uint32_t NIF_DEFAULT_PICK_ONLY_LAYER_BIT = 1u << 9; // PhysicsLayers.Bit(10)

enum NifPickRule : int32_t {
	NIF_PICK_NONE = 0,
	NIF_PICK_ACTIVATABLE = 1,
	NIF_PICK_HARVESTABLE = 2,
};

enum NifAlphaMode : int32_t {
	NIF_ALPHA_OPAQUE = 0,
	NIF_ALPHA_TEST = 1,
	NIF_ALPHA_BLEND = 2,
};

inline bool is_editor_marker_name(const char *p_name) {
	if (p_name == nullptr) {
		return false;
	}
	static constexpr char NEEDLE[] = "editormarker";
	static constexpr size_t NLEN = sizeof(NEEDLE) - 1;
	const size_t hlen = std::strlen(p_name);
	if (hlen < NLEN) {
		return false;
	}
	for (size_t i = 0; i + NLEN <= hlen; i++) {
		bool match = true;
		for (size_t j = 0; j < NLEN; j++) {
			const unsigned char c = static_cast<unsigned char>(p_name[i + j]);
			if (static_cast<char>(std::tolower(c)) != NEEDLE[j]) {
				match = false;
				break;
			}
		}
		if (match) {
			return true;
		}
	}
	return false;
}

inline void nif_frame_from_engine(const float *p_eng, size_t p_float_count, float p_scale, std::vector<float> &r_nif) {
	r_nif.resize(p_float_count);
	for (size_t i = 0; i + 2 < p_float_count; i += 3) {
		r_nif[i + 0] = p_eng[i + 0] * p_scale;
		r_nif[i + 1] = -p_eng[i + 2] * p_scale;
		r_nif[i + 2] = p_eng[i + 1] * p_scale;
	}
}

inline void engine_frame_from_nif(const float *p_nif, size_t p_float_count, float p_scale, std::vector<float> &r_eng) {
	r_eng.resize(p_float_count);
	for (size_t i = 0; i + 2 < p_float_count; i += 3) {
		r_eng[i + 0] = p_nif[i + 0] * p_scale;
		r_eng[i + 1] = p_nif[i + 2] * p_scale;
		r_eng[i + 2] = -p_nif[i + 1] * p_scale;
	}
}

inline void flip_winding_nif_to_godot(const uint32_t *p_indices, size_t p_count, PackedInt32Array &r_tris) {
	const size_t tri_floats = (p_count / 3) * 3;
	r_tris.resize(static_cast<int64_t>(tri_floats));
	int32_t *dst = r_tris.ptrw();
	for (size_t i = 0; i + 2 < tri_floats; i += 3) {
		dst[i + 0] = static_cast<int32_t>(p_indices[i + 0]);
		dst[i + 1] = static_cast<int32_t>(p_indices[i + 2]);
		dst[i + 2] = static_cast<int32_t>(p_indices[i + 1]);
	}
}

inline void compute_vertex_normals(
		const PackedVector3Array &p_verts,
		const PackedInt32Array &p_godot_tris,
		PackedVector3Array &r_normals) {
	const int64_t vcount = p_verts.size();
	r_normals.resize(vcount);
	Vector3 *dst = r_normals.ptrw();
	for (int64_t i = 0; i < vcount; i++) {
		dst[i] = Vector3();
	}
	const Vector3 *vp = p_verts.ptr();
	const int32_t *tp = p_godot_tris.ptr();
	const int64_t icount = p_godot_tris.size();
	for (int64_t i = 0; i + 2 < icount; i += 3) {
		const int32_t a = tp[i + 0], b = tp[i + 1], c = tp[i + 2];
		if (a < 0 || b < 0 || c < 0 || a >= vcount || b >= vcount || c >= vcount) {
			continue;
		}
		const Vector3 n = -(vp[b] - vp[a]).cross(vp[c] - vp[a]);
		dst[a] += n;
		dst[b] += n;
		dst[c] += n;
	}
	for (int64_t i = 0; i < vcount; i++) {
		dst[i] = dst[i].length_squared() > static_cast<real_t>(1e-8) ? dst[i].normalized() : Vector3(0, 1, 0);
	}
}

// Matches Fo4TangentFrame.FromNif verbatim.
inline void fo4_tangent_from_nif(
		const Vector3 &p_normal,
		const Vector3 &p_nif_tangent,
		const Vector3 &p_nif_bitangent,
		bool p_has_bitangent,
		Vector3 &r_tangent,
		float &r_sign) {
	Vector3 along_u = p_has_bitangent ? p_nif_bitangent : Vector3();
	if (along_u.length_squared() < static_cast<real_t>(1e-12)) {
		along_u = p_normal.cross(p_nif_tangent);
	}
	r_tangent = along_u.normalized();
	r_sign = p_normal.cross(r_tangent).dot(p_nif_tangent) < static_cast<real_t>(0) ? -1.0f : 1.0f;
}

// Matches AssetConverterMain.BuildPlainTangents verbatim.
inline bool build_plain_tangents(
		const float *p_raw_normals,
		const float *p_raw_tangents,
		const PackedVector3Array &p_norm_normals,
		PackedFloat32Array &r_tangents) {
	const int64_t vcount = p_norm_normals.size();
	if (p_raw_normals == nullptr || p_raw_tangents == nullptr || vcount <= 0) {
		return false;
	}
	r_tangents.resize(vcount * 4);
	float *dst = r_tangents.ptrw();
	const Vector3 *np = p_norm_normals.ptr();
	for (int64_t i = 0; i < vcount; i++) {
		const float tx = p_raw_tangents[i * 4 + 0];
		const float ty = p_raw_tangents[i * 4 + 1];
		const float tz = p_raw_tangents[i * 4 + 2];
		const float w = p_raw_tangents[i * 4 + 3];
		const float nx = p_raw_normals[i * 3 + 0];
		const float ny = p_raw_normals[i * 3 + 1];
		const float nz = p_raw_normals[i * 3 + 2];
		const Vector3 t(tx, ty, tz);
		const Vector3 b(w * (ny * tz - nz * ty), w * (nz * tx - nx * tz), w * (nx * ty - ny * tx));
		Vector3 tg;
		float sign = 1.0f;
		fo4_tangent_from_nif(np[i], t, b, true, tg, sign);
		dst[i * 4 + 0] = static_cast<float>(tg.x);
		dst[i * 4 + 1] = static_cast<float>(tg.y);
		dst[i * 4 + 2] = static_cast<float>(tg.z);
		dst[i * 4 + 3] = sign;
	}
	return true;
}

// Double-precision NIF transform matching OpenCommonwealth.Services.NifXf verbatim.
struct NifXf {
	double r[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
	double t[3] = { 0, 0, 0 };
	double s = 1.0;

	static NifXf identity() { return NifXf{}; }

	static NifXf from_floats(const float p_rot[9], const float p_trans[3], float p_scale) {
		NifXf out;
		for (int i = 0; i < 9; i++) {
			out.r[i] = static_cast<double>(p_rot[i]);
		}
		for (int i = 0; i < 3; i++) {
			out.t[i] = static_cast<double>(p_trans[i]);
		}
		out.s = (p_scale == 0.0f) ? 1.0 : static_cast<double>(p_scale);
		return out;
	}

	void rotate(double p_x, double p_y, double p_z, double &r_x, double &r_y, double &r_z) const {
		r_x = r[0] * p_x + r[1] * p_y + r[2] * p_z;
		r_y = r[3] * p_x + r[4] * p_y + r[5] * p_z;
		r_z = r[6] * p_x + r[7] * p_y + r[8] * p_z;
	}

	void apply(double p_x, double p_y, double p_z, double &r_x, double &r_y, double &r_z) const {
		double rx = 0.0, ry = 0.0, rz = 0.0;
		rotate(p_x, p_y, p_z, rx, ry, rz);
		r_x = s * rx + t[0];
		r_y = s * ry + t[1];
		r_z = s * rz + t[2];
	}

	NifXf compose(const NifXf &p_child) const {
		NifXf out;
		for (int i = 0; i < 3; i++) {
			for (int j = 0; j < 3; j++) {
				out.r[i * 3 + j] = r[i * 3 + 0] * p_child.r[j] +
						r[i * 3 + 1] * p_child.r[3 + j] +
						r[i * 3 + 2] * p_child.r[6 + j];
			}
		}
		double rx = 0.0, ry = 0.0, rz = 0.0;
		rotate(s * p_child.t[0], s * p_child.t[1], s * p_child.t[2], rx, ry, rz);
		out.t[0] = t[0] + rx;
		out.t[1] = t[1] + ry;
		out.t[2] = t[2] + rz;
		out.s = s * p_child.s;
		return out;
	}

	NifXf inverse() const {
		NifXf out;
		out.r[0] = r[0];
		out.r[1] = r[3];
		out.r[2] = r[6];
		out.r[3] = r[1];
		out.r[4] = r[4];
		out.r[5] = r[7];
		out.r[6] = r[2];
		out.r[7] = r[5];
		out.r[8] = r[8];
		out.s = 1.0 / s;
		double rx = 0.0, ry = 0.0, rz = 0.0;
		out.rotate(t[0], t[1], t[2], rx, ry, rz);
		out.t[0] = -out.s * rx;
		out.t[1] = -out.s * ry;
		out.t[2] = -out.s * rz;
		return out;
	}

	void deviation_from_identity(double &r_rot, double &r_trans, double &r_scale) const {
		static constexpr double ID[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
		r_rot = 0.0;
		for (int i = 0; i < 9; i++) {
			r_rot = std::max(r_rot, std::fabs(r[i] - ID[i]));
		}
		r_trans = std::max(std::fabs(t[0]), std::max(std::fabs(t[1]), std::fabs(t[2])));
		r_scale = std::fabs(s - 1.0);
	}
};

struct HavokLayerFilter {
	std::unordered_set<uint32_t> collides_with_nothing;
	uint32_t non_collidable = NIF_DEFAULT_NON_COLLIDABLE_LAYER;

	static HavokLayerFilter vanilla() {
		HavokLayerFilter f;
		static constexpr uint32_t LAYERS[] = {
			12, 16, 18, 19, 21, 22, 23, 24, 25, 34, 36, 37, 42, 44, 45, 47, 48, 49, 51, 52, 54
		};
		for (uint32_t l : LAYERS) {
			f.collides_with_nothing.insert(l);
		}
		return f;
	}

	bool is_nothing(uint32_t p_layer) const { return collides_with_nothing.find(p_layer) != collides_with_nothing.end(); }
	bool is_pick_only(uint32_t p_layer) const { return p_layer == non_collidable; }
};

inline Basis collision_row_major_to_basis(const float p_m[9]) {
	return Basis(p_m[0], p_m[1], p_m[2], p_m[3], p_m[4], p_m[5], p_m[6], p_m[7], p_m[8]);
}

inline Basis collision_capsule_basis(const Vector3 &p_axis) {
	if (p_axis.is_zero_approx()) {
		return Basis();
	}
	return Basis(Quaternion(Vector3(0, 1, 0), p_axis.normalized()));
}

} // namespace GardenBaker
