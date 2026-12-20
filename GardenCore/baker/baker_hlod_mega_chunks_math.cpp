/**************************************************************************/
/*  baker_hlod_mega_chunks_math.cpp                                       */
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

#include "baker_hlod_mega_chunks_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace GardenBaker {
namespace hlod_mega_detail {
namespace {

constexpr double k_pi = 3.14159265358979323846;

Vec3d cross_d(const Vec3d &p_a, const Vec3d &p_b) {
	return {
		p_a.y * p_b.z - p_a.z * p_b.y,
		p_a.z * p_b.x - p_a.x * p_b.z,
		p_a.x * p_b.y - p_a.y * p_b.x,
	};
}

Vec3d orthogonal_vec(const Vec3d &p_n, const Vec3d &p_t) {
	const double d = p_n.x * p_t.x + p_n.y * p_t.y + p_n.z * p_t.z;
	double x = p_t.x - p_n.x * d;
	double y = p_t.y - p_n.y * d;
	double z = p_t.z - p_n.z * d;
	const double l = std::sqrt(x * x + y * y + z * z);
	if (l > 1e-6) {
		return { x / l, y / l, z / l };
	}
	const Vec3d alt = cross_d({ p_n.z, -p_n.x, p_n.y }, p_n);
	const double al = std::sqrt(alt.x * alt.x + alt.y * alt.y + alt.z * alt.z);
	if (al > 1e-6) {
		return { alt.x / al, alt.y / al, alt.z / al };
	}
	return std::fabs(p_n.x) < 0.9 ? orthogonal_vec(p_n, { 1.0, 0.0, 0.0 }) : orthogonal_vec(p_n, { 0.0, 1.0, 0.0 });
}

Quat4d basis_to_quat_trace(const Vec3d &p_t, const Vec3d &p_b, const Vec3d &p_n, double p_trace) {
	const double s = 0.5 / std::sqrt(p_trace + 1.0);
	return { 0.25 / s, (p_n.y - p_b.z) * s, (p_t.z - p_n.x) * s, (p_b.x - p_t.y) * s };
}

Quat4d basis_to_quat(const Vec3d &p_t, const Vec3d &p_b, const Vec3d &p_n) {
	const double trace = p_t.x + p_b.y + p_n.z;
	if (trace > 0.0) {
		return basis_to_quat_trace(p_t, p_b, p_n, trace);
	}
	if (p_t.x > p_b.y && p_t.x > p_n.z) {
		const double s = 2.0 * std::sqrt(std::max(1e-12, 1.0 + p_t.x - p_b.y - p_n.z));
		return { (p_n.y - p_b.z) / s, 0.25 * s, (p_t.y + p_b.x) / s, (p_t.z + p_n.x) / s };
	}
	if (p_b.y > p_n.z) {
		const double s = 2.0 * std::sqrt(std::max(1e-12, 1.0 + p_b.y - p_t.x - p_n.z));
		return { (p_t.z - p_n.x) / s, (p_t.y + p_b.x) / s, 0.25 * s, (p_b.z + p_n.y) / s };
	}
	const double s = 2.0 * std::sqrt(std::max(1e-12, 1.0 + p_n.z - p_t.x - p_b.y));
	return { (p_b.x - p_t.y) / s, (p_t.z + p_n.x) / s, (p_b.z + p_n.y) / s, 0.25 * s };
}

int8_t pack_snorm_byte(float p_v) {
	if (!std::isfinite(p_v)) {
		return 0;
	}
	const double clamped = std::clamp(double(p_v), -1.0, 1.0) * 127.0;
	return static_cast<int8_t>(std::clamp(static_cast<int>(round_half_to_even(clamped)), -127, 127));
}

bool valid_uv_pair(float p_u, float p_w) {
	constexpr float half_uv = k_mega_uv_scale * 0.5f;
	return std::isfinite(p_u) && std::isfinite(p_w) && std::fabs(p_u) <= half_uv && std::fabs(p_w) <= half_uv;
}

void pack_single_vertex_normal_attr(
		const uint8_t *p_vert,
		const uint8_t *p_attr,
		int32_t p_normal_base,
		int32_t p_v,
		PrepackedData &r_out) {
	const int64_t sa = int64_t(p_v) * k_attr_stride;
	const int64_t no = int64_t(p_normal_base) + int64_t(p_v) * k_normal_stride;
	const Vec3d n = oct_decode_d(read_u16_le(p_vert + no) / 65535.0, read_u16_le(p_vert + no + 2) / 65535.0);
	double sign = 1.0;
	const Vec3d t = oct_tangent_decode(read_u16_le(p_vert + no + 4), read_u16_le(p_vert + no + 6), sign);
	double angle = 0.0;
	const Vec3d axis = axis_angle_encode(n, t, sign, angle);
	double ou = 0.0;
	double ov = 0.0;
	oct_encode_d(axis, ou, ov);
	r_out.angles[size_t(p_v)] = unorm16(angle);
	const int64_t dn = int64_t(p_v) * k_comp_normal_stride;
	write_u16_le(r_out.normals.data() + dn, unorm16(ou));
	write_u16_le(r_out.normals.data() + dn + 2, unorm16(ov));
	const int64_t da = int64_t(p_v) * k_comp_attr_stride;
	const float u = read_f32_le(p_attr + sa + k_uv_offset);
	const float w = read_f32_le(p_attr + sa + k_uv_offset + 4);
	std::memcpy(r_out.attributes.data() + da + k_colour_offset, p_attr + sa + k_colour_offset, 4);
	write_u16_le(r_out.attributes.data() + da + k_uv_offset, unorm16(double(u) / double(k_mega_uv_scale) + 0.5));
	write_u16_le(r_out.attributes.data() + da + k_uv_offset + 2, unorm16(double(w) / double(k_mega_uv_scale) + 0.5));
	std::memcpy(r_out.attributes.data() + da + k_dst_c0_offset, p_attr + sa + k_src_c0_offset, 8);
	std::memcpy(r_out.attributes.data() + da + k_dst_c1_offset, p_attr + sa + k_src_c1_offset, 4);
	std::memcpy(r_out.attributes.data() + da + k_dst_c2_offset, p_attr + sa + k_src_c2_offset, 4);
}

bool in_page_box(float p_x, float p_y, float p_z, const Vec3f &p_page_origin) {
	if (!std::isfinite(p_x) || !std::isfinite(p_y) || !std::isfinite(p_z)) {
		return false;
	}
	return p_x >= p_page_origin.x && p_x <= p_page_origin.x + k_page_span_xz &&
			p_y >= p_page_origin.y && p_y <= p_page_origin.y + k_page_span_y &&
			p_z >= p_page_origin.z && p_z <= p_page_origin.z + k_page_span_xz;
}

Vec3f tri_centroid(const float *p_pos, const int32_t *p_idx, int32_t p_tri) {
	constexpr float third = 1.0f / 3.0f;
	const int64_t t = int64_t(p_tri) * 3;
	const int64_t v0 = int64_t(p_idx[t]) * 3;
	const int64_t v1 = int64_t(p_idx[t + 1]) * 3;
	const int64_t v2 = int64_t(p_idx[t + 2]) * 3;
	return {
		(p_pos[v0] + p_pos[v1] + p_pos[v2]) * third,
		(p_pos[v0 + 1] + p_pos[v1 + 1] + p_pos[v2 + 1]) * third,
		(p_pos[v0 + 2] + p_pos[v1 + 2] + p_pos[v2 + 2]) * third,
	};
}

void expand_aabb(Aabb3f &r_box, float p_x, float p_y, float p_z) {
	r_box.min_x = std::min(r_box.min_x, p_x);
	r_box.max_x = std::max(r_box.max_x, p_x);
	r_box.min_y = std::min(r_box.min_y, p_y);
	r_box.max_y = std::max(r_box.max_y, p_y);
	r_box.min_z = std::min(r_box.min_z, p_z);
	r_box.max_z = std::max(r_box.max_z, p_z);
}

Aabb3f init_empty_aabb() {
	const float inf = std::numeric_limits<float>::infinity();
	return { inf, inf, inf, -inf, -inf, -inf };
}

Aabb3f compute_centroid_bounds(const MortonSlice &p_slice) {
	Aabb3f box = init_empty_aabb();
	for (int32_t k = 0; k < p_slice.count; k++) {
		const Vec3f c = tri_centroid(p_slice.positions, p_slice.indices, p_slice.start_tri + k);
		expand_aabb(box, c.x, c.y, c.z);
	}
	return box;
}

void reorder_triangles(const MortonSlice &p_slice, const std::vector<int32_t> &p_order) {
	const int64_t base = int64_t(p_slice.start_tri) * 3;
	const size_t n3 = size_t(p_slice.count) * 3;
	std::vector<int32_t> sorted_idx(n3);
	for (int32_t k = 0; k < p_slice.count; k++) {
		const int64_t src = int64_t(p_slice.start_tri + p_order[size_t(k)]) * 3;
		const size_t dst = size_t(k) * 3;
		sorted_idx[dst] = p_slice.indices[src];
		sorted_idx[dst + 1] = p_slice.indices[src + 1];
		sorted_idx[dst + 2] = p_slice.indices[src + 2];
	}
	std::memcpy(p_slice.indices + base, sorted_idx.data(), n3 * sizeof(int32_t));
	if (p_slice.normals == nullptr) {
		return;
	}
	std::vector<float> sorted_norm(n3);
	for (int32_t k = 0; k < p_slice.count; k++) {
		const int64_t src = int64_t(p_slice.start_tri + p_order[size_t(k)]) * 3;
		const size_t dst = size_t(k) * 3;
		sorted_norm[dst] = p_slice.normals[src];
		sorted_norm[dst + 1] = p_slice.normals[src + 1];
		sorted_norm[dst + 2] = p_slice.normals[src + 2];
	}
	std::memcpy(p_slice.normals + base, sorted_norm.data(), n3 * sizeof(float));
}

bool decode_uncompressed_positions(const SurfaceJob &p_job, std::vector<float> &r_pos, String &r_err) {
	const int64_t needed = int64_t(p_job.vertex_count) * k_pos_stride;
	if (p_job.vertex_data.size() < needed) {
		r_err = "vertex_data too small for uncompressed positions";
		return false;
	}
	const uint8_t *src = p_job.vertex_data.ptr();
	r_pos.resize(size_t(p_job.vertex_count) * 3);
	for (int32_t v = 0; v < p_job.vertex_count; v++) {
		const int64_t o = int64_t(v) * k_pos_stride;
		const float x = read_f32_le(src + o);
		const float y = read_f32_le(src + o + 4);
		const float z = read_f32_le(src + o + 8);
		if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
			r_err = "non-finite vertex position";
			return false;
		}
		r_pos[size_t(v) * 3] = x;
		r_pos[size_t(v) * 3 + 1] = y;
		r_pos[size_t(v) * 3 + 2] = z;
	}
	return true;
}

bool decode_compressed_positions(const SurfaceJob &p_job, std::vector<float> &r_pos, String &r_err) {
	const int64_t needed = int64_t(p_job.vertex_count) * k_comp_pos_stride;
	if (p_job.vertex_data.size() < needed) {
		r_err = "vertex_data too small for compressed positions";
		return false;
	}
	const uint8_t *src = p_job.vertex_data.ptr();
	const float sx = p_job.aabb_size.x / 65535.0f;
	const float sy = p_job.aabb_size.y / 65535.0f;
	const float sz = p_job.aabb_size.z / 65535.0f;
	r_pos.resize(size_t(p_job.vertex_count) * 3);
	for (int32_t v = 0; v < p_job.vertex_count; v++) {
		const int64_t o = int64_t(v) * k_comp_pos_stride;
		const float x = p_job.aabb_pos.x + float(read_u16_le(src + o)) * sx;
		const float y = p_job.aabb_pos.y + float(read_u16_le(src + o + 2)) * sy;
		const float z = p_job.aabb_pos.z + float(read_u16_le(src + o + 4)) * sz;
		if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
			r_err = "non-finite compressed vertex position";
			return false;
		}
		r_pos[size_t(v) * 3] = x;
		r_pos[size_t(v) * 3 + 1] = y;
		r_pos[size_t(v) * 3 + 2] = z;
	}
	return true;
}

} // namespace

