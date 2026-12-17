/**************************************************************************/
/*  baker_mesh_packer.cpp                                                 */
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

#include "baker_mesh_packer.h"

#include "core/math/math_funcs.h"
#include "servers/rendering/rendering_server_enums.h"

#include <algorithm>
#include <cstring>

namespace GardenBaker {

namespace {

constexpr Vector3 SMALL_AABB_EXTENT = Vector3(CMP_EPSILON, CMP_EPSILON, CMP_EPSILON);
constexpr int32_t MAX_SKIN_BONE_INDEX = UINT16_MAX;

uint32_t custom_channel_byte_size(int32_t p_custom_fmt) {
	switch (p_custom_fmt) {
		case RSE::ARRAY_CUSTOM_RGBA8_UNORM:
		case RSE::ARRAY_CUSTOM_RGBA8_SNORM:
		case RSE::ARRAY_CUSTOM_RG_HALF:
		case RSE::ARRAY_CUSTOM_R_FLOAT:
			return 4U;
		case RSE::ARRAY_CUSTOM_RGBA_HALF:
		case RSE::ARRAY_CUSTOM_RG_FLOAT:
			return 8U;
		case RSE::ARRAY_CUSTOM_RGB_FLOAT:
			return 12U;
		case RSE::ARRAY_CUSTOM_RGBA_FLOAT:
			return 16U;
		default:
			return 0U;
	}
}

bool is_custom_float_format(int32_t p_custom_fmt) {
	return p_custom_fmt >= RSE::ARRAY_CUSTOM_R_FLOAT && p_custom_fmt <= RSE::ARRAY_CUSTOM_RGBA_FLOAT;
}

AABB compute_vertices_aabb(const Vector3 *p_verts, int p_count) {
	Vector3 mn = p_verts[0];
	Vector3 mx = p_verts[0];
	for (int i = 1; i < p_count; i++) {
		mn = mn.min(p_verts[i]);
		mx = mx.max(p_verts[i]);
	}
	AABB box(mn, mx - mn);
	box.size = box.size.max(SMALL_AABB_EXTENT);
	return box;
}

void encode_octahedral_pair(const Vector2 &p_enc, uint16_t r_out[2], bool p_sanitize_tangent) {
	const double x = Math::is_finite(p_enc.x) ? static_cast<double>(p_enc.x) : 0.0;
	const double y = Math::is_finite(p_enc.y) ? static_cast<double>(p_enc.y) : 0.0;
	r_out[0] = static_cast<uint16_t>(CLAMP(x * 65535.0, 0.0, 65535.0));
	r_out[1] = static_cast<uint16_t>(CLAMP(y * 65535.0, 0.0, 65535.0));
	if (p_sanitize_tangent && r_out[0] == 0U && r_out[1] == 65535U) {
		r_out[0] = 65535U;
	}
}

bool pack_tangents(const MeshSurfaceSpec &p_surf, int p_vcount, uint8_t *r_base, uint32_t p_nt_stride, uint32_t p_off, String &r_error) {
	if (!p_surf.tangents.is_empty()) {
		if (p_surf.tangents.size() != p_vcount * 4) {
			r_error = "tangents length mismatch";
			return false;
		}
		const float *tptr = p_surf.tangents.ptr();
		for (int i = 0; i < p_vcount; i++) {
			const Vector3 tv(tptr[i * 4 + 0], tptr[i * 4 + 1], tptr[i * 4 + 2]);
			uint16_t oct[2];
			encode_octahedral_pair(tv.octahedron_tangent_encode(tptr[i * 4 + 3]), oct, true);
			std::memcpy(r_base + static_cast<size_t>(i) * p_nt_stride + p_off, oct, 4U);
		}
		return true;
	}
	const Vector3 *norms = p_surf.normals.ptr();
	for (int i = 0; i < p_vcount; i++) {
		const Vector3 n = norms[i];
		const Vector3 tan = Vector3(n.z, -n.x, n.y).cross(n.normalized()).normalized();
		uint16_t oct[2];
		encode_octahedral_pair(tan.octahedron_tangent_encode(1.0f), oct, true);
		std::memcpy(r_base + static_cast<size_t>(i) * p_nt_stride + p_off, oct, 4U);
	}
	return true;
}

bool pack_vertex_and_normal_buffer(const MeshSurfaceSpec &p_surf, int p_vcount, uint64_t p_format, PackedByteArray &r_vertex_data, String &r_error) {
	const bool has_normal = (p_format & RSE::ARRAY_FORMAT_NORMAL) != 0;
	const bool has_tangent = (p_format & RSE::ARRAY_FORMAT_TANGENT) != 0;
	const uint32_t v_stride = 12U;
	if (has_tangent && !has_normal) {
		r_error = "tangents require normals";
		return false;
	}
	const uint32_t nt_stride = (has_normal ? 4U : 0U) + (has_tangent ? 4U : 0U);
	const uint32_t nt_base = v_stride * static_cast<uint32_t>(p_vcount);
	if (r_vertex_data.resize(static_cast<int64_t>(v_stride + nt_stride) * static_cast<int64_t>(p_vcount)) != OK) {
		r_error = "out of memory allocating vertex buffer";
		return false;
	}
	uint8_t *vw = r_vertex_data.ptrw();
	const Vector3 *verts = p_surf.vertices.ptr();
	for (int i = 0; i < p_vcount; i++) {
		const float pos[3] = { static_cast<float>(verts[i].x), static_cast<float>(verts[i].y), static_cast<float>(verts[i].z) };
		std::memcpy(vw + static_cast<size_t>(i) * v_stride, pos, sizeof(pos));
	}
	if (has_normal) {
		if (p_surf.normals.size() != p_vcount) {
			r_error = "normals count mismatch";
			return false;
		}
		const Vector3 *norms = p_surf.normals.ptr();
		for (int i = 0; i < p_vcount; i++) {
			uint16_t oct[2];
			encode_octahedral_pair(norms[i].octahedron_encode(), oct, false);
			std::memcpy(vw + nt_base + static_cast<size_t>(i) * nt_stride, oct, 4U);
		}
	}
	return !has_tangent || pack_tangents(p_surf, p_vcount, vw + nt_base, nt_stride, has_normal ? 4U : 0U, r_error);
}

bool pack_uv_stream(const PackedVector2Array &p_uvs, int p_vcount, uint32_t p_off, uint32_t p_stride, uint8_t *r_aw, String &r_error) {
	if (p_uvs.size() != p_vcount) {
		r_error = "UV count mismatch";
		return false;
	}
	const Vector2 *src = p_uvs.ptr();
	for (int i = 0; i < p_vcount; i++) {
		const float uv[2] = { static_cast<float>(src[i].x), static_cast<float>(src[i].y) };
		std::memcpy(r_aw + static_cast<size_t>(i) * p_stride + p_off, uv, 8U);
	}
	return true;
}

bool pack_custom_channel(const MeshCustomChannelSpec &p_ch, int p_vcount, uint32_t p_off, uint32_t p_stride, uint8_t *r_aw, String &r_error) {
	const uint32_t elem_size = custom_channel_byte_size(p_ch.format);
	if (elem_size == 0U) {
		r_error = vformat("invalid custom attribute format (%d)", p_ch.format);
		return false;
	}
	const bool is_float = is_custom_float_format(p_ch.format);
	const int64_t expected = is_float ? (static_cast<int64_t>(p_vcount) * static_cast<int64_t>(elem_size / 4U))
									  : (static_cast<int64_t>(p_vcount) * static_cast<int64_t>(elem_size));
	const int64_t actual = is_float ? p_ch.floats.size() : p_ch.bytes.size();
	if (actual != expected) {
		r_error = "custom attribute channel length mismatch";
		return false;
	}
	const uint8_t *src = is_float ? reinterpret_cast<const uint8_t *>(p_ch.floats.ptr()) : p_ch.bytes.ptr();
	for (int i = 0; i < p_vcount; i++) {
		std::memcpy(r_aw + static_cast<size_t>(i) * p_stride + p_off, src + static_cast<size_t>(i) * elem_size, elem_size);
	}
	return true;
}

bool pack_color_stream(const PackedColorArray &p_colors, int p_vcount, uint32_t p_off, uint32_t p_stride, uint8_t *r_aw, String &r_error) {
	if (p_colors.size() != p_vcount) {
		r_error = "vertex color count mismatch";
		return false;
	}
	const Color *csrc = p_colors.ptr();
	for (int i = 0; i < p_vcount; i++) {
		const uint8_t rgba[4] = {
			static_cast<uint8_t>(CLAMP(csrc[i].r * 255.0, 0.0, 255.0)),
			static_cast<uint8_t>(CLAMP(csrc[i].g * 255.0, 0.0, 255.0)),
			static_cast<uint8_t>(CLAMP(csrc[i].b * 255.0, 0.0, 255.0)),
			static_cast<uint8_t>(CLAMP(csrc[i].a * 255.0, 0.0, 255.0)),
		};
		std::memcpy(r_aw + static_cast<size_t>(i) * p_stride + p_off, rgba, 4U);
	}
	return true;
}

bool pack_attribute_buffer(const MeshSurfaceSpec &p_surf, int p_vcount, uint64_t p_format, PackedByteArray &r_attrib_data, String &r_error) {
	uint32_t stride = 0, off_color = 0, off_uv = 0, off_uv2 = 0, off_custom[4] = {};
	if (p_format & RSE::ARRAY_FORMAT_COLOR) { off_color = stride; stride += 4U; }
	if (p_format & RSE::ARRAY_FORMAT_TEX_UV) { off_uv = stride; stride += 8U; }
	if (p_format & RSE::ARRAY_FORMAT_TEX_UV2) { off_uv2 = stride; stride += 8U; }
	for (int c = 0; c < 4; c++) {
		if (!p_surf.custom[c].present) { continue; }
		const uint32_t sz = custom_channel_byte_size(p_surf.custom[c].format);
		if (sz == 0U) { r_error = "invalid custom channel format"; return false; }
		off_custom[c] = stride;
		stride += sz;
	}
	if (stride == 0U) { return true; }
	if (r_attrib_data.resize(static_cast<int64_t>(stride) * static_cast<int64_t>(p_vcount)) != OK) {
		r_error = "out of memory allocating attribute buffer";
		return false;
	}
	uint8_t *aw = r_attrib_data.ptrw();
	if ((p_format & RSE::ARRAY_FORMAT_COLOR) && !pack_color_stream(p_surf.colors, p_vcount, off_color, stride, aw, r_error)) { return false; }
	if ((p_format & RSE::ARRAY_FORMAT_TEX_UV) && !pack_uv_stream(p_surf.uvs, p_vcount, off_uv, stride, aw, r_error)) { return false; }
	if ((p_format & RSE::ARRAY_FORMAT_TEX_UV2) && !pack_uv_stream(p_surf.uv2s, p_vcount, off_uv2, stride, aw, r_error)) { return false; }
	for (int c = 0; c < 4; c++) {
		if (p_surf.custom[c].present && !pack_custom_channel(p_surf.custom[c], p_vcount, off_custom[c], stride, aw, r_error)) { return false; }
	}
	return true;
}

void compute_bone_aabbs(const MeshSurfaceSpec &p_surf, int p_vcount, uint32_t p_bone_count, int32_t p_max_bone, std::vector<AABB> &r_out) {
	r_out.assign(static_cast<size_t>(p_max_bone + 1), AABB(Vector3(), Vector3(-1, -1, -1)));
	const Vector3 *verts = p_surf.vertices.ptr();
	const int32_t *bsrc = p_surf.bones.ptr();
	const float *wsrc = p_surf.weights.ptr();
	bool any_valid = false;
	for (int i = 0; i < p_vcount; i++) {
		for (uint32_t j = 0; j < p_bone_count; j++) {
			const float w = wsrc[i * p_bone_count + j];
			const int32_t idx = bsrc[i * p_bone_count + j];
			if (w == 0.0f || idx < 0 || idx > p_max_bone) {
				continue;
			}
			AABB &box = r_out[static_cast<size_t>(idx)];
			if (box.size.x < 0.0f) {
				box = AABB(verts[i], SMALL_AABB_EXTENT);
				any_valid = true;
			} else {
				box.expand_to(verts[i]);
			}
		}
	}
	if (!any_valid) {
		r_out.clear();
	}
}

bool validate_skin_inputs(const MeshSurfaceSpec &p_surf, int p_vcount, uint32_t p_bone_count, String &r_error) {
	const int expected = p_vcount * static_cast<int>(p_bone_count);
	if (p_surf.bones.size() != expected || p_surf.weights.size() != expected) {
		r_error = "skin bones/weights array length mismatch";
		return false;
	}
	const int32_t *all_bones = p_surf.bones.ptr();
	for (int i = 0; i < p_surf.bones.size(); i++) {
		if (all_bones[i] < 0 || all_bones[i] > MAX_SKIN_BONE_INDEX) {
			r_error = vformat("skin bone index %d out of range [0, %d]", all_bones[i], MAX_SKIN_BONE_INDEX);
			return false;
		}
	}
	return true;
}

// Writes packed bone indices + weights for every vertex; returns the highest bone index.
int32_t write_skin_vertices(const MeshSurfaceSpec &p_surf, int p_vcount, uint32_t p_bone_count, uint8_t *r_sw) {
	const uint32_t b_size = 2U * p_bone_count;
	const uint32_t stride = b_size + b_size;
	int32_t max_bone = 0;
	uint16_t tmp[8];
	for (int i = 0; i < p_vcount; i++) {
		const int32_t *bsrc = p_surf.bones.ptr() + static_cast<size_t>(i) * p_bone_count;
		for (uint32_t j = 0; j < p_bone_count; j++) {
			tmp[j] = static_cast<uint16_t>(bsrc[j]);
			max_bone = std::max(max_bone, bsrc[j]);
		}
		std::memcpy(r_sw + static_cast<size_t>(i) * stride, tmp, b_size);

		const float *wsrc = p_surf.weights.ptr() + static_cast<size_t>(i) * p_bone_count;
		for (uint32_t j = 0; j < p_bone_count; j++) {
			tmp[j] = static_cast<uint16_t>(CLAMP(wsrc[j] * 65535.0, 0.0, 65535.0));
		}
		std::memcpy(r_sw + static_cast<size_t>(i) * stride + b_size, tmp, b_size);
	}
	return max_bone;
}

bool pack_skin_buffer(const MeshSurfaceSpec &p_surf, int p_vcount, uint64_t p_format, PackedByteArray &r_skin_data, std::vector<AABB> &r_bone_aabbs, String &r_error) {
	const bool has_bones = (p_format & RSE::ARRAY_FORMAT_BONES) != 0;
	const bool has_weights = (p_format & RSE::ARRAY_FORMAT_WEIGHTS) != 0;
	if (!has_bones && !has_weights) {
		return true;
	}
	if (has_bones != has_weights) {
		r_error = "skin surface needs both bones and weights";
		return false;
	}
	const uint32_t bone_count = (p_format & RSE::ARRAY_FLAG_USE_8_BONE_WEIGHTS) ? 8U : 4U;
	const uint32_t b_size = 2U * bone_count;
	const uint32_t w_size = 2U * bone_count;
	const uint32_t stride = b_size + w_size;
	if (!validate_skin_inputs(p_surf, p_vcount, bone_count, r_error)) {
		return false;
	}
	if (r_skin_data.resize(static_cast<int64_t>(stride) * static_cast<int64_t>(p_vcount)) != OK) {
		r_error = "out of memory allocating skin buffer";
		return false;
	}
	const int32_t max_bone = write_skin_vertices(p_surf, p_vcount, bone_count, r_skin_data.ptrw());
	if (max_bone >= 0) {
		compute_bone_aabbs(p_surf, p_vcount, bone_count, max_bone, r_bone_aabbs);
	}
	return true;
}

bool pack_index_buffer(const PackedInt32Array &p_indices, int p_vcount, PackedByteArray &r_out, String &r_error) {
	const int icount = p_indices.size();
	if (icount <= 0) {
		return true;
	}
	const bool use_16 = (p_vcount <= 65536 && p_vcount > 0);
	if (r_out.resize(static_cast<int64_t>(icount) * (use_16 ? 2 : 4)) != OK) {
		r_error = "out of memory allocating index buffer";
		return false;
	}
	uint8_t *dst = r_out.ptrw();
	const int32_t *src = p_indices.ptr();
	for (int i = 0; i < icount; i++) {
		if (src[i] < 0 || src[i] >= p_vcount) {
			r_error = vformat("mesh index %d out of range [0, %d)", src[i], p_vcount);
			return false;
		}
		if (use_16) {
			const uint16_t v = static_cast<uint16_t>(src[i]);
			std::memcpy(dst + static_cast<size_t>(i) * 2U, &v, 2U);
		} else {
			const uint32_t v = static_cast<uint32_t>(src[i]);
			std::memcpy(dst + static_cast<size_t>(i) * 4U, &v, 4U);
		}
	}
	return true;
}

bool append_lods_if_present(const MeshSurfaceSpec &p_surf, int p_vcount, RsrcValue &r_dict, String &r_error) {
	if (p_surf.lods.empty() || p_surf.indices.is_empty()) {
		return true;
	}
	std::vector<const MeshLodSpec *> sorted;
	for (const MeshLodSpec &lod : p_surf.lods) {
		if (lod.edge_length > 0.0f && !lod.indices.is_empty() && lod.indices.size() < p_surf.indices.size()) {
			sorted.push_back(&lod);
		}
	}
	if (sorted.empty()) {
		return true;
	}
	std::sort(sorted.begin(), sorted.end(), [](const MeshLodSpec *p_a, const MeshLodSpec *p_b) { return p_a->edge_length < p_b->edge_length; });
	RsrcValue lods_arr = RsrcValue::make_array();
	for (const MeshLodSpec *lod : sorted) {
		PackedByteArray lod_bytes;
		if (!pack_index_buffer(lod->indices, p_vcount, lod_bytes, r_error)) {
			return false;
		}
		lods_arr.push_array(RsrcValue::from_variant(lod->edge_length));
		lods_arr.push_array(RsrcValue::from_variant(lod_bytes));
	}
	r_dict.push_dict("lods", std::move(lods_arr));
	return true;
}

uint64_t build_surface_format(const MeshSurfaceSpec &p_surf, int p_vcount) {
	uint64_t fmt = RSE::ARRAY_FORMAT_VERTEX | RSE::ARRAY_FLAG_FORMAT_CURRENT_VERSION;
	if (!p_surf.normals.is_empty()) {
		fmt |= RSE::ARRAY_FORMAT_NORMAL | RSE::ARRAY_FORMAT_TANGENT;
	} else if (!p_surf.tangents.is_empty()) {
		fmt |= RSE::ARRAY_FORMAT_TANGENT;
	}
	if (!p_surf.colors.is_empty()) {
		fmt |= RSE::ARRAY_FORMAT_COLOR;
	}
	if (!p_surf.uvs.is_empty()) {
		fmt |= RSE::ARRAY_FORMAT_TEX_UV;
	}
	if (!p_surf.uv2s.is_empty()) {
		fmt |= RSE::ARRAY_FORMAT_TEX_UV2;
	}
	for (int c = 0; c < 4; c++) {
		if (p_surf.custom[c].present) {
			const uint64_t shift = RSE::ARRAY_FORMAT_CUSTOM_BASE + static_cast<uint64_t>(c) * RSE::ARRAY_FORMAT_CUSTOM_BITS;
			fmt |= (1ULL << (RSE::ARRAY_CUSTOM0 + c)) | ((static_cast<uint64_t>(p_surf.custom[c].format) & RSE::ARRAY_FORMAT_CUSTOM_MASK) << shift);
		}
	}
	if (!p_surf.bones.is_empty()) {
		fmt |= RSE::ARRAY_FORMAT_BONES | (p_surf.bones.size() == p_vcount * 8 ? static_cast<uint64_t>(RSE::ARRAY_FLAG_USE_8_BONE_WEIGHTS) : 0ULL);
	}
	if (!p_surf.weights.is_empty()) {
		fmt |= RSE::ARRAY_FORMAT_WEIGHTS;
	}
	if (!p_surf.indices.is_empty()) {
		fmt |= RSE::ARRAY_FORMAT_INDEX;
	}
	return fmt;
}

} // namespace

bool pack_array_mesh_surface(const MeshSurfaceSpec &p_surf, const RsrcRef &p_material_ref, RsrcValue &r_surface_dict, String &r_error) {
	const int vcount = p_surf.vertices.size();
	if (vcount <= 0 || p_surf.primitive < 0 || p_surf.primitive >= RSE::PRIMITIVE_MAX) {
		r_error = vcount <= 0 ? String("surface has no vertices") : vformat("invalid mesh primitive type (%d)", p_surf.primitive);
		return false;
	}
	const uint64_t format = build_surface_format(p_surf, vcount);
	PackedByteArray vertex_data, attrib_data, skin_data, index_data;
	std::vector<AABB> bone_aabbs;
	if (!pack_vertex_and_normal_buffer(p_surf, vcount, format, vertex_data, r_error) ||
			!pack_attribute_buffer(p_surf, vcount, format, attrib_data, r_error) ||
			!pack_skin_buffer(p_surf, vcount, format, skin_data, bone_aabbs, r_error) ||
			!pack_index_buffer(p_surf.indices, vcount, index_data, r_error)) {
		return false;
	}

	r_surface_dict = RsrcValue::make_dict();
	r_surface_dict.push_dict("format", RsrcValue::from_variant(static_cast<int64_t>(format)));
	r_surface_dict.push_dict("primitive", RsrcValue::from_variant(p_surf.primitive));
	r_surface_dict.push_dict("vertex_data", RsrcValue::from_variant(vertex_data));
	r_surface_dict.push_dict("vertex_count", RsrcValue::from_variant(vcount));
	if (!skin_data.is_empty()) {
		r_surface_dict.push_dict("skin_data", RsrcValue::from_variant(skin_data));
	}
	if (!attrib_data.is_empty()) {
		r_surface_dict.push_dict("attribute_data", RsrcValue::from_variant(attrib_data));
	}
	r_surface_dict.push_dict("aabb", RsrcValue::from_variant(p_surf.has_aabb ? p_surf.aabb : compute_vertices_aabb(p_surf.vertices.ptr(), vcount)));
	r_surface_dict.push_dict("uv_scale", RsrcValue::from_variant(Vector4(0.0f, 0.0f, 0.0f, 0.0f)));
	if (!p_surf.indices.is_empty()) {
		r_surface_dict.push_dict("index_data", RsrcValue::from_variant(index_data));
		r_surface_dict.push_dict("index_count", RsrcValue::from_variant(p_surf.indices.size()));
	}
	if (!append_lods_if_present(p_surf, vcount, r_surface_dict, r_error)) {
		return false;
	}
	if (!bone_aabbs.empty()) {
		RsrcValue ba = RsrcValue::make_array();
		for (const AABB &b : bone_aabbs) {
			ba.push_array(RsrcValue::from_variant(b));
		}
		r_surface_dict.push_dict("bone_aabbs", std::move(ba));
	}
	if (p_material_ref.kind != RsrcRef::EMPTY) {
		r_surface_dict.push_dict("material", RsrcValue::from_ref(p_material_ref));
	}
	if (!p_surf.name.is_empty()) {
		r_surface_dict.push_dict("name", RsrcValue::from_variant(p_surf.name));
	}
	return true;
}

} // namespace GardenBaker
