/**************************************************************************/
/*  baker_nif_skin.h                                                      */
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

#include "baker_nif_math.h"
#include "baker_radicle_abi.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace GardenBaker {

constexpr double SKIN_ROT_TOL = 1e-4;
constexpr double SKIN_TRANS_TOL = 1e-3;
constexpr double SKIN_SCALE_TOL = 1e-4;
constexpr double SKIN_MOVE_TOL = 1e-4;
constexpr double SKIN_DIR_TOL = 1e-4;

struct SkinRestShapeData {
	std::string name;
	std::vector<std::optional<NifXf>> bone_to_global;
	std::vector<std::optional<NifXf>> skin_to_bone;
	std::vector<int32_t> indices;
	std::vector<float> weights;
};

struct SkinRestResult {
	int32_t bones = 0;
	int32_t bones_off_bind = 0;
	int32_t vertices = 0;
	int32_t vertices_changed = 0;
	int32_t vertices_moved = 0;
	double largest_move = 0.0;
	bool verified = false;
};

struct PosedPartBuffers {
	bool posed = false;
	std::vector<float> positions;
	std::vector<float> normals;
	std::vector<float> tangents;
};

struct SkinRestSummary {
	int32_t skinned_shapes = 0;
	int32_t vertices_moved = 0;
	bool changed = false;
	bool complete = true;
};

namespace nif_skin_math {

inline bool compute_rest_deltas(const SkinRestShapeData &p_skin, std::vector<std::optional<NifXf>> &r_deltas) {
	const size_t count = std::min(p_skin.bone_to_global.size(), p_skin.skin_to_bone.size());
	std::vector<std::optional<NifXf>> bind_to_global(count);
	std::optional<NifXf> reference;
	for (size_t b = 0; b < count; b++) {
		if (!p_skin.bone_to_global[b].has_value() || !p_skin.skin_to_bone[b].has_value()) {
			continue;
		}
		bind_to_global[b] = p_skin.bone_to_global[b]->compose(*p_skin.skin_to_bone[b]);
		if (!reference.has_value()) {
			reference = bind_to_global[b];
		}
	}
	if (!reference.has_value()) {
		return false;
	}
	const NifXf inv_ref = reference->inverse();
	r_deltas.assign(count, std::nullopt);
	for (size_t b = 0; b < count; b++) {
		if (!bind_to_global[b].has_value()) {
			continue;
		}
		const NifXf delta = inv_ref.compose(*bind_to_global[b]);
		double rot = 0.0, trans = 0.0, scale = 0.0;
		delta.deviation_from_identity(rot, trans, scale);
		if (rot > SKIN_ROT_TOL || trans > SKIN_TRANS_TOL || scale > SKIN_SCALE_TOL) {
			r_deltas[b] = delta;
		}
	}
	return true;
}

inline bool blend_direction(
		const SkinRestShapeData &p_skin,
		const std::vector<std::optional<NifXf>> &p_deltas,
		size_t p_v,
		double p_sum,
		float *r_dirs) {
	if (r_dirs == nullptr) {
		return false;
	}
	const double dx = r_dirs[p_v * 3 + 0], dy = r_dirs[p_v * 3 + 1], dz = r_dirs[p_v * 3 + 2];
	double ax = 0.0, ay = 0.0, az = 0.0;
	for (size_t k = 0; k < 4; k++) {
		const float weight = p_skin.weights[p_v * 4 + k];
		if (weight <= 0.0f) {
			continue;
		}
		const double w = static_cast<double>(weight) / p_sum;
		const int32_t b = p_skin.indices[p_v * 4 + k];
		double rx = dx, ry = dy, rz = dz;
		if (b >= 0 && static_cast<size_t>(b) < p_deltas.size() && p_deltas[static_cast<size_t>(b)].has_value()) {
			p_deltas[static_cast<size_t>(b)]->rotate(dx, dy, dz, rx, ry, rz);
		}
		ax += w * rx;
		ay += w * ry;
		az += w * rz;
	}
	const double len = std::sqrt(ax * ax + ay * ay + az * az);
	if (len < 1e-12) {
		return false;
	}
	ax /= len;
	ay /= len;
	az /= len;
	if (std::max(std::fabs(ax - dx), std::max(std::fabs(ay - dy), std::fabs(az - dz))) <= SKIN_DIR_TOL) {
		return false;
	}
	r_dirs[p_v * 3 + 0] = static_cast<float>(ax);
	r_dirs[p_v * 3 + 1] = static_cast<float>(ay);
	r_dirs[p_v * 3 + 2] = static_cast<float>(az);
	return true;
}

inline int32_t count_used_off_bind(
		const SkinRestShapeData &p_skin,
		const std::vector<std::optional<NifXf>> &p_deltas,
		size_t p_vcount,
		bool &r_unposable) {
	std::vector<uint8_t> used(p_deltas.size(), 0);
	bool any_used = false;
	r_unposable = false;
	for (size_t k = 0; k < p_skin.indices.size(); k++) {
		if (p_skin.weights[k] <= 0.0f) {
			continue;
		}
		const int32_t b = p_skin.indices[k];
		if (b < 0 || static_cast<size_t>(b) >= used.size()) {
			r_unposable = true;
			continue;
		}
		used[static_cast<size_t>(b)] = 1;
		any_used = true;
		if (!p_skin.bone_to_global[static_cast<size_t>(b)].has_value() || !p_skin.skin_to_bone[static_cast<size_t>(b)].has_value()) {
			r_unposable = true;
		}
	}
	if (p_vcount > 0 && !any_used) {
		r_unposable = true;
	}
	int32_t off = 0;
	for (size_t b = 0; b < p_deltas.size(); b++) {
		if (used[b] && p_deltas[b].has_value()) {
			off++;
		}
	}
	return off;
}

struct SkinDirPtrs {
	float *normals = nullptr;
	float *tangents = nullptr;
	float *bitangents = nullptr;
};

inline const NifXf *bone_delta(const std::vector<std::optional<NifXf>> &p_deltas, int32_t p_b) {
	if (p_b < 0 || static_cast<size_t>(p_b) >= p_deltas.size() || !p_deltas[static_cast<size_t>(p_b)].has_value()) {
		return nullptr;
	}
	return &*p_deltas[static_cast<size_t>(p_b)];
}

inline bool vertex_weight_sum(
		const SkinRestShapeData &p_skin,
		const std::vector<std::optional<NifXf>> &p_deltas,
		size_t p_v,
		double &r_sum) {
	r_sum = 0.0;
	bool affected = false;
	for (size_t k = 0; k < 4; k++) {
		const float w = p_skin.weights[p_v * 4 + k];
		if (w <= 0.0f) {
			continue;
		}
		r_sum += static_cast<double>(w);
		affected |= (bone_delta(p_deltas, p_skin.indices[p_v * 4 + k]) != nullptr);
	}
	return affected;
}

inline bool blend_position(
		const SkinRestShapeData &p_skin,
		const std::vector<std::optional<NifXf>> &p_deltas,
		size_t p_v,
		double p_sum,
		std::vector<float> &r_verts,
		SkinRestResult &r_res) {
	const double px = r_verts[p_v * 3 + 0], py = r_verts[p_v * 3 + 1], pz = r_verts[p_v * 3 + 2];
	double nx = 0.0, ny = 0.0, nz = 0.0;
	for (size_t k = 0; k < 4; k++) {
		const float wf = p_skin.weights[p_v * 4 + k];
		if (wf <= 0.0f) {
			continue;
		}
		const double w = static_cast<double>(wf) / p_sum;
		double tx = px, ty = py, tz = pz;
		const NifXf *delta = bone_delta(p_deltas, p_skin.indices[p_v * 4 + k]);
		if (delta != nullptr) {
			delta->apply(px, py, pz, tx, ty, tz);
		}
		nx += w * tx;
		ny += w * ty;
		nz += w * tz;
	}
	const double move = std::sqrt((nx - px) * (nx - px) + (ny - py) * (ny - py) + (nz - pz) * (nz - pz));
	if (move > SKIN_MOVE_TOL) {
		r_verts[p_v * 3 + 0] = static_cast<float>(nx);
		r_verts[p_v * 3 + 1] = static_cast<float>(ny);
		r_verts[p_v * 3 + 2] = static_cast<float>(nz);
		r_res.vertices_moved++;
		r_res.largest_move = std::max(r_res.largest_move, move);
		return true;
	}
	return false;
}

inline bool pose_single_vertex(
		const SkinRestShapeData &p_skin,
		const std::vector<std::optional<NifXf>> &p_deltas,
		size_t p_v,
		std::vector<float> &r_verts,
		const SkinDirPtrs &p_dirs,
		SkinRestResult &r_res) {
	double sum = 0.0;
	if (!vertex_weight_sum(p_skin, p_deltas, p_v, sum) || sum <= 0.0) {
		return false;
	}
	bool any_change = blend_position(p_skin, p_deltas, p_v, sum, r_verts, r_res);
	any_change |= blend_direction(p_skin, p_deltas, p_v, sum, p_dirs.normals);
	any_change |= blend_direction(p_skin, p_deltas, p_v, sum, p_dirs.tangents);
	any_change |= blend_direction(p_skin, p_deltas, p_v, sum, p_dirs.bitangents);
	return any_change;
}

} // namespace nif_skin_math

