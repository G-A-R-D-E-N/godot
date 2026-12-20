/**************************************************************************/
/*  baker_nif_geom.h                                                      */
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

#include "baker_mesh_packer.h"

#include "core/os/memory.h"
#include "core/variant/array.h"
#include "scene/resources/3d/importer_mesh.h"
#include "scene/resources/mesh.h"
#include "scene/resources/surface_tool.h"

#include <cmath>
#include <utility>
#include <vector>

extern bool (*array_mesh_lightmap_unwrap_callback)(float p_texel_size, const float *p_vertices, const float *p_normals, int p_vertex_count, const int *p_indices, int p_index_count, const uint8_t *p_cache_data, bool *r_use_cache, uint8_t **r_mesh_cache, int *r_mesh_cache_size, float **r_uv, int **r_vertex, int *r_vertex_count, int **r_index, int *r_index_count, int *r_size_hint_x, int *r_size_hint_y);

namespace GardenBaker {

namespace nif_conv_detail {

constexpr float NIF_LOD_NORMAL_MERGE_ANGLE = 60.0f;
constexpr int NIF_UNWRAP_MAX_VERTS = 20000;
constexpr float NIF_UNWRAP_MIN_DIAGONAL = 0.0001f;

inline bool nif_geometry_passes_supported() {
	return array_mesh_lightmap_unwrap_callback != nullptr && SurfaceTool::simplify_scale_func != nullptr && SurfaceTool::simplify_with_attrib_func != nullptr;
}

inline Array nif_surface_arrays(const MeshSurfaceSpec &p_surf) {
	Array a;
	a.resize(Mesh::ARRAY_MAX);
	a[Mesh::ARRAY_VERTEX] = p_surf.vertices;
	if (!p_surf.normals.is_empty()) {
		a[Mesh::ARRAY_NORMAL] = p_surf.normals;
	}
	if (!p_surf.tangents.is_empty()) {
		a[Mesh::ARRAY_TANGENT] = p_surf.tangents;
	}
	if (!p_surf.colors.is_empty()) {
		a[Mesh::ARRAY_COLOR] = p_surf.colors;
	}
	if (!p_surf.uvs.is_empty()) {
		a[Mesh::ARRAY_TEX_UV] = p_surf.uvs;
	}
	if (!p_surf.uv2s.is_empty()) {
		a[Mesh::ARRAY_TEX_UV2] = p_surf.uv2s;
	}
	if (!p_surf.indices.is_empty()) {
		a[Mesh::ARRAY_INDEX] = p_surf.indices;
	}
	return a;
}

inline void nif_generate_surface_lods(MeshSurfaceSpec &r_surf) {
	if (r_surf.primitive != Mesh::PRIMITIVE_TRIANGLES || r_surf.indices.is_empty() || r_surf.vertices.is_empty()) {
		return;
	}
	Ref<ImporterMesh> importer;
	importer.instantiate();
	importer->add_surface(Mesh::PRIMITIVE_TRIANGLES, nif_surface_arrays(r_surf));
	importer->generate_lods(NIF_LOD_NORMAL_MERGE_ANGLE, Array());
	r_surf.lods.clear();
	for (int i = 0; i < importer->get_surface_lod_count(0); i++) {
		MeshLodSpec lod;
		lod.edge_length = importer->get_surface_lod_size(0, i);
		lod.indices = importer->get_surface_lod_indices(0, i);
		r_surf.lods.push_back(std::move(lod));
	}
}

struct NifUnwrapBuffers {
	float *uv = nullptr;
	int *vertex = nullptr;
	int *index = nullptr;
	~NifUnwrapBuffers() {
		if (uv != nullptr) {
			memfree(uv);
		}
		if (vertex != nullptr) {
			memfree(vertex);
		}
		if (index != nullptr) {
			memfree(index);
		}
	}
};

struct NifUnwrapInput {
	std::vector<float> vertices;
	std::vector<float> normals;
	std::vector<int> indices;
	std::vector<std::pair<int, int>> uv_indices;
};

inline bool nif_collect_surface_input(const MeshSurfaceSpec &s, int p_surface, NifUnwrapInput &r_in) {
	constexpr float eps = 1.19209290e-7F;
	const int vc = s.vertices.size();
	if (s.primitive != Mesh::PRIMITIVE_TRIANGLES || s.normals.size() != vc || !s.bones.is_empty()) {
		return false;
	}
	const int vertex_ofs = static_cast<int>(r_in.vertices.size() / 3);
	for (int j = 0; j < vc; j++) {
		const Vector3 &v = s.vertices[j];
		const Vector3 n = s.normals[j].normalized();
		r_in.vertices.insert(r_in.vertices.end(), { float(v.x), float(v.y), float(v.z) });
		r_in.normals.insert(r_in.normals.end(), { float(n.x), float(n.y), float(n.z) });
		r_in.uv_indices.push_back({ p_surface, j });
	}
	const int ic = s.indices.is_empty() ? vc / 3 * 3 : s.indices.size();
	for (int j = 0; j < ic / 3; j++) {
		int t[3];
		for (int k = 0; k < 3; k++) {
			t[k] = s.indices.is_empty() ? j * 3 + k : s.indices[j * 3 + k];
			if (t[k] < 0 || t[k] >= vc) {
				return false;
			}
		}
		const Vector3 &p0 = s.vertices[t[0]];
		const Vector3 &p1 = s.vertices[t[1]];
		const Vector3 &p2 = s.vertices[t[2]];
		if ((p0 - p1).length_squared() < eps || (p1 - p2).length_squared() < eps || (p2 - p0).length_squared() < eps) {
			continue;
		}
		r_in.indices.push_back(vertex_ofs + t[0]);
		r_in.indices.push_back(vertex_ofs + t[1]);
		r_in.indices.push_back(vertex_ofs + t[2]);
	}
	return true;
}

inline bool nif_collect_unwrap_input(const std::vector<MeshSurfaceSpec> &p_surfaces, NifUnwrapInput &r_in) {
	for (size_t i = 0; i < p_surfaces.size(); i++) {
		if (!nif_collect_surface_input(p_surfaces[i], int(i), r_in)) {
			return false;
		}
	}
	return true;
}

inline int nif_unwrap_triangle_surface(const NifUnwrapInput &p_in, const NifUnwrapBuffers &p_out, int p_vertex_count, int p_tri) {
	int surface = -1;
	for (int k = 0; k < 3; k++) {
		const int gi = p_out.index[p_tri + k];
		if (gi < 0 || gi >= p_vertex_count || p_out.vertex[gi] < 0 || p_out.vertex[gi] >= static_cast<int>(p_in.uv_indices.size())) {
			return -1;
		}
		const int s = p_in.uv_indices[p_out.vertex[gi]].first;
		if (surface >= 0 && s != surface) {
			return -1;
		}
		surface = s;
	}
	return surface;
}

inline void nif_emit_unwrapped_vertex(const MeshSurfaceSpec &p_src, SurfaceTool &r_st, int p_vi, float p_u, float p_v) {
	if (!p_src.colors.is_empty()) {
		r_st.set_color(p_src.colors[p_vi]);
	}
	if (!p_src.uvs.is_empty()) {
		r_st.set_uv(p_src.uvs[p_vi]);
	}
	r_st.set_normal(p_src.normals[p_vi]);
	if (!p_src.tangents.is_empty()) {
		r_st.set_tangent(Plane(p_src.tangents[p_vi * 4 + 0], p_src.tangents[p_vi * 4 + 1], p_src.tangents[p_vi * 4 + 2], p_src.tangents[p_vi * 4 + 3]));
	}
	r_st.set_uv2(Vector2(p_u, p_v));
	r_st.add_vertex(p_src.vertices[p_vi]);
}

inline bool nif_emit_unwrapped_surfaces(const std::vector<MeshSurfaceSpec> &p_surfaces, const NifUnwrapInput &p_in, const NifUnwrapBuffers &p_out, int p_vertex_count, int p_index_count, std::vector<Ref<SurfaceTool>> &r_tools) {
	for (Ref<SurfaceTool> &st : r_tools) {
		st.instantiate();
		st->begin(Mesh::PRIMITIVE_TRIANGLES);
	}
	for (int i = 0; i + 2 < p_index_count; i += 3) {
		const int surface = nif_unwrap_triangle_surface(p_in, p_out, p_vertex_count, i);
		if (surface < 0) {
			return false;
		}
		for (int k = 0; k < 3; k++) {
			const int gi = p_out.index[i + k];
			nif_emit_unwrapped_vertex(p_surfaces[surface], *r_tools[surface].ptr(), p_in.uv_indices[p_out.vertex[gi]].second, p_out.uv[gi * 2 + 0], p_out.uv[gi * 2 + 1]);
		}
	}
	return true;
}

inline void nif_rebuild_surface_spec(const MeshSurfaceSpec &p_src, SurfaceTool &r_st, MeshSurfaceSpec &r_dst) {
	r_st.index();
	const Array a = r_st.commit_to_arrays();
	r_dst.primitive = p_src.primitive;
	r_dst.material_index = p_src.material_index;
	r_dst.name = p_src.name;
	r_dst.vertices = a[Mesh::ARRAY_VERTEX];
	r_dst.normals = a[Mesh::ARRAY_NORMAL];
	if (!p_src.tangents.is_empty()) {
		r_dst.tangents = a[Mesh::ARRAY_TANGENT];
	}
	if (!p_src.colors.is_empty()) {
		r_dst.colors = a[Mesh::ARRAY_COLOR];
	}
	if (!p_src.uvs.is_empty()) {
		r_dst.uvs = a[Mesh::ARRAY_TEX_UV];
	}
	r_dst.uv2s = a[Mesh::ARRAY_TEX_UV2];
	r_dst.indices = a[Mesh::ARRAY_INDEX];
}

// Ports ArrayMesh::lightmap_unwrap_cached (identity base transform, no cache) onto MeshSurfaceSpec.
inline bool nif_unwrap_surfaces(std::vector<MeshSurfaceSpec> &r_surfaces, float p_texel_size, Vector2i &r_hint) {
	if (array_mesh_lightmap_unwrap_callback == nullptr || !(p_texel_size > 0.0f)) {
		return false;
	}
	NifUnwrapInput in;
	if (!nif_collect_unwrap_input(r_surfaces, in)) {
		return false;
	}

	bool use_cache = false;
	uint8_t *gen_cache = nullptr;
	int gen_cache_size = 0;
	NifUnwrapBuffers out;
	int gen_vertex_count = 0;
	int gen_index_count = 0;
	int size_x = 0;
	int size_y = 0;
	const bool ok = array_mesh_lightmap_unwrap_callback(p_texel_size, in.vertices.data(), in.normals.data(), static_cast<int>(in.vertices.size() / 3), in.indices.data(), static_cast<int>(in.indices.size()), nullptr, &use_cache, &gen_cache, &gen_cache_size, &out.uv, &out.vertex, &gen_vertex_count, &out.index, &gen_index_count, &size_x, &size_y);
	if (gen_cache != nullptr) {
		memfree(gen_cache);
	}
	if (!ok) {
		return false;
	}

	std::vector<Ref<SurfaceTool>> tools(r_surfaces.size());
	if (!nif_emit_unwrapped_surfaces(r_surfaces, in, out, gen_vertex_count, gen_index_count, tools)) {
		return false;
	}

	std::vector<MeshSurfaceSpec> result;
	for (size_t i = 0; i < tools.size(); i++) {
		if (tools[i]->get_vertex_array().is_empty()) {
			continue;
		}
		MeshSurfaceSpec dst;
		nif_rebuild_surface_spec(r_surfaces[i], *tools[i].ptr(), dst);
		result.push_back(std::move(dst));
	}
	r_surfaces = std::move(result);
	r_hint = Vector2i(size_x, size_y);
	return true;
}

inline bool nif_unwrap_applies(bool p_wanted, bool p_finite, bool p_have_bbox, const Vector3 &p_bmin, const Vector3 &p_bmax, int64_t p_total_verts) {
	return p_wanted && p_finite && p_have_bbox && (p_bmax - p_bmin).length() > NIF_UNWRAP_MIN_DIAGONAL && p_total_verts <= NIF_UNWRAP_MAX_VERTS;
}

} // namespace nif_conv_detail

} // namespace GardenBaker
