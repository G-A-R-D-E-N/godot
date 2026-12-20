/**************************************************************************/
/*  baker_material_utils.cpp                                              */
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

#include "baker_material_utils.h"
#include "baker_material_utils_internal.h"

#include "GardenCore/baker/garden_texture_baker.h"

#include "core/variant/array.h"
#include "core/variant/variant.h"

#include <unordered_map>

namespace GardenBaker {
namespace mat_utils {
namespace {

constexpr int k_palette_chunk = 4096;

struct PalTap {
	int i0 = 0;
	int i1 = 0;
	double f = 0.0;
};

struct PaletteRowArgs {
	PackedByteArray pixels;
	PackedByteArray palette;
	int pal_w = 0;
	int pal_h = 0;
	double row = 0.0;
	int max_threads = 0;
};

struct CubeFaceInput {
	int size = 0;
	int row_offset = 0;
	bool linear = false;
	bool is_float = false;
	PackedByteArray bytes;
	PackedFloat32Array floats;
};

struct CubeRowSum {
	double r = 0.0;
	double g = 0.0;
	double b = 0.0;
	double sr = 0.0;
	double sg = 0.0;
	double sb = 0.0;
	double w = 0.0;
	bool ok = true;
};

struct CubeTintArgs {
	std::array<CubeFaceInput, 6> faces;
	bool has_ref = false;
	Vector3 ref_linear;
	int total_rows = 0;
	int max_threads = 0;
};

int clamp_int(int p_v, int p_lo, int p_hi) {
	return p_v < p_lo ? p_lo : (p_v > p_hi ? p_hi : p_v);
}

int saturate_floor_int(double p_v) {
	if (p_v >= 2147483647.0) {
		return std::numeric_limits<int>::max();
	}
	if (p_v <= -2147483648.0) {
		return std::numeric_limits<int>::min();
	}
	return static_cast<int>(p_v);
}

uint8_t round_to_byte_even(double p_v) {
	const double r = std::nearbyint(p_v);
	if (!(r > 0.0)) {
		return 0;
	}
	return r >= 255.0 ? uint8_t(255) : static_cast<uint8_t>(r);
}

PalTap make_pal_tap(double p_t, int p_n) {
	const double s = p_t * static_cast<double>(p_n) - 0.5;
	const double fl = std::floor(s);
	const int i = saturate_floor_int(fl);
	return { clamp_int(i, 0, p_n - 1), clamp_int(i + 1, 0, p_n - 1), s - fl };
}

double sample_pal_ch(const uint8_t *p_pal, int p_w, const PalTap &p_col, const PalTap &p_row, int p_c) {
	const auto px = [&](int p_x, int p_y) {
		return static_cast<double>(p_pal[(static_cast<size_t>(p_y) * size_t(p_w) + size_t(p_x)) * 4u + size_t(p_c)]) / 255.0;
	};
	const double r0 = px(p_col.i0, p_row.i0) * (1.0 - p_col.f) + px(p_col.i1, p_row.i0) * p_col.f;
	const double r1 = px(p_col.i0, p_row.i1) * (1.0 - p_col.f) + px(p_col.i1, p_row.i1) * p_col.f;
	return r0 * (1.0 - p_row.f) + r1 * p_row.f;
}

void build_palette_lut(const PaletteRowArgs &p_args, uint8_t r_lut[256 * 3]) {
	const double clamped_row = std::clamp(p_args.row, 0.0, 1.0);
	const PalTap row_tap = make_pal_tap(clamped_row, p_args.pal_h);
	const uint8_t *pal = p_args.palette.ptr();
	for (int g = 0; g < 256; g++) {
		const PalTap col_tap = make_pal_tap(static_cast<double>(g) / 255.0, p_args.pal_w);
		for (int c = 0; c < 3; c++) {
			r_lut[g * 3 + c] = round_to_byte_even(sample_pal_ch(pal, p_args.pal_w, col_tap, row_tap, c) * 255.0);
		}
	}
}

bool parse_palette_dims(const Dictionary &p_spec, int64_t p_pixel_bytes, String &r_err) {
	if (!p_spec.has("width") && !p_spec.has("height")) {
		return true;
	}
	const int w = int(p_spec.get("width", 0));
	const int h = int(p_spec.get("height", 0));
	int64_t px = 0;
	int64_t need = 0;
	if (!valid_dims(w, h, px) || !safe_mul_i64(px, 4, need) || p_pixel_bytes < need) {
		r_err = "invalid width/height for pixels buffer";
		return false;
	}
	return true;
}

bool parse_palette_row_args(const Dictionary &p_spec, PaletteRowArgs &r_args, String &r_err) {
	r_args.pixels = p_spec.get("pixels", PackedByteArray());
	r_args.palette = p_spec.get("palette", PackedByteArray());
	r_args.pal_w = int(p_spec.get("palette_width", 0));
	r_args.pal_h = int(p_spec.get("palette_height", 0));
	r_args.row = double(p_spec.get("row", 0.0));
	r_args.max_threads = int(p_spec.get("max_threads", 0));
	if (r_args.pixels.is_empty() || r_args.pixels.size() % 4 != 0) {
		r_err = "pixels must be non-empty RGBA8";
		return false;
	}
	int64_t pal_px = 0;
	int64_t pal_bytes = 0;
	if (!valid_dims(r_args.pal_w, r_args.pal_h, pal_px) || !safe_mul_i64(pal_px, 4, pal_bytes) || r_args.palette.size() != pal_bytes) {
		r_err = "palette buffer does not match palette_width x palette_height x 4";
		return false;
	}
	if (!std::isfinite(r_args.row)) {
		r_err = "row must be finite";
		return false;
	}
	return parse_palette_dims(p_spec, r_args.pixels.size(), r_err);
}

void remap_palette_chunk(const uint8_t *p_src, uint8_t *p_dst, const uint8_t *p_lut, int64_t p_start, int64_t p_end) {
	for (int64_t i = p_start; i < p_end; i++) {
		const size_t off = static_cast<size_t>(i) * 4u;
		const size_t li = static_cast<size_t>(p_src[off + 1u]) * 3u;
		p_dst[off + 0u] = p_lut[li + 0u];
		p_dst[off + 1u] = p_lut[li + 1u];
		p_dst[off + 2u] = p_lut[li + 2u];
		p_dst[off + 3u] = p_src[off + 3u];
	}
}

double cube_corner_angle(double p_u, double p_v) {
	return std::atan2(p_u * p_v, std::sqrt(1.0 + p_u * p_u + p_v * p_v));
}

bool build_face_solid_angles(int p_n, std::vector<double> &r_omega) {
	size_t count = 0;
	if (!safe_mul_size(size_t(p_n), size_t(p_n), count)) {
		return false;
	}
	std::vector<double> edge(size_t(p_n) + 1u);
	for (int i = 0; i <= p_n; i++) {
		edge[size_t(i)] = 2.0 * static_cast<double>(i) / static_cast<double>(p_n) - 1.0;
	}
	r_omega.resize(count);
	for (int y = 0; y < p_n; y++) {
		const double y0 = edge[size_t(y)];
		const double y1 = edge[size_t(y) + 1u];
		for (int x = 0; x < p_n; x++) {
			const double x0 = edge[size_t(x)];
			const double x1 = edge[size_t(x) + 1u];
			r_omega[size_t(y) * size_t(p_n) + size_t(x)] =
					cube_corner_angle(x1, y1) - cube_corner_angle(x0, y1) - cube_corner_angle(x1, y0) + cube_corner_angle(x0, y0);
		}
	}
	return true;
}

double channel_to_linear(double p_v, bool p_already_linear) {
	if (p_already_linear) {
		return p_v > 0.0 ? p_v : 0.0;
	}
	const double e = std::clamp(p_v, 0.0, 1.0);
	return srgb_to_linear_d(e);
}

bool parse_cube_face_buffer(const Dictionary &p_face, int64_t p_need, CubeFaceInput &r_in) {
	const Variant rgba8_v = p_face.get("rgba8", Variant());
	if (rgba8_v.get_type() == Variant::PACKED_BYTE_ARRAY) {
		r_in.bytes = rgba8_v;
		r_in.is_float = false;
		return r_in.bytes.size() == p_need;
	}
	const Variant rgbaf_v = p_face.get("rgbaf", Variant());
	if (rgbaf_v.get_type() == Variant::PACKED_FLOAT32_ARRAY) {
		r_in.floats = rgbaf_v;
		r_in.is_float = true;
		return r_in.floats.size() == p_need;
	}
	return false;
}

bool parse_cube_face(const Dictionary &p_face, CubeFaceInput &r_in, String &r_err) {
	const int w = int(p_face.get("width", 0));
	const int h = int(p_face.get("height", w));
	int64_t px = 0;
	int64_t need = 0;
	if (!valid_dims(w, h, px) || w != h || !safe_mul_i64(px, 4, need)) {
		r_err = "cube face must have valid square width/height";
		return false;
	}
	r_in.size = w;
	r_in.linear = bool(p_face.get("linear", false));
	if (!parse_cube_face_buffer(p_face, need, r_in)) {
		r_err = "cube face requires rgba8 or rgbaf matching width x width x 4";
		return false;
	}
	return true;
}

bool is_valid_ref_vec3(const Vector3 &p_ref) {
	if (!std::isfinite(p_ref.x) || !std::isfinite(p_ref.y) || !std::isfinite(p_ref.z)) {
		return false;
	}
	return p_ref.x > 1e-12f && p_ref.y > 1e-12f && p_ref.z > 1e-12f;
}

bool parse_ref_linear(const Dictionary &p_spec, CubeTintArgs &r_args, String &r_err) {
	if (!p_spec.has("reference_linear")) {
		return true;
	}
	const Variant v = p_spec.get("reference_linear", Variant());
	Vector3 ref;
	if (v.get_type() == Variant::VECTOR3) {
		ref = v;
	} else if (v.get_type() == Variant::PACKED_FLOAT32_ARRAY) {
		const PackedFloat32Array a = v;
		if (a.size() != 3) {
			r_err = "reference_linear must have 3 components";
			return false;
		}
		ref = Vector3(a[0], a[1], a[2]);
	} else {
		r_err = "reference_linear must be Vector3 or PackedFloat32Array(3)";
		return false;
	}
	if (!is_valid_ref_vec3(ref)) {
		r_err = "reference_linear must be finite and > 1e-12";
		return false;
	}
	r_args.has_ref = true;
	r_args.ref_linear = ref;
	return true;
}

bool parse_cube_tint_args(const Dictionary &p_spec, CubeTintArgs &r_args, String &r_err) {
	const Array faces = p_spec.get("faces", Array());
	if (faces.size() != 6) {
		r_err = "faces must contain exactly 6 cubemap faces";
		return false;
	}
	r_args.max_threads = int(p_spec.get("max_threads", 0));
	int total_rows = 0;
	for (int f = 0; f < 6; f++) {
		if (!parse_cube_face(Dictionary(faces[f]), r_args.faces[size_t(f)], r_err)) {
			return false;
		}
		r_args.faces[size_t(f)].row_offset = total_rows;
		if (total_rows > std::numeric_limits<int>::max() - r_args.faces[size_t(f)].size) {
			r_err = "cubemap row count overflow";
			return false;
		}
		total_rows += r_args.faces[size_t(f)].size;
	}
	r_args.total_rows = total_rows;
	return parse_ref_linear(p_spec, r_args, r_err);
}

void read_cube_pixel(const CubeFaceInput &p_face, size_t p_idx, double r_rgb[3], bool &r_ok) {
	if (p_face.is_float) {
		const float *ptr = p_face.floats.ptr() + p_idx;
		if (!std::isfinite(ptr[0]) || !std::isfinite(ptr[1]) || !std::isfinite(ptr[2])) {
			r_ok = false;
			return;
		}
		r_rgb[0] = ptr[0];
		r_rgb[1] = ptr[1];
		r_rgb[2] = ptr[2];
		return;
	}
	const uint8_t *ptr = p_face.bytes.ptr() + p_idx;
	r_rgb[0] = static_cast<double>(ptr[0]) / 255.0;
	r_rgb[1] = static_cast<double>(ptr[1]) / 255.0;
	r_rgb[2] = static_cast<double>(ptr[2]) / 255.0;
}

CubeRowSum sum_cube_row(const CubeFaceInput &p_face, const std::vector<double> &p_omega, int p_y) {
	CubeRowSum s;
	const int n = p_face.size;
	const size_t row_base = size_t(p_y) * size_t(n);
	for (int x = 0; x < n; x++) {
		double rgb[3] = { 0.0, 0.0, 0.0 };
		read_cube_pixel(p_face, (row_base + size_t(x)) * 4u, rgb, s.ok);
		if (!s.ok) {
			return s;
		}
		const double w = p_omega[row_base + size_t(x)];
		s.r += w * channel_to_linear(rgb[0], p_face.linear);
		s.g += w * channel_to_linear(rgb[1], p_face.linear);
		s.b += w * channel_to_linear(rgb[2], p_face.linear);
		s.sr += w * rgb[0];
		s.sg += w * rgb[1];
		s.sb += w * rgb[2];
		s.w += w;
	}
	return s;
}

int find_cube_face_for_row(const CubeTintArgs &p_args, int p_global_row) {
	for (int f = 5; f >= 0; f--) {
		if (p_global_row >= p_args.faces[size_t(f)].row_offset) {
			return f;
		}
	}
	return 0;
}

bool prepare_solid_angle_tables(const CubeTintArgs &p_args, std::unordered_map<int, std::vector<double>> &r_tables) {
	for (int f = 0; f < 6; f++) {
		const int n = p_args.faces[size_t(f)].size;
		if (r_tables.find(n) != r_tables.end()) {
			continue;
		}
		std::vector<double> omega;
		if (!build_face_solid_angles(n, omega)) {
			return false;
		}
		r_tables.emplace(n, std::move(omega));
	}
	return true;
}

bool reduce_cube_rows(const std::vector<CubeRowSum> &p_rows, CubeRowSum &r_total) {
	for (const CubeRowSum &rs : p_rows) {
		if (!rs.ok) {
			return false;
		}
		r_total.r += rs.r;
		r_total.g += rs.g;
		r_total.b += rs.b;
		r_total.sr += rs.sr;
		r_total.sg += rs.sg;
		r_total.sb += rs.sb;
		r_total.w += rs.w;
	}
	return r_total.w > 0.0 && std::isfinite(r_total.w);
}

Dictionary finish_palette_row(const PackedByteArray &p_out, const uint8_t p_lut[256 * 3], int64_t p_pixel_count) {
	PackedByteArray lut_out;
	if (lut_out.resize(256 * 3) != OK) {
		return make_fail("failed to allocate lut buffer");
	}
	std::copy(p_lut, p_lut + 256 * 3, lut_out.ptrw());
	Dictionary res;
	res["ok"] = true;
	res["pixels"] = p_out;
	res["lut"] = lut_out;
	res["pixel_count"] = p_pixel_count;
	return res;
}

} // namespace
} // namespace mat_utils

Dictionary bake_palette_row_v1(const Dictionary &p_spec) {
	using namespace mat_utils;
	PaletteRowArgs args;
	String err;
	if (!parse_palette_row_args(p_spec, args, err)) {
		return make_fail(err);
	}
	uint8_t lut[256 * 3];
	build_palette_lut(args, lut);
	PackedByteArray out;
	if (out.resize(args.pixels.size()) != OK) {
		return make_fail("failed to allocate output pixels buffer");
	}
	const int64_t pixel_count = args.pixels.size() / 4;
	const int chunks = static_cast<int>((pixel_count + k_palette_chunk - 1) / k_palette_chunk);
	const uint8_t *src = args.pixels.ptr();
	uint8_t *dst = out.ptrw();
	auto body = [&](int p_chunk) {
		const int64_t start = int64_t(p_chunk) * k_palette_chunk;
		const int64_t end = std::min<int64_t>(start + k_palette_chunk, pixel_count);
		remap_palette_chunk(src, dst, lut, start, end);
	};
	parallel_for(chunks, args.max_threads, body);
	return finish_palette_row(out, lut, pixel_count);
}

Dictionary compute_cube_tint_v1(const Dictionary &p_spec) {
	using namespace mat_utils;
	CubeTintArgs args;
	String err;
	if (!parse_cube_tint_args(p_spec, args, err)) {
		return make_fail(err);
	}
	std::unordered_map<int, std::vector<double>> tables;
	if (!prepare_solid_angle_tables(args, tables)) {
		return make_fail("failed to build solid-angle table");
	}
	std::vector<CubeRowSum> rows(static_cast<size_t>(args.total_rows));
	auto body = [&](int p_row) {
		const int f = find_cube_face_for_row(args, p_row);
		const CubeFaceInput &face = args.faces[size_t(f)];
		rows[size_t(p_row)] = sum_cube_row(face, tables.at(face.size), p_row - face.row_offset);
	};
	parallel_for(args.total_rows, args.max_threads, body);
	CubeRowSum total;
	if (!reduce_cube_rows(rows, total)) {
		return make_fail("cubemap contains non-finite pixels or zero solid-angle weight");
	}
	const Vector3 lin(static_cast<float>(total.r / total.w), static_cast<float>(total.g / total.w), static_cast<float>(total.b / total.w));
	const Vector3 stored(static_cast<float>(total.sr / total.w), static_cast<float>(total.sg / total.w), static_cast<float>(total.sb / total.w));
	Dictionary res;
	res["ok"] = true;
	res["linear_mean"] = lin;
	res["stored_mean"] = stored;
	res["weight_sum"] = total.w;
	if (args.has_ref) {
		res["parity_ratio"] = Vector3(lin.x / args.ref_linear.x, lin.y / args.ref_linear.y, lin.z / args.ref_linear.z);
	}
	return res;
}

Dictionary bake_skin_scatter_v1(const Dictionary &p_spec) {
	return mat_utils::run_skin_scatter_v1(p_spec);
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::bake_skin_scatter_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_skin_scatter_v1(p_spec);
}

Dictionary GardenTextureBaker::bake_palette_row_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_palette_row_v1(p_spec);
}

Dictionary GardenTextureBaker::compute_cube_tint_v1(const Dictionary &p_spec) {
	return GardenBaker::compute_cube_tint_v1(p_spec);
}