uint16_t read_u16_le(const uint8_t *p_src) {
	return uint16_t(p_src[0]) | (uint16_t(p_src[1]) << 8);
}

int32_t read_i32_le(const uint8_t *p_src) {
	const uint32_t u = uint32_t(p_src[0]) | (uint32_t(p_src[1]) << 8) |
			(uint32_t(p_src[2]) << 16) | (uint32_t(p_src[3]) << 24);
	int32_t out = 0;
	std::memcpy(&out, &u, sizeof(out));
	return out;
}

float read_f32_le(const uint8_t *p_src) {
	const uint32_t u = uint32_t(p_src[0]) | (uint32_t(p_src[1]) << 8) |
			(uint32_t(p_src[2]) << 16) | (uint32_t(p_src[3]) << 24);
	float out = 0.0f;
	std::memcpy(&out, &u, sizeof(out));
	return out;
}

void write_u16_le(uint8_t *p_dst, uint16_t p_val) {
	p_dst[0] = uint8_t(p_val & 0xFFu);
	p_dst[1] = uint8_t((p_val >> 8) & 0xFFu);
}

void write_i32_le(uint8_t *p_dst, int32_t p_val) {
	uint32_t u = 0;
	std::memcpy(&u, &p_val, sizeof(u));
	p_dst[0] = uint8_t(u & 0xFFu);
	p_dst[1] = uint8_t((u >> 8) & 0xFFu);
	p_dst[2] = uint8_t((u >> 16) & 0xFFu);
	p_dst[3] = uint8_t((u >> 24) & 0xFFu);
}

