/**************************************************************************/
/*  garden_baker_ao_dispatch.cpp                                          */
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

#include "garden_baker_world_extras_dispatch.h"

#include "baker_ao_occlusion.h"
#include "baker_proxy_input.h"
#include "garden_baker_world_extras_parse.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

namespace GardenBakerWorldExtras {

namespace {

constexpr int64_t AO_MAX_LAYER_LIMIT = 1 << 16;
constexpr int64_t AO_MAX_TERRAIN_STEPS = 1 << 16;

bool positive_finite(double p_v) {
	return std::isfinite(p_v) && p_v > 0.0;
}

bool fits_int32(int64_t p_v) {
	return p_v >= std::numeric_limits<int32_t>::min() && p_v <= std::numeric_limits<int32_t>::max();
}

struct AoSceneState {
	GardenScenery::TreeData tree;
	PackedByteArray alpha;
	PackedInt32Array objects;
	PackedInt32Array slots;
	PackedFloat32Array lattice;
	PackedFloat32Array block_max;
	GardenScenery::AoLattice ground;
	GardenScenery::OcclusionScene scene;

	const char *read_lattice(const Dictionary &p_scene, std::string &r_err) {
		if (!GardenScenery::present(p_scene, "lattice")) {
			return nullptr;
		}
		const Dictionary g = Dictionary(p_scene["lattice"]);
		const int64_t cols = int64_t(g.get("columns", 0));
		const int64_t rows = int64_t(g.get("rows", 0));
		const int64_t bx = int64_t(g.get("blocks_x", 0));
		const int64_t by = int64_t(g.get("blocks_y", 0));
		const int64_t bs = int64_t(g.get("block_samples", 0));
		if (!fits_int32(cols) || !fits_int32(rows) || !fits_int32(bx) || !fits_int32(by) || !fits_int32(bs)) {
			return "ao ground lattice is malformed";
		}
		if (!read_f32_field(g, "lattice", lattice, r_err) || !read_f32_field(g, "block_max", block_max, r_err)) {
			return "ao ground lattice arrays are malformed";
		}
		if (cols < 1 || rows < 1 || bs < 1 || cols * rows > std::numeric_limits<int32_t>::max() ||
				bx != (cols + bs - 1) / bs || by != (rows + bs - 1) / bs ||
				lattice.size() != cols * rows || block_max.size() != bx * by) {
			return "ao ground lattice dimensions disagree";
		}
		ground.lattice = lattice.ptr();
		ground.block_max = block_max.ptr();
		ground.i0 = int64_t(g.get("i0", 0));
		ground.j0 = int64_t(g.get("j0", 0));
		ground.columns = static_cast<int32_t>(cols);
		ground.rows = static_cast<int32_t>(rows);
		ground.blocks_x = static_cast<int32_t>(bx);
		ground.blocks_y = static_cast<int32_t>(by);
		ground.block_samples = static_cast<int32_t>(bs);
		ground.spacing = double(g.get("spacing", 0.0));
		ground.scale = double(g.get("scale", 0.0));
		if (!positive_finite(ground.spacing) || !positive_finite(ground.scale)) {
			return "ao ground lattice scale or spacing must be positive finite";
		}
		scene.ground = &ground;
		return nullptr;
	}

	const char *read_slots(int64_t p_object_count) {
		if (slots.is_empty()) {
			return nullptr;
		}
		scene.slots = slots.ptr();
		for (int64_t o = 0; o < p_object_count; o++) {
			const int32_t finest = slots[o * 2];
			const int32_t coarsest = slots[o * 2 + 1];
			if (finest <= coarsest) {
				scene.max_finest = std::max(scene.max_finest, finest);
				scene.min_coarsest = std::min(scene.min_coarsest, coarsest);
			}
		}
		for (int64_t t = 0; t < objects.size(); t++) {
			if (objects[t] < 0 || objects[t] >= p_object_count) {
				return "ao triangle object is out of range";
			}
		}
		return nullptr;
	}

