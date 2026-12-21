/**************************************************************************/
/*  baker_air_pockets.cpp                                                 */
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

#include "baker_air_pockets.h"

#include "baker_air_pockets_core.h"
#include "garden_texture_baker.h"

#include "core/object/worker_thread_pool.h"
#include "core/variant/variant.h"

#include <cmath>
#include <cstring>

namespace GardenBaker {
namespace {

using apocket::GroundGrid;
using apocket::ParallelFor;
using apocket::Params;
using apocket::Pocket;
using apocket::Result;
using apocket::SceneInput;
using gocc_detail::Vec3f;

constexpr int64_t k_max_triangles = 4000000;

Dictionary make_error(const char *p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = String(p_msg);
	return out;
}

bool read_num(const Dictionary &p_spec, const char *p_key, double &r_out, const char *&r_err) {
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant val = p_spec.get(p_key, Variant());
	if (val.get_type() != Variant::FLOAT && val.get_type() != Variant::INT) {
		r_err = "numeric option has wrong type";
		return false;
	}
	r_out = double(val);
	if (!std::isfinite(r_out)) {
		r_err = "numeric option must be finite";
		return false;
	}
	return true;
}

bool read_params(const Dictionary &p_spec, Params &r_p, const char *&r_err) {
	const bool ok = read_num(p_spec, "cell_size", r_p.cell_size, r_err) &&
			read_num(p_spec, "opening_size", r_p.opening_size, r_err) &&
			read_num(p_spec, "vertical_opening_size", r_p.vertical_opening_size, r_err) &&
			read_num(p_spec, "min_volume", r_p.min_volume, r_err) &&
			read_num(p_spec, "min_core_volume", r_p.min_core_volume, r_err) &&
			read_num(p_spec, "min_height", r_p.min_height, r_err) &&
			read_num(p_spec, "min_width", r_p.min_width, r_err) &&
			read_num(p_spec, "min_closure", r_p.min_closure, r_err) &&
			read_num(p_spec, "min_wall_agreement", r_p.min_wall_agreement, r_err);
	if (!ok) {
		return false;
	}
	r_p.has_blend_override = p_spec.has("blend_override");
	if (r_p.has_blend_override && !read_num(p_spec, "blend_override", r_p.blend_override, r_err)) {
		return false;
	}
	if (!(r_p.cell_size > 0.0) || !(r_p.opening_size > 0.0) || !(r_p.vertical_opening_size > 0.0)) {
		r_err = "cell_size and opening sizes must be positive";
		return false;
	}
	return true;
}

bool read_vec3(const Dictionary &p_spec, const char *p_key, Vec3f &r_out, const char *&r_err) {
	if (!p_spec.has(p_key) || p_spec.get(p_key, Variant()).get_type() != Variant::VECTOR3) {
		r_err = "min and max must be Vector3";
		return false;
	}
	const Vector3 v = p_spec.get(p_key, Vector3());
	r_out = { float(v.x), float(v.y), float(v.z) };
	if (!r_out.is_finite()) {
		r_err = "min and max must be finite";
		return false;
	}
	return true;
}

bool read_bytes(const Dictionary &p_spec, const char *p_key, int64_t p_tris, std::vector<uint8_t> &r_out, const char *&r_err) {
	if (!p_spec.has(p_key)) {
		return true;
	}
	if (p_spec.get(p_key, Variant()).get_type() != Variant::PACKED_BYTE_ARRAY) {
		r_err = "flags and opacity must be PackedByteArray";
		return false;
	}
	const PackedByteArray bytes = p_spec.get(p_key, PackedByteArray());
	if (bytes.is_empty()) {
		return true;
	}
	if (bytes.size() != p_tris) {
		r_err = "flags and opacity length must match triangle count";
		return false;
	}
	r_out.assign(bytes.ptr(), bytes.ptr() + bytes.size());
	return true;
}

bool read_corners(const Dictionary &p_spec, std::vector<Vec3f> &r_out, const char *&r_err) {
	if (!p_spec.has("corners") || p_spec.get("corners", Variant()).get_type() != Variant::PACKED_VECTOR3_ARRAY) {
		r_err = "corners PackedVector3Array is required";
		return false;
	}
	const PackedVector3Array corners = p_spec.get("corners", PackedVector3Array());
	if (corners.size() % 3 != 0 || corners.size() / 3 > k_max_triangles) {
		r_err = "corners size must be a multiple of 3 within the triangle limit";
		return false;
	}
	r_out.resize(static_cast<size_t>(corners.size()));
	const Vector3 *src = corners.ptr();
	for (int64_t i = 0; i < corners.size(); i++) {
		r_out[static_cast<size_t>(i)] = { float(src[i].x), float(src[i].y), float(src[i].z) };
		if (!r_out[static_cast<size_t>(i)].is_finite()) {
			r_err = "corners contains non-finite vertex";
			return false;
		}
	}
	return true;
}

bool read_ground(const Dictionary &p_spec, PackedFloat32Array &r_heights, GroundGrid &r_ground, const char *&r_err) {
	if (!p_spec.has("ground_heights")) {
		return true;
	}
	if (p_spec.get("ground_heights", Variant()).get_type() != Variant::PACKED_FLOAT32_ARRAY) {
		r_err = "ground_heights must be a PackedFloat32Array";
		return false;
	}
	r_heights = p_spec.get("ground_heights", PackedFloat32Array());
	double quads = 0.0;
	double step = 0.0;
	if (!read_num(p_spec, "ground_quads", quads, r_err) || !read_num(p_spec, "ground_step", step, r_err)) {
		return false;
	}
	const int64_t n = quads >= 1.0 && quads <= 4096.0 ? int64_t(quads) + 1 : 0;
	if (n == 0 || !(step > 0.0) || r_heights.size() != n * n) {
		r_err = "ground grid needs quads >= 1, positive step and (quads + 1)^2 heights";
		return false;
	}
	for (int64_t i = 0; i < r_heights.size(); i++) {
		if (!std::isfinite(r_heights[i])) {
			r_err = "ground_heights contains non-finite value";
			return false;
		}
	}
	r_ground.heights = r_heights.ptr();
	r_ground.quads = static_cast<int>(quads);
	r_ground.step = static_cast<float>(step);
	return true;
}

struct GroupCtx {
	const std::function<void(int64_t)> *body = nullptr;
};

void group_cb(void *p_ud, uint32_t p_index) {
	(*static_cast<GroupCtx *>(p_ud)->body)(static_cast<int64_t>(p_index));
}

ParallelFor make_parallel(int p_max_threads) {
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (p_max_threads == 1 || wtp == nullptr || wtp->get_thread_count() <= 1 ||
			wtp->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID || wtp->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID) {
		return ParallelFor();
	}
	return [wtp, p_max_threads](int64_t p_count, const std::function<void(int64_t)> &p_body) {
		GroupCtx ctx;
		ctx.body = &p_body;
		const int tasks = p_max_threads > 1 ? int(MIN<int64_t>(p_max_threads, p_count)) : -1;
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&group_cb, &ctx, int(p_count), tasks, true, "GardenAirPockets");
		wtp->wait_for_group_task_completion(gid);
	};
}

Dictionary make_result(const Result &p_r, bool p_keep_cells) {
	const int64_t count = static_cast<int64_t>(p_r.pockets.size());
	PackedFloat64Array packed;
	packed.resize(count * AIR_POCKETS_STRIDE);
	PackedInt32Array open;
	open.resize(count);
	PackedInt32Array walls;
	walls.resize(count);
	double *w = packed.ptrw();
	for (int64_t i = 0; i < count; i++) {
		const Pocket &q = p_r.pockets[static_cast<size_t>(i)];
		const double v[AIR_POCKETS_STRIDE] = { q.center.x, q.center.y, q.center.z, q.axis_x.x, q.axis_x.y, q.axis_x.z, q.axis_z.x, q.axis_z.y, q.axis_z.z,
			q.size.x, q.size.y, q.size.z, q.blend, q.air_volume, q.fill, q.closure };
		for (int k = 0; k < AIR_POCKETS_STRIDE; k++) {
			w[i * AIR_POCKETS_STRIDE + k] = v[k];
		}
		open.write[i] = q.open ? 1 : 0;
		walls.write[i] = q.wall_faces;
	}
	Dictionary out;
	out["ok"] = true;
	out["version"] = AIR_POCKETS_VERSION;
	out["pocket_count"] = count;
	out["pockets"] = packed;
	out["pocket_open"] = open;
	out["pocket_wall_faces"] = walls;
	out["nx"] = p_r.nx;
	out["ny"] = p_r.ny;
	out["nz"] = p_r.nz;
	out["cell_size"] = p_r.used_cell_size;
	out["radius"] = p_r.radius;
	out["radius_y"] = p_r.radius_y;
	out["region_count"] = p_r.region_count;
	if (p_keep_cells) {
		PackedByteArray cells;
		cells.resize(static_cast<int64_t>(p_r.cells.size()));
		if (!p_r.cells.empty()) {
			memcpy(cells.ptrw(), p_r.cells.data(), p_r.cells.size());
		}
		out["cells"] = cells;
	}
	return out;
}

} // namespace