double round_half_to_even(double p_v) {
	if (!std::isfinite(p_v)) {
		return 0.0;
	}
	const double fl = std::floor(p_v);
	const double frac = p_v - fl;
	if (frac < 0.5) {
		return fl;
	}
	if (frac > 0.5) {
		return fl + 1.0;
	}
	return (std::fmod(fl, 2.0) == 0.0) ? fl : (fl + 1.0);
}

uint16_t unorm16(double p_v) {
	if (!std::isfinite(p_v)) {
		return 0;
	}
	const double r = round_half_to_even(p_v * 65535.0);
	return static_cast<uint16_t>(std::clamp(r, 0.0, 65535.0));
}

uint32_t pack_snorm4x8(float p_x, float p_y, float p_z, float p_w) {
	const uint32_t bx = uint32_t(uint8_t(pack_snorm_byte(p_x)));
	const uint32_t by = uint32_t(uint8_t(pack_snorm_byte(p_y)));
	const uint32_t bz = uint32_t(uint8_t(pack_snorm_byte(p_z)));
	const uint32_t bw = uint32_t(uint8_t(pack_snorm_byte(p_w)));
	return bx | (by << 8) | (bz << 16) | (bw << 24);
}

uint32_t expand_bits10(uint32_t p_v) {
	p_v &= 0x3FFu;
	p_v = (p_v | (p_v << 16)) & 0x030000FFu;
	p_v = (p_v | (p_v << 8)) & 0x0300F00Fu;
	p_v = (p_v | (p_v << 4)) & 0x030C30C3u;
	p_v = (p_v | (p_v << 2)) & 0x09249249u;
	return p_v;
}

