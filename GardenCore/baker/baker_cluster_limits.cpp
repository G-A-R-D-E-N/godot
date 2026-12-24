/**************************************************************************/
/*  baker_cluster_limits.cpp                                              */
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

#include "baker_cluster_limits.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace GardenBaker {

using RendererRD::VisbufClusterDag;

namespace {

constexpr float POINTS_AT_ONE_METRE = 703.74f;
constexpr int LARGEST_IMAGE = 420;
constexpr int VIEW_COUNT = 6;
constexpr float DISTANCES[ClusterLimits::DISTANCE_COUNT] = { 18.75f, 37.5f, 75.0f, 150.0f, 300.0f, 600.0f, 1200.0f, 2400.0f };
constexpr float COST_WEIGHTS[ClusterLimits::DISTANCE_COUNT] = { 0.15f, 0.15f, 0.15f, 0.175f, 0.225f, 0.3f, 0.4f, 0.4f };
constexpr float STEPS[ClusterLimits::STEP_COUNT] = { 0.35f, 0.5f, 0.71f, 1.0f, 1.41f, 2.0f, 2.83f, 4.0f, 5.66f, 8.0f };
constexpr float VIEW_HEIGHTS[3] = { 0.03f, 0.25f, 0.6f };
constexpr float SKY[3] = { 0.35f, 0.45f, 0.60f };
constexpr float NOTHING = 1e30f;
constexpr float NOT_MEASURED = -1.0f;

struct View {
	float right[3];
	float up[3];
	float forward[3];
	float centre[3];
	float point_metres;
	int size;
	int samples;

	void turn(float p_around, float p_height) {
		const float ca = std::cos(p_around), sa = std::sin(p_around), ce = std::cos(p_height), se = std::sin(p_height);
		forward[0] = -ca * ce;
		forward[1] = -se;
		forward[2] = -sa * ce;
		right[0] = sa;
		right[1] = 0.0f;
		right[2] = -ca;
		up[0] = right[1] * forward[2] - right[2] * forward[1];
		up[1] = right[2] * forward[0] - right[0] * forward[2];
		up[2] = right[0] * forward[1] - right[1] * forward[0];
	}
};

float dot(const float p_a[3], const float p_b[3]) {
	return p_a[0] * p_b[0] + p_a[1] * p_b[1] + p_a[2] * p_b[2];
}

struct Canvas {
	int width = 0;
	std::vector<float> depth;
	std::vector<float> color;

	void start(const View &p_view) {
		width = p_view.size * p_view.samples;
		depth.assign(size_t(width) * width, NOTHING);
		color.resize(size_t(width) * width * 3U);
	}

	static bool is_inside(float p_weight, float p_dx, float p_dy) {
		return p_weight > 0.0f || (p_weight == 0.0f && (p_dy < 0.0f || (p_dy == 0.0f && p_dx > 0.0f)));
	}

	void draw(const View &p_view, const ClusterLimitCorner *const p_corners[3], bool p_two_sided) {
		const float scale = p_view.samples / p_view.point_metres;
		float sx[3], sy[3], sz[3];
		for (int i = 0; i < 3; i++) {
			const float *p = p_corners[i]->position;
			const float d[3] = { p[0] - p_view.centre[0], p[1] - p_view.centre[1], p[2] - p_view.centre[2] };
			sx[i] = dot(d, p_view.right) * scale + width * 0.5f;
			sy[i] = width * 0.5f - dot(d, p_view.up) * scale;
			sz[i] = dot(d, p_view.forward);
		}
		int a = 0, b = 1, c = 2;
		float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
		const bool front = area > 0.0f;
		if (area == 0.0f || (!front && !p_two_sided)) {
			return;
		}
		if (!front) {
			std::swap(b, c);
			area = -area;
		}
		const int x0 = std::max(0, int(std::ceil(std::min({ sx[0], sx[1], sx[2] }) - 0.5f)));
		const int x1 = std::min(width - 1, int(std::floor(std::max({ sx[0], sx[1], sx[2] }) - 0.5f)));
		const int y0 = std::max(0, int(std::ceil(std::min({ sy[0], sy[1], sy[2] }) - 0.5f)));
		const int y1 = std::min(width - 1, int(std::floor(std::max({ sy[0], sy[1], sy[2] }) - 0.5f)));
		const float inverse = 1.0f / area;
		for (int y = y0; y <= y1; y++) {
			for (int x = x0; x <= x1; x++) {
				const float fx = x + 0.5f, fy = y + 0.5f;
				const float ea = (sx[c] - sx[b]) * (fy - sy[b]) - (sy[c] - sy[b]) * (fx - sx[b]);
				const float eb = (sx[a] - sx[c]) * (fy - sy[c]) - (sy[a] - sy[c]) * (fx - sx[c]);
				const float ec = (sx[b] - sx[a]) * (fy - sy[a]) - (sy[b] - sy[a]) * (fx - sx[a]);
				if (!is_inside(ea, sx[c] - sx[b], sy[c] - sy[b]) || !is_inside(eb, sx[a] - sx[c], sy[a] - sy[c]) || !is_inside(ec, sx[b] - sx[a], sy[b] - sy[a])) {
					continue;
				}
				float w[3];
				w[a] = ea * inverse;
				w[b] = eb * inverse;
				w[c] = ec * inverse;
				put(size_t(y) * width + x, w[0] * sz[0] + w[1] * sz[1] + w[2] * sz[2], p_corners, w, front);
			}
		}
	}

