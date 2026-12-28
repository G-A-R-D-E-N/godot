/**************************************************************************/
/*  ray_omm.h                                                             */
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

#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "servers/rendering/rendering_device.h"

namespace RendererRD {

class RayOmm {
public:
	enum Format : uint16_t {
		FORMAT_2_STATE = 1,
		FORMAT_4_STATE = 2,
	};

	static constexpr int16_t SPECIAL_TRANSPARENT = -1;
	static constexpr int16_t SPECIAL_OPAQUE = -2;
	static constexpr int16_t SPECIAL_UNKNOWN_TRANSPARENT = -3;
	static constexpr int16_t SPECIAL_UNKNOWN_OPAQUE = -4;
	static constexpr uint16_t MAX_SUBDIVISION_LEVEL = 3;
	static constexpr uint32_t INVALID_ALPHA_SOURCE = 0xFFFFFFFFu;

	struct TriangleDescriptor {
		uint32_t data_offset = 0;
		uint16_t subdivision_level = 0;
		uint16_t format = FORMAT_4_STATE;
	};

	static_assert(sizeof(TriangleDescriptor) == 8);

	struct AlphaSource {
		Vector<uint8_t> alpha_bytes;
		uint32_t width = 0;
		uint32_t height = 0;
		float alpha_cut = 0.5f;
		float uv_scale[2] = { 1.0f, 1.0f };
		float uv_offset[2] = { 0.0f, 0.0f };
		bool invert_alpha = false;
	};

	struct BakeInput {
		const float *triangle_uvs = nullptr;
		const uint32_t *triangle_alpha_ids = nullptr;
		const AlphaSource *alpha_sources = nullptr;
		uint32_t alpha_source_count = 0;
		uint32_t triangle_count = 0;
		uint16_t subdivision_level = 2;
		Format format = FORMAT_4_STATE;
	};

	struct CpuBake {
		LocalVector<uint8_t> data_bytes;
		LocalVector<TriangleDescriptor> descriptors;
		LocalVector<int32_t> tri_indices;
		uint16_t subdiv = 0;
		uint32_t opaque_triangles = 0;
		uint32_t transparent_triangles = 0;
		uint32_t unknown_triangles = 0;
		uint32_t encoded_triangles = 0;
	};

	struct BuiltMicromap {
		RID micromap;
		RID data_buffer;
		RID triangle_buffer;
		RID index_buffer;
		LocalVector<RDD::OpacityMicromapUsageCount> usage_counts;
		uint64_t storage_bytes = 0;
		uint32_t opaque_triangles = 0;
		uint32_t transparent_triangles = 0;
		uint32_t unknown_triangles = 0;
		uint32_t encoded_triangles = 0;
	};

	class AlphaCache {
	public:
		static constexpr uint64_t MAX_CACHE_BYTES = 32ull * 1024ull * 1024ull;
		static constexpr uint32_t MAX_CACHE_ENTRIES = 256u;

		struct Entry {
			RID backing_rd;
			uint64_t data_version = 0;
			uint32_t width = 0;
			uint32_t height = 0;
			Vector<uint8_t> alpha_bytes;
			bool valid = false;
		};

		const Entry *get_or_extract(RID p_texture_rid);
		void clear() {
			cache.clear();
			cached_bytes = 0;
		}
		bool is_empty() const { return cache.is_empty(); }

	private:
		HashMap<RID, Entry> cache;
		uint64_t cached_bytes = 0;
	};

	struct BaryTri {
		float u[3];
		float v[3];
	};

	static bool is_hardware_omm_active();
	static BaryTri bary_from_index(uint32_t p_micro_idx, uint32_t p_subdiv);
	static bool bake_cpu_data(const BakeInput &p_input, CpuBake &r_cpu);
	static bool bake_and_create(const BakeInput &p_input, BuiltMicromap &r_out);
	static void free_micromap(BuiltMicromap &r_omm);

private:
	static float _sample_alpha(const AlphaSource &p_src, float p_u, float p_v);
	static uint8_t _classify_micro_triangle(const AlphaSource &p_src, const float *p_uv, const BaryTri &p_bary, Format p_format);
};

} // namespace RendererRD
