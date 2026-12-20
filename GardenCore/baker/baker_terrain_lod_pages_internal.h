/**************************************************************************/
/*  baker_terrain_lod_pages_internal.h                                    */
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

#include "core/string/ustring.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace GardenBaker {
namespace terrain_lod_detail {

constexpr int k_patch_quads = 32;
constexpr int k_patch_verts = k_patch_quads + 1; // 33
constexpr int k_apron = 2;
constexpr int k_page_verts = k_patch_verts + 2 * k_apron; // 37
constexpr int k_cell_verts = k_patch_verts * k_patch_verts; // 1089
constexpr int k_page_height_floats = k_page_verts * k_page_verts; // 1369
constexpr int k_colour_channels = 4;
constexpr int k_colour_page_bytes = k_cell_verts * k_colour_channels; // 4356
constexpr int k_cell_rgb_bytes = k_cell_verts * 3;
constexpr int k_cell_surface_bytes = k_cell_verts * k_colour_channels;
constexpr int k_max_root_level = 7;
constexpr int k_ring_level = 4;
constexpr int k_ring_stride = 1 << k_ring_level; // 16
constexpr int k_ring_points_per_cell = k_patch_quads / k_ring_stride; // 2
constexpr int k_max_ring_root_level = 11;
constexpr int k_ring_align = 1 << k_max_root_level; // 128
constexpr int k_algorithm_version = 2;
constexpr float k_outside_linear = 0.18f;
constexpr float k_no_layer_grey = 0.5f;
constexpr float k_default_angle_deg = 22.0f;
constexpr float k_max_angle_deg = 45.0f;
constexpr float k_angle_steps = 5.0f;
constexpr float k_lod_noise_scale = 3.778f;
constexpr float k_lod_noise_bias = 2.006f;
constexpr float k_surface_def_roughness = 0.9f;
constexpr float k_surface_def_f0 = 0.04f;
constexpr float k_surface_def_ao = 1.0f;
constexpr float k_surface_def_diffuse_rough = 0.6f;
constexpr int64_t k_max_sample_grid_elems = 1LL << 26; // 64M elements guard
constexpr int64_t k_max_cell_span = 4096;
constexpr uint64_t k_max_dds_bytes = 1ULL << 29;

struct NodeId {
	int32_t level = 0;
	int32_t x = 0;
	int32_t y = 0;

	int32_t size_cells() const { return 1 << level; }
	int32_t min_cell_x() const { return x << level; }
	int32_t min_cell_y() const { return y << level; }
	int32_t sample_stride() const { return 1 << level; }

	NodeId child(int p_quad) const {
		return { level - 1, (x << 1) | (p_quad & 1), (y << 1) | ((p_quad >> 1) & 1) };
	}

	bool operator==(const NodeId &p_o) const {
		return level == p_o.level && x == p_o.x && y == p_o.y;
	}
};

struct NodeIdHash {
	size_t operator()(const NodeId &p_id) const {
		uint64_t h = uint64_t(uint32_t(p_id.level)) * 0x9E3779B97F4A7C15ULL;
		h ^= uint64_t(uint32_t(p_id.x)) * 0xBF58476D1CE4E5B9ULL + (h << 6) + (h >> 2);
		h ^= uint64_t(uint32_t(p_id.y)) * 0x94D049BB133111EBULL + (h << 6) + (h >> 2);
		return static_cast<size_t>(h);
	}
};

struct CellCoord {
	int32_t x = 0;
	int32_t y = 0;

	bool operator==(const CellCoord &p_o) const { return x == p_o.x && y == p_o.y; }
};

struct CellCoordHash {
	size_t operator()(const CellCoord &p_c) const {
		uint64_t k = (uint64_t(uint32_t(p_c.x)) << 32) | uint64_t(uint32_t(p_c.y));
		k ^= k >> 30;
		k *= 0xBF58476D1CE4E5B9ULL;
		k ^= k >> 27;
		k *= 0x94D049BB133111EBULL;
		k ^= k >> 31;
		return static_cast<size_t>(k);
	}
};

struct RingData {
	bool present = false;
	bool has_colours = false;
	int32_t min_cell_x = 0;
	int32_t min_cell_y = 0;
	int32_t width_cells = 0;
	int32_t height_cells = 0;
	int32_t points_x = 0;
	int32_t points_y = 0;
	std::vector<float> heights;
	std::vector<float> colours;

	bool covers(int64_t p_i, int64_t p_j) const;
	float sample_height(int64_t p_i, int64_t p_j) const;
	void sample_colour(int64_t p_i, int64_t p_j, float r_rgba[4]) const;
};

struct RingLayout {
	int32_t origin_cell_x = 0;
	int32_t origin_cell_y = 0;
	int32_t width_cells = 0;
	int32_t height_cells = 0;
	int32_t root_level = 0;
	int32_t box_x = 0;
	int32_t box_y = 0;
	int32_t box_w = 0;
	int32_t box_h = 0;
	int32_t ring_x = 0;
	int32_t ring_y = 0;
	int32_t ring_w = 0;
	int32_t ring_h = 0;

	bool in_box(const NodeId &p_id) const;
	bool exists(const NodeId &p_id) const;
};

struct TreeDesc {
	int32_t origin_cell_x = 0;
	int32_t origin_cell_y = 0;
	int32_t width_cells = 0;
	int32_t height_cells = 0;
	int32_t root_level = 0;
	bool sparse = false;
	RingLayout layout;
	std::vector<NodeId> nodes;
	std::unordered_map<NodeId, int64_t, NodeIdHash> node_to_slot;
};

struct HeightField {
	float default_height = 0.0f;
	int32_t min_x = 0;
	int32_t min_y = 0;
	int32_t max_x = 0;
	int32_t max_y = 0;
	const float *data = nullptr;
	std::unordered_map<CellCoord, int64_t, CellCoordHash> cell_to_idx;

