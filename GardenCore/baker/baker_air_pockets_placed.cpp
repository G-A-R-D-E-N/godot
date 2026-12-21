/**************************************************************************/
/*  baker_air_pockets_placed.cpp                                          */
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

#include "baker_air_pockets_placed.h"

#include "baker_air_pockets.h"
#include "garden_texture_baker.h"

#include "core/variant/variant.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace GardenBaker {
namespace {

using apocket::SceneInput;
using gocc_detail::Vec3f;

constexpr int64_t k_max_triangles = 4000000;
constexpr int k_matrix_stride = 12;
constexpr int64_t k_default_cap_bytes = 512LL << 20;

struct MeshEntry {
	std::vector<float> corners; // 9 floats per triangle
	std::vector<uint8_t> flags;
	std::vector<uint8_t> opacity;
	uint64_t last_use = 0;

	int64_t bytes() const { return int64_t(corners.size() * sizeof(float) + flags.size() + opacity.size()); }
};

struct Registry {
	std::mutex mutex;
	std::unordered_map<int32_t, MeshEntry> meshes;
	int64_t bytes = 0;
	int64_t cap_bytes = k_default_cap_bytes;
	uint64_t stamp = 0;
};

Registry &registry() {
	static Registry reg;
	return reg;
}

Dictionary make_error(const char *p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = String(p_msg);
	return out;
}

bool read_required(const Dictionary &p_spec, const char *p_key, double &r_out) {
	const Variant val = p_spec.get(p_key, Variant());
	if (val.get_type() != Variant::FLOAT && val.get_type() != Variant::INT) {
		return false;
	}
	r_out = double(val);
	return std::isfinite(r_out);
}

template <typename T>
bool read_packed(const Dictionary &p_spec, const char *p_key, Variant::Type p_type, T &r_out) {
	if (!p_spec.has(p_key) || p_spec.get(p_key, Variant()).get_type() != p_type) {
		return false;
	}
	const T value = p_spec.get(p_key, T());
	r_out = value;
	return true;
}

bool register_meshes(const Dictionary &p_spec, Registry &p_reg) {
	if (!p_spec.has("new_mesh_ids")) {
		return true;
	}
	PackedInt32Array ids, tris;
	PackedFloat32Array corners;
	PackedByteArray flags, opacity;
	if (!read_packed(p_spec, "new_mesh_ids", Variant::PACKED_INT32_ARRAY, ids) || !read_packed(p_spec, "new_mesh_tris", Variant::PACKED_INT32_ARRAY, tris) ||
			!read_packed(p_spec, "new_corners", Variant::PACKED_FLOAT32_ARRAY, corners) || !read_packed(p_spec, "new_flags", Variant::PACKED_BYTE_ARRAY, flags) ||
			!read_packed(p_spec, "new_opacity", Variant::PACKED_BYTE_ARRAY, opacity) || ids.size() != tris.size()) {
		return false;
	}
	int64_t total = 0;
	for (int64_t i = 0; i < tris.size(); i++) {
		if (tris[i] <= 0 || total + tris[i] > k_max_triangles) {
			return false;
		}
		total += tris[i];
	}
	if (corners.size() != total * 9 || flags.size() != total || opacity.size() != total) {
		return false;
	}
	int64_t at = 0;
	for (int64_t i = 0; i < ids.size(); i++) {
		const int64_t n = tris[i];
		MeshEntry entry;
		entry.corners.assign(corners.ptr() + at * 9, corners.ptr() + (at + n) * 9);
		entry.flags.assign(flags.ptr() + at, flags.ptr() + at + n);
		entry.opacity.assign(opacity.ptr() + at, opacity.ptr() + at + n);
		at += n;
		auto found = p_reg.meshes.find(ids[i]);
		if (found != p_reg.meshes.end()) {
			p_reg.bytes -= found->second.bytes();
			p_reg.meshes.erase(found);
		}
		p_reg.bytes += entry.bytes();
		p_reg.meshes.emplace(ids[i], std::move(entry));
	}
	return true;
}

void evict_unused(Registry &p_reg) {
	for (auto it = p_reg.meshes.begin(); p_reg.bytes > p_reg.cap_bytes && it != p_reg.meshes.end();) {
		if (it->second.last_use == p_reg.stamp) {
			++it;
			continue;
		}
		p_reg.bytes -= it->second.bytes();
		it = p_reg.meshes.erase(it);
	}
}

// Constraint: the sum order matches Transform3D * Vector3 in GodotSharp, and the double result is rounded to float once.
inline Vec3f transform_corner(const double *p_m, const float *p_c) {
	const double x = p_c[0];
	const double y = p_c[1];
	const double z = p_c[2];
	return { static_cast<float>(p_m[0] * x + p_m[1] * y + p_m[2] * z + p_m[9]),
		static_cast<float>(p_m[3] * x + p_m[4] * y + p_m[5] * z + p_m[10]),
		static_cast<float>(p_m[6] * x + p_m[7] * y + p_m[8] * z + p_m[11]) };
}

struct Gathered {
	SceneInput scene;
	float bottom = 0.0f;
	float top = 0.0f;
	PackedInt32Array missing;
	const char *error = nullptr;
};

bool gather(const PackedInt32Array &p_meshes, const PackedFloat64Array &p_matrices, Registry &p_reg, Gathered &r_out) {
	std::vector<int32_t> missing;
	int64_t total = 0;
	for (int64_t i = 0; i < p_meshes.size(); i++) {
		auto found = p_reg.meshes.find(p_meshes[i]);
		if (found == p_reg.meshes.end()) {
			missing.push_back(p_meshes[i]);
			continue;
		}
		total += int64_t(found->second.flags.size());
	}
	if (!missing.empty()) {
		std::sort(missing.begin(), missing.end());
		missing.erase(std::unique(missing.begin(), missing.end()), missing.end());
		for (const int32_t id : missing) {
			r_out.missing.push_back(id);
		}
		r_out.error = "placement references unregistered meshes";
		return false;
	}
	if (total > k_max_triangles) {
		r_out.error = "placed triangle count is over the limit";
		return false;
	}
	SceneInput &scene = r_out.scene;
	scene.corners.reserve(static_cast<size_t>(total) * 3);
	scene.flags.reserve(static_cast<size_t>(total));
	scene.opacity.reserve(static_cast<size_t>(total));
	r_out.top = -std::numeric_limits<float>::max();
	r_out.bottom = std::numeric_limits<float>::max();
	for (int64_t i = 0; i < p_meshes.size(); i++) {
		MeshEntry &mesh = p_reg.meshes.find(p_meshes[i])->second;
		mesh.last_use = p_reg.stamp;
		const double *m = p_matrices.ptr() + i * k_matrix_stride;
		for (size_t c = 0; c < mesh.corners.size(); c += 3) {
			const Vec3f w = transform_corner(m, mesh.corners.data() + c);
			if (!w.is_finite()) {
				r_out.error = "corners contains non-finite vertex";
				return false;
			}
			r_out.top = std::max(r_out.top, w.y);
			r_out.bottom = std::min(r_out.bottom, w.y);
			scene.corners.push_back(w);
		}
		scene.flags.insert(scene.flags.end(), mesh.flags.begin(), mesh.flags.end());
		scene.opacity.insert(scene.opacity.end(), mesh.opacity.begin(), mesh.opacity.end());
	}
	return true;
}

bool scene_bounds(const Dictionary &p_spec, float p_bottom, float p_top, SceneInput &r_scene, const char *&r_err) {
	double region = 0.0, margin = 0.0, floor_m = 0.0, headroom = 0.0;
	if (!read_required(p_spec, "region_size", region) || !read_required(p_spec, "margin", margin) || !read_required(p_spec, "floor", floor_m) ||
			!read_required(p_spec, "headroom", headroom)) {
		r_err = "region_size, margin, floor and headroom are required";
		return false;
	}
	const float cell = static_cast<float>(region), pad = static_cast<float>(margin), under = static_cast<float>(floor_m), over = static_cast<float>(headroom);
	float bottom = p_bottom, top = p_top;
	if (p_spec.has("ground_heights")) {
		PackedFloat32Array heights;
		if (!read_packed(p_spec, "ground_heights", Variant::PACKED_FLOAT32_ARRAY, heights)) {
			r_err = "ground_heights must be a PackedFloat32Array";
			return false;
		}
		float lowest = std::numeric_limits<float>::max(), highest = -std::numeric_limits<float>::max();
		for (int64_t i = 0; i < heights.size(); i++) {
			lowest = std::min(lowest, heights[i]);
			highest = std::max(highest, heights[i]);
		}
		bottom = std::max(bottom, lowest) - under;
		top = std::min(top, highest + over);
	}
	r_scene.min = { -pad, bottom - under, -cell - pad };
	r_scene.max = { cell + pad, top + under, pad };
	return true;
}

void add_scene(Dictionary &r_out, const SceneInput &p_scene) {
	PackedFloat32Array corners;
	corners.resize(static_cast<int64_t>(p_scene.corners.size()) * 3);
	float *w = corners.ptrw();
	for (size_t i = 0; i < p_scene.corners.size(); i++) {
		w[i * 3] = p_scene.corners[i].x;
		w[i * 3 + 1] = p_scene.corners[i].y;
		w[i * 3 + 2] = p_scene.corners[i].z;
	}
	PackedByteArray flags, opacity;
	flags.resize(static_cast<int64_t>(p_scene.flags.size()));
	opacity.resize(static_cast<int64_t>(p_scene.opacity.size()));
	if (!p_scene.flags.empty()) {
		memcpy(flags.ptrw(), p_scene.flags.data(), p_scene.flags.size());
		memcpy(opacity.ptrw(), p_scene.opacity.data(), p_scene.opacity.size());
	}
	PackedFloat32Array bounds;
	for (const Vec3f &v : { p_scene.min, p_scene.max }) {
		bounds.push_back(v.x);
		bounds.push_back(v.y);
		bounds.push_back(v.z);
	}
	r_out["scene_corners"] = corners;
	r_out["scene_flags"] = flags;
	r_out["scene_opacity"] = opacity;
	r_out["scene_bounds"] = bounds;
}

} // namespace