uint32_t morton_3d(uint32_t p_x, uint32_t p_y, uint32_t p_z) {
	return expand_bits10(p_x) | (expand_bits10(p_y) << 1) | (expand_bits10(p_z) << 2);
}

void oct_encode_d(const Vec3d &p_v, double &r_u, double &r_v) {
	const double l = std::fabs(p_v.x) + std::fabs(p_v.y) + std::fabs(p_v.z);
	if (l <= 0.0 || !std::isfinite(l)) {
		r_u = 0.5;
		r_v = 0.5;
		return;
	}
	const double x = p_v.x / l;
	const double y = p_v.y / l;
	const double z = p_v.z / l;
	if (z >= 0.0) {
		r_u = x * 0.5 + 0.5;
		r_v = y * 0.5 + 0.5;
		return;
	}
	const double ox = (1.0 - std::fabs(y)) * (x >= 0.0 ? 1.0 : -1.0);
	const double oy = (1.0 - std::fabs(x)) * (y >= 0.0 ? 1.0 : -1.0);
	r_u = ox * 0.5 + 0.5;
	r_v = oy * 0.5 + 0.5;
}

Vec3d oct_decode_d(double p_u, double p_v) {
	const double ox = p_u * 2.0 - 1.0;
	const double oy = p_v * 2.0 - 1.0;
	const double z = 1.0 - std::fabs(ox) - std::fabs(oy);
	const double x = z < 0.0 ? (1.0 - std::fabs(oy)) * (ox >= 0.0 ? 1.0 : -1.0) : ox;
	const double y = z < 0.0 ? (1.0 - std::fabs(ox)) * (oy >= 0.0 ? 1.0 : -1.0) : oy;
	const double l = std::sqrt(x * x + y * y + z * z);
	return l > 1e-12 ? Vec3d{ x / l, y / l, z / l } : Vec3d{ 0.0, 1.0, 0.0 };
}

