/**************************************************************************/
/*  baker_terrain_cell.cpp                                                */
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

#include "baker_terrain_cell.h"

#include "garden_texture_baker.h"

#include "core/variant/array.h"

#include <algorithm>
#include <cmath>

#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace GardenBaker {
namespace {

constexpr float k_quad_size = 128.0f;

Dictionary make_error(const char *p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = String(p_msg);
	return out;
}

Vector3 normalize_or_zero(float p_x, float p_y, float p_z) {
	const float lengthsq = p_x * p_x + p_y * p_y + p_z * p_z;
	if (lengthsq == 0.0f) {
		return Vector3(0.0f, 0.0f, 0.0f);
	}
	const float length = std::sqrt(lengthsq);
	return Vector3(p_x / length, p_y / length, p_z / length);
}

float sample_alpha_bilinear(const float *p_grid, int p_px, int p_py) {
	constexpr int last = TERRAIN_CELL_ALPHA_GRID - 1;
	const float fx = static_cast<float>(p_px) / static_cast<float>(TERRAIN_CELL_SPLAT_RES - 1) * static_cast<float>(last);
	const float fy = static_cast<float>(p_py) / static_cast<float>(TERRAIN_CELL_SPLAT_RES - 1) * static_cast<float>(last);
	const int x0 = std::min(static_cast<int>(std::floor(fx)), last);
	const int y0 = std::min(static_cast<int>(std::floor(fy)), last);
	const int x1 = std::min(x0 + 1, last);
	const int y1 = std::min(y0 + 1, last);
	const float tx = fx - static_cast<float>(x0);
	const float ty = fy - static_cast<float>(y0);
	const float c00 = p_grid[y0 * TERRAIN_CELL_ALPHA_GRID + x0];
	const float c10 = p_grid[y0 * TERRAIN_CELL_ALPHA_GRID + x1];
	const float c01 = p_grid[y1 * TERRAIN_CELL_ALPHA_GRID + x0];
	const float c11 = p_grid[y1 * TERRAIN_CELL_ALPHA_GRID + x1];
	const float top = c00 * (1.0f - tx) + c10 * tx;
	const float bot = c01 * (1.0f - tx) + c11 * tx;
	return top * (1.0f - ty) + bot * ty;
}

uint8_t weight_byte(float p_value) {
	if (!(p_value > 0.0f)) {
		return 0;
	}
	if (p_value >= 1.0f) {
		return 255;
	}
	return static_cast<uint8_t>(p_value * 255.0f);
}

template <typename T, typename P>
void copy_to_packed(const std::vector<T> &p_src, P &r_dst) {
	r_dst.resize(static_cast<int64_t>(p_src.size()));
	std::copy(p_src.begin(), p_src.end(), r_dst.ptrw());
}

template <typename T, typename P>
Array pack_quadrants(const std::vector<T> (&p_src)[4]) {
	Array out;
	for (int q = 0; q < 4; q++) {
		P packed;
		copy_to_packed(p_src[q], packed);
		out.push_back(packed);
	}
	return out;
}

struct CellSpec {
	PackedFloat32Array elevation;
	PackedFloat32Array canonical;
	PackedByteArray colors;
	PackedFloat32Array splat[4];
	float scale = 0.0f;
};

bool read_packed_f32(const Dictionary &p_spec, const char *p_key, PackedFloat32Array &r_out) {
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant v = p_spec[p_key];
	if (v.get_type() != Variant::PACKED_FLOAT32_ARRAY) {
		return false;
	}
	r_out = v;
	return true;
}

bool scale_geometry_finite(float p_scale) {
	const float step = k_quad_size * p_scale;
	const float max_pos = (static_cast<float>(TERRAIN_CELL_VERTS - 1) * k_quad_size) * p_scale;
	return std::isfinite(step) && std::isfinite(2.0f * step) && std::isfinite(max_pos);
}

bool heights_finite(const PackedFloat32Array &p_heights, float p_scale) {
	const int64_t count = p_heights.size();
	const float *data = p_heights.ptr();
	for (int64_t i = 0; i < count; i++) {
		const float h = data[i];
		if (!std::isfinite(h) || !std::isfinite(h * p_scale)) {
			return false;
		}
	}
	return true;
}

const char *parse_heights(const Dictionary &p_spec, CellSpec &r_out) {
	if (!read_packed_f32(p_spec, "elevation", r_out.elevation) || !read_packed_f32(p_spec, "canonical", r_out.canonical)) {
		return "elevation and canonical must be PackedFloat32Array";
	}
	const bool has_canonical = r_out.canonical.size() != 0;
	if (has_canonical ? r_out.canonical.size() != TERRAIN_CELL_RING * TERRAIN_CELL_RING
					  : r_out.elevation.size() != TERRAIN_CELL_VERTS * TERRAIN_CELL_VERTS) {
		return "heights must be 33x33 elevation or 35x35 canonical";
	}
	const PackedFloat32Array &heights = has_canonical ? r_out.canonical : r_out.elevation;
	if (!heights_finite(heights, r_out.scale)) {
		return "heights must be finite after scaling";
	}
	return nullptr;
}

const char *parse_spec(const Dictionary &p_spec, CellSpec &r_out) {
	if (!p_spec.has("scale")) {
		return "scale is required";
	}
	const Variant scale = p_spec["scale"];
	if (scale.get_type() != Variant::FLOAT && scale.get_type() != Variant::INT) {
		return "scale must be a number";
	}
	r_out.scale = static_cast<float>(double(scale));
	if (!std::isfinite(r_out.scale) || r_out.scale <= 0.0f) {
		return "scale must be positive and finite";
	}
	if (!scale_geometry_finite(r_out.scale)) {
		return "scale overflows terrain geometry";
	}
	if (const char *err = parse_heights(p_spec, r_out)) {
		return err;
	}
	if (p_spec.has("colors")) {
		const Variant c = p_spec["colors"];
		if (c.get_type() != Variant::PACKED_BYTE_ARRAY) {
			return "colors must be PackedByteArray";
		}
		r_out.colors = c;
		if (r_out.colors.size() < TERRAIN_CELL_VERTS * TERRAIN_CELL_VERTS * 3) {
			return "colors must hold 33x33 RGB bytes";
		}
	}
	if (!p_spec.has("splat_weights")) {
		return "splat_weights is required";
	}
	const Variant sw = p_spec["splat_weights"];
	if (sw.get_type() != Variant::ARRAY) {
		return "splat_weights must be an Array";
	}
	const Array weights = sw;
	if (weights.size() != 4) {
		return "splat_weights must hold four quadrants";
	}
	constexpr int grid = TERRAIN_CELL_ALPHA_GRID * TERRAIN_CELL_ALPHA_GRID;
	for (int q = 0; q < 4; q++) {
		const Variant w = weights[q];
		if (w.get_type() != Variant::PACKED_FLOAT32_ARRAY) {
			return "each quadrant splat must be PackedFloat32Array";
		}
		r_out.splat[q] = w;
		const int64_t n = r_out.splat[q].size();
		if (n % grid != 0 || n / grid > TERRAIN_CELL_MAX_SLOTS) {
			return "quadrant splat must hold at most 8 grids of 17x17";
		}
	}
	return nullptr;
}

} // namespace

