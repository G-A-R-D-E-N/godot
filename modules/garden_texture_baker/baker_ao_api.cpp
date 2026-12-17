/**************************************************************************/
/*  baker_ao_api.cpp                                                      */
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

#include "baker_ao_api.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

using GardenScenery::present;

namespace {

struct AoPoints {
	PackedFloat64Array positions;
	PackedFloat64Array normals;
	PackedInt32Array receiver_objects;
	PackedByteArray receiver_alpha;
	PackedByteArray skyward;

	int64_t count() const { return positions.size() / 3; }

	const char *read(const Dictionary &p_points) {
		positions = p_points.get("positions", Variant());
		normals = p_points.get("normals", Variant());
		receiver_objects = p_points.get("receiver_objects", Variant());
		receiver_alpha = p_points.get("receiver_alpha", Variant());
		skyward = p_points.get("skyward", Variant());
		if (positions.size() % 3 != 0 || normals.size() != positions.size()) {
			return "AO points need 3 position and 3 normal values each";
		}
		if (receiver_objects.size() != count() || receiver_alpha.size() != count() || skyward.size() != count()) {
			return "AO receiver arrays disagree on the point count";
		}
		return nullptr;
	}

	GardenScenery::OcclusionPoint at(int64_t i) const {
		GardenScenery::OcclusionPoint q;
		q.p = { positions[i * 3], positions[i * 3 + 1], positions[i * 3 + 2] };
		q.n = { normals[i * 3], normals[i * 3 + 1], normals[i * 3 + 2] };
		q.receiver = receiver_objects[i];
		q.receiver_alpha = receiver_alpha[i] != 0;
		q.skyward = skyward[i] != 0;
		return q;
	}
};

bool positive_finite(double v) {
	return std::isfinite(v) && v > 0.0;
}

constexpr int64_t AO_MAX_LAYER_LIMIT = 1 << 16;
constexpr int64_t AO_MAX_TERRAIN_STEPS = 1 << 16;

const char *read_ao_params(const Dictionary &p_params, GardenScenery::AoParams &r_params) {
	static const char *const keys[] = { "radius", "bias", "enclosed_distance", "rays", "ignore_own", "golden", "pi", "ground_lift",
		"alpha_opacity", "alpha_skip", "back_face_tolerance", "escape_tolerance", "enclosed_fraction", "coplanar_slack",
		"max_alpha_layers", "terrain_steps" };
	for (const char *key : keys) {
		if (!present(p_params, key)) {
			return "ao params are incomplete";
		}
	}
	const int64_t rays = p_params["rays"];
	if (rays < 1 || rays > GardenScenery::AO_MAX_RAYS) {
		return "ao ray count is out of range";
	}
	r_params.radius = p_params["radius"];
	if (!positive_finite(r_params.radius)) {
		return "ao radius must be a finite positive number";
	}
	r_params.bias = p_params["bias"];
	r_params.enclosed_distance = p_params["enclosed_distance"];
	const int64_t alpha_layers = p_params["max_alpha_layers"];
	const int64_t terrain_steps = p_params["terrain_steps"];
	if (alpha_layers < 0 || alpha_layers > AO_MAX_LAYER_LIMIT) {
		return "ao alpha layer limit is out of range";
	}
	if (terrain_steps < 0 || terrain_steps > AO_MAX_TERRAIN_STEPS) {
		return "ao terrain step count is out of range";
	}
	r_params.rays = static_cast<int32_t>(rays);
	r_params.ignore_own = p_params["ignore_own"].booleanize() ? 1 : 0;
	r_params.golden = p_params["golden"];
	r_params.pi = p_params["pi"];
	r_params.ground_lift = p_params["ground_lift"];
	r_params.alpha_opacity = p_params["alpha_opacity"];
	r_params.alpha_skip = p_params["alpha_skip"];
	r_params.back_face_tolerance = p_params["back_face_tolerance"];
	r_params.escape_tolerance = p_params["escape_tolerance"];
	r_params.enclosed_fraction = p_params["enclosed_fraction"];
	r_params.coplanar_slack = p_params["coplanar_slack"];
	r_params.max_alpha_layers = static_cast<int32_t>(alpha_layers);
	r_params.terrain_steps = static_cast<int32_t>(terrain_steps);
	return nullptr;
}

bool fits_int32(int64_t v) {
	return v >= INT32_MIN && v <= INT32_MAX;
}

Dictionary ao_failure(const char *p_problem) {
	Dictionary result;
	result["error"] = p_problem;
	return result;
}

} // namespace