Vec3f oct_decode_u16_f(const uint8_t *p_src) {
	float ox = float(read_u16_le(p_src)) * (2.0f / 65535.0f) - 1.0f;
	float oy = float(read_u16_le(p_src + 2)) * (2.0f / 65535.0f) - 1.0f;
	const float oz = 1.0f - std::fabs(ox) - std::fabs(oy);
	if (oz < 0.0f) {
		const float tx = ox;
		ox = (1.0f - std::fabs(oy)) * (tx >= 0.0f ? 1.0f : -1.0f);
		oy = (1.0f - std::fabs(tx)) * (oy >= 0.0f ? 1.0f : -1.0f);
	}
	const float len = std::sqrt(ox * ox + oy * oy + oz * oz);
	return len > 1e-6f ? Vec3f{ ox / len, oy / len, oz / len } : Vec3f{ 0.0f, 1.0f, 0.0f };
}

Vec3d oct_tangent_decode(uint16_t p_qu, uint16_t p_qv, double &r_sign) {
	const double u = double(p_qu) / 65535.0;
	const double v0 = double(p_qv) / 65535.0;
	r_sign = v0 < 0.5 ? -1.0 : 1.0;
	const double v = ((r_sign < 0.0 ? 1.0 - v0 : v0) - 0.5) * 2.0;
	return oct_decode_d(u, std::clamp(v, 0.0, 1.0));
}

Vec3d axis_angle_encode(const Vec3d &p_n, const Vec3d &p_t, double p_sign, double &r_angle01) {
	const double nl = std::sqrt(p_n.x * p_n.x + p_n.y * p_n.y + p_n.z * p_n.z);
	const Vec3d n = nl > 1e-12 ? Vec3d{ p_n.x / nl, p_n.y / nl, p_n.z / nl } : Vec3d{ 0.0, 1.0, 0.0 };
	const Vec3d t = orthogonal_vec(n, p_t);
	Quat4d q = basis_to_quat(t, cross_d(n, t), n);
	if (q.w < 0.0) {
		q = { -q.w, -q.x, -q.y, -q.z };
	}
	const double vl = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
	const double angle = 2.0 * std::atan2(vl, q.w);
	r_angle01 = p_sign < 0.0
			? std::clamp((1.0 - angle / k_pi) * 0.5, 0.0, 0.49999)
			: std::clamp((angle / k_pi) * 0.5 + 0.5, 0.500008, 1.0);
	return vl > 1e-12 ? Vec3d{ q.x / vl, q.y / vl, q.z / vl } : Vec3d{ 0.0, 0.0, 1.0 };
}