Dictionary find_air_pockets_scene(const Dictionary &p_spec, const apocket::SceneInput &p_scene) {
	const char *err = nullptr;
	Params params;
	PackedFloat32Array heights;
	GroundGrid ground;
	if (!read_params(p_spec, params, err) || !read_ground(p_spec, heights, ground, err)) {
		return make_error(err ? err : "invalid air pocket spec");
	}
	params.keep_cells = p_spec.get("keep_cells", false);
	const int max_threads = int(p_spec.get("max_threads", 0));
	Result result;
	if (!apocket::find_air_pockets(p_scene, params, ground, make_parallel(max_threads), result)) {
		return make_error("air pocket search rejected its parameters");
	}
	return make_result(result, params.keep_cells);
}

Dictionary find_air_pockets_v1(const Dictionary &p_spec) {
	const char *err = nullptr;
	SceneInput scene;
	if (!read_corners(p_spec, scene.corners, err) || !read_vec3(p_spec, "min", scene.min, err) || !read_vec3(p_spec, "max", scene.max, err) ||
			!read_bytes(p_spec, "flags", int64_t(scene.corners.size() / 3), scene.flags, err) || !read_bytes(p_spec, "opacity", int64_t(scene.corners.size() / 3), scene.opacity, err)) {
		return make_error(err ? err : "invalid air pocket spec");
	}
	return find_air_pockets_scene(p_spec, scene);
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::find_air_pockets_v1(const Dictionary &p_spec) {
	return GardenBaker::find_air_pockets_v1(p_spec);
}