namespace {

struct VertexSource {
	const float *elevation;
	const float *canonical;
	const uint8_t *colors;
	float scale;
};

struct VertexBuffers {
	std::vector<Vector3> &verts;
	std::vector<Vector3> &normals;
	std::vector<Color> &colors;
	TerrainCellMesh &out;
};

struct QuadrantSlice {
	const std::vector<Vector3> &verts;
	const std::vector<Vector3> &normals;
	const std::vector<Color> &colors;
	TerrainCellMesh &out;
	int quadrant;
	int x0;
	int y0;
};

void compute_vertex(int x, int y, const VertexSource &p_src, VertexBuffers &r_buf) {
	constexpr int n = TERRAIN_CELL_VERTS;
	constexpr int ring = TERRAIN_CELL_RING;
	const int vi = x * n + y;
	const float step = k_quad_size * p_src.scale;
	const float h = p_src.canonical != nullptr ? p_src.canonical[(y + 1) * ring + x + 1] : p_src.elevation[y * n + x];
	r_buf.verts[vi] = Vector3(static_cast<float>(x) * k_quad_size * p_src.scale, h * p_src.scale, -(static_cast<float>(y) * k_quad_size) * p_src.scale);
	r_buf.out.heights[vi] = h * p_src.scale;

	float hx0, hx1, hy0, hy1, dx, dy;
	if (p_src.canonical != nullptr) {
		hx0 = p_src.canonical[(y + 1) * ring + x];
		hx1 = p_src.canonical[(y + 1) * ring + x + 2];
		hy0 = p_src.canonical[y * ring + x + 1];
		hy1 = p_src.canonical[(y + 2) * ring + x + 1];
		dx = dy = 2.0f * step;
	} else {
		hx0 = x > 0 ? p_src.elevation[y * n + x - 1] : h;
		hx1 = x < n - 1 ? p_src.elevation[y * n + x + 1] : h;
		hy0 = y > 0 ? p_src.elevation[(y - 1) * n + x] : h;
		hy1 = y < n - 1 ? p_src.elevation[(y + 1) * n + x] : h;
		dx = (x > 0 && x < n - 1) ? 2.0f * step : step;
		dy = (y > 0 && y < n - 1) ? 2.0f * step : step;
	}
	const float dhdx = (hx1 - hx0) * p_src.scale / dx;
	const float dhdy = (hy1 - hy0) * p_src.scale / dy;
	r_buf.normals[vi] = normalize_or_zero(-dhdx, 1.0f, dhdy);
}

void compute_vertices(const VertexSource &p_src, VertexBuffers &r_buf) {
	constexpr int n = TERRAIN_CELL_VERTS;
	for (int x = 0; x < n; x++) {
		for (int y = 0; y < n; y++) {
			const int vi = x * n + y;
			compute_vertex(x, y, p_src, r_buf);
			if (p_src.colors != nullptr) {
				const int c = (y * n + x) * 3;
				r_buf.colors[vi] = Color(p_src.colors[c] / 255.0f, p_src.colors[c + 1] / 255.0f, p_src.colors[c + 2] / 255.0f);
			}
		}
	}
}

void copy_quadrant_vertex(int lx, int ly, QuadrantSlice &r_dst) {
	constexpr int n = TERRAIN_CELL_VERTS;
	constexpr int qv = TERRAIN_CELL_QUAD_VERTS;
	const int src = (r_dst.x0 + lx) * n + (r_dst.y0 + ly);
	const int dst = lx * qv + ly;
	r_dst.out.vertices[r_dst.quadrant][dst] = r_dst.verts[src];
	r_dst.out.normals[r_dst.quadrant][dst] = r_dst.normals[src];
	r_dst.out.uvs[r_dst.quadrant][dst] = Vector2(static_cast<float>(lx) / static_cast<float>(qv - 1), static_cast<float>(ly) / static_cast<float>(qv - 1));
	if (!r_dst.colors.empty()) {
		r_dst.out.colors[r_dst.quadrant][dst] = r_dst.colors[src];
	}
}

void split_quadrants(const std::vector<Vector3> &p_verts, const std::vector<Vector3> &p_normals, const std::vector<Color> &p_colors, TerrainCellMesh &r_out) {
	constexpr int qv = TERRAIN_CELL_QUAD_VERTS;
	for (int q = 0; q < 4; q++) {
		const int x0 = (q & 1) != 0 ? TERRAIN_CELL_QUADS / 2 : 0;
		const int y0 = (q & 2) != 0 ? TERRAIN_CELL_QUADS / 2 : 0;
		r_out.vertices[q].resize(qv * qv);
		r_out.normals[q].resize(qv * qv);
		r_out.uvs[q].resize(qv * qv);
		if (!p_colors.empty()) {
			r_out.colors[q].resize(qv * qv);
		} else {
			r_out.colors[q].clear();
		}
		QuadrantSlice dst{ p_verts, p_normals, p_colors, r_out, q, x0, y0 };
		for (int lx = 0; lx < qv; lx++) {
			for (int ly = 0; ly < qv; ly++) {
				copy_quadrant_vertex(lx, ly, dst);
			}
		}
	}
}

void build_indices(TerrainCellMesh &r_out) {
	constexpr int qv = TERRAIN_CELL_QUAD_VERTS;
	r_out.indices.clear();
	r_out.indices.reserve((qv - 1) * (qv - 1) * 6);
	for (int lx = 0; lx < qv - 1; lx++) {
		for (int ly = 0; ly < qv - 1; ly++) {
			const int i00 = lx * qv + ly;
			const int i10 = (lx + 1) * qv + ly;
			const int i01 = lx * qv + ly + 1;
			const int i11 = (lx + 1) * qv + ly + 1;
			const int quad[6] = { i00, i01, i10, i10, i01, i11 };
			r_out.indices.insert(r_out.indices.end(), quad, quad + 6);
		}
	}
}

void build_faces(const std::vector<Vector3> &p_verts, TerrainCellMesh &r_out) {
	constexpr int n = TERRAIN_CELL_VERTS;
	r_out.faces.clear();
	r_out.faces.reserve(TERRAIN_CELL_QUADS * TERRAIN_CELL_QUADS * 6);
	for (int x = 0; x < TERRAIN_CELL_QUADS; x++) {
		for (int y = 0; y < TERRAIN_CELL_QUADS; y++) {
			const int i00 = x * n + y;
			const int i10 = (x + 1) * n + y;
			const int i01 = x * n + y + 1;
			const int i11 = (x + 1) * n + y + 1;
			const int quad[6] = { i00, i01, i10, i10, i01, i11 };
			for (int i : quad) {
				r_out.faces.push_back(p_verts[i]);
			}
		}
	}
}

void write_splat_pixel(const float *p_weights, int p_slots, int px, int py, uint8_t *r_a, uint8_t *r_b) {
	constexpr int grid = TERRAIN_CELL_ALPHA_GRID * TERRAIN_CELL_ALPHA_GRID;
	for (int s = 0; s < p_slots; s++) {
		const uint8_t w = weight_byte(sample_alpha_bilinear(p_weights + s * grid, px, py));
		if (s < 4) {
			r_a[s] = w;
		} else {
			r_b[s - 4] = w;
		}
	}
}

} // namespace

