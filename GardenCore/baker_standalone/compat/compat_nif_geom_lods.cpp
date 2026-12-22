/**************************************************************************/
/*  compat_nif_geom_lods.cpp                                              */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/**************************************************************************/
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

#include "scene/resources/3d/importer_mesh.h"

#include "core/math/math_defs.h"
#include "core/math/math_funcs.h"
#include "scene/resources/surface_tool.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace {

struct Vec3Key {
	uint32_t x = 0;
	uint32_t y = 0;
	uint32_t z = 0;

	bool operator==(const Vec3Key &p_o) const {
		return x == p_o.x && y == p_o.y && z == p_o.z;
	}
};

struct Vec3KeyHash {
	size_t operator()(const Vec3Key &p_k) const noexcept {
		size_t h = 14695981039346656037ULL;
		h ^= static_cast<size_t>(p_k.x) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
		h ^= static_cast<size_t>(p_k.y) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
		h ^= static_cast<size_t>(p_k.z) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
		return h;
	}
};

uint32_t pos_bits(double p_v) {
	const float f = static_cast<float>(p_v);
	uint32_t bits = 0;
	std::memcpy(&bits, &f, sizeof(bits));
	return bits == 0x80000000u ? 0u : bits;
}

Vec3Key make_pos_key(const Vector3 &p_v) {
	return { pos_bits(p_v.x), pos_bits(p_v.y), pos_bits(p_v.z) };
}

bool color_approx_eq(const Color &p_a, const Color &p_b) {
	return Math::is_equal_approx(p_a.r, p_b.r) &&
			Math::is_equal_approx(p_a.g, p_b.g) &&
			Math::is_equal_approx(p_a.b, p_b.b) &&
			Math::is_equal_approx(p_a.a, p_b.a);
}

struct MergeInput {
	PackedVector3Array vertices;
	PackedVector3Array normals;
	PackedFloat32Array tangents;
	PackedVector2Array uvs;
	PackedVector2Array uv2s;
	PackedColorArray colors;
	PackedInt32Array indices;
	float normal_dot_threshold = 0.5f;
};

struct MergedMesh {
	std::vector<float> positions;
	std::vector<float> attribs;
	std::vector<unsigned int> indices;
	std::vector<int32_t> inverse_remap;
	float attrib_weights[6] = { 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f };
	size_t vertex_count = 0;
};

bool verts_match(const MergeInput &p_in, int64_t p_a, int64_t p_b) {
	if (!p_in.uvs.is_empty() && (p_in.uvs[p_a] - p_in.uvs[p_b]).length_squared() >= CMP_EPSILON2) {
		return false;
	}
	if (!p_in.uv2s.is_empty() && (p_in.uv2s[p_a] - p_in.uv2s[p_b]).length_squared() >= CMP_EPSILON2) {
		return false;
	}
	if (!p_in.tangents.is_empty() && (p_in.tangents[p_a * 4 + 3] < 0.0f) != (p_in.tangents[p_b * 4 + 3] < 0.0f)) {
		return false;
	}
	if (p_in.normals[p_a].dot(p_in.normals[p_b]) <= p_in.normal_dot_threshold) {
		return false;
	}
	return p_in.colors.is_empty() || color_approx_eq(p_in.colors[p_a], p_in.colors[p_b]);
}

void fill_missing_normals(MergeInput &r_in) {
	const int64_t vc = r_in.vertices.size();
	if (r_in.normals.size() == vc) {
		return;
	}
	r_in.normals.resize(vc);
	for (int64_t i = 0; i < vc; i++) {
		r_in.normals.write[i] = Vector3();
	}
	for (int64_t i = 0; i + 2 < r_in.indices.size(); i += 3) {
		const int32_t i0 = r_in.indices[i + 0];
		const int32_t i1 = r_in.indices[i + 1];
		const int32_t i2 = r_in.indices[i + 2];
		if (i0 < 0 || i1 < 0 || i2 < 0 || i0 >= vc || i1 >= vc || i2 >= vc) {
			continue;
		}
		const Vector3 n = (r_in.vertices[i0] - r_in.vertices[i2]).cross(r_in.vertices[i0] - r_in.vertices[i1]);
		r_in.normals.write[i0] += n;
		r_in.normals.write[i1] += n;
		r_in.normals.write[i2] += n;
	}
	for (int64_t i = 0; i < vc; i++) {
		r_in.normals.write[i] = r_in.normals[i].normalized();
	}
}