bool compute_page_bounds(const Aabb3f &p_box, Vec3f &r_origin) {
	r_origin.x = std::floor(p_box.min_x / k_origin_snap_xz) * k_origin_snap_xz;
	r_origin.y = std::floor(p_box.min_y / k_origin_snap_y) * k_origin_snap_y;
	r_origin.z = std::floor(p_box.min_z / k_origin_snap_xz) * k_origin_snap_xz;
	return p_box.max_x <= r_origin.x + k_page_span_xz &&
			p_box.max_y <= r_origin.y + k_page_span_y &&
			p_box.max_z <= r_origin.z + k_page_span_xz;
}

bool compute_local_bounds(const float *p_positions, int32_t p_vertex_count, Aabb3f &r_out) {
	if (p_positions == nullptr || p_vertex_count <= 0) {
		return false;
	}
	Aabb3f box = init_empty_aabb();
	for (int32_t v = 0; v < p_vertex_count; v++) {
		const int64_t o = int64_t(v) * 3;
		expand_aabb(box, p_positions[o], p_positions[o + 1], p_positions[o + 2]);
	}
	r_out = box;
	return true;
}

PrepackedData prepack_normals_and_attributes(
		const uint8_t *p_vert,
		const uint8_t *p_attr,
		int64_t p_vert_len,
		int64_t p_attr_len,
		int32_t p_vertex_count) {
	PrepackedData out;
	const int64_t min_vert = int64_t(p_vertex_count) * (k_pos_stride + k_normal_stride);
	const int64_t min_attr = int64_t(p_vertex_count) * k_attr_stride;
	if (p_vertex_count <= 0 || p_vert == nullptr || p_attr == nullptr || p_vert_len < min_vert || p_attr_len < min_attr) {
		return out;
	}
	for (int32_t v = 0; v < p_vertex_count; v++) {
		const int64_t sa = int64_t(v) * k_attr_stride + k_uv_offset;
		if (!valid_uv_pair(read_f32_le(p_attr + sa), read_f32_le(p_attr + sa + 4))) {
			return out;
		}
	}
	out.normals.resize(size_t(p_vertex_count) * k_comp_normal_stride);
	out.angles.resize(size_t(p_vertex_count));
	out.attributes.resize(size_t(p_vertex_count) * k_comp_attr_stride);
	const int32_t normal_base = p_vertex_count * k_pos_stride;
	for (int32_t v = 0; v < p_vertex_count; v++) {
		pack_single_vertex_normal_attr(p_vert, p_attr, normal_base, v, out);
	}
	out.ok = true;
	return out;
}

bool try_pack_positions_with_prepacked(
		const uint8_t *p_vert,
		const PrepackedData &p_pre,
		const Vec3f &p_origin,
		const Vec3f &p_page_origin,
		std::vector<uint8_t> &r_out) {
	const size_t vc = p_pre.angles.size();
	if (!p_pre.ok || p_vert == nullptr || vc == 0) {
		return false;
	}
	std::vector<uint8_t> pos_out(vc * size_t(k_comp_pos_stride));
	for (size_t v = 0; v < vc; v++) {
		const size_t po = v * size_t(k_pos_stride);
		const float wx = read_f32_le(p_vert + po) + p_origin.x;
		const float wy = read_f32_le(p_vert + po + 4) + p_origin.y;
		const float wz = read_f32_le(p_vert + po + 8) + p_origin.z;
		if (!in_page_box(wx, wy, wz, p_page_origin)) {
			return false;
		}
		const size_t dp = v * size_t(k_comp_pos_stride);
		write_u16_le(pos_out.data() + dp, unorm16(double(wx - p_page_origin.x) / double(k_page_span_xz)));
		write_u16_le(pos_out.data() + dp + 2, unorm16(double(wy - p_page_origin.y) / double(k_page_span_y)));
		write_u16_le(pos_out.data() + dp + 4, unorm16(double(wz - p_page_origin.z) / double(k_page_span_xz)));
		write_u16_le(pos_out.data() + dp + 6, p_pre.angles[v]);
	}
	r_out = std::move(pos_out);
	return true;
}