void build_terrain_cell_mesh(const float *p_elevation, const float *p_canonical, const uint8_t *p_colors, float p_scale, TerrainCellMesh &r_out) {
	constexpr int n = TERRAIN_CELL_VERTS;
	std::vector<Vector3> verts(n * n);
	std::vector<Vector3> normals(n * n);
	std::vector<Color> colors;
	if (p_colors != nullptr) {
		colors.resize(n * n);
	}
	r_out.heights.assign(n * n, 0.0f);

	VertexSource src{ p_elevation, p_canonical, p_colors, p_scale };
	VertexBuffers buf{ verts, normals, colors, r_out };
	compute_vertices(src, buf);
	split_quadrants(verts, normals, colors, r_out);
	build_indices(r_out);
	build_faces(verts, r_out);
}

void build_terrain_cell_splat(const float *p_weights, int p_slots, uint8_t *r_a, uint8_t *r_b) {
	for (int py = 0; py < TERRAIN_CELL_SPLAT_RES; py++) {
		for (int px = 0; px < TERRAIN_CELL_SPLAT_RES; px++) {
			const int idx = (py * TERRAIN_CELL_SPLAT_RES + px) * 4;
			write_splat_pixel(p_weights, p_slots, px, py, r_a + idx, r_b + idx);
		}
	}
}