void merge_surface_vertices(const MergeInput &p_in, MergedMesh &r_out) {
	const int64_t vc = p_in.vertices.size();
	std::unordered_map<Vec3Key, std::vector<std::pair<int32_t, int64_t>>, Vec3KeyHash> buckets;
	std::vector<int32_t> remap(static_cast<size_t>(vc), 0);
	std::vector<Vector3> merged_normals;
	std::vector<int32_t> merged_counts;

	for (int64_t j = 0; j < vc; j++) {
		auto &close = buckets[make_pos_key(p_in.vertices[j])];
		int32_t found = -1;
		for (const auto &entry : close) {
			if (verts_match(p_in, j, entry.second)) {
				found = entry.first;
				break;
			}
		}
		if (found >= 0) {
			remap[static_cast<size_t>(j)] = found;
			merged_normals[static_cast<size_t>(found)] += p_in.normals[j];
			merged_counts[static_cast<size_t>(found)]++;
			continue;
		}
		const int32_t id = static_cast<int32_t>(r_out.inverse_remap.size());
		close.push_back({ id, j });
		remap[static_cast<size_t>(j)] = id;
		r_out.inverse_remap.push_back(static_cast<int32_t>(j));
		merged_normals.push_back(p_in.normals[j]);
		merged_counts.push_back(1);
		const Vector3 &v = p_in.vertices[j];
		r_out.positions.push_back(static_cast<float>(v.x));
		r_out.positions.push_back(static_cast<float>(v.y));
		r_out.positions.push_back(static_cast<float>(v.z));
	}

	r_out.vertex_count = r_out.inverse_remap.size();
	const bool has_colors = !p_in.colors.is_empty();
	if (has_colors) {
		r_out.attrib_weights[3] = 1.0f;
		r_out.attrib_weights[4] = 1.0f;
		r_out.attrib_weights[5] = 1.0f;
	}
	r_out.attribs.assign(r_out.vertex_count * 6u, 0.0f);
	for (size_t j = 0; j < r_out.vertex_count; j++) {
		const Vector3 n = merged_normals[j] / static_cast<real_t>(merged_counts[j]);
		r_out.attribs[j * 6u + 0u] = static_cast<float>(n.x);
		r_out.attribs[j * 6u + 1u] = static_cast<float>(n.y);
		r_out.attribs[j * 6u + 2u] = static_cast<float>(n.z);
		if (has_colors) {
			const Color &c = p_in.colors[r_out.inverse_remap[j]];
			r_out.attribs[j * 6u + 3u] = c.r;
			r_out.attribs[j * 6u + 4u] = c.g;
			r_out.attribs[j * 6u + 5u] = c.b;
		}
	}

	r_out.indices.resize(static_cast<size_t>(p_in.indices.size()));
	for (int64_t j = 0; j < p_in.indices.size(); j++) {
		r_out.indices[static_cast<size_t>(j)] = static_cast<unsigned int>(remap[static_cast<size_t>(p_in.indices[j])]);
	}
}

bool valid_indices(const PackedInt32Array &p_indices, int64_t p_vc) {
	if (p_indices.is_empty() || (p_indices.size() % 3) != 0) {
		return false;
	}
	for (int64_t i = 0; i < p_indices.size(); i++) {
		if (p_indices[i] < 0 || p_indices[i] >= p_vc) {
			return false;
		}
	}
	return true;
}

