/**************************************************************************/
/*  baker_nif_skin.cpp                                                    */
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

#include "baker_nif_skin.h"

#include <unordered_map>
#include <unordered_set>

namespace GardenBaker {

namespace {

std::string take_bytes_string(const RadicleAbi &p_abi, uint8_t *p_bytes, size_t p_size) {
	RadicleBytesGuard guard(&p_abi, p_bytes);
	return (p_bytes != nullptr && p_size > 0) ? std::string(reinterpret_cast<const char *>(p_bytes), p_size) : std::string();
}

void read_nif_node_worlds(
		const RadicleAbi &p_abi,
		const radicle_nif *p_nif,
		std::unordered_map<std::string, std::optional<NifXf>> &r_worlds,
		std::unordered_set<std::string> &r_duplicates) {
	size_t count = 0;
	if (p_abi.fn_nif_node_count(p_nif, &count) != RADICLE_STATUS_OK || count == 0) {
		return;
	}
	struct RawNode {
		std::string name;
		int32_t parent = -1;
		NifXf local;
	};
	std::vector<RawNode> nodes(count);
	for (size_t i = 0; i < count; i++) {
		uint8_t *nb = nullptr;
		size_t ns = 0;
		if (p_abi.fn_nif_node_name(p_nif, i, &nb, &ns) == RADICLE_STATUS_OK) {
			nodes[i].name = take_bytes_string(p_abi, nb, ns);
		}
		p_abi.fn_nif_node_parent(p_nif, i, &nodes[i].parent);
		float trans[3] = {}, rot[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, scale = 1.0f;
		if (p_abi.fn_nif_node_transform(p_nif, i, trans, rot, &scale) == RADICLE_STATUS_OK) {
			nodes[i].local = NifXf::from_floats(rot, trans, scale);
		}
	}
	for (size_t i = 0; i < count; i++) {
		std::optional<NifXf> world = nodes[i].local;
		size_t steps = 0;
		int32_t cur = nodes[i].parent;
		while (cur >= 0 && static_cast<size_t>(cur) < count) {
			if (++steps > count) {
				world = std::nullopt;
				break;
			}
			world = nodes[static_cast<size_t>(cur)].local.compose(*world);
			cur = nodes[static_cast<size_t>(cur)].parent;
		}
		auto it = r_worlds.find(nodes[i].name);
		if (it == r_worlds.end()) {
			r_worlds.emplace(nodes[i].name, world);
		} else {
			r_duplicates.insert(nodes[i].name);
			it->second = std::nullopt;
		}
	}
}

struct DrawnShapeRef {
	size_t shape_idx = 0;
	size_t vcount = 0;
	std::string name;
};

struct SkinBoneRead {
	std::vector<std::string> names;
	std::vector<NifXf> raw_binds;
	std::vector<std::optional<NifXf>> b2g;
	int first = -1;
};

void read_skin_bones(
		const RadicleAbi &p_abi,
		const radicle_nif *p_nif,
		size_t p_shape_idx,
		size_t p_bone_count,
		const std::unordered_map<std::string, std::optional<NifXf>> &p_worlds,
		SkinBoneRead &r_bones) {
	r_bones.names.resize(p_bone_count);
	r_bones.raw_binds.resize(p_bone_count);
	r_bones.b2g.resize(p_bone_count);
	for (size_t b = 0; b < p_bone_count; b++) {
		uint8_t *bn = nullptr;
		size_t bns = 0;
		if (p_abi.fn_nif_shape_bone_name(p_nif, p_shape_idx, b, &bn, &bns) == RADICLE_STATUS_OK) {
			r_bones.names[b] = take_bytes_string(p_abi, bn, bns);
		}
		float center[3] = {}, radius = 0.0f, rot[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, trans[3] = {}, scale = 1.0f;
		p_abi.fn_nif_shape_bone_transform(p_nif, p_shape_idx, b, center, &radius, rot, trans, &scale);
		r_bones.raw_binds[b] = NifXf::from_floats(rot, trans, scale);
		auto it = p_worlds.find(r_bones.names[b]);
		if (it != p_worlds.end() && it->second.has_value()) {
			r_bones.b2g[b] = it->second;
			if (r_bones.first < 0) {
				r_bones.first = static_cast<int>(b);
			}
		}
	}
}

bool read_skin_rest_shape(
		const RadicleAbi &p_abi,
		const radicle_nif *p_nif,
		const DrawnShapeRef &p_shape,
		const std::unordered_map<std::string, std::optional<NifXf>> &p_worlds,
		const std::unordered_set<std::string> &p_duplicates,
		SkinRestShapeData &r_out) {
	const size_t shape_idx = p_shape.shape_idx;
	const size_t vcount = p_shape.vcount;
	size_t bone_count = 0;
	if (p_abi.fn_nif_shape_bone_count(p_nif, shape_idx, &bone_count) != RADICLE_STATUS_OK || bone_count == 0) {
		return false;
	}
	float *w_ptr = nullptr;
	size_t w_cnt = 0;
	if (p_abi.fn_nif_shape_weights(p_nif, shape_idx, &w_ptr, &w_cnt) != RADICLE_STATUS_OK) {
		return false;
	}
	RadicleFloatsGuard w_guard(&p_abi, w_ptr);
	uint8_t *bi_ptr = nullptr;
	size_t bi_cnt = 0;
	if (w_cnt != vcount * 4 || p_abi.fn_nif_shape_bone_indices(p_nif, shape_idx, &bi_ptr, &bi_cnt) != RADICLE_STATUS_OK) {
		return false;
	}
	RadicleBytesGuard bi_guard(&p_abi, bi_ptr);
	if (bi_cnt != vcount * 4) {
		return false;
	}

	SkinBoneRead bones;
	read_skin_bones(p_abi, p_nif, shape_idx, bone_count, p_worlds, bones);
	const int first = bones.first;

	r_out.name = p_shape.name;
	r_out.weights.assign(w_ptr, w_ptr + w_cnt);
	r_out.indices.resize(bi_cnt);
	for (size_t k = 0; k < bi_cnt; k++) {
		r_out.indices[k] = static_cast<int32_t>(bi_ptr[k]);
	}
	const size_t reach = first < 0 ? bone_count : static_cast<size_t>(first) + 1;
	bool ambig = false;
	for (size_t b = 0; b < reach; b++) {
		ambig |= (p_duplicates.find(bones.names[b]) != p_duplicates.end());
	}
	r_out.bone_to_global = ambig ? std::vector<std::optional<NifXf>>(bone_count, std::nullopt) : std::move(bones.b2g);
	r_out.skin_to_bone.resize(bone_count);
	if (ambig || first < 0) {
		for (size_t b = 0; b < bone_count; b++) {
			r_out.skin_to_bone[b] = bones.raw_binds[b];
		}
	} else {
		const NifXf inv = r_out.bone_to_global[static_cast<size_t>(first)]->compose(bones.raw_binds[static_cast<size_t>(first)]).inverse();
		for (size_t b = 0; b < bone_count; b++) {
			r_out.skin_to_bone[b] = bones.raw_binds[b].compose(inv);
		}
	}
	return true;
}

void unpack_part_tangents_to_nif(
		const radicle_mesh_part &p_part,
		std::vector<float> &r_nif_tangs,
		std::vector<float> &r_nif_bitangs) {
	if (p_part.normals == nullptr || p_part.tangents == nullptr) {
		return;
	}
	std::vector<float> t_eng(p_part.vertex_count * 3), b_eng(p_part.vertex_count * 3);
	for (size_t v = 0; v < p_part.vertex_count; v++) {
		const float tx = p_part.tangents[v * 4 + 0], ty = p_part.tangents[v * 4 + 1], tz = p_part.tangents[v * 4 + 2], w = p_part.tangents[v * 4 + 3];
		const float nx = p_part.normals[v * 3 + 0], ny = p_part.normals[v * 3 + 1], nz = p_part.normals[v * 3 + 2];
		t_eng[v * 3 + 0] = tx;
		t_eng[v * 3 + 1] = ty;
		t_eng[v * 3 + 2] = tz;
		b_eng[v * 3 + 0] = w * (ny * tz - nz * ty);
		b_eng[v * 3 + 1] = w * (nz * tx - nx * tz);
		b_eng[v * 3 + 2] = w * (nx * ty - ny * tx);
	}
	nif_frame_from_engine(t_eng.data(), t_eng.size(), 1.0f, r_nif_tangs);
	nif_frame_from_engine(b_eng.data(), b_eng.size(), 1.0f, r_nif_bitangs);
}

void repack_posed_tangents(
		size_t p_vcount,
		const std::vector<float> &p_normals,
		const std::vector<float> &p_nif_tangs,
		const std::vector<float> &p_nif_bitangs,
		std::vector<float> &r_tangents) {
	if (p_normals.empty() || p_nif_tangs.empty() || p_nif_bitangs.empty()) {
		return;
	}
	std::vector<float> t_eng, b_eng;
	engine_frame_from_nif(p_nif_tangs.data(), p_nif_tangs.size(), 1.0f, t_eng);
	engine_frame_from_nif(p_nif_bitangs.data(), p_nif_bitangs.size(), 1.0f, b_eng);
	r_tangents.resize(p_vcount * 4);
	for (size_t v = 0; v < p_vcount; v++) {
		const Vector3 n = Vector3(p_normals[v * 3 + 0], p_normals[v * 3 + 1], p_normals[v * 3 + 2]).normalized();
		const Vector3 t(t_eng[v * 3 + 0], t_eng[v * 3 + 1], t_eng[v * 3 + 2]);
		const Vector3 b(b_eng[v * 3 + 0], b_eng[v * 3 + 1], b_eng[v * 3 + 2]);
		Vector3 tg;
		float sign = 1.0f;
		fo4_tangent_from_nif(n, t, b, true, tg, sign);
		r_tangents[v * 4 + 0] = static_cast<float>(tg.x);
		r_tangents[v * 4 + 1] = static_cast<float>(tg.y);
		r_tangents[v * 4 + 2] = static_cast<float>(tg.z);
		r_tangents[v * 4 + 3] = sign;
	}
}

void collect_drawn_shapes(const RadicleAbi &p_abi, const radicle_nif *p_nif, size_t p_shape_count, std::vector<DrawnShapeRef> &r_drawn) {
	for (size_t s = 0; s < p_shape_count; s++) {
		size_t vc = 0;
		if (p_abi.fn_nif_shape_vertex_count(p_nif, s, &vc) != RADICLE_STATUS_OK || vc == 0) {
			continue;
		}
		uint16_t *tris = nullptr;
		size_t tcnt = 0;
		if (p_abi.fn_nif_shape_triangles(p_nif, s, &tris, &tcnt) != RADICLE_STATUS_OK) {
			continue;
		}
		RadicleU16Guard t_guard(&p_abi, tris);
		if (tcnt == 0) {
			continue;
		}
		uint8_t *sn = nullptr;
		size_t sns = 0;
		std::string sname = (p_abi.fn_nif_shape_name(p_nif, s, &sn, &sns) == RADICLE_STATUS_OK)
				? take_bytes_string(p_abi, sn, sns)
				: std::string();
		r_drawn.push_back({ s, vc, std::move(sname) });
	}
}

} // namespace

void apply_skin_rest_pose_for_nif(
		const RadicleAbi &p_abi,
		const radicle_nif *p_nif,
		const radicle_mesh *p_mesh,
		float p_units_per_metre,
		std::vector<PosedPartBuffers> &r_posed,
		SkinRestSummary &r_summary) {
	r_posed.resize(p_mesh->part_count);
	bool any_skinned = false;
	for (size_t i = 0; i < p_mesh->part_count; i++) {
		any_skinned |= (p_mesh->parts[i].skin != nullptr);
	}
	if (!any_skinned) {
		return;
	}

	std::unordered_map<std::string, std::optional<NifXf>> worlds;
	std::unordered_set<std::string> duplicates;
	read_nif_node_worlds(p_abi, p_nif, worlds, duplicates);

	size_t shape_count = 0;
	if (p_abi.fn_nif_shape_count(p_nif, &shape_count) != RADICLE_STATUS_OK) {
		r_summary.complete = false;
		return;
	}
	std::vector<DrawnShapeRef> drawn;
	collect_drawn_shapes(p_abi, p_nif, shape_count, drawn);

	const float inv_scale = 1.0f / p_units_per_metre;
	for (size_t i = 0; i < p_mesh->part_count; i++) {
		const radicle_mesh_part &part = p_mesh->parts[i];
		if (part.skin == nullptr) {
			continue;
		}
		const char *pname = part.name != nullptr ? part.name : "";
		SkinRestShapeData skin_data;
		if (i >= drawn.size() || drawn[i].name != pname ||
				!read_skin_rest_shape(p_abi, p_nif, drawn[i], worlds, duplicates, skin_data)) {
			r_summary.complete = false;
			continue;
		}
		std::vector<float> nif_verts, nif_norms, nif_tangs, nif_bitangs;
		nif_frame_from_engine(part.positions, part.vertex_count * 3, p_units_per_metre, nif_verts);
		if (part.normals != nullptr) {
			nif_frame_from_engine(part.normals, part.vertex_count * 3, 1.0f, nif_norms);
		}
		unpack_part_tangents_to_nif(part, nif_tangs, nif_bitangs);

		const SkinRestResult sr = pose_skin_rest_shape(
				skin_data, nif_verts,
				nif_norms.empty() ? nullptr : nif_norms.data(),
				nif_tangs.empty() ? nullptr : nif_tangs.data(),
				nif_bitangs.empty() ? nullptr : nif_bitangs.data());
		r_summary.skinned_shapes++;
		r_summary.complete &= sr.verified;
		if (sr.vertices_changed == 0) {
			continue;
		}
		r_summary.changed = true;
		r_summary.vertices_moved += sr.vertices_moved;

		PosedPartBuffers &dst = r_posed[i];
		dst.posed = true;
		engine_frame_from_nif(nif_verts.data(), nif_verts.size(), inv_scale, dst.positions);
		if (!nif_norms.empty()) {
			engine_frame_from_nif(nif_norms.data(), nif_norms.size(), 1.0f, dst.normals);
		}
		repack_posed_tangents(part.vertex_count, dst.normals, nif_tangs, nif_bitangs, dst.tangents);
	}
}

} // namespace GardenBaker