String GardenAmbientOcclusion::create_scene(const Dictionary &p_scene) {
	if (created) {
		return "ao scene is already created";
	}
	scene = GardenScenery::OcclusionScene();
	if (const char *problem = read_scene(p_scene)) {
		return problem;
	}
	created = true;
	return String();
}

const char *GardenAmbientOcclusion::read_scene(const Dictionary &p_scene) {
	if (const char *problem = GardenScenery::read_tree(p_scene.get("occluders", Variant()), tree)) {
		return problem;
	}
	if (const char *problem = read_receivers(p_scene)) {
		return problem;
	}
	if (const char *problem = read_lattice(p_scene)) {
		return problem;
	}
	scene.occluders = tree.view();
	if (!GardenScenery::valid_bvh(scene.occluders, scene.occluders.triangle_count)) {
		return "ao occluder tree is malformed";
	}
	const int64_t object_count = p_scene.get("object_count", 0);
	if (object_count < 0 || object_count > INT32_MAX) {
		return "ao object count is out of range";
	}
	scene.object_count = static_cast<int32_t>(object_count);
	scene.alpha = alpha.is_empty() ? nullptr : alpha.ptr();
	scene.objects = objects.is_empty() ? nullptr : objects.ptr();
	return build_slots(object_count);
}

const char *GardenAmbientOcclusion::read_receivers(const Dictionary &p_scene) {
	const int64_t triangles = tree.ids.size();
	const int64_t object_count = p_scene.get("object_count", 0);
	alpha = p_scene.get("alpha", Variant());
	objects = p_scene.get("objects", Variant());
	slots = p_scene.get("slots", Variant());
	const bool alpha_ok = !present(p_scene, "alpha") || alpha.size() == triangles;
	const bool objects_ok = !present(p_scene, "objects") || objects.size() == triangles;
	const bool slots_ok = !present(p_scene, "slots") || (object_count >= 0 && object_count <= INT32_MAX && slots.size() == object_count * 2);
	if (!alpha_ok || !objects_ok || !slots_ok) {
		return "AO scene arrays disagree on the triangle or object count";
	}
	return nullptr;
}

const char *GardenAmbientOcclusion::read_lattice(const Dictionary &p_scene) {
	if (!present(p_scene, "lattice")) {
		return nullptr;
	}
	const Dictionary g = p_scene.get("lattice", Variant());
	const int64_t columns = g.get("columns", 0);
	const int64_t rows = g.get("rows", 0);
	const int64_t blocks_x = g.get("blocks_x", 0);
	const int64_t blocks_y = g.get("blocks_y", 0);
	const int64_t block_samples = g.get("block_samples", 0);
	if (!fits_int32(columns) || !fits_int32(rows) || !fits_int32(blocks_x) || !fits_int32(blocks_y) || !fits_int32(block_samples)) {
		return "ao ground lattice is malformed";
	}
	lattice = g.get("lattice", Variant());
	block_max = g.get("block_max", Variant());
	if (lattice.size() != columns * rows || block_max.size() != blocks_x * blocks_y) {
		return "AO height lattice arrays disagree with its dimensions";
	}
	if (columns < 1 || rows < 1 || block_samples < 1 || columns * rows > INT32_MAX ||
			blocks_x != (columns + block_samples - 1) / block_samples || blocks_y != (rows + block_samples - 1) / block_samples) {
		return "ao ground lattice is malformed";
	}
	ground.lattice = lattice.ptr();
	ground.block_max = block_max.ptr();
	ground.i0 = g.get("i0", 0);
	ground.j0 = g.get("j0", 0);
	ground.columns = static_cast<int32_t>(columns);
	ground.rows = static_cast<int32_t>(rows);
	ground.blocks_x = static_cast<int32_t>(blocks_x);
	ground.blocks_y = static_cast<int32_t>(blocks_y);
	ground.block_samples = static_cast<int32_t>(block_samples);
	ground.spacing = g.get("spacing", 0.0);
	ground.scale = g.get("scale", 0.0);
	if (!positive_finite(ground.spacing) || !positive_finite(ground.scale)) {
		return "ao ground lattice scale or spacing is not a finite positive number";
	}
	scene.ground = &ground;
	return nullptr;
}