	const char *load(const Dictionary &p_raw) {
		if (!p_raw.has("occluders") || p_raw["occluders"].get_type() != Variant::DICTIONARY) {
			return "ao scene requires 'occluders' object";
		}
		std::string err;
		Dictionary occ;
		if (!convert_tree_dict(Dictionary(p_raw["occluders"]), occ, err)) {
			return "ao occluders tree is malformed";
		}
		if (const char *problem = GardenScenery::read_tree(occ, tree)) {
			return problem;
		}
		const int64_t tris = tree.ids.size();
		const int64_t obj_count = int64_t(p_raw.get("object_count", 0));
		if (obj_count < 0 || obj_count > std::numeric_limits<int32_t>::max()) {
			return "ao object count is out of range";
		}
		if (!read_bytes_field(p_raw, "alpha", alpha, err) || !read_i32_field(p_raw, "objects", objects, err) ||
				!read_i32_field(p_raw, "slots", slots, err)) {
			return "ao scene arrays are malformed";
		}
		const bool alpha_ok = !GardenScenery::present(p_raw, "alpha") || alpha.size() == tris;
		const bool obj_ok = !GardenScenery::present(p_raw, "objects") || objects.size() == tris;
		const bool slot_ok = !GardenScenery::present(p_raw, "slots") || slots.size() == obj_count * 2;
		if (!alpha_ok || !obj_ok || !slot_ok) {
			return "ao scene arrays disagree on triangle or object count";
		}
		if (const char *problem = read_lattice(p_raw, err)) {
			return problem;
		}
		scene.occluders = tree.view();
		if (!GardenScenery::valid_bvh(scene.occluders, scene.occluders.triangle_count)) {
			return "ao occluder tree is malformed";
		}
		scene.object_count = static_cast<int32_t>(obj_count);
		scene.alpha = alpha.is_empty() ? nullptr : alpha.ptr();
		scene.objects = objects.is_empty() ? nullptr : objects.ptr();
		return read_slots(obj_count);
	}
};

const char *read_ao_params(const Dictionary &p_params, GardenScenery::AoParams &r_params) {
	static constexpr const char *kKeys[] = {
		"radius", "bias", "enclosed_distance", "rays", "ignore_own", "golden", "pi", "ground_lift",
		"alpha_opacity", "alpha_skip", "back_face_tolerance", "escape_tolerance", "enclosed_fraction",
		"coplanar_slack", "max_alpha_layers", "terrain_steps",
	};
	for (const char *key : kKeys) {
		if (!GardenScenery::present(p_params, key)) {
			return "ao params are incomplete";
		}
	}
	const int64_t rays = int64_t(p_params["rays"]);
	const int64_t alpha_layers = int64_t(p_params["max_alpha_layers"]);
	const int64_t terrain_steps = int64_t(p_params["terrain_steps"]);
	const double radius = double(p_params["radius"]);
	if (rays < 1 || rays > GardenScenery::AO_MAX_RAYS || !positive_finite(radius)) {
		return "ao ray count or radius is out of range";
	}
	if (alpha_layers < 0 || alpha_layers > AO_MAX_LAYER_LIMIT || terrain_steps < 0 || terrain_steps > AO_MAX_TERRAIN_STEPS) {
		return "ao layer limit or terrain steps is out of range";
	}
	r_params.radius = radius;
	r_params.bias = double(p_params["bias"]);
	r_params.enclosed_distance = double(p_params["enclosed_distance"]);
	r_params.rays = static_cast<int32_t>(rays);
	r_params.ignore_own = bool(p_params["ignore_own"]) ? 1 : 0;
	r_params.golden = double(p_params["golden"]);
	r_params.pi = double(p_params["pi"]);
	r_params.ground_lift = double(p_params["ground_lift"]);
	r_params.alpha_opacity = double(p_params["alpha_opacity"]);
	r_params.alpha_skip = double(p_params["alpha_skip"]);
	r_params.back_face_tolerance = double(p_params["back_face_tolerance"]);
	r_params.escape_tolerance = double(p_params["escape_tolerance"]);
	r_params.enclosed_fraction = double(p_params["enclosed_fraction"]);
	r_params.coplanar_slack = double(p_params["coplanar_slack"]);
	r_params.max_alpha_layers = static_cast<int32_t>(alpha_layers);
	r_params.terrain_steps = static_cast<int32_t>(terrain_steps);
	return nullptr;
}

struct AoPointsData {
	PackedFloat64Array pos;
	PackedFloat64Array norm;
	PackedInt32Array ro;
	PackedByteArray ra;
	PackedByteArray sky;
	int64_t count = 0;
};

bool parse_ao_points(const Dictionary &p_raw, AoPointsData &r_pts, std::string &r_err) {
	Dictionary pts;
	if (!convert_ao_points(p_raw, pts, r_err)) {
		return false;
	}
	r_pts.pos = PackedFloat64Array(pts.get("positions", PackedFloat64Array()));
	r_pts.norm = PackedFloat64Array(pts.get("normals", PackedFloat64Array()));
	r_pts.ro = PackedInt32Array(pts.get("receiver_objects", PackedInt32Array()));
	r_pts.ra = PackedByteArray(pts.get("receiver_alpha", PackedByteArray()));
	r_pts.sky = PackedByteArray(pts.get("skyward", PackedByteArray()));
	r_pts.count = r_pts.pos.size() / 3;
	const bool ok = (r_pts.pos.size() % 3) == 0 && r_pts.norm.size() == r_pts.pos.size() &&
			r_pts.ro.size() == r_pts.count && r_pts.ra.size() == r_pts.count && r_pts.sky.size() == r_pts.count;
	if (!ok) {
		r_err = "ao point arrays disagree on point count";
	}
	return ok;
}

Dictionary sample_ao_batch(const GardenScenery::Occlusion &p_occ, const AoPointsData &p_pts) {
	PackedFloat64Array values;
	PackedByteArray flags;
	PackedInt32Array counts;
	if (values.resize(p_pts.count) != OK || flags.resize(p_pts.count) != OK || counts.resize(p_pts.count * 3) != OK) {
		return make_extras_error("ao sample output could not be allocated");
	}
	for (int64_t i = 0; i < p_pts.count; i++) {
		const GardenScenery::OcclusionPoint q{
			{ p_pts.pos[i * 3], p_pts.pos[i * 3 + 1], p_pts.pos[i * 3 + 2] },
			{ p_pts.norm[i * 3], p_pts.norm[i * 3 + 1], p_pts.norm[i * 3 + 2] },
			p_pts.ro[i],
			p_pts.ra[i] != 0,
			p_pts.sky[i] != 0,
		};
		const GardenScenery::OcclusionOutcome o = p_occ.sample(q);
		values.ptrw()[i] = o.value;
		flags.ptrw()[i] = static_cast<uint8_t>((o.valid ? GardenScenery::AO_SAMPLE_VALID_BIT : 0) |
				(o.buried ? GardenScenery::AO_SAMPLE_BURIED_BIT : 0) |
				(o.callback ? GardenScenery::AO_SAMPLE_NEEDS_CALLBACK_BIT : 0));
		counts.ptrw()[i * 3] = o.back_hits;
		counts.ptrw()[i * 3 + 1] = o.near_hits;
		counts.ptrw()[i * 3 + 2] = o.escaped;
	}
	Dictionary res;
	res["ok"] = true;
	res["values"] = values;
	res["flags"] = flags;
	res["counts"] = counts;
	return res;
}

bool has_ao_sections(const Dictionary &p_root) {
	return p_root.has("scene") && p_root["scene"].get_type() == Variant::DICTIONARY &&
			p_root.has("params") && p_root["params"].get_type() == Variant::DICTIONARY &&
			p_root.has("points") && p_root["points"].get_type() == Variant::DICTIONARY;
}

} // namespace

Dictionary dispatch_ambient_occlusion(const Dictionary &p_root) {
	if (!has_ao_sections(p_root)) {
		return make_extras_error("ambient_occlusion requires 'scene', 'params', and 'points'");
	}
	AoSceneState state;
	if (const char *problem = state.load(Dictionary(p_root["scene"]))) {
		return make_extras_error(problem);
	}
	GardenScenery::AoParams params;
	if (const char *problem = read_ao_params(Dictionary(p_root["params"]), params)) {
		return make_extras_error(problem);
	}
	AoPointsData pts;
	std::string err;
	if (!parse_ao_points(Dictionary(p_root["points"]), pts, err)) {
		return make_extras_error(err);
	}
	const GardenScenery::Occlusion occ(state.scene, params);
	return sample_ao_batch(occ, pts);
}

} // namespace GardenBakerWorldExtras
