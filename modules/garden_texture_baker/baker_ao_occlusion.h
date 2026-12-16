/**************************************************************************/
/*  baker_ao_occlusion.h                                                  */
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

#include "baker_proxy_bvh.h"

#include <cstdint>
#include <limits>
#include <vector>

namespace GardenScenery {

constexpr uint32_t AO_SAMPLE_VALID_BIT = 1;
constexpr uint32_t AO_SAMPLE_BURIED_BIT = 2;
// Set when a ground lookup left the lattice: the caller re-samples that point on its own ground.
constexpr uint32_t AO_SAMPLE_NEEDS_CALLBACK_BIT = 4;

constexpr int AO_MAX_RAYS = 4096;

// Invariant: lattice holds columns*rows heights; block_max holds blocks_x*blocks_y maxima over block_samples-square blocks.
struct AoLattice {
	const float *lattice{ nullptr };
	const float *block_max{ nullptr };
	int64_t i0{ 0 };
	int64_t j0{ 0 };
	int32_t columns{ 0 };
	int32_t rows{ 0 };
	int32_t blocks_x{ 0 };
	int32_t blocks_y{ 0 };
	int32_t block_samples{ 0 };
	double spacing{ 0 };
	double scale{ 0 };
};

struct AoParams {
	double radius{ 0 };
	double bias{ 0 };
	double enclosed_distance{ 0 };
	int32_t rays{ 0 };
	int32_t ignore_own{ 0 };
	double golden{ 0 };
	double pi{ 0 };
	double ground_lift{ 0 };
	double alpha_opacity{ 0 };
	double alpha_skip{ 0 };
	double back_face_tolerance{ 0 };
	double escape_tolerance{ 0 };
	double enclosed_fraction{ 0 };
	double coplanar_slack{ 0 };
	int32_t max_alpha_layers{ 0 };
	int32_t terrain_steps{ 0 };
};

struct OcclusionScene {
	Bvh occluders;
	const uint8_t *alpha{ nullptr };
	const int32_t *objects{ nullptr };
	const int32_t *slots{ nullptr };
	int32_t object_count{ 0 };
	int32_t max_finest{ std::numeric_limits<int32_t>::min() };
	int32_t min_coarsest{ std::numeric_limits<int32_t>::max() };
	const AoLattice *ground{ nullptr };
};

struct OcclusionPoint {
	Vec p;
	Vec n;
	int32_t receiver{ -1 };
	bool receiver_alpha{ false };
	bool skyward{ false };
};

struct OcclusionOutcome {
	double value{ 0 };
	bool valid{ false };
	bool buried{ false };
	bool callback{ false };
	int32_t back_hits{ 0 };
	int32_t near_hits{ 0 };
	int32_t escaped{ 0 };
};

class Occlusion {
public:
	Occlusion(const OcclusionScene &p_scene, const AoParams &p_params);

	OcclusionOutcome sample(const OcclusionPoint &q) const;

private:
	struct Filter {
		const OcclusionScene *scene{ nullptr };
		int32_t object{ -1 };
		bool active{ false };
		bool ignore_own{ false };
		bool ignore_own_alpha{ false };
		bool by_slot{ false };
		int32_t own_finest{ 0 };
		int32_t own_coarsest{ 0 };

		bool accept(int tri) const;
	};

	struct Basis {
		Vec t, b, n;
	};

	struct Start {
		Vec origin;
		double ground_max{ -std::numeric_limits<double>::infinity() };
	};

	Filter make_filter(int32_t receiver, bool receiver_alpha) const;
	Basis basis(const OcclusionPoint &q) const;
	Start start(const OcclusionPoint &q, Vec n, OcclusionOutcome &out) const;
	double height(double x, double z, bool &outside) const;
	double max_near(double x, double z) const;
	double ground_hit(const Start &from, Vec d, bool &outside) const;
	double cast(const Ray &ray, double ground, const Filter &filter, OcclusionOutcome &tally) const;
	double openness(double t) const;

	const OcclusionScene scene;
	const AoParams params;
	std::vector<double> cos_table;
	std::vector<double> sin_table;
};

} // namespace GardenScenery