Dictionary bake_terrain_cell_v1(const Dictionary &p_spec) {
	CellSpec spec;
	if (const char *err = parse_spec(p_spec, spec)) {
		return make_error(err);
	}
	const bool has_canonical = spec.canonical.size() != 0;
	const bool has_colors = spec.colors.size() != 0;
	TerrainCellMesh mesh;
	build_terrain_cell_mesh(spec.elevation.ptr(), has_canonical ? spec.canonical.ptr() : nullptr,
			has_colors ? spec.colors.ptr() : nullptr, spec.scale, mesh);

	constexpr int grid = TERRAIN_CELL_ALPHA_GRID * TERRAIN_CELL_ALPHA_GRID;
	constexpr int64_t pixels = TERRAIN_CELL_SPLAT_RES * TERRAIN_CELL_SPLAT_RES * 4;
	Array splat_a;
	Array splat_b;
	for (int q = 0; q < 4; q++) {
		PackedByteArray a;
		PackedByteArray b;
		a.resize(pixels);
		b.resize(pixels);
		a.fill(0);
		b.fill(0);
		build_terrain_cell_splat(spec.splat[q].ptr(), static_cast<int>(spec.splat[q].size() / grid), a.ptrw(), b.ptrw());
		splat_a.push_back(a);
		splat_b.push_back(b);
	}

	Dictionary out;
	out["ok"] = true;
	out["version"] = TERRAIN_CELL_VERSION;
	PackedFloat32Array heights;
	copy_to_packed(mesh.heights, heights);
	out["heights"] = heights;
	out["vertices"] = pack_quadrants<Vector3, PackedVector3Array>(mesh.vertices);
	out["normals"] = pack_quadrants<Vector3, PackedVector3Array>(mesh.normals);
	out["uvs"] = pack_quadrants<Vector2, PackedVector2Array>(mesh.uvs);
	if (has_colors) {
		out["colors"] = pack_quadrants<Color, PackedColorArray>(mesh.colors);
	}
	PackedInt32Array indices;
	copy_to_packed(mesh.indices, indices);
	out["indices"] = indices;
	PackedVector3Array faces;
	copy_to_packed(mesh.faces, faces);
	out["faces"] = faces;
	out["splat_a"] = splat_a;
	out["splat_b"] = splat_b;
	return out;
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::bake_terrain_cell_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_terrain_cell_v1(p_spec);
}
