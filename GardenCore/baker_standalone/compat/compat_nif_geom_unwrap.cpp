/**************************************************************************/
/*  compat_nif_geom_unwrap.cpp                                            */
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

#include "scene/resources/surface_tool.h"

#include "core/os/memory.h"

#include <meshoptimizer.h>
#include <xatlas.h>

#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

extern bool (*array_mesh_lightmap_unwrap_callback)(
		float p_texel_size,
		const float *p_vertices,
		const float *p_normals,
		int p_vertex_count,
		const int *p_indices,
		int p_index_count,
		const uint8_t *p_cache_data,
		bool *r_use_cache,
		uint8_t **r_mesh_cache,
		int *r_mesh_cache_size,
		float **r_uv,
		int **r_vertex,
		int *r_vertex_count,
		int **r_index,
		int *r_index_count,
		int *r_size_hint_x,
		int *r_size_hint_y);

namespace {

uint32_t f32_bits(float p_v) {
	uint32_t bits = 0;
	std::memcpy(&bits, &p_v, sizeof(bits));
	return bits == 0x80000000u ? 0u : bits;
}

void hash_mix(size_t &r_h, uint32_t p_v) {
	r_h ^= static_cast<size_t>(p_v) + 0x9e3779b97f4a7c15ULL + (r_h << 6) + (r_h >> 2);
}

struct VertexKey {
	uint32_t data[18] = {};
	uint32_t flags = 0;

	bool operator==(const VertexKey &p_o) const {
		return flags == p_o.flags && std::memcmp(data, p_o.data, sizeof(data)) == 0;
	}
};

struct VertexKeyHash {
	size_t operator()(const VertexKey &p_k) const noexcept {
		size_t h = 14695981039346656037ULL;
		hash_mix(h, p_k.flags);
		for (uint32_t v : p_k.data) {
			hash_mix(h, v);
		}
		return h;
	}
};

VertexKey make_vertex_key(const SurfaceTool::Vertex &p_v) {
	VertexKey k;
	k.data[0] = f32_bits(static_cast<float>(p_v.vertex.x));
	k.data[1] = f32_bits(static_cast<float>(p_v.vertex.y));
	k.data[2] = f32_bits(static_cast<float>(p_v.vertex.z));
	if (p_v.has_normal) {
		k.flags |= 1u;
		k.data[3] = f32_bits(static_cast<float>(p_v.normal.x));
		k.data[4] = f32_bits(static_cast<float>(p_v.normal.y));
		k.data[5] = f32_bits(static_cast<float>(p_v.normal.z));
	}
	if (p_v.has_tangent) {
		k.flags |= 2u;
		k.data[6] = f32_bits(static_cast<float>(p_v.tangent.normal.x));
		k.data[7] = f32_bits(static_cast<float>(p_v.tangent.normal.y));
		k.data[8] = f32_bits(static_cast<float>(p_v.tangent.normal.z));
		k.data[9] = f32_bits(static_cast<float>(p_v.tangent.d));
	}
	if (p_v.has_color) {
		k.flags |= 4u;
		k.data[10] = f32_bits(p_v.color.r);
		k.data[11] = f32_bits(p_v.color.g);
		k.data[12] = f32_bits(p_v.color.b);
		k.data[13] = f32_bits(p_v.color.a);
	}
	if (p_v.has_uv) {
		k.flags |= 8u;
		k.data[14] = f32_bits(static_cast<float>(p_v.uv.x));
		k.data[15] = f32_bits(static_cast<float>(p_v.uv.y));
	}
	if (p_v.has_uv2) {
		k.flags |= 16u;
		k.data[16] = f32_bits(static_cast<float>(p_v.uv2.x));
		k.data[17] = f32_bits(static_cast<float>(p_v.uv2.y));
	}
	return k;
}

struct UnwrapRequest {
	float texel_size = 0.0f;
	const float *vertices = nullptr;
	const float *normals = nullptr;
	int vertex_count = 0;
	const int *indices = nullptr;
	int index_count = 0;