	bool try_sample(int64_t p_i, int64_t p_j, float &r_h) const;
	float sample(int64_t p_i, int64_t p_j, const RingData &p_ring) const;
};

struct ColourField {
	uint8_t default_rgb[3] = { 188, 188, 188 };
	uint8_t default_angle = 110;
	uint8_t default_surface[4] = { 230, 51, 255, 153 };
	const uint8_t *rgb_data = nullptr;
	const uint8_t *angle_data = nullptr;
	const uint8_t *surface_data = nullptr;
	bool has_angles = false;
	bool has_surface = false;
	std::unordered_map<CellCoord, int64_t, CellCoordHash> rgb_cells;
	std::unordered_map<CellCoord, int64_t, CellCoordHash> surface_cells;
};

inline int64_t floor_div(int64_t p_a, int64_t p_b) {
	int64_t q = p_a / p_b;
	if ((p_a % p_b != 0) && ((p_a < 0) != (p_b < 0))) {
		q--;
	}
	return q;
}

inline int32_t ceil_div(int32_t p_a, int32_t p_b) {
	return (p_a + p_b - 1) / p_b;
}

inline int32_t nodes_across(int32_t p_cells, int32_t p_level) {
	return (p_cells + (1 << p_level) - 1) >> p_level;
}

inline bool mul_overflows_i64(int64_t p_a, int64_t p_b, int64_t &r_out) {
	if (p_a < 0 || p_b < 0) {
		return true;
	}
	if (p_a == 0 || p_b == 0) {
		r_out = 0;
		return false;
	}
	if (p_a > INT64_MAX / p_b) {
		return true;
	}
	r_out = p_a * p_b;
	return false;
}

inline float round_half_to_even(float p_v) {
	const float fl = std::floor(p_v);
	const float frac = p_v - fl;
	if (frac > 0.5f) {
		return fl + 1.0f;
	}
	if (frac < 0.5f) {
		return fl;
	}
	const int64_t iv = static_cast<int64_t>(fl);
	return (iv & 1) != 0 ? fl + 1.0f : fl;
}

inline uint8_t encode_angle(float p_degrees) {
	const float clamped = std::clamp(p_degrees, 0.0f, k_max_angle_deg);
	return static_cast<uint8_t>(round_half_to_even(clamped * k_angle_steps));
}

inline float decode_angle(uint8_t p_encoded) {
	return float(p_encoded) / k_angle_steps;
}

inline uint8_t pack_surface_channel(int p_ch, float p_value) {
	const float unit = std::clamp(p_value, 0.0f, 1.0f);
	const float mapped = (p_ch == 1) ? std::sqrt(unit) : unit;
	return static_cast<uint8_t>(round_half_to_even(mapped * 255.0f));
}

inline float unpack_surface_channel(int p_ch, uint8_t p_value) {
	const float unit = float(p_value) / 255.0f;
	return (p_ch == 1) ? (unit * unit) : unit;
}

struct SrgbTables {
	float byte_to_linear[256] = {};
	float thresholds[255] = {};

	SrgbTables() {
		for (int i = 0; i < 256; i++) {
			const double s = double(i) / 255.0;
			const double lin = (s <= 0.04045) ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
			byte_to_linear[i] = float(lin);
		}
		for (int k = 0; k < 255; k++) {
			const double s = (double(k) + 0.5) / 255.0;
			const double lin = (s <= 0.04045) ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
			thresholds[k] = float(lin);
		}
	}
};

inline const SrgbTables &srgb_tables() {
	static const SrgbTables tables;
	return tables;
}

inline float srgb_byte_to_linear(uint8_t p_b) {
	return srgb_tables().byte_to_linear[p_b];
}

inline uint8_t srgb_linear_to_byte(float p_linear) {
	if (!(p_linear > 0.0f)) {
		return 0;
	}
	if (p_linear >= 1.0f) {
		return 255;
	}
	const float *thr = srgb_tables().thresholds;
	int lo = 0;
	int hi = 255;
	while (lo < hi) {
		const int mid = (lo + hi) >> 1;
		if (thr[mid] < p_linear) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return static_cast<uint8_t>(lo);
}

inline bool is_finite_f32(float p_v) {
	return std::isfinite(p_v);
}

inline bool all_finite(const float *p_ptr, int64_t p_count) {
	for (int64_t i = 0; i < p_count; i++) {
		if (!std::isfinite(p_ptr[i])) {
			return false;
		}
	}
	return true;
}

inline Dictionary make_error(const String &p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = p_msg;
	return out;
}

void dispatch_group_task(void (*p_func)(void *, uint32_t), void *p_ctx, int64_t p_count, int p_max_threads, const char *p_desc);

bool parse_ring_data(const Dictionary &p_spec, RingData &r_ring, String &r_error);
bool compute_ring_layout(const HeightField &p_hf, const RingData &p_ring, RingLayout &r_lay, String &r_error);

bool bake_colour_stage(
		const Dictionary &p_spec,
		const TreeDesc &p_tree,
		const RingData &p_ring,
		int p_max_threads,
		Dictionary &r_out,
		String &r_error);

bool bake_noise_stage(
		const Dictionary &p_spec,
		int p_max_threads,
		Dictionary &r_out,
		String &r_error);

bool bake_lod_texture_stage(
		const Dictionary &p_spec,
		Dictionary &r_out,
		String &r_error);

} // namespace terrain_lod_detail
} // namespace GardenBaker