	void put(size_t p_at, float p_depth, const ClusterLimitCorner *const p_corners[3], const float p_weights[3], bool p_front) {
		if (p_depth >= depth[p_at]) {
			return;
		}
		depth[p_at] = p_depth;
		const auto mix = [&](const float *p_a, const float *p_b, const float *p_c, int p_axis) {
			return p_weights[0] * p_a[p_axis] + p_weights[1] * p_b[p_axis] + p_weights[2] * p_c[p_axis];
		};
		float n[3];
		for (int i = 0; i < 3; i++) {
			n[i] = mix(p_corners[0]->normal, p_corners[1]->normal, p_corners[2]->normal, i);
		}
		float length = std::sqrt(dot(n, n));
		length = length < 1e-6f ? 1.0f : (p_front ? length : -length);
		const float light = std::max(0.0f, (n[0] * 0.48f + n[1] * 0.72f + n[2] * 0.50f) / length) * 1.6f + 0.35f + 0.15f * n[1] / length;
		for (int i = 0; i < 3; i++) {
			color[p_at * 3U + i] = mix(p_corners[0]->color, p_corners[1]->color, p_corners[2]->color, i) * light;
		}
	}
};

struct Image {
	std::vector<float> cover;
	std::vector<float> color;

	void take(const Canvas &p_canvas, const View &p_view) {
		const size_t count = size_t(p_view.size) * p_view.size;
		cover.assign(count, 0.0f);
		color.assign(count * 3U, 0.0f);
		const float share = 1.0f / (p_view.samples * p_view.samples);
		for (int y = 0; y < p_canvas.width; y++) {
			for (int x = 0; x < p_canvas.width; x++) {
				const size_t from = size_t(y) * p_canvas.width + x;
				const size_t to = size_t(y / p_view.samples) * p_view.size + x / p_view.samples;
				const bool hit = p_canvas.depth[from] < NOTHING;
				if (hit) {
					cover[to] += share;
				}
				for (int i = 0; i < 3; i++) {
					color[to * 3U + i] += (hit ? p_canvas.color[from * 3U + i] : SKY[i]) * share;
				}
			}
		}
	}

	double wrong_against(const Image &p_other) const {
		double sum = 0.0;
		for (size_t at = 0; at < cover.size(); at++) {
			if (cover[at] == 0.0f && p_other.cover[at] == 0.0f) {
				continue;
			}
			float most = 0.0f;
			for (int i = 0; i < 3; i++) {
				most = std::max(most, std::fabs(color[at * 3U + i] - p_other.color[at * 3U + i]));
			}
			most *= 255.0f;
			sum += (most / 16.0f) * (most / 16.0f);
		}
		return sum;
	}
};

bool stands_at(const VisbufClusterDag::Cluster &p_cluster, float p_error) {
	return p_cluster.lod_error <= p_error && p_cluster.parent_error > p_error;
}

} // namespace