const char *GardenAmbientOcclusion::build_slots(int64_t p_object_count) {
	if (slots.is_empty()) {
		return nullptr;
	}
	scene.slots = slots.ptr();
	for (int64_t o = 0; o < p_object_count; o++) {
		const int32_t finest = slots[o * 2], coarsest = slots[o * 2 + 1];
		if (finest > coarsest) {
			continue;
		}
		scene.max_finest = std::max(scene.max_finest, finest);
		scene.min_coarsest = std::min(scene.min_coarsest, coarsest);
	}
	for (int64_t t = 0; t < objects.size(); t++) {
		if (objects[t] < 0 || objects[t] >= p_object_count) {
			return "ao triangle object is out of range";
		}
	}
	return nullptr;
}

Dictionary GardenAmbientOcclusion::sample(const Dictionary &p_params, const Dictionary &p_points) const {
	if (!created) {
		return ao_failure("ao scene is not created");
	}
	GardenScenery::AoParams params;
	if (const char *problem = read_ao_params(p_params, params)) {
		return ao_failure(problem);
	}
	AoPoints points;
	if (const char *problem = points.read(p_points)) {
		return ao_failure(problem);
	}
	const int64_t count = points.count();
	PackedFloat64Array values;
	PackedByteArray flags;
	PackedInt32Array counts;
	if (values.resize(count) != OK || flags.resize(count) != OK || counts.resize(count * 3) != OK) {
		return ao_failure("ao sample output could not be allocated");
	}
	double *value_out = values.ptrw();
	uint8_t *flag_out = flags.ptrw();
	int32_t *count_out = counts.ptrw();
	const GardenScenery::Occlusion occlusion(scene, params);
	for (int64_t i = 0; i < count; i++) {
		const GardenScenery::OcclusionOutcome out = occlusion.sample(points.at(i));
		value_out[i] = out.value;
		flag_out[i] = static_cast<uint8_t>((out.valid ? GardenScenery::AO_SAMPLE_VALID_BIT : 0) | (out.buried ? GardenScenery::AO_SAMPLE_BURIED_BIT : 0) |
				(out.callback ? GardenScenery::AO_SAMPLE_NEEDS_CALLBACK_BIT : 0));
		count_out[i * 3] = out.back_hits;
		count_out[i * 3 + 1] = out.near_hits;
		count_out[i * 3 + 2] = out.escaped;
	}
	Dictionary result;
	result["values"] = values;
	result["flags"] = flags;
	result["counts"] = counts;
	return result;
}

void GardenAmbientOcclusion::_bind_methods() {
	ClassDB::bind_method(D_METHOD("create_scene", "scene"), &GardenAmbientOcclusion::create_scene);
	ClassDB::bind_method(D_METHOD("sample", "params", "points"), &GardenAmbientOcclusion::sample);

	BIND_BITFIELD_FLAG(SAMPLE_VALID);
	BIND_BITFIELD_FLAG(SAMPLE_BURIED);
	BIND_BITFIELD_FLAG(SAMPLE_NEEDS_CALLBACK);
}