Dictionary find_air_pockets_placed_v1(const Dictionary &p_spec) {
	PackedInt32Array placed_meshes;
	PackedFloat64Array matrices;
	if (!read_packed(p_spec, "placement_meshes", Variant::PACKED_INT32_ARRAY, placed_meshes) ||
			!read_packed(p_spec, "placement_matrices", Variant::PACKED_FLOAT64_ARRAY, matrices) || matrices.size() != placed_meshes.size() * k_matrix_stride) {
		return make_error("placement_meshes and placement_matrices (12 per placement) are required");
	}
	Registry &reg = registry();
	Gathered got;
	{
		std::lock_guard<std::mutex> lock(reg.mutex);
		reg.stamp++;
		if (!register_meshes(p_spec, reg)) {
			return make_error("new mesh data is malformed");
		}
		const bool gathered = gather(placed_meshes, matrices, reg, got);
		evict_unused(reg);
		if (!gathered) {
			Dictionary out = make_error(got.error);
			out["missing"] = got.missing;
			return out;
		}
	}
	SceneInput &scene = got.scene;
	const char *err = nullptr;
	const int64_t tri_count = static_cast<int64_t>(scene.flags.size());
	if (tri_count == 0) {
		Dictionary out;
		out["ok"] = true;
		out["tri_count"] = 0;
		return out;
	}
	if (!scene_bounds(p_spec, got.bottom, got.top, scene, err)) {
		return make_error(err);
	}
	Dictionary out = find_air_pockets_scene(p_spec, scene);
	if (bool(out.get("ok", false))) {
		out["tri_count"] = tri_count;
		if (bool(p_spec.get("return_scene", false))) {
			add_scene(out, scene);
		}
	}
	return out;
}

void clear_pocket_mesh_registry() {
	Registry &reg = registry();
	std::lock_guard<std::mutex> lock(reg.mutex);
	reg.meshes.clear();
	reg.bytes = 0;
	reg.cap_bytes = k_default_cap_bytes;
}

void set_pocket_mesh_registry_cap(int64_t p_bytes) {
	Registry &reg = registry();
	std::lock_guard<std::mutex> lock(reg.mutex);
	reg.cap_bytes = p_bytes;
}

int64_t pocket_mesh_registry_count() {
	Registry &reg = registry();
	std::lock_guard<std::mutex> lock(reg.mutex);
	return static_cast<int64_t>(reg.meshes.size());
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::find_air_pockets_placed_v1(const Dictionary &p_spec) {
	return GardenBaker::find_air_pockets_placed_v1(p_spec);
}
