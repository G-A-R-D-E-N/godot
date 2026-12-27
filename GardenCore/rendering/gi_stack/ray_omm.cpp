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
#include "core/io/image.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"

#include <cmath>

namespace RendererRD {

const RayOmm::AlphaCache::Entry *RayOmm::AlphaCache::get_or_extract(RID p_texture_rid) {
	if (p_texture_rid.is_null()) {
		return nullptr;
	}
	TextureStorage *ts = TextureStorage::get_singleton();
	if (ts == nullptr) {
		return nullptr;
	}
	const uint64_t version = ts->texture_get_data_version(p_texture_rid);
	Entry *existing = cache.getptr(p_texture_rid);
	if (existing != nullptr && existing->data_version == version) {
		return existing->valid ? existing : nullptr;
	}

	Entry entry;
	entry.data_version = version;
	Ref<Image> img = ts->texture_2d_get(p_texture_rid);
	if (img.is_valid() && !img->is_empty()) {
		if (img->is_compressed()) {
			img = img->duplicate();
			if (img.is_valid() && img->decompress() != OK) {
				img.unref();
			}
		}
		if (img.is_valid() && !img->is_empty()) {
			const uint32_t w = uint32_t(img->get_width());
			const uint32_t h = uint32_t(img->get_height());
			const uint64_t count = uint64_t(w) * uint64_t(h);
			if (count > 0 && count <= 16777216ull) {
				entry.width = w;
				entry.height = h;
				entry.alpha_bytes.resize(int64_t(count));
				uint8_t *dst = entry.alpha_bytes.ptrw();
				if (img->get_format() == Image::FORMAT_RGBA8) {
					const PackedByteArray raw = img->get_data();
					const uint8_t *src = raw.ptr();
					if (uint64_t(raw.size()) >= count * 4ull) {
						for (uint32_t i = 0; i < uint32_t(count); i++) {
							dst[i] = src[i * 4u + 3u];
						}
						entry.valid = true;
					}
				} else {
					for (uint32_t y = 0; y < h; y++) {
						for (uint32_t x = 0; x < w; x++) {
							const float a = CLAMP(img->get_pixel(int(x), int(y)).a, 0.0f, 1.0f);
							dst[y * w + x] = uint8_t(a * 255.0f + 0.5f);
						}
					}
					entry.valid = true;
				}
			}
		}
	}
	if (existing != nullptr) {
		cached_bytes -= MIN(cached_bytes, uint64_t(existing->alpha_bytes.size()));
	}
	if (cache.size() >= MAX_CACHE_ENTRIES || cached_bytes + entry.alpha_bytes.size() > MAX_CACHE_BYTES) {
		clear();
	}
	cached_bytes += entry.alpha_bytes.size();
	Entry &stored = cache.insert(p_texture_rid, entry)->value;
	return stored.valid ? &stored : nullptr;
}

bool RayOmm::is_hardware_omm_active() {
	if (!GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/hardware_omm")) {
		return false;
	}
	RD *rd = RD::get_singleton();
	return rd != nullptr && rd->has_feature(RD::SUPPORTS_OPACITY_MICROMAP);
}

float RayOmm::_sample_alpha(const AlphaSource &p_src, float p_u, float p_v) {
	const uint8_t *bytes = p_src.alpha_bytes.ptr();
	if (bytes == nullptr || p_src.width == 0 || p_src.height == 0 || !std::isfinite(p_u) || !std::isfinite(p_v)) {
		return 1.0f;
	}
	const float tu = p_u * p_src.uv_scale[0] + p_src.uv_offset[0];
	const float tv = p_v * p_src.uv_scale[1] + p_src.uv_offset[1];
	if (!std::isfinite(tu) || !std::isfinite(tv)) {
		return 1.0f;
	}
	const float u = tu - std::floor(tu);
	const float v = tv - std::floor(tv);
	const uint32_t x = MIN(uint32_t(u * float(p_src.width)), p_src.width - 1u);
	const uint32_t y = MIN(uint32_t(v * float(p_src.height)), p_src.height - 1u);
	const uint64_t idx = uint64_t(y) * uint64_t(p_src.width) + uint64_t(x);
	if (idx >= uint64_t(p_src.alpha_bytes.size())) {
		return 1.0f;
	}
	const float a = float(bytes[idx]) * (1.0f / 255.0f);
	return p_src.invert_alpha ? (1.0f - a) : a;
}

RayOmm::BaryTri RayOmm::bary_from_index(uint32_t p_micro_idx, uint32_t p_subdiv) {
	BaryTri out = {};
	const uint32_t scale = 1u << p_subdiv;
	const float inv = 1.0f / float(scale);
	uint32_t v0u = 0u;
	uint32_t v0v = 0u;
	uint32_t v1u = scale;
	uint32_t v1v = 0u;
	uint32_t v2u = 0u;
	uint32_t v2v = scale;

	for (uint32_t level = p_subdiv; level > 0u; level--) {
		const uint32_t shift = (level - 1u) * 2u;
		const uint32_t sub = (p_micro_idx >> shift) & 3u;
		const uint32_t m01u = (v0u + v1u) >> 1u;
		const uint32_t m01v = (v0v + v1v) >> 1u;
		const uint32_t m12u = (v1u + v2u) >> 1u;
		const uint32_t m12v = (v1v + v2v) >> 1u;
		const uint32_t m20u = (v2u + v0u) >> 1u;
		const uint32_t m20v = (v2v + v0v) >> 1u;
		switch (sub) {
			case 0u:
				v1u = m01u;
				v1v = m01v;
				v2u = m20u;
				v2v = m20v;
				break;
			case 1u:
				v0u = m12u;
				v0v = m12v;
				v1u = m20u;
				v1v = m20v;
				v2u = m01u;
				v2v = m01v;
				break;
			case 2u:
				v0u = m01u;
				v0v = m01v;
				v2u = m12u;
				v2v = m12v;
				break;
			case 3u:
				v0u = m20u;
				v0v = m20v;
				v1u = m12u;
				v1v = m12v;
				break;
		}
	}

	out.u[0] = float(v0u) * inv;
	out.v[0] = float(v0v) * inv;
	out.u[1] = float(v1u) * inv;
	out.v[1] = float(v1v) * inv;
	out.u[2] = float(v2u) * inv;
	out.v[2] = float(v2v) * inv;
	return out;
}

namespace {

struct MicroSamples {
	float bw[7];
	float bx[7];
	float by[7];
};

MicroSamples make_micro_samples(const RayOmm::BaryTri &p_bary) {
	MicroSamples s;
	s.bx[0] = p_bary.u[0];
	s.bx[1] = p_bary.u[1];
	s.bx[2] = p_bary.u[2];
	s.bx[3] = 0.5f * (p_bary.u[0] + p_bary.u[1]);
	s.bx[4] = 0.5f * (p_bary.u[1] + p_bary.u[2]);
	s.bx[5] = 0.5f * (p_bary.u[2] + p_bary.u[0]);
	s.bx[6] = (p_bary.u[0] + p_bary.u[1] + p_bary.u[2]) * (1.0f / 3.0f);
	s.by[0] = p_bary.v[0];
	s.by[1] = p_bary.v[1];
	s.by[2] = p_bary.v[2];
	s.by[3] = 0.5f * (p_bary.v[0] + p_bary.v[1]);
	s.by[4] = 0.5f * (p_bary.v[1] + p_bary.v[2]);
	s.by[5] = 0.5f * (p_bary.v[2] + p_bary.v[0]);
	s.by[6] = (p_bary.v[0] + p_bary.v[1] + p_bary.v[2]) * (1.0f / 3.0f);
	for (uint32_t i = 0; i < 7u; i++) {
		s.bw[i] = 1.0f - s.bx[i] - s.by[i];
	}
	return s;
}

} // namespace

uint8_t RayOmm::_classify_micro_triangle(const AlphaSource &p_src, const float *p_uv, const BaryTri &p_bary, Format p_format) {
	const MicroSamples samples = make_micro_samples(p_bary);
	const float hi_cut = MIN(p_src.alpha_cut + 0.02f, 1.0f);
	const float lo_cut = MAX(p_src.alpha_cut - 0.02f, 0.0f);
	uint32_t hi_pass = 0;
	uint32_t lo_fail = 0;
	uint32_t mid_pass = 0;
	for (uint32_t i = 0; i < 7u; i++) {
		const float u = samples.bw[i] * p_uv[0] + samples.bx[i] * p_uv[2] + samples.by[i] * p_uv[4];
		const float v = samples.bw[i] * p_uv[1] + samples.bx[i] * p_uv[3] + samples.by[i] * p_uv[5];
		const float a = _sample_alpha(p_src, u, v);
		if (a >= hi_cut) {
			hi_pass++;
		}
		if (a < lo_cut) {
			lo_fail++;
		}
		if (a >= p_src.alpha_cut) {
			mid_pass++;
		}
	}
	if (hi_pass == 7u) {
		return 1u;
	}
	if (lo_fail == 7u) {
		return 0u;
	}
	if (p_format == FORMAT_2_STATE) {
		return (mid_pass >= 4u) ? 1u : 0u;
	}
	return (mid_pass >= 4u) ? 3u : 2u;
}

bool RayOmm::bake_cpu_data(const BakeInput &p_input, CpuBake &r_cpu) {
	r_cpu = CpuBake{};
	if (p_input.triangle_count == 0 || p_input.triangle_uvs == nullptr || p_input.triangle_alpha_ids == nullptr || p_input.alpha_sources == nullptr || p_input.alpha_source_count == 0) {
		return false;
	}

	const uint16_t subdiv = MIN(p_input.subdivision_level, MAX_SUBDIVISION_LEVEL);
	const uint32_t micro_count = 1u << (2u * subdiv);
	const uint32_t bits_per_micro = (p_input.format == FORMAT_4_STATE) ? 2u : 1u;
	const uint32_t bytes_per_tri = MAX<uint32_t>((micro_count * bits_per_micro + 7u) / 8u, 1u);
	r_cpu.subdiv = subdiv;
	r_cpu.tri_indices.resize(p_input.triangle_count);

	constexpr uint32_t MAX_MICRO_COUNT = 1u << (2u * MAX_SUBDIVISION_LEVEL);
	MicroSamples sample_table[MAX_MICRO_COUNT];
	for (uint32_t m = 0; m < micro_count; m++) {
		sample_table[m] = make_micro_samples(bary_from_index(m, subdiv));
	}

	uint8_t scratch[(MAX_MICRO_COUNT * 2u + 7u) / 8u];

	for (uint32_t t = 0; t < p_input.triangle_count; t++) {
		const uint32_t src_id = p_input.triangle_alpha_ids[t];
		if (src_id >= p_input.alpha_source_count || p_input.alpha_sources[src_id].alpha_bytes.is_empty()) {
			r_cpu.tri_indices[t] = SPECIAL_UNKNOWN_OPAQUE;
			r_cpu.unknown_triangles++;
			continue;
		}
		const AlphaSource &src = p_input.alpha_sources[src_id];
		const float *uv = p_input.triangle_uvs + t * 6u;
		const float hi_cut = MIN(src.alpha_cut + 0.02f, 1.0f);
		const float lo_cut = MAX(src.alpha_cut - 0.02f, 0.0f);
		memset(scratch, 0, bytes_per_tri);
		bool all_opaque = true;
		bool all_transparent = true;
		bool any_definite = false;
		for (uint32_t m = 0; m < micro_count; m++) {
			const MicroSamples &samples = sample_table[m];
			uint32_t hi_pass = 0;
			uint32_t lo_fail = 0;
			uint32_t mid_pass = 0;
			for (uint32_t i = 0; i < 7u; i++) {
				const float u = samples.bw[i] * uv[0] + samples.bx[i] * uv[2] + samples.by[i] * uv[4];
				const float v = samples.bw[i] * uv[1] + samples.bx[i] * uv[3] + samples.by[i] * uv[5];
				const float a = _sample_alpha(src, u, v);
				if (a >= hi_cut) {
					hi_pass++;
				}
				if (a < lo_cut) {
					lo_fail++;
				}
				if (a >= src.alpha_cut) {
					mid_pass++;
				}
			}
			uint8_t state;
			if (hi_pass == 7u) {
				state = 1u;
			} else if (lo_fail == 7u) {
				state = 0u;
			} else if (p_input.format == FORMAT_2_STATE) {
				state = (mid_pass >= 4u) ? 1u : 0u;
			} else {
				state = (mid_pass >= 4u) ? 3u : 2u;
			}
			all_opaque = all_opaque && (state == 1u);
			all_transparent = all_transparent && (state == 0u);
			any_definite = any_definite || (state == 0u || state == 1u);
			const uint32_t bit_pos = m * bits_per_micro;
			scratch[bit_pos >> 3u] |= uint8_t(state << (bit_pos & 7u));
		}
		if (all_opaque) {
			r_cpu.tri_indices[t] = SPECIAL_OPAQUE;
			r_cpu.opaque_triangles++;
			continue;
		}
		if (all_transparent) {
			r_cpu.tri_indices[t] = SPECIAL_TRANSPARENT;
			r_cpu.transparent_triangles++;
			continue;
		}
		if (!any_definite) {
			r_cpu.tri_indices[t] = SPECIAL_UNKNOWN_OPAQUE;
			r_cpu.unknown_triangles++;
			continue;
		}
		const uint32_t desc_idx = r_cpu.descriptors.size();
		TriangleDescriptor desc;
		desc.data_offset = r_cpu.data_bytes.size();
		desc.subdivision_level = subdiv;
		desc.format = p_input.format;
		r_cpu.descriptors.push_back(desc);
		const uint32_t base = r_cpu.data_bytes.size();
		r_cpu.data_bytes.resize(base + bytes_per_tri);
		memcpy(r_cpu.data_bytes.ptr() + base, scratch, bytes_per_tri);
		r_cpu.tri_indices[t] = int32_t(desc_idx);
		r_cpu.encoded_triangles++;
	}

	return r_cpu.opaque_triangles > 0 || r_cpu.transparent_triangles > 0 || r_cpu.encoded_triangles > 0;
}

bool RayOmm::bake_and_create(const BakeInput &p_input, BuiltMicromap &r_out) {
	free_micromap(r_out);
	if (!is_hardware_omm_active()) {
		return false;
	}
	CpuBake cpu;
	if (!bake_cpu_data(p_input, cpu)) {
		return false;
	}
	r_out.opaque_triangles = cpu.opaque_triangles;
	r_out.transparent_triangles = cpu.transparent_triangles;
	r_out.unknown_triangles = cpu.unknown_triangles;
	r_out.encoded_triangles = cpu.encoded_triangles;

	if (cpu.descriptors.is_empty()) {
		TriangleDescriptor dummy;
		dummy.data_offset = 0;
		dummy.subdivision_level = 0;
		dummy.format = p_input.format;
		cpu.descriptors.push_back(dummy);
		cpu.data_bytes.resize(4);
		memset(cpu.data_bytes.ptr(), 0x55, 4);
	}

	RD *rd = RD::get_singleton();
	const BitField<RD::BufferCreationBits> omm_bits(RD::BUFFER_CREATION_DEVICE_ADDRESS_BIT | RD::BUFFER_CREATION_MICROMAP_BUILD_INPUT_READ_ONLY_BIT);
	const BitField<RD::BufferCreationBits> idx_bits(RD::BUFFER_CREATION_DEVICE_ADDRESS_BIT | RD::BUFFER_CREATION_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT | RD::BUFFER_CREATION_MICROMAP_BUILD_INPUT_READ_ONLY_BIT);

	r_out.data_buffer = rd->storage_buffer_create(cpu.data_bytes.size(), Span<uint8_t>(cpu.data_bytes.ptr(), cpu.data_bytes.size()), BitField<RD::StorageBufferUsage>(0), omm_bits);
	r_out.triangle_buffer = rd->storage_buffer_create(cpu.descriptors.size() * sizeof(TriangleDescriptor), Span<uint8_t>(reinterpret_cast<const uint8_t *>(cpu.descriptors.ptr()), cpu.descriptors.size() * sizeof(TriangleDescriptor)), BitField<RD::StorageBufferUsage>(0), omm_bits);
	r_out.index_buffer = rd->storage_buffer_create(cpu.tri_indices.size() * sizeof(int32_t), Span<uint8_t>(reinterpret_cast<const uint8_t *>(cpu.tri_indices.ptr()), cpu.tri_indices.size() * sizeof(int32_t)), BitField<RD::StorageBufferUsage>(0), idx_bits);
	if (r_out.data_buffer.is_null() || r_out.triangle_buffer.is_null() || r_out.index_buffer.is_null()) {
		free_micromap(r_out);
		return false;
	}

	RDD::OpacityMicromapUsageCount usage;
	usage.count = cpu.descriptors.size();
	usage.subdivision_level = (r_out.encoded_triangles > 0) ? cpu.subdiv : 0u;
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
	r_omm.unknown_triangles = 0;
	r_omm.encoded_triangles = 0;
}

} // namespace RendererRD