	bool valid() const {
		return texel_size > 0.0f && vertices != nullptr && normals != nullptr && indices != nullptr && vertex_count > 0 && index_count > 0;
	}
};

struct UnwrapResult {
	float **uv = nullptr;
	int **vertex = nullptr;
	int *vertex_count = nullptr;
	int **index = nullptr;
	int *index_count = nullptr;
	int *size_hint_x = nullptr;
	int *size_hint_y = nullptr;
};

bool copy_xatlas_output(const xatlas::Atlas &p_atlas, UnwrapResult &r_res) {
	const xatlas::Mesh &output = p_atlas.meshes[0];
	int *out_vert = static_cast<int *>(memalloc(sizeof(int) * output.vertexCount));
	float *out_uv = static_cast<float *>(memalloc(sizeof(float) * output.vertexCount * 2));
	int *out_idx = static_cast<int *>(memalloc(sizeof(int) * output.indexCount));
	if (out_vert == nullptr || out_uv == nullptr || out_idx == nullptr) {
		memfree(out_vert);
		memfree(out_uv);
		memfree(out_idx);
		return false;
	}
	const float w = static_cast<float>(p_atlas.width);
	const float h = static_cast<float>(p_atlas.height);
	for (uint32_t i = 0; i < output.vertexCount; i++) {
		out_vert[i] = static_cast<int>(output.vertexArray[i].xref);
		out_uv[i * 2 + 0] = output.vertexArray[i].uv[0] / w;
		out_uv[i * 2 + 1] = output.vertexArray[i].uv[1] / h;
	}
	for (uint32_t i = 0; i < output.indexCount; i++) {
		out_idx[i] = static_cast<int>(output.indexArray[i]);
	}
	*r_res.size_hint_x = static_cast<int>(p_atlas.width);
	*r_res.size_hint_y = static_cast<int>(p_atlas.height);
	*r_res.vertex = out_vert;
	*r_res.uv = out_uv;
	*r_res.vertex_count = static_cast<int>(output.vertexCount);
	*r_res.index = out_idx;
	*r_res.index_count = static_cast<int>(output.indexCount);
	return true;
}

bool run_xatlas_unwrap(const UnwrapRequest &p_req, UnwrapResult &r_res) {
	if (!p_req.valid()) {
		return false;
	}
	xatlas::MeshDecl input_mesh;
	input_mesh.indexData = p_req.indices;
	input_mesh.indexCount = static_cast<uint32_t>(p_req.index_count);
	input_mesh.indexFormat = xatlas::IndexFormat::UInt32;
	input_mesh.vertexCount = static_cast<uint32_t>(p_req.vertex_count);
	input_mesh.vertexPositionData = p_req.vertices;
	input_mesh.vertexPositionStride = sizeof(float) * 3;
	input_mesh.vertexNormalData = p_req.normals;
	input_mesh.vertexNormalStride = sizeof(float) * 3;
	input_mesh.vertexUvData = nullptr;
	input_mesh.vertexUvStride = 0;

	xatlas::ChartOptions chart_options;
	chart_options.fixWinding = true;
	xatlas::PackOptions pack_options;
	pack_options.padding = 1;
	pack_options.maxChartSize = 4094;
	pack_options.blockAlign = true;
	pack_options.texelsPerUnit = 1.0f / p_req.texel_size;

	xatlas::Atlas *atlas = xatlas::Create();
	if (atlas == nullptr) {
		return false;
	}
	if (xatlas::AddMesh(atlas, input_mesh, 1) != xatlas::AddMeshError::Success) {
		xatlas::Destroy(atlas);
		return false;
	}
	xatlas::Generate(atlas, chart_options, pack_options);
	const bool ok = atlas->meshCount > 0 && atlas->width > 0 && atlas->height > 0 && copy_xatlas_output(*atlas, r_res);
	xatlas::Destroy(atlas);
	return ok;
}

// Signature is fixed by array_mesh_lightmap_unwrap_callback in GardenCore/baker/baker_nif_geom.h.
bool xatlas_lightmap_unwrap_impl(
		float p_texel_size,
		const float *p_vertices,
		const float *p_normals,
		int p_vertex_count,
		const int *p_indices,
		int p_index_count,
		const uint8_t *p_cache_data,
		bool *r_use_cache,
		uint8_t **r_mesh_cache,
		int *r_mesh_cache_size,
		float **r_uv,
		int **r_vertex,
		int *r_vertex_count,
		int **r_index,
		int *r_index_count,
		int *r_size_hint_x,
		int *r_size_hint_y) {
	(void)p_cache_data;
	if (r_mesh_cache != nullptr) {
		*r_mesh_cache = nullptr;
	}
	if (r_mesh_cache_size != nullptr) {
		*r_mesh_cache_size = 0;
	}
	if (r_use_cache != nullptr) {
		*r_use_cache = false;
	}
	const UnwrapRequest req{ p_texel_size, p_vertices, p_normals, p_vertex_count, p_indices, p_index_count };
	UnwrapResult res{ r_uv, r_vertex, r_vertex_count, r_index, r_index_count, r_size_hint_x, r_size_hint_y };
	return run_xatlas_unwrap(req, res);
}

void fill_surface_arrays(const std::vector<SurfaceTool::Vertex> &p_verts, const std::vector<int32_t> &p_indices, Array &r_out) {
	r_out.resize(Mesh::ARRAY_MAX);
	const int64_t vc = static_cast<int64_t>(p_verts.size());
	bool has_n = false;
	bool has_t = false;
	bool has_c = false;
	bool has_uv = false;
	bool has_uv2 = false;
	for (const SurfaceTool::Vertex &v : p_verts) {
		has_n |= v.has_normal;
		has_t |= v.has_tangent;
		has_c |= v.has_color;
		has_uv |= v.has_uv;
		has_uv2 |= v.has_uv2;
	}

	PackedVector3Array pos;
	PackedVector3Array nrm;
	PackedFloat32Array tan;
	PackedColorArray col;
	PackedVector2Array uv;
	PackedVector2Array uv2;
	pos.resize(vc);
	if (has_n) {
		nrm.resize(vc);
	}
	if (has_t) {
		tan.resize(vc * 4);
	}
	if (has_c) {
		col.resize(vc);
	}
	if (has_uv) {
		uv.resize(vc);
	}
	if (has_uv2) {
		uv2.resize(vc);
	}
	for (int64_t i = 0; i < vc; i++) {
		const SurfaceTool::Vertex &v = p_verts[static_cast<size_t>(i)];
		pos.write[i] = v.vertex;
		if (has_n) {
			nrm.write[i] = v.normal;
		}
		if (has_t) {
			tan.write[i * 4 + 0] = static_cast<float>(v.tangent.normal.x);
			tan.write[i * 4 + 1] = static_cast<float>(v.tangent.normal.y);
			tan.write[i * 4 + 2] = static_cast<float>(v.tangent.normal.z);
			tan.write[i * 4 + 3] = static_cast<float>(v.tangent.d);
		}
		if (has_c) {
			col.write[i] = v.color;
		}
		if (has_uv) {
			uv.write[i] = v.uv;
		}
		if (has_uv2) {
			uv2.write[i] = v.uv2;
		}
	}
	r_out[Mesh::ARRAY_VERTEX] = pos;
	if (has_n) {
		r_out[Mesh::ARRAY_NORMAL] = nrm;
	}
	if (has_t) {
		r_out[Mesh::ARRAY_TANGENT] = tan;
	}
	if (has_c) {
		r_out[Mesh::ARRAY_COLOR] = col;
	}
	if (has_uv) {
		r_out[Mesh::ARRAY_TEX_UV] = uv;
	}
	if (has_uv2) {
		r_out[Mesh::ARRAY_TEX_UV2] = uv2;
	}
	if (!p_indices.empty()) {
		PackedInt32Array idx;
		idx.resize(static_cast<int64_t>(p_indices.size()));
		std::memcpy(idx.ptrw(), p_indices.data(), p_indices.size() * sizeof(int32_t));
		r_out[Mesh::ARRAY_INDEX] = idx;
	}
}

struct RealNifGeomAutoInit {
	RealNifGeomAutoInit() {
		garden_baker_install_real_nif_geom();
	}
};

RealNifGeomAutoInit g_real_nif_geom_auto_init;

} // namespace