void build_lod_chain(const MergedMesh &p_merged, std::vector<ImporterMesh::SurfaceLod> &r_lods) {
	constexpr float kMaxMeshError = 1.0f;
	constexpr size_t kMinTargetIndices = 12u;
	const float scale = SurfaceTool::simplify_scale_func(p_merged.positions.data(), p_merged.vertex_count, sizeof(float) * 3);
	std::vector<unsigned int> current = p_merged.indices;
	float current_error = 0.0f;
	bool allow_prune = true;

	while (current.size() > kMinTargetIndices * 2u) {
		const size_t prev_count = current.size();
		const size_t target = std::max(((prev_count / 3u) / 2u) * 3u, kMinTargetIndices);
		std::vector<unsigned int> next(prev_count);
		unsigned int opts = SurfaceTool::SIMPLIFY_SPARSE | SurfaceTool::SIMPLIFY_LOCK_BORDER;
		if (allow_prune) {
			opts |= SurfaceTool::SIMPLIFY_PRUNE;
		}
		float step_error = 0.0f;
		const size_t new_count = SurfaceTool::simplify_with_attrib_func(
				next.data(), current.data(), prev_count,
				p_merged.positions.data(), p_merged.vertex_count, sizeof(float) * 3,
				p_merged.attribs.data(), sizeof(float) * 6,
				p_merged.attrib_weights, 6u, nullptr,
				target, kMaxMeshError, opts, &step_error);
		if (new_count == 0 && allow_prune) {
			allow_prune = false;
			continue;
		}
		current_error = std::max(current_error * 1.5f, step_error);
		next.resize(new_count);
		current = next;
		if (new_count == 0 || static_cast<float>(new_count) >= static_cast<float>(prev_count) * 0.75f || current_error > kMaxMeshError) {
			break;
		}
		ImporterMesh::SurfaceLod lod;
		lod.distance = std::max(current_error * scale, static_cast<float>(CMP_EPSILON2));
		lod.indices.resize(static_cast<int64_t>(new_count));
		for (size_t i = 0; i < new_count; i++) {
			lod.indices.write[static_cast<int64_t>(i)] = p_merged.inverse_remap[static_cast<size_t>(next[i])];
		}
		r_lods.push_back(std::move(lod));
	}

	std::sort(r_lods.begin(), r_lods.end(), [](const ImporterMesh::SurfaceLod &p_a, const ImporterMesh::SurfaceLod &p_b) {
		return p_a.distance < p_b.distance;
	});
}

} // namespace

void ImporterMesh::add_surface(Mesh::PrimitiveType p_primitive, const Array &p_arrays) {
	Surface s;
	s.primitive = p_primitive;
	s.arrays = p_arrays;
	surfaces.push_back(std::move(s));
}

void ImporterMesh::generate_lods(float p_normal_merge_angle, const Array &p_skin_pose_transform_array) {
	(void)p_skin_pose_transform_array;
	garden_baker_install_real_nif_geom();
	if (SurfaceTool::simplify_scale_func == nullptr || SurfaceTool::simplify_with_attrib_func == nullptr) {
		return;
	}
	for (Surface &surf : surfaces) {
		surf.lods.clear();
		if (surf.primitive != Mesh::PRIMITIVE_TRIANGLES || surf.arrays.size() < Mesh::ARRAY_MAX) {
			continue;
		}
		MergeInput in;
		in.vertices = surf.arrays[Mesh::ARRAY_VERTEX];
		in.normals = surf.arrays[Mesh::ARRAY_NORMAL];
		in.tangents = surf.arrays[Mesh::ARRAY_TANGENT];
		in.uvs = surf.arrays[Mesh::ARRAY_TEX_UV];
		in.uv2s = surf.arrays[Mesh::ARRAY_TEX_UV2];
		in.colors = surf.arrays[Mesh::ARRAY_COLOR];
		in.indices = surf.arrays[Mesh::ARRAY_INDEX];
		in.normal_dot_threshold = static_cast<float>(Math::cos(static_cast<double>(p_normal_merge_angle) * (Math::PI / 180.0)));
		if (in.vertices.is_empty() || !valid_indices(in.indices, in.vertices.size())) {
			continue;
		}
		fill_missing_normals(in);
		MergedMesh merged;
		merge_surface_vertices(in, merged);
		build_lod_chain(merged, surf.lods);
	}
}

int ImporterMesh::get_surface_lod_count(int p_surface) const {
	if (p_surface < 0 || static_cast<size_t>(p_surface) >= surfaces.size()) {
		return 0;
	}
	return static_cast<int>(surfaces[static_cast<size_t>(p_surface)].lods.size());
}

float ImporterMesh::get_surface_lod_size(int p_surface, int p_lod) const {
	if (p_surface < 0 || static_cast<size_t>(p_surface) >= surfaces.size()) {
		return 0.0f;
	}
	const auto &lods = surfaces[static_cast<size_t>(p_surface)].lods;
	if (p_lod < 0 || static_cast<size_t>(p_lod) >= lods.size()) {
		return 0.0f;
	}
	return lods[static_cast<size_t>(p_lod)].distance;
}

PackedInt32Array ImporterMesh::get_surface_lod_indices(int p_surface, int p_lod) const {
	if (p_surface < 0 || static_cast<size_t>(p_surface) >= surfaces.size()) {
		return PackedInt32Array();
	}
	const auto &lods = surfaces[static_cast<size_t>(p_surface)].lods;
	if (p_lod < 0 || static_cast<size_t>(p_lod) >= lods.size()) {
		return PackedInt32Array();
	}
	return lods[static_cast<size_t>(p_lod)].indices;
}
