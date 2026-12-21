/**************************************************************************/
/*  visbuf_geometry_pool.cpp                                              */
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

#include "visbuf_geometry_pool.h"

#include "core/math/math_funcs.h"
#include "core/templates/hash_map.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server.h"

#include <cfloat>

using namespace RendererRD;

Mutex VisbufGeometryPool::singleton_mutex;
VisbufGeometryPool *VisbufGeometryPool::singleton = nullptr;

VisbufGeometryPool *VisbufGeometryPool::get_singleton() {
	MutexLock lock(singleton_mutex);
	if (!singleton) {
		singleton = memnew(VisbufGeometryPool);
	}
	return singleton;
}

void VisbufGeometryPool::shutdown_singleton() {
	MutexLock lock(singleton_mutex);
	if (singleton) {
		memdelete(singleton);
		singleton = nullptr;
	}
}

VisbufGeometryPool::~VisbufGeometryPool() {
	cleanup();
}

void VisbufGeometryPool::cleanup() {
	MutexLock lock(pool_mutex);
	RD *rd = RD::get_singleton();
	if (rd) {
		if (vertex_buffer.is_valid()) {
			rd->free_rid(vertex_buffer);
		}
		if (triangle_buffer.is_valid()) {
			rd->free_rid(triangle_buffer);
		}
		if (meshlet_buffer.is_valid()) {
			rd->free_rid(meshlet_buffer);
		}
	}
	vertex_buffer = RID();
	triangle_buffer = RID();
	meshlet_buffer = RID();
	vertices.clear();
	triangle_bytes.clear();
	meshlets.clear();
	active_meshlets = 0;
	uploaded_vertices = 0;
	uploaded_tri_bytes = 0;
	uploaded_meshlets = 0;
	gpu_vertex_capacity = 0;
	gpu_tri_byte_capacity = 0;
	gpu_meshlet_capacity = 0;
}

void VisbufGeometryPool::_ensure_gpu_buffer(RID &r_buf, uint32_t &r_cap, uint32_t p_needed, uint32_t p_elem_size, uint32_t &r_uploaded) {
	if (p_needed == 0 || p_needed <= r_cap) {
		return;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);
	uint32_t new_cap = MAX(r_cap, 4096u);
	while (new_cap < p_needed) {
		new_cap = new_cap * 2u;
	}
	if (r_buf.is_valid()) {
		rd->free_rid(r_buf);
	}
	r_buf = rd->storage_buffer_create(uint64_t(new_cap) * uint64_t(p_elem_size));
	r_cap = new_cap;
	r_uploaded = 0;
}