void garden_baker_install_real_nif_geom() {
	array_mesh_lightmap_unwrap_callback = &xatlas_lightmap_unwrap_impl;
	SurfaceTool::simplify_scale_func = &meshopt_simplifyScale;
	SurfaceTool::simplify_with_attrib_func = &meshopt_simplifyWithAttributes;
}

void SurfaceTool::begin(Mesh::PrimitiveType p_primitive) {
	primitive = p_primitive;
	current = Vertex();
	vertices.clear();
	indices.clear();
}

void SurfaceTool::set_color(const Color &p_color) {
	current.color = p_color;
	current.has_color = true;
}

void SurfaceTool::set_uv(const Vector2 &p_uv) {
	current.uv = p_uv;
	current.has_uv = true;
}

void SurfaceTool::set_uv2(const Vector2 &p_uv2) {
	current.uv2 = p_uv2;
	current.has_uv2 = true;
}

void SurfaceTool::set_normal(const Vector3 &p_normal) {
	current.normal = p_normal;
	current.has_normal = true;
}

void SurfaceTool::set_tangent(const Plane &p_tangent) {
	current.tangent = p_tangent;
	current.has_tangent = true;
}

void SurfaceTool::add_vertex(const Vector3 &p_vertex) {
	current.vertex = p_vertex;
	vertices.push_back(current);
}

void SurfaceTool::index() {
	if (!indices.empty() || vertices.empty()) {
		return;
	}
	std::unordered_map<VertexKey, int32_t, VertexKeyHash> map;
	map.reserve(vertices.size());
	std::vector<Vertex> unique_verts;
	unique_verts.reserve(vertices.size());
	indices.reserve(vertices.size());
	for (const Vertex &v : vertices) {
		const VertexKey key = make_vertex_key(v);
		auto it = map.find(key);
		if (it != map.end()) {
			indices.push_back(it->second);
			continue;
		}
		const int32_t next_idx = static_cast<int32_t>(unique_verts.size());
		map.emplace(key, next_idx);
		unique_verts.push_back(v);
		indices.push_back(next_idx);
	}
	vertices = std::move(unique_verts);
}

Array SurfaceTool::get_vertex_array() const {
	Array out;
	out.resize(static_cast<int64_t>(vertices.size()));
	for (size_t i = 0; i < vertices.size(); i++) {
		out[static_cast<int64_t>(i)] = vertices[i].vertex;
	}
	return out;
}

Array SurfaceTool::commit_to_arrays() {
	Array out;
	fill_surface_arrays(vertices, indices, out);
	return out;
}