void sort_bucket_by_morton(const MortonSlice &p_slice) {
	if (p_slice.count <= 1) {
		return;
	}
	const Aabb3f box = compute_centroid_bounds(p_slice);
	const float inv_x = box.max_x > box.min_x ? 1023.0f / (box.max_x - box.min_x) : 0.0f;
	const float inv_y = box.max_y > box.min_y ? 1023.0f / (box.max_y - box.min_y) : 0.0f;
	const float inv_z = box.max_z > box.min_z ? 1023.0f / (box.max_z - box.min_z) : 0.0f;
	std::vector<uint32_t> keys(static_cast<size_t>(p_slice.count), 0);
	std::vector<int32_t> order(static_cast<size_t>(p_slice.count), 0);
	for (int32_t k = 0; k < p_slice.count; k++) {
		const Vec3f c = tri_centroid(p_slice.positions, p_slice.indices, p_slice.start_tri + k);
		const uint32_t qx = uint32_t(std::clamp(int((c.x - box.min_x) * inv_x + 0.5f), 0, 1023));
		const uint32_t qy = uint32_t(std::clamp(int((c.y - box.min_y) * inv_y + 0.5f), 0, 1023));
		const uint32_t qz = uint32_t(std::clamp(int((c.z - box.min_z) * inv_z + 0.5f), 0, 1023));
		keys[size_t(k)] = morton_3d(qx, qy, qz);
		order[size_t(k)] = k;
	}
	std::stable_sort(order.begin(), order.end(), [&keys](int32_t p_a, int32_t p_b) {
		return keys[size_t(p_a)] < keys[size_t(p_b)];
	});
	reorder_triangles(p_slice, order);
}

Aabb3f build_chunk_bounds(const float *p_pos, const int32_t *p_idx, int32_t p_first, int32_t p_count) {
	Aabb3f box = init_empty_aabb();
	const int64_t end = int64_t(p_first) + int64_t(p_count);
	for (int64_t i = p_first; i < end; i++) {
		const int64_t v = int64_t(p_idx[i]) * 3;
		expand_aabb(box, p_pos[v], p_pos[v + 1], p_pos[v + 2]);
	}
	return box;
}

bool decode_positions(const SurfaceJob &p_job, std::vector<float> &r_pos, String &r_err) {
	return p_job.compressed
			? decode_compressed_positions(p_job, r_pos, r_err)
			: decode_uncompressed_positions(p_job, r_pos, r_err);
}

bool decode_indices(const SurfaceJob &p_job, std::vector<int32_t> &r_idx, String &r_err) {
	const int64_t ic = p_job.index_count;
	const int64_t idx_size = (p_job.vertex_count > 0 && p_job.vertex_count <= 65536) ? 2 : 4;
	if (p_job.index_data.size() < ic * idx_size) {
		r_err = "index_data too small for index_count";
		return false;
	}
	const uint8_t *src = p_job.index_data.ptr();
	r_idx.resize(size_t(ic));
	for (int64_t i = 0; i < ic; i++) {
		const int32_t val = idx_size == 2 ? int32_t(read_u16_le(src + i * 2)) : read_i32_le(src + i * 4);
		if (val < 0 || val >= p_job.vertex_count) {
			r_err = "index out of vertex_count bounds";
			return false;
		}
		r_idx[size_t(i)] = val;
	}
	return true;
}

} // namespace hlod_mega_detail
} // namespace GardenBaker