static void _oct_encode(const Vector3 &p_v, const Vector3 &p_fallback, float &r_ox, float &r_oy) {
	Vector3 n = p_v;
	const real_t len_sq = n.length_squared();
	n = (len_sq > 1e-12) ? (n / Math::sqrt(len_sq)) : p_fallback;
	const float inv_l1 = 1.0f / (float(Math::abs(n.x)) + float(Math::abs(n.y)) + float(Math::abs(n.z)));
	float ox = float(n.x) * inv_l1;
	float oy = float(n.y) * inv_l1;
	if (n.z < 0.0) {
		const float tx = (1.0f - Math::abs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
		const float ty = (1.0f - Math::abs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
		ox = tx;
		oy = ty;
	}
	r_ox = ox;
	r_oy = oy;
}

static uint32_t _encode_oct_snorm16(const Vector3 &p_v) {
	float ox = 0.0f, oy = 0.0f;
	_oct_encode(p_v, Vector3(0.0f, 1.0f, 0.0f), ox, oy);
	const int32_t ix = CLAMP(int32_t(Math::round(ox * 32767.0f)), -32767, 32767);
	const int32_t iy = CLAMP(int32_t(Math::round(oy * 32767.0f)), -32767, 32767);
	return uint32_t(uint16_t(int16_t(ix))) | (uint32_t(uint16_t(int16_t(iy))) << 16u);
}

static uint32_t _encode_oct_tan15(const Vector3 &p_v, float p_sign) {
	float ox = 0.0f, oy = 0.0f;
	_oct_encode(p_v, Vector3(1.0f, 0.0f, 0.0f), ox, oy);
	const uint32_t ux = uint32_t(CLAMP(int32_t(Math::round((ox * 0.5f + 0.5f) * 32766.0f)), 0, 32766));
	const uint32_t uy = uint32_t(CLAMP(int32_t(Math::round((oy * 0.5f + 0.5f) * 32766.0f)), 0, 32766));
	const uint32_t sign_bit = (p_sign >= 0.0f) ? 0x80000000u : 0u;
	return (ux & 0x7FFFu) | ((uy & 0x7FFFu) << 15u) | sign_bit;
}

static VisbufResidentVertexGpu _pack_vertex(const Vector3 *p_pos, const Vector3 *p_nrm, const float *p_tan, const Vector2 *p_uv, const Color *p_col, uint32_t p_idx) {
	VisbufResidentVertexGpu rv = {};
	const Vector3 &pos = p_pos[p_idx];
	rv.px = float(pos.x);
	rv.py = float(pos.y);
	rv.pz = float(pos.z);
	rv.normal_oct = _encode_oct_snorm16(p_nrm ? p_nrm[p_idx] : Vector3(0.0f, 1.0f, 0.0f));
	rv.u = p_uv ? float(p_uv[p_idx].x) : 0.0f;
	rv.v = p_uv ? float(p_uv[p_idx].y) : 0.0f;
	if (p_tan) {
		rv.tangent_oct_sign = _encode_oct_tan15(Vector3(p_tan[p_idx * 4 + 0], p_tan[p_idx * 4 + 1], p_tan[p_idx * 4 + 2]), p_tan[p_idx * 4 + 3]);
	} else {
		rv.tangent_oct_sign = _encode_oct_tan15(Vector3(1.0f, 0.0f, 0.0f), 1.0f);
	}
	if (p_col) {
		const Color &c = p_col[p_idx];
		const uint32_t cr = uint32_t(CLAMP(int32_t(Math::round(c.r * 255.0f)), 0, 255));
		const uint32_t cg = uint32_t(CLAMP(int32_t(Math::round(c.g * 255.0f)), 0, 255));
		const uint32_t cb = uint32_t(CLAMP(int32_t(Math::round(c.b * 255.0f)), 0, 255));
		const uint32_t ca = uint32_t(CLAMP(int32_t(Math::round(c.a * 255.0f)), 0, 255));
		rv.color_rgba8 = cr | (cg << 8u) | (cb << 16u) | (ca << 24u);
	} else {
		rv.color_rgba8 = 0xFFFFFFFFu;
	}
	return rv;
}

bool VisbufGeometryPool::register_surface(const RenderingServerTypes::SurfaceData &p_surface, uint32_t &r_meshlet_offset, uint32_t &r_meshlet_count) {
	r_meshlet_offset = 0;
	r_meshlet_count = 0;

	if (p_surface.primitive != RSE::PRIMITIVE_TRIANGLES || p_surface.vertex_count < 3) {
		return false;
	}
	if (p_surface.format & (RSE::ARRAY_FLAG_USE_2D_VERTICES | RSE::ARRAY_FORMAT_BONES | RSE::ARRAY_FORMAT_WEIGHTS)) {
		return false;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	if (!rs) {
		return false;
	}

	const Array arrays = rs->mesh_create_arrays_from_surface_data(p_surface);
	if (arrays.size() != RSE::ARRAY_MAX) {
		return false;
	}
	const PackedVector3Array pos_arr = arrays[RSE::ARRAY_VERTEX];
	if (pos_arr.size() < 3) {
		return false;
	}
	const PackedVector3Array nrm_arr = arrays[RSE::ARRAY_NORMAL];
	const PackedFloat32Array tan_arr = arrays[RSE::ARRAY_TANGENT];
	const PackedVector2Array uv_arr = arrays[RSE::ARRAY_TEX_UV];
	const PackedColorArray col_arr = arrays[RSE::ARRAY_COLOR];
	const PackedInt32Array idx_arr = arrays[RSE::ARRAY_INDEX];

	const uint32_t vcount = uint32_t(pos_arr.size());
	const bool has_idx = idx_arr.size() >= 3;
	const uint32_t tri_total = has_idx ? (uint32_t(idx_arr.size()) / 3u) : (vcount / 3u);
	if (tri_total == 0) {
		return false;
	}

	const Vector3 *pos_ptr = pos_arr.ptr();
	const Vector3 *nrm_ptr = nrm_arr.size() == pos_arr.size() ? nrm_arr.ptr() : nullptr;
	const float *tan_ptr = tan_arr.size() == pos_arr.size() * 4 ? tan_arr.ptr() : nullptr;
	const Vector2 *uv_ptr = uv_arr.size() == pos_arr.size() ? uv_arr.ptr() : nullptr;
	const Color *col_ptr = col_arr.size() == pos_arr.size() ? col_arr.ptr() : nullptr;
	const int32_t *idx_ptr = has_idx ? idx_arr.ptr() : nullptr;

	MutexLock lock(pool_mutex);
	const uint32_t est_meshlets = (tri_total + MAX_MESHLET_TRIS - 1u) / MAX_MESHLET_TRIS;
	if (meshlets.size() + est_meshlets > MAX_POOL_MESHLETS) {
		return false;
	}
	r_meshlet_offset = meshlets.size();

	uint32_t cur_vtx_map[MAX_MESHLET_VERTS];
	uint32_t cur_vtx_count = 0;
	uint8_t cur_tris[MAX_MESHLET_TRIS * 3];
	uint32_t cur_tri_count = 0;
	HashMap<uint32_t, uint8_t> global_to_local;

	auto flush_meshlet = [&]() {
		if (cur_tri_count == 0) {
			return;
		}
		while ((triangle_bytes.size() & 3u) != 0u) {
			triangle_bytes.push_back(0);
		}
		const uint32_t v_off = vertices.size();
		const uint32_t t_off = triangle_bytes.size();

		Vector3 bmin(FLT_MAX, FLT_MAX, FLT_MAX);
		Vector3 bmax(-FLT_MAX, -FLT_MAX, -FLT_MAX);
		for (uint32_t v = 0; v < cur_vtx_count; v++) {
			const uint32_t gidx = cur_vtx_map[v];
			const Vector3 &p = pos_ptr[gidx];
			bmin = bmin.min(p);
			bmax = bmax.max(p);
			vertices.push_back(_pack_vertex(pos_ptr, nrm_ptr, tan_ptr, uv_ptr, col_ptr, gidx));
		}
		const uint32_t tb_len = cur_tri_count * 3u;
		const uint32_t tb_start = triangle_bytes.size();
		triangle_bytes.resize(tb_start + tb_len);
		memcpy(triangle_bytes.ptr() + tb_start, cur_tris, tb_len);

		const Vector3 center = (bmin + bmax) * 0.5;
		float rad2 = 0.0f;
		for (uint32_t v = 0; v < cur_vtx_count; v++) {
			const float d2 = float(pos_ptr[cur_vtx_map[v]].distance_squared_to(center));
			if (d2 > rad2) {
				rad2 = d2;
			}
		}

		Vector3 cone_sum(0.0, 0.0, 0.0);
		LocalVector<Vector3> tri_normals;
		tri_normals.reserve(cur_tri_count);
		for (uint32_t ti = 0; ti < cur_tri_count; ti++) {
			const Vector3 &p0 = pos_ptr[cur_vtx_map[cur_tris[ti * 3 + 0]]];
			const Vector3 &p1 = pos_ptr[cur_vtx_map[cur_tris[ti * 3 + 1]]];
			const Vector3 &p2 = pos_ptr[cur_vtx_map[cur_tris[ti * 3 + 2]]];
			Vector3 fn = (p2 - p0).cross(p1 - p0);
			const real_t flen = fn.length();
			if (flen > 1e-7) {
				fn /= flen;
				tri_normals.push_back(fn);
				cone_sum += fn;
			}
		}
		float cone_ax = 0.0f, cone_ay = 0.0f, cone_az = 0.0f, cone_cutoff = 1.0f;
		const real_t clen = cone_sum.length();
		if (clen > 1e-5 && !tri_normals.is_empty()) {
			const Vector3 axis = cone_sum / clen;
			real_t min_dot = 1.0;
			for (uint32_t ti = 0; ti < tri_normals.size(); ti++) {
				min_dot = MIN(min_dot, axis.dot(tri_normals[ti]));
			}
			if (min_dot > 0.1) {
				cone_ax = float(axis.x);
				cone_ay = float(axis.y);
				cone_az = float(axis.z);
				cone_cutoff = float(Math::sqrt(MAX(0.0, 1.0 - min_dot * min_dot)));
			}
		}

		VisbufMeshletDescGpu desc = {};
		desc.bound_sphere[0] = float(center.x);
		desc.bound_sphere[1] = float(center.y);
		desc.bound_sphere[2] = float(center.z);
		desc.bound_sphere[3] = MAX(Math::sqrt(rad2), 0.01f);
		desc.normal_cone[0] = cone_ax;
		desc.normal_cone[1] = cone_ay;
		desc.normal_cone[2] = cone_az;
		desc.normal_cone[3] = cone_cutoff;
		desc.vertex_offset = v_off;
		desc.triangle_offset = t_off;
		desc.vertex_count = cur_vtx_count;
		desc.triangle_count = cur_tri_count;
		meshlets.push_back(desc);

		cur_vtx_count = 0;
		cur_tri_count = 0;
		global_to_local.clear();
	};

	for (uint32_t t = 0; t < tri_total; t++) {
		const uint32_t i0 = has_idx ? uint32_t(idx_ptr[t * 3 + 0]) : (t * 3 + 0);
		const uint32_t i1 = has_idx ? uint32_t(idx_ptr[t * 3 + 1]) : (t * 3 + 1);
		const uint32_t i2 = has_idx ? uint32_t(idx_ptr[t * 3 + 2]) : (t * 3 + 2);
		if (i0 >= vcount || i1 >= vcount || i2 >= vcount) {
			continue;
		}
		uint32_t need = 0;
		if (!global_to_local.has(i0)) {
			need++;
		}
		if (i1 != i0 && !global_to_local.has(i1)) {
			need++;
		}
		if (i2 != i0 && i2 != i1 && !global_to_local.has(i2)) {
			need++;
		}
		if (cur_tri_count >= MAX_MESHLET_TRIS || cur_vtx_count + need > MAX_MESHLET_VERTS) {
			flush_meshlet();
		}
		auto map_vtx = [&](uint32_t p_g) -> uint8_t {
			if (const uint8_t *existing = global_to_local.getptr(p_g)) {
				return *existing;
			}
			const uint8_t l = uint8_t(cur_vtx_count);
			cur_vtx_map[cur_vtx_count++] = p_g;
			global_to_local.insert(p_g, l);
			return l;
		};
		cur_tris[cur_tri_count * 3 + 0] = map_vtx(i0);
		cur_tris[cur_tri_count * 3 + 1] = map_vtx(i1);
		cur_tris[cur_tri_count * 3 + 2] = map_vtx(i2);
		cur_tri_count++;
	}
	flush_meshlet();

	r_meshlet_count = meshlets.size() - r_meshlet_offset;
	active_meshlets += r_meshlet_count;
	if (r_meshlet_count > 0) {
		uploads_dirty.store(true, std::memory_order_release);
	}
	return r_meshlet_count > 0;
}

void VisbufGeometryPool::unregister_surface(uint32_t p_meshlet_offset, uint32_t p_meshlet_count) {
	if (p_meshlet_count == 0) {
		return;
	}
	MutexLock lock(pool_mutex);
	active_meshlets = (active_meshlets > p_meshlet_count) ? (active_meshlets - p_meshlet_count) : 0u;
	if (active_meshlets == 0u) {
		vertices.clear();
		triangle_bytes.clear();
		meshlets.clear();
		uploaded_vertices = 0;
		uploaded_tri_bytes = 0;
		uploaded_meshlets = 0;
	} else if (p_meshlet_offset + p_meshlet_count == meshlets.size()) {
		const uint32_t trim_v = meshlets[p_meshlet_offset].vertex_offset;
		const uint32_t trim_t = meshlets[p_meshlet_offset].triangle_offset;
		meshlets.resize(p_meshlet_offset);
		vertices.resize(trim_v);
		triangle_bytes.resize(trim_t);
		uploaded_meshlets = MIN(uploaded_meshlets, meshlets.size());
		uploaded_vertices = MIN(uploaded_vertices, vertices.size());
		uploaded_tri_bytes = MIN(uploaded_tri_bytes, triangle_bytes.size());
	}
}

void VisbufGeometryPool::flush_uploads() {
	if (!uploads_dirty.load(std::memory_order_acquire)) {
		return;
	}
	MutexLock lock(pool_mutex);
	uploads_dirty.store(false, std::memory_order_relaxed);
	if (meshlets.is_empty()) {
		return;
	}
	while ((triangle_bytes.size() & 3u) != 0u) {
		triangle_bytes.push_back(0);
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	_ensure_gpu_buffer(vertex_buffer, gpu_vertex_capacity, vertices.size(), sizeof(VisbufResidentVertexGpu), uploaded_vertices);
	_ensure_gpu_buffer(triangle_buffer, gpu_tri_byte_capacity, triangle_bytes.size(), sizeof(uint8_t), uploaded_tri_bytes);
	_ensure_gpu_buffer(meshlet_buffer, gpu_meshlet_capacity, meshlets.size(), sizeof(VisbufMeshletDescGpu), uploaded_meshlets);

	if (uploaded_vertices < vertices.size()) {
		const uint32_t count = vertices.size() - uploaded_vertices;
		rd->buffer_update(vertex_buffer, uint64_t(uploaded_vertices) * sizeof(VisbufResidentVertexGpu), uint64_t(count) * sizeof(VisbufResidentVertexGpu), vertices.ptr() + uploaded_vertices);
		uploaded_vertices = vertices.size();
	}
	if (uploaded_tri_bytes < triangle_bytes.size()) {
		const uint32_t count = triangle_bytes.size() - uploaded_tri_bytes;
		rd->buffer_update(triangle_buffer, uploaded_tri_bytes, count, triangle_bytes.ptr() + uploaded_tri_bytes);
		uploaded_tri_bytes = triangle_bytes.size();
	}
	if (uploaded_meshlets < meshlets.size()) {
		const uint32_t count = meshlets.size() - uploaded_meshlets;
		rd->buffer_update(meshlet_buffer, uint64_t(uploaded_meshlets) * sizeof(VisbufMeshletDescGpu), uint64_t(count) * sizeof(VisbufMeshletDescGpu), meshlets.ptr() + uploaded_meshlets);
		uploaded_meshlets = meshlets.size();
	}
}