void ClusterLimits::measure(const VisbufClusterDag::Result &p_tree, const std::vector<ClusterLimitCorner> &p_corners,
		const std::vector<uint32_t> &p_vertex_surface, const std::vector<uint8_t> &p_two_sided) {
	float least[3] = { NOTHING, NOTHING, NOTHING };
	float most[3] = { -NOTHING, -NOTHING, -NOTHING };
	for (const ClusterLimitCorner &corner : p_corners) {
		for (int i = 0; i < 3; i++) {
			least[i] = std::min(least[i], corner.position[i]);
			most[i] = std::max(most[i], corner.position[i]);
		}
	}
	View view = {};
	float diagonal = 0.0f;
	for (int i = 0; i < 3; i++) {
		view.centre[i] = 0.5f * (least[i] + most[i]);
		diagonal += (most[i] - least[i]) * (most[i] - least[i]);
	}
	diagonal = std::sqrt(diagonal);

	Canvas canvas;
	Image whole, seen;
	const auto draw = [&](float p_error, Image &r_image) {
		canvas.start(view);
		for (const VisbufClusterDag::Cluster &cluster : p_tree.clusters) {
			if (!stands_at(cluster, p_error)) {
				continue;
			}
			for (uint32_t t = 0; t + 2U < cluster.triangles.size(); t += 3U) {
				const uint32_t first = cluster.vertices[cluster.triangles[t]];
				const ClusterLimitCorner *corners[3] = { &p_corners[first], &p_corners[cluster.vertices[cluster.triangles[t + 1U]]], &p_corners[cluster.vertices[cluster.triangles[t + 2U]]] };
				canvas.draw(view, corners, p_two_sided[p_vertex_surface[first]] != 0U);
			}
		}
		r_image.take(canvas, view);
	};

	Reading readings[DISTANCE_COUNT][STEP_COUNT];
	for (int d = 0; d < DISTANCE_COUNT; d++) {
		view.point_metres = DISTANCES[d] / POINTS_AT_ONE_METRE;
		for (int s = 0; s < STEP_COUNT; s++) {
			for (const VisbufClusterDag::Cluster &cluster : p_tree.clusters) {
				if (stands_at(cluster, view.point_metres * STEPS[s])) {
					readings[d][s].clusters++;
					readings[d][s].triangles += cluster.triangles.size() / 3U;
				}
			}
		}
		view.size = int(std::min(diagonal / view.point_metres, float(LARGEST_IMAGE))) + 4;
		if (view.size > LARGEST_IMAGE) {
			for (Reading &reading : readings[d]) {
				reading.wrong = NOT_MEASURED;
			}
			continue;
		}
		view.samples = view.size > 200 ? 4 : (view.size > 60 ? 6 : 10);
		for (int v = 0; v < VIEW_COUNT; v++) {
			view.turn(v * 1.0471976f + 0.21f, VIEW_HEIGHTS[v % 3]);
			draw(view.point_metres * 0.1f, whole);
			double last = 0.0;
			for (int s = 0; s < STEP_COUNT; s++) {
				Reading &reading = readings[d][s];
				const bool changed = s == 0 || reading.clusters != readings[d][s - 1].clusters || reading.triangles != readings[d][s - 1].triangles;
				if (changed) {
					draw(view.point_metres * STEPS[s], seen);
					last = whole.wrong_against(seen);
				}
				reading.wrong += float(last / VIEW_COUNT);
			}
		}
	}
	choose(readings);
}

void ClusterLimits::choose(const Reading p_readings[DISTANCE_COUNT][STEP_COUNT]) {
	bool any = false;
	for (int d = 0; d < DISTANCE_COUNT; d++) {
		any = any || p_readings[d][UNCHANGED_STEP].wrong >= 0.0f;
	}
	const auto cost_of = [&](int p_distance, int p_step) {
		const Reading &reading = p_readings[p_distance][p_step];
		if (!any || p_readings[p_distance][UNCHANGED_STEP].wrong < 0.0f) {
			return 0.02 * std::abs(p_step - UNCHANGED_STEP);
		}
		return reading.wrong + COST_WEIGHTS[p_distance] * (reading.clusters + reading.triangles / 64.0);
	};
	double best[STEP_COUNT], next[STEP_COUNT];
	int from[DISTANCE_COUNT][STEP_COUNT] = {};
	for (int s = 0; s < STEP_COUNT; s++) {
		best[s] = cost_of(0, s);
	}
	for (int d = 1; d < DISTANCE_COUNT; d++) {
		for (int s = 0; s < STEP_COUNT; s++) {
			double least = 1e300;
			for (int before = 0; before < STEP_COUNT; before++) {
				if (std::log(STEPS[s] * DISTANCES[d]) >= std::log(STEPS[before] * DISTANCES[d - 1]) + 1e-3 && best[before] < least) {
					least = best[before];
					from[d][s] = before;
				}
			}
			next[s] = least + cost_of(d, s);
		}
		std::memcpy(best, next, sizeof(best));
	}
	int step = int(std::min_element(best, best + STEP_COUNT) - best);
	for (int d = DISTANCE_COUNT - 1; d >= 0; d--) {
		limits[d] = STEPS[step] * DISTANCES[d] / POINTS_AT_ONE_METRE;
		step = from[d][step];
	}
}

float ClusterLimits::move(float p_error) const {
	constexpr float LARGEST = 1e29f;
	constexpr int LAST = DISTANCE_COUNT - 1;
	const float point = 1.0f / POINTS_AT_ONE_METRE;
	if (p_error <= 0.0f || p_error >= LARGEST) {
		return p_error;
	}
	if (p_error <= limits[0]) {
		return p_error * DISTANCES[0] * point / limits[0];
	}
	if (p_error >= limits[LAST]) {
		return std::min(p_error * DISTANCES[LAST] * point / limits[LAST], LARGEST);
	}
	int d = 0;
	while (p_error > limits[d + 1]) {
		d++;
	}
	return DISTANCES[d] * point * std::pow(DISTANCES[d + 1] / DISTANCES[d], std::log(p_error / limits[d]) / std::log(limits[d + 1] / limits[d]));
}

void ClusterLimits::apply(VisbufClusterDag::Result &r_tree) const {
	for (VisbufClusterDag::Cluster &cluster : r_tree.clusters) {
		cluster.lod_error = move(cluster.lod_error);
		cluster.parent_error = move(cluster.parent_error);
	}
}

} // namespace GardenBaker
