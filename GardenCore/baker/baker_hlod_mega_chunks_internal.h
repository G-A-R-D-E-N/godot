/**************************************************************************/
/*  baker_hlod_mega_chunks_internal.h                                     */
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
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include <cstdint>
#include <vector>

namespace GardenBaker {
namespace hlod_mega_detail {

constexpr int k_pos_stride = 12;
constexpr int k_normal_stride = 8;
constexpr int k_attr_stride = 28;
constexpr int k_comp_pos_stride = 8;
constexpr int k_comp_normal_stride = 4;
constexpr int k_comp_attr_stride = 24;
constexpr int k_colour_offset = 0;
constexpr int k_uv_offset = 4;
constexpr int k_src_c0_offset = 12;
constexpr int k_src_c1_offset = 20;
constexpr int k_src_c2_offset = 24;
constexpr int k_dst_c0_offset = 8;
constexpr int k_dst_c1_offset = 16;
constexpr int k_dst_c2_offset = 20;
constexpr int k_min_chunk_tris = 64;
constexpr int k_default_chunk_tris = 2048;
constexpr int k_default_group_size = 4;
constexpr int k_min_group_tris = 64;
constexpr double k_group_error_ratio = 0.04;
constexpr double k_min_group_error = 0.05;
constexpr float k_page_span_xz = 6120.0f;
constexpr float k_origin_snap_xz = 1224.0f;
constexpr float k_page_span_y = 1530.0f;
constexpr float k_origin_snap_y = 306.0f;
constexpr float k_mega_uv_scale = 64.0f;

struct Vec3f {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
};

struct Vec3d {
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;
};

struct Quat4d {
	double w = 1.0;
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;
};

struct Aabb3f {
	float min_x = 0.0f;
	float min_y = 0.0f;
	float min_z = 0.0f;
	float max_x = 0.0f;
	float max_y = 0.0f;
	float max_z = 0.0f;
};

struct Cone4f {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	float cutoff = 1.0f;
};

struct MegaChunk {
	Aabb3f bounds;
	int32_t first_index = 0;
	int32_t index_count = 0;
	Cone4f cone;
	float self_error = 0.0f;
	float parent_error = 0.0f;
};

struct ClusterNode {
	int32_t id = 0;
	int32_t group_id = 0;
	int32_t parent_group_id = -1;
	Vec3d center;
	double radius = 0.0;
	Vec3d parent_center;
	double parent_radius = 0.0;
	double self_error = 0.0;
	double parent_error = 0.0;
	Vec3d cone_axis{ 0.0, 1.0, 0.0 };
	double cone_cutoff = 1.0;
	int32_t first_index = 0;
	int32_t triangle_count = 0;
};

struct PrepackedData {
	bool ok = false;
	std::vector<uint8_t> normals;
	std::vector<uint16_t> angles;
	std::vector<uint8_t> attributes;
};

struct SurfaceJob {
	int32_t surface_index = 0;
	int32_t vertex_count = 0;
	int32_t index_count = 0;
	int32_t max_tris_per_chunk = k_default_chunk_tris;
	bool billboard = false;
	bool overlay = false;
	bool compressed = false;
	bool allow_special = false;
	bool pack_positions = false;
	bool has_origin = false;
	bool has_page_origin = false;
	Vec3f origin;
	Vec3f page_origin;
	Vec3f aabb_pos;
	Vec3f aabb_size;
	PackedByteArray vertex_data;
	PackedByteArray attribute_data;
	PackedByteArray index_data;
	PackedByteArray materials_cull_back;
	bool has_dag = false;
	int32_t dag_group_size = k_default_group_size;
	Array dag_simplified_groups;
};

struct SurfaceResult {
	bool ok = false;
	bool skipped = false;
	int32_t surface_index = 0;
	String error_message;
	int32_t total_leaf_indices = 0;
	std::vector<int32_t> source_indices;
	std::vector<MegaChunk> chunks;
	int32_t bucket_counts[7] = {};
	bool has_bucket_counts = false;
	bool has_local_bounds = false;
	Aabb3f local_bounds;
	PrepackedData prepacked;
	bool compressed_positions_ok = false;
	std::vector<uint8_t> compressed_positions;
	bool has_dag = false;
	std::vector<int32_t> dag_indices;
	std::vector<ClusterNode> dag_nodes;
};

struct DagInput {
	const float *positions = nullptr;
	int32_t vertex_count = 0;
	const int32_t *leaf_indices = nullptr;
	int32_t leaf_index_count = 0;
	std::vector<ClusterNode> leaves;
	int32_t group_size = k_default_group_size;
	std::vector<std::vector<int32_t>> simplified_groups;
};

struct DagOutput {
	bool ok = false;
	String error_message;
	std::vector<int32_t> all_indices;
	std::vector<ClusterNode> nodes;
};

struct MortonSlice {
	const float *positions = nullptr;
	int32_t *indices = nullptr;
	float *normals = nullptr;
	int32_t start_tri = 0;
	int32_t count = 0;
};

uint16_t read_u16_le(const uint8_t *p_src);
int32_t read_i32_le(const uint8_t *p_src);
float read_f32_le(const uint8_t *p_src);
void write_u16_le(uint8_t *p_dst, uint16_t p_val);
void write_i32_le(uint8_t *p_dst, int32_t p_val);

double round_half_to_even(double p_v);
uint16_t unorm16(double p_v);
uint32_t pack_snorm4x8(float p_x, float p_y, float p_z, float p_w);
uint32_t expand_bits10(uint32_t p_v);
uint32_t morton_3d(uint32_t p_x, uint32_t p_y, uint32_t p_z);

void oct_encode_d(const Vec3d &p_v, double &r_u, double &r_v);
Vec3d oct_decode_d(double p_u, double p_v);
Vec3f oct_decode_u16_f(const uint8_t *p_src);
Vec3d oct_tangent_decode(uint16_t p_qu, uint16_t p_qv, double &r_sign);
Vec3d axis_angle_encode(const Vec3d &p_n, const Vec3d &p_t, double p_sign, double &r_angle01);

bool compute_page_bounds(const Aabb3f &p_box, Vec3f &r_origin);
bool compute_local_bounds(const float *p_positions, int32_t p_vertex_count, Aabb3f &r_out);
PrepackedData prepack_normals_and_attributes(const uint8_t *p_vert, const uint8_t *p_attr, int64_t p_vert_len, int64_t p_attr_len, int32_t p_vertex_count);
bool try_pack_positions_with_prepacked(const uint8_t *p_vert, const PrepackedData &p_pre, const Vec3f &p_origin, const Vec3f &p_page_origin, std::vector<uint8_t> &r_out);

void sort_bucket_by_morton(const MortonSlice &p_slice);
Aabb3f build_chunk_bounds(const float *p_pos, const int32_t *p_idx, int32_t p_first, int32_t p_count);
bool decode_positions(const SurfaceJob &p_job, std::vector<float> &r_pos, String &r_err);
bool decode_indices(const SurfaceJob &p_job, std::vector<int32_t> &r_idx, String &r_err);

double group_error_for_radius(double p_radius);
DagOutput build_two_level_dag(const DagInput &p_input);
void process_surface_job(const SurfaceJob &p_job, SurfaceResult &r_res);

} // namespace hlod_mega_detail
} // namespace GardenBaker
