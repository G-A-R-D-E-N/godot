/**************************************************************************/
/*  ray_omm.cpp                                                           */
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

#include "ray_omm.h"

#include "core/config/project_settings.h"

#include <cmath>

namespace RendererRD {

bool RayOmm::is_hardware_omm_active() {
	if (!GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/hardware_omm")) {
		return false;
	}
	RD *rd = RD::get_singleton();
	return rd != nullptr && rd->has_feature(RD::SUPPORTS_OPACITY_MICROMAP);
}

float RayOmm::_sample_alpha(const AlphaSource &p_src, float p_u, float p_v) {
	if (p_src.alpha_bytes == nullptr || p_src.width == 0 || p_src.height == 0) {
		return 1.0f;
	}
	float u = p_u - std::floor(p_u);
	float v = p_v - std::floor(p_v);
	uint32_t x = MIN(uint32_t(u * float(p_src.width)), p_src.width - 1u);
	uint32_t y = MIN(uint32_t(v * float(p_src.height)), p_src.height - 1u);
	return float(p_src.alpha_bytes[y * p_src.width + x]) * (1.0f / 255.0f);
}

void RayOmm::_bary_from_index(uint32_t p_micro_idx, uint32_t p_subdiv, float &r_u0, float &r_v0, float &r_u1, float &r_v1, float &r_u2, float &r_v2) {
	const uint32_t n = 1u << p_subdiv;
	const float inv = 1.0f / float(n);
	uint32_t row = 0;
	uint32_t rem = p_micro_idx;
	while (row < n) {
		const uint32_t tris_in_row = 2u * (n - row) - 1u;
		if (rem < tris_in_row) {
			break;
		}
		rem -= tris_in_row;
		row++;
	}
	const uint32_t col = rem >> 1u;
	if ((rem & 1u) == 0u) {
		r_u0 = float(col) * inv;
		r_v0 = float(row) * inv;
		r_u1 = float(col + 1u) * inv;
		r_v1 = float(row) * inv;
		r_u2 = float(col) * inv;
		r_v2 = float(row + 1u) * inv;
	} else {
		r_u0 = float(col + 1u) * inv;
		r_v0 = float(row) * inv;
		r_u1 = float(col + 1u) * inv;
		r_v1 = float(row + 1u) * inv;
		r_u2 = float(col) * inv;
		r_v2 = float(row + 1u) * inv;
	}
}

uint8_t RayOmm::_classify_micro_triangle(const AlphaSource &p_src, const float *p_uv, float p_b0x, float p_b0y, float p_b1x, float p_b1y, float p_b2x, float p_b2y, Format p_format) {
	const float cx = (p_b0x + p_b1x + p_b2x) * (1.0f / 3.0f);
	const float cy = (p_b0y + p_b1y + p_b2y) * (1.0f / 3.0f);
	const float bx[4] = { p_b0x, p_b1x, p_b2x, cx };
	const float by[4] = { p_b0y, p_b1y, p_b2y, cy };
	uint32_t pass_count = 0;
	for (uint32_t i = 0; i < 4; i++) {
		const float bw = 1.0f - bx[i] - by[i];
		const float u = bw * p_uv[0] + bx[i] * p_uv[2] + by[i] * p_uv[4];
		const float v = bw * p_uv[1] + bx[i] * p_uv[3] + by[i] * p_uv[5];
		if (_sample_alpha(p_src, u, v) >= p_src.alpha_cut) {
			pass_count++;
		}
	}
	if (pass_count == 4u) {
		return 1u;
	}
	if (pass_count == 0u) {
		return 0u;
	}
	if (p_format == FORMAT_2_STATE) {
		return (pass_count >= 2u) ? 1u : 0u;
	}
	return (pass_count >= 2u) ? 3u : 2u;
}

bool RayOmm::bake_and_create(const BakeInput &p_input, BuiltMicromap &r_out) {
	free_micromap(r_out);
	if (!is_hardware_omm_active() || p_input.triangle_count == 0 || p_input.triangle_uvs == nullptr || p_input.alpha.alpha_bytes == nullptr) {
		return false;
	}

	const uint16_t subdiv = MIN(p_input.subdivision_level, MAX_SUBDIVISION_LEVEL);
	const uint32_t micro_count = 1u << (2u * subdiv);
	const uint32_t bits_per_micro = (p_input.format == FORMAT_4_STATE) ? 2u : 1u;
	const uint32_t bytes_per_tri = MAX<uint32_t>((micro_count * bits_per_micro + 7u) / 8u, 1u);

	LocalVector<uint8_t> data_bytes;
	LocalVector<TriangleDescriptor> descriptors;
	LocalVector<int32_t> tri_indices;
	tri_indices.resize(p_input.triangle_count);

	LocalVector<uint8_t> scratch;
	scratch.resize(bytes_per_tri);

	for (uint32_t t = 0; t < p_input.triangle_count; t++) {
		const float *uv = p_input.triangle_uvs + t * 6u;
		memset(scratch.ptr(), 0, bytes_per_tri);
		bool all_opaque = true;
		bool all_transparent = true;
		for (uint32_t m = 0; m < micro_count; m++) {
			float u0, v0, u1, v1, u2, v2;
			_bary_from_index(m, subdiv, u0, v0, u1, v1, u2, v2);
			const uint8_t state = _classify_micro_triangle(p_input.alpha, uv, u0, v0, u1, v1, u2, v2, p_input.format);
			all_opaque = all_opaque && (state == 1u);
			all_transparent = all_transparent && (state == 0u);
			const uint32_t bit_pos = m * bits_per_micro;
			scratch[bit_pos >> 3u] |= uint8_t(state << (bit_pos & 7u));
		}
		if (all_opaque) {
			tri_indices[t] = SPECIAL_OPAQUE;
			r_out.opaque_triangles++;
			continue;
		}
		if (all_transparent) {
			tri_indices[t] = SPECIAL_TRANSPARENT;
			r_out.transparent_triangles++;
			continue;
		}
		const uint32_t desc_idx = descriptors.size();
		TriangleDescriptor desc;
		desc.data_offset = data_bytes.size();
		desc.subdivision_level = subdiv;
		desc.format = p_input.format;
		descriptors.push_back(desc);
		const uint32_t base = data_bytes.size();
		data_bytes.resize(base + bytes_per_tri);
		memcpy(data_bytes.ptr() + base, scratch.ptr(), bytes_per_tri);
		tri_indices[t] = int32_t(desc_idx);
		r_out.encoded_triangles++;
	}

	if (descriptors.is_empty()) {
		TriangleDescriptor dummy;
		dummy.data_offset = 0;
		dummy.subdivision_level = 0;
		dummy.format = p_input.format;
		descriptors.push_back(dummy);
		data_bytes.resize(4);
		memset(data_bytes.ptr(), 0x55, 4);
	}

	RD *rd = RD::get_singleton();
	const BitField<RD::BufferCreationBits> omm_bits(RD::BUFFER_CREATION_DEVICE_ADDRESS_BIT | RD::BUFFER_CREATION_MICROMAP_BUILD_INPUT_READ_ONLY_BIT);
	const BitField<RD::BufferCreationBits> idx_bits(RD::BUFFER_CREATION_DEVICE_ADDRESS_BIT | RD::BUFFER_CREATION_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT | RD::BUFFER_CREATION_MICROMAP_BUILD_INPUT_READ_ONLY_BIT);

	r_out.data_buffer = rd->storage_buffer_create(data_bytes.size(), Span<uint8_t>(data_bytes.ptr(), data_bytes.size()), BitField<RD::StorageBufferUsage>(0), omm_bits);
	r_out.triangle_buffer = rd->storage_buffer_create(descriptors.size() * sizeof(TriangleDescriptor), Span<uint8_t>(reinterpret_cast<const uint8_t *>(descriptors.ptr()), descriptors.size() * sizeof(TriangleDescriptor)), BitField<RD::StorageBufferUsage>(0), omm_bits);
	r_out.index_buffer = rd->storage_buffer_create(tri_indices.size() * sizeof(int32_t), Span<uint8_t>(reinterpret_cast<const uint8_t *>(tri_indices.ptr()), tri_indices.size() * sizeof(int32_t)), BitField<RD::StorageBufferUsage>(0), idx_bits);
	if (r_out.data_buffer.is_null() || r_out.triangle_buffer.is_null() || r_out.index_buffer.is_null()) {
		free_micromap(r_out);
		return false;
	}

	RDD::OpacityMicromapUsageCount usage;
	usage.count = descriptors.size();
	usage.subdivision_level = (r_out.encoded_triangles > 0) ? subdiv : 0u;
	usage.format = p_input.format;
	r_out.usage_counts.clear();
	r_out.usage_counts.push_back(usage);

	r_out.micromap = rd->opacity_micromap_create(Span<RDD::OpacityMicromapUsageCount>(r_out.usage_counts.ptr(), r_out.usage_counts.size()), r_out.data_buffer, r_out.triangle_buffer);
	if (r_out.micromap.is_null()) {
		free_micromap(r_out);
		return false;
	}
	r_out.storage_bytes = rd->opacity_micromap_get_size_bytes(r_out.micromap);
	return true;
}

void RayOmm::free_micromap(BuiltMicromap &r_omm) {
	RD *rd = RD::get_singleton();
	if (rd) {
		if (r_omm.micromap.is_valid()) {
			rd->free_rid(r_omm.micromap);
		}
		if (r_omm.index_buffer.is_valid()) {
			rd->free_rid(r_omm.index_buffer);
		}
		if (r_omm.triangle_buffer.is_valid()) {
			rd->free_rid(r_omm.triangle_buffer);
		}
		if (r_omm.data_buffer.is_valid()) {
			rd->free_rid(r_omm.data_buffer);
		}
	}
	r_omm.micromap = RID();
	r_omm.index_buffer = RID();
	r_omm.triangle_buffer = RID();
	r_omm.data_buffer = RID();
	r_omm.usage_counts.clear();
	r_omm.storage_bytes = 0;
	r_omm.opaque_triangles = 0;
	r_omm.transparent_triangles = 0;
	r_omm.encoded_triangles = 0;
}

} // namespace RendererRD