inline SkinRestResult pose_skin_rest_shape(
		const SkinRestShapeData &p_skin,
		std::vector<float> &r_verts,
		float *r_normals,
		float *r_tangents,
		float *r_bitangents) {
	const size_t vcount = r_verts.size() / 3;
	SkinRestResult res;
	res.bones = static_cast<int32_t>(std::min(p_skin.bone_to_global.size(), p_skin.skin_to_bone.size()));
	res.vertices = static_cast<int32_t>(vcount);
	if (p_skin.indices.size() != vcount * 4 || p_skin.weights.size() != vcount * 4) {
		return res;
	}
	std::vector<std::optional<NifXf>> deltas;
	if (!nif_skin_math::compute_rest_deltas(p_skin, deltas)) {
		return res;
	}
	bool unposable = false;
	res.bones_off_bind = nif_skin_math::count_used_off_bind(p_skin, deltas, vcount, unposable);
	res.verified = !unposable;
	if (res.bones_off_bind == 0) {
		return res;
	}
	const nif_skin_math::SkinDirPtrs dirs{ r_normals, r_tangents, r_bitangents };
	for (size_t v = 0; v < vcount; v++) {
		if (nif_skin_math::pose_single_vertex(p_skin, deltas, v, r_verts, dirs, res)) {
			res.vertices_changed++;
		}
	}
	return res;
}

// Reads NIF node hierarchy + per-shape bone transforms once via Radicle and poses all skinned parts.
void apply_skin_rest_pose_for_nif(
		const RadicleAbi &p_abi,
		const radicle_nif *p_nif,
		const radicle_mesh *p_mesh,
		float p_units_per_metre,
		std::vector<PosedPartBuffers> &r_posed,
		SkinRestSummary &r_summary);

} // namespace GardenBaker
