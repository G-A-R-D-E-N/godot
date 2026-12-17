/**************************************************************************/
/*  baker_scenery_mesh.cpp                                                */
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

#include "baker_scenery_mesh.h"

#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>
#include <limits>
#include <utility>

namespace GardenSceneryKernels {

namespace {

constexpr int BINS = 16;
constexpr int MAX_LEAF = 8;
constexpr int MAX_DEPTH = 60;
constexpr double MAX_COORDINATE = 1e15;
constexpr double MAX_ROOF_BINS = 1e7;
constexpr double PI_VALUE = 3.14159265358979323846;

int32_t wrapping_subtract(int32_t a, int32_t b) {
	return static_cast<int32_t>(static_cast<uint32_t>(a) - static_cast<uint32_t>(b));
}

void reset_box(float *box) {
	box[0] = box[1] = box[2] = FLT_MAX;
	box[3] = box[4] = box[5] = -FLT_MAX;
}

void grow_box(float *into, const float *from) {
	for (int k = 0; k < 3; k++) {
		if (from[k] < into[k]) {
			into[k] = from[k];
		}
		if (from[3 + k] > into[3 + k]) {
			into[3 + k] = from[3 + k];
		}
	}
}

double box_area(const float *b) {
	const double x = static_cast<double>(b[3]) - b[0], y = static_cast<double>(b[4]) - b[1], z = static_cast<double>(b[5]) - b[2];
	return 2 * (x * y + y * z + z * x);
}

int bin_of(float c, float low, float scale) {
	// Constraint: test the float before converting, so NaN or an out-of-range product never reaches the cast.
	const float v = (c - low) * scale;
	if (!(v > 0)) {
		return 0;
	}
	return v >= BINS ? BINS - 1 : static_cast<int>(v);
}

float round_down(double v) {
	const float f = static_cast<float>(v);
	return f > v ? std::nextafter(f, -std::numeric_limits<float>::infinity()) : f;
}

float round_up(double v) {
	const float f = static_cast<float>(v);
	return f < v ? std::nextafter(f, std::numeric_limits<float>::infinity()) : f;
}

struct TreeBuild {
	std::vector<float> boxes;
	std::vector<float> centres;
	std::vector<int> order;
	std::vector<BvhNode> &nodes;

	explicit TreeBuild(std::vector<BvhNode> &r_nodes) :
			nodes(r_nodes) {}

	struct SplitChoice {
		int axis = -1;
		int bin = 0;
		double cost = DBL_MAX;
	};

	void fit_node(int index, int start, int count, float *box, float *centre) {
		reset_box(box);
		reset_box(centre);
		for (int i = start; i < start + count; i++) {
			const int t = order[i];
			grow_box(box, &boxes[t * 6]);
			const float *c = &centres[t * 3];
			const float point[6] = { c[0], c[1], c[2], c[0], c[1], c[2] };
			grow_box(centre, point);
		}
		for (int k = 0; k < 3; k++) {
			nodes[index].min[k] = box[k];
			nodes[index].max[k] = box[3 + k];
		}
		nodes[index].first = start;
		nodes[index].count = count;
	}

	void fill_bins(int start, int count, const float *lows, const float *scales, int *counts, float *bin_boxes) {
		for (int b = 0; b < 3 * BINS; b++) {
			reset_box(&bin_boxes[b * 6]);
		}
		for (int i = start; i < start + count; i++) {
			const int t = order[i];
			for (int k = 0; k < 3; k++) {
				if (scales[k] <= 0) {
					continue;
				}
				const int b = k * BINS + bin_of(centres[t * 3 + k], lows[k], scales[k]);
				counts[b]++;
				grow_box(&bin_boxes[b * 6], &boxes[t * 6]);
			}
		}
	}

	static SplitChoice choose_split(int count, const float *box, const float *scales, const int *counts, const float *bin_boxes) {
		SplitChoice choice;
		const double parent = std::max(box_area(box), 1e-30);
		double left_cost[BINS] = {};
		for (int k = 0; k < 3; k++) {
			if (scales[k] <= 0) {
				continue;
			}
			float acc[6];
			reset_box(acc);
			int n = 0;
			for (int b = 0; b < BINS - 1; b++) {
				const int at = k * BINS + b;
				n += counts[at];
				if (counts[at] > 0) {
					grow_box(acc, &bin_boxes[at * 6]);
				}
				left_cost[b] = n == 0 ? 0 : box_area(acc) * n;
			}
			reset_box(acc);
			n = 0;
			for (int b = BINS - 1; b > 0; b--) {
				const int at = k * BINS + b;
				n += counts[at];
				if (counts[at] > 0) {
					grow_box(acc, &bin_boxes[at * 6]);
				}
				if (n == 0 || n == count) {
					continue;
				}
				const double candidate = 1.0 + 1.0 * (left_cost[b - 1] + box_area(acc) * n) / parent;
				if (candidate < choice.cost) {
					choice.cost = candidate;
					choice.axis = k;
					choice.bin = b;
				}
			}
		}
		return choice;
	}

	int partition_split(int start, int count, const SplitChoice &choice, const float *lows, const float *scales) {
		if (choice.axis < 0) {
			return start + count / 2;
		}
		const int axis = choice.axis;
		int i = start, j = start + count - 1;
		while (i <= j) {
			const int t = order[i];
			if (bin_of(centres[t * 3 + axis], lows[axis], scales[axis]) < choice.bin) {
				i++;
				continue;
			}
			order[i] = order[j];
			order[j] = t;
			j--;
		}
		int mid = i;
		if (mid == start || mid == start + count) {
			mid = start + count / 2;
		}
		return mid;
	}

	void build(int index, int start, int count, int depth) {
		float box[6], centre[6];
		fit_node(index, start, count, box, centre);
		if (count <= 1 || depth >= MAX_DEPTH) {
			return;
		}

		float lows[3], scales[3];
		for (int k = 0; k < 3; k++) {
			lows[k] = centre[k];
			const float span = centre[3 + k] - centre[k];
			const float scale = span > 0 ? BINS / span : 0;
			// Constraint: a span so small that the float scale overflows cannot be binned; leave that axis unsplit.
			scales[k] = std::isfinite(scale) ? scale : 0;
		}
		int counts[3 * BINS] = {};
		float bin_boxes[3 * BINS * 6];
		fill_bins(start, count, lows, scales, counts, bin_boxes);

		const SplitChoice choice = choose_split(count, box, scales, counts, bin_boxes);
		if (count <= MAX_LEAF && 1.0 * count <= choice.cost) {
			return;
		}

		const int mid = partition_split(start, count, choice, lows, scales);

		const int left = static_cast<int>(nodes.size());
		nodes.resize(nodes.size() + 2);
		nodes[index].first = left;
		nodes[index].count = 0;
		build(left, start, mid - start, depth + 1);
		build(left + 1, mid, start + count - mid, depth + 1);
	}
};

double square(double x, double y, double z) {
	return x * x + y * y + z * z;
}

double closest_on_triangle(double px, double py, double pz, const double *t) {
	const double ax = t[0], ay = t[1], az = t[2];
	const double bx = t[3], by = t[4], bz = t[5];
	const double cx = t[6], cy = t[7], cz = t[8];
	const double abx = bx - ax, aby = by - ay, abz = bz - az;
	const double acx = cx - ax, acy = cy - ay, acz = cz - az;
	const double apx = px - ax, apy = py - ay, apz = pz - az;
	const double d1 = abx * apx + aby * apy + abz * apz, d2 = acx * apx + acy * apy + acz * apz;
	if (d1 <= 0 && d2 <= 0) {
		return square(px - ax, py - ay, pz - az);
	}
	const double bpx = px - bx, bpy = py - by, bpz = pz - bz;
	const double d3 = abx * bpx + aby * bpy + abz * bpz, d4 = acx * bpx + acy * bpy + acz * bpz;
	if (d3 >= 0 && d4 <= d3) {
		return square(px - bx, py - by, pz - bz);
	}
	const double vc = d1 * d4 - d3 * d2;
	if (vc <= 0 && d1 >= 0 && d3 <= 0) {
		const double s = d1 / (d1 - d3);
		return square(px - (ax + s * abx), py - (ay + s * aby), pz - (az + s * abz));
	}
	const double cpx = px - cx, cpy = py - cy, cpz = pz - cz;
	const double d5 = abx * cpx + aby * cpy + abz * cpz, d6 = acx * cpx + acy * cpy + acz * cpz;
	if (d6 >= 0 && d5 <= d6) {
		return square(px - cx, py - cy, pz - cz);
	}
	const double vb = d5 * d2 - d1 * d6;
	if (vb <= 0 && d2 >= 0 && d6 <= 0) {
		const double w = d2 / (d2 - d6);
		return square(px - (ax + w * acx), py - (ay + w * acy), pz - (az + w * acz));
	}
	const double va = d3 * d6 - d5 * d4;
	if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) {
		const double w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
		return square(px - (bx + w * (cx - bx)), py - (by + w * (cy - by)), pz - (bz + w * (cz - bz)));
	}
	const double denom = va + vb + vc;
	if (denom == 0) {
		const double da = square(px - ax, py - ay, pz - az), db = square(px - bx, py - by, pz - bz), dc = square(px - cx, py - cy, pz - cz);
		if (da <= db && da <= dc) {
			return da;
		}
		return db <= dc ? db : dc;
	}
	const double vv = vb / denom, ww = vc / denom;
	return square(px - (ax + abx * vv + acx * ww), py - (ay + aby * vv + acy * ww), pz - (az + abz * vv + acz * ww));
}

double box_distance_sq(const BvhNode &n, double x, double y, double z) {
	double dx = n.min[0] - x, dy = n.min[1] - y, dz = n.min[2] - z;
	if (dx < 0) {
		dx = x - n.max[0];
		if (dx < 0) {
			dx = 0;
		}
	}
	if (dy < 0) {
		dy = y - n.max[1];
		if (dy < 0) {
			dy = 0;
		}
	}
	if (dz < 0) {
		dz = z - n.max[2];
		if (dz < 0) {
			dz = 0;
		}
	}
	return dx * dx + dy * dy + dz * dz;
}

double area_of(const double *t) {
	const double abx = t[3] - t[0], aby = t[4] - t[1], abz = t[5] - t[2];
	const double acx = t[6] - t[0], acy = t[7] - t[1], acz = t[8] - t[2];
	const double cx = aby * acz - abz * acy, cy = abz * acx - abx * acz, cz = abx * acy - aby * acx;
	return 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
}

double percentile_of(std::vector<double> &values, double percentile) {
	if (values.empty()) {
		return 0;
	}
	if (std::isnan(percentile)) {
		return std::numeric_limits<double>::infinity();
	}
	std::sort(values.begin(), values.end(), [](double a, double b) { return std::isnan(a) ? !std::isnan(b) : a < b; });
	const double n = static_cast<double>(values.size());
	const double index = std::min(std::max(std::ceil(percentile * n) - 1, 0.0), n - 1);
	return values[static_cast<size_t>(index)];
}

int binary_search(const std::vector<double> &values, double value) {
	int low = 0, high = static_cast<int>(values.size()) - 1;
	while (low <= high) {
		const int i = low + ((high - low) >> 1);
		if (values[i] == value) {
			return i;
		}
		if (values[i] < value) {
			low = i + 1;
		} else {
			high = i - 1;
		}
	}
	return ~low;
}

double edge_height(double up, double zp, double uq, double zq, double lo, double hi) {
	if (up == uq) {
		return -std::numeric_limits<double>::infinity();
	}
	const double low = std::min(up, uq), high = std::max(up, uq);
	double best = -std::numeric_limits<double>::infinity();
	if (lo >= low && lo <= high) {
		best = zp + (zq - zp) * (lo - up) / (uq - up);
	}
	if (hi >= low && hi <= high) {
		best = std::max(best, zp + (zq - zp) * (hi - up) / (uq - up));
	}
	return best;
}

double roof_height(const Roofline &r, int k, int bin, double floor) {
	const int at = bin - r.first[k];
	const std::vector<double> &top = r.top[k];
	return at >= 0 && at < static_cast<int>(top.size()) && !std::isinf(top[at]) ? top[at] : floor;
}

double roof_distance(const Roofline &r, int k, double pu, double ph, double floor) {
	const int centre = static_cast<int>(std::floor(pu / r.bin));
	double best = DBL_MAX;
	for (int step = 0; std::max(0, step - 1) * r.bin < best; step++) {
		for (int side = step == 0 ? 1 : -1; side <= 1; side += 2) {
			const int g = centre + side * step;
			const double h = roof_height(r, k, g, floor), next = roof_height(r, k, g + 1, floor);
			const double dx = std::max(0.0, std::max(g * r.bin - pu, pu - (g + 1) * r.bin)), dy = ph - h;
			best = std::min(best, std::sqrt(dx * dx + dy * dy));
			const double rx = std::abs(pu - (g + 1) * r.bin);
			const double ry = ph < std::min(h, next) ? std::min(h, next) - ph : (ph > std::max(h, next) ? ph - std::max(h, next) : 0);
			best = std::min(best, std::sqrt(rx * rx + ry * ry));
		}
	}
	return best;
}

void roof_collect(const Roofline &from, const Roofline &to, int k, double floor, std::vector<double> &into) {
	const std::vector<double> &top = from.top[k];
	for (int i = 0; i < static_cast<int>(top.size()); i++) {
		if (std::isinf(top[i])) {
			continue;
		}
		into.push_back(roof_distance(to, k, (from.first[k] + i + 0.5) * from.bin, top[i], floor));
	}
}

double edge_side(double ax, double ay, double bx, double by, double x, double y) {
	return (bx - ax) * (y - ay) - (by - ay) * (x - ax);
}

} // namespace

DotNetRandom::DotNetRandom(int32_t seed) {
	const int32_t subtraction = seed == INT32_MIN ? INT32_MAX : (seed < 0 ? -seed : seed);
	int32_t mj = wrapping_subtract(161803398, subtraction);
	seeds[55] = mj;
	int32_t mk = 1;
	int ii = 0;
	for (int i = 1; i < 55; i++) {
		ii += 21;
		if (ii >= 55) {
			ii -= 55;
		}
		seeds[ii] = mk;
		mk = wrapping_subtract(mj, mk);
		if (mk < 0) {
			mk += INT32_MAX;
		}
		mj = seeds[ii];
	}
	for (int k = 1; k < 5; k++) {
		for (int i = 1; i < 56; i++) {
			int n = i + 30;
			if (n >= 55) {
				n -= 55;
			}
			seeds[i] = wrapping_subtract(seeds[i], seeds[1 + n]);
			if (seeds[i] < 0) {
				seeds[i] += INT32_MAX;
			}
		}
	}
}

int32_t DotNetRandom::next() {
	if (++next_index >= 56) {
		next_index = 1;
	}
	if (++next_offset >= 56) {
		next_offset = 1;
	}
	int32_t value = wrapping_subtract(seeds[next_index], seeds[next_offset]);
	if (value == INT32_MAX) {
		value--;
	}
	if (value < 0) {
		value += INT32_MAX;
	}
	seeds[next_index] = value;
	return value;
}

double DotNetRandom::next_double() {
	return next() * (1.0 / INT32_MAX);
}

bool ErrorMesh::build(const double *values, int64_t count, int azimuths, double bin) {
	triangles.clear();
	leaf_triangles.clear();
	nodes.clear();
	roofline = Roofline();
	if (count % 9 != 0 || count / 9 > INT32_MAX / 18) {
		return false;
	}
	for (int64_t i = 0; i < count; i++) {
		if (!(std::abs(values[i]) <= MAX_COORDINATE)) {
			return false;
		}
	}
	if (azimuths > 0 && bin > 0 && count > 0) {
		double extent = 0;
		for (int64_t i = 0; i < count; i++) {
			extent = std::max(extent, std::abs(values[i]));
		}
		if (extent * 4 / bin > MAX_ROOF_BINS || !std::isfinite(bin)) {
			return false;
		}
	}
	triangles.assign(values, values + count);
	build_tree();
	build_roofline(azimuths, bin);
	return true;
}

void ErrorMesh::build_tree() {
	const int n = static_cast<int>(triangles.size() / 9);
	if (n == 0) {
		return;
	}
	TreeBuild state(nodes);
	state.boxes.resize(static_cast<size_t>(n) * 6);
	state.centres.resize(static_cast<size_t>(n) * 3);
	state.order.resize(n);
	for (int t = 0; t < n; t++) {
		state.order[t] = t;
		const int o = t * 9;
		for (int k = 0; k < 3; k++) {
			const double a = triangles[o + k], b = triangles[o + 3 + k], c = triangles[o + 6 + k];
			double lo = a < b ? a : b, hi = a < b ? b : a;
			if (c < lo) {
				lo = c;
			}
			if (c > hi) {
				hi = c;
			}
			const float fl = round_down(lo), fh = round_up(hi);
			state.boxes[t * 6 + k] = fl;
			state.boxes[t * 6 + 3 + k] = fh;
			state.centres[t * 3 + k] = 0.5f * fl + 0.5f * fh;
		}
	}
	nodes.resize(1);
	state.build(0, 0, n, 0);
	leaf_triangles.resize(static_cast<size_t>(n) * 9);
	for (int i = 0; i < n; i++) {
		std::copy_n(&triangles[static_cast<size_t>(state.order[i]) * 9], 9, &leaf_triangles[static_cast<size_t>(i) * 9]);
	}
}

double ErrorMesh::distance(double x, double y, double z) const {
	if (nodes.empty()) {
		return std::numeric_limits<double>::infinity();
	}
	int stack[MAX_DEPTH + 4];
	double keys[MAX_DEPTH + 4];
	int sp = 0, ni = 0;
	double best = DBL_MAX;
	while (true) {
		const BvhNode &n = nodes[ni];
		if (n.count > 0) {
			for (int i = n.first, end = n.first + n.count; i < end; i++) {
				const double d = closest_on_triangle(x, y, z, &leaf_triangles[static_cast<size_t>(i) * 9]);
				if (d >= best) {
					continue;
				}
				best = d;
			}
		} else {
			int near_node = n.first, far_node = near_node + 1;
			double d0 = box_distance_sq(nodes[near_node], x, y, z);
			double d1 = box_distance_sq(nodes[far_node], x, y, z);
			if (d1 < d0) {
				std::swap(d0, d1);
				std::swap(near_node, far_node);
			}
			if (d0 < best) {
				if (d1 < best) {
					stack[sp] = far_node;
					keys[sp] = d1;
					sp++;
				}
				ni = near_node;
				continue;
			}
		}
		bool popped = false;
		while (sp > 0) {
			sp--;
			if (keys[sp] < best) {
				ni = stack[sp];
				popped = true;
				break;
			}
		}
		if (!popped) {
			return std::sqrt(best);
		}
	}
}

double ErrorMesh::one_sided_percentile(const ErrorMesh &to, int samples, double percentile, int seed) const {
	const int count = static_cast<int>(triangles.size() / 9);
	std::vector<double> cumulative(count);
	double total = 0;
	for (int t = 0; t < count; t++) {
		total += area_of(&triangles[static_cast<size_t>(t) * 9]);
		cumulative[t] = total;
	}

	std::vector<double> distances;
	if (total <= 0) {
		for (size_t v = 0; v + 2 < triangles.size(); v += 3) {
			distances.push_back(to.distance(triangles[v], triangles[v + 1], triangles[v + 2]));
		}
	} else {
		DotNetRandom rng(seed);
		for (int s = 0; s < samples; s++) {
			const double pick = rng.next_double() * total;
			int t = binary_search(cumulative, pick);
			if (t < 0) {
				t = ~t;
			}
			t = std::min(t, count - 1);
			const double r1 = std::sqrt(rng.next_double());
			const double r2 = rng.next_double();
			const double wa = 1 - r1, wb = r1 * (1 - r2), wc = r1 * r2;
			const double *p = &triangles[static_cast<size_t>(t) * 9];
			distances.push_back(to.distance(
					wa * p[0] + wb * p[3] + wc * p[6],
					wa * p[1] + wb * p[4] + wc * p[7],
					wa * p[2] + wb * p[5] + wc * p[8]));
		}
	}
	return percentile_of(distances, percentile);
}

double ErrorMesh::surface_error(const ErrorMesh &other, int samples, double percentile, int seed) const {
	if (triangles.size() < 9 || other.triangles.size() < 9) {
		return std::numeric_limits<double>::infinity();
	}
	const double there = one_sided_percentile(other, samples, percentile, seed);
	const double back = other.one_sided_percentile(*this, samples, percentile, static_cast<int>(static_cast<uint32_t>(seed) + 1));
	return std::isnan(there) || there > back ? there : back;
}

double ErrorMesh::lost_error(const ErrorMesh &level, int samples, double percentile, int seed) const {
	if (triangles.size() < 9) {
		return std::numeric_limits<double>::infinity();
	}
	return one_sided_percentile(level, samples, percentile, seed);
}

void ErrorMesh::build_roofline(int azimuths, double bin) {
	const int count = static_cast<int>(triangles.size() / 9);
	if (count == 0 || azimuths <= 0 || !(bin > 0) || !std::isfinite(bin)) {
		return;
	}
	roofline.bin = bin;
	roofline.floor = DBL_MAX;
	for (int i = 2; i < count * 9; i += 3) {
		roofline.floor = std::min(roofline.floor, triangles[i]);
	}
	const int vertices = count * 3;
	std::vector<double> u(vertices);
	for (int k = 0; k < azimuths; k++) {
		const double angle = PI_VALUE * k / azimuths;
		const double ax = -std::sin(angle), ay = std::cos(angle);
		double lo = DBL_MAX, hi = -DBL_MAX;
		for (int v = 0; v < vertices; v++) {
			const double value = triangles[static_cast<size_t>(v) * 3] * ax + triangles[static_cast<size_t>(v) * 3 + 1] * ay;
			u[v] = value;
			lo = std::min(lo, value);
			hi = std::max(hi, value);
		}
		const int b0 = static_cast<int>(std::floor(lo / bin));
		std::vector<double> heights(static_cast<int>(std::floor(hi / bin)) - b0 + 1, -std::numeric_limits<double>::infinity());
		for (int t = 0; t < count; t++) {
			const int o = t * 3;
			const double ua = u[o], ub = u[o + 1], uc = u[o + 2];
			const double za = triangles[static_cast<size_t>(o) * 3 + 2], zb = triangles[static_cast<size_t>(o) * 3 + 5], zc = triangles[static_cast<size_t>(o) * 3 + 8];
			const int j0 = static_cast<int>(std::floor(std::min(ua, std::min(ub, uc)) / bin));
			const int j1 = static_cast<int>(std::floor(std::max(ua, std::max(ub, uc)) / bin));
			for (int j = j0; j <= j1; j++) {
				const double low = j * bin, high = low + bin;
				double best = -std::numeric_limits<double>::infinity();
				if (ua >= low && ua <= high) {
					best = std::max(best, za);
				}
				if (ub >= low && ub <= high) {
					best = std::max(best, zb);
				}
				if (uc >= low && uc <= high) {
					best = std::max(best, zc);
				}
				best = std::max(best, edge_height(ua, za, ub, zb, low, high));
				best = std::max(best, edge_height(ub, zb, uc, zc, low, high));
				best = std::max(best, edge_height(uc, zc, ua, za, low, high));
				const int at = j - b0;
				if (best > heights[at]) {
					heights[at] = best;
				}
			}
		}
		roofline.first.push_back(b0);
		roofline.top.push_back(std::move(heights));
	}
}

double ErrorMesh::roofline_error(const ErrorMesh &other, double percentile) const {
	const Roofline &a = roofline, &b = other.roofline;
	if (a.top.empty() || b.top.empty() || a.top.size() != b.top.size() || a.bin != b.bin) {
		return 0;
	}
	const double floor = std::min(a.floor, b.floor);
	std::vector<double> to_b, to_a;
	for (int k = 0; k < static_cast<int>(a.top.size()); k++) {
		roof_collect(a, b, k, floor, to_b);
		roof_collect(b, a, k, floor, to_a);
	}
	return std::max(percentile_of(to_b, percentile), percentile_of(to_a, percentile));
}

namespace {

// True when the triangle's XY projection has no area; such a triangle covers no grid point.
bool projection_degenerate(const float *p) {
	return edge_side(p[0], p[1], p[3], p[4], p[6], p[7]) == 0;
}

bool covers_point(const float *p, double x, double y, double epsilon) {
	const double d0 = edge_side(p[0], p[1], p[3], p[4], x, y);
	const double d1 = edge_side(p[3], p[4], p[6], p[7], x, y);
	const double d2 = edge_side(p[6], p[7], p[0], p[1], x, y);
	return (d0 >= -epsilon && d1 >= -epsilon && d2 >= -epsilon) || (d0 <= epsilon && d1 <= epsilon && d2 <= epsilon);
}

} // namespace

void raster_mask(const float *triangles, int64_t count, const RasterGrid &grid, uint8_t *mask) {
	const int columns = grid.columns, rows = grid.rows;
	const double step = grid.step, epsilon = grid.epsilon;
	for (int j = 0; j < rows; j++) {
		// Widened before the step is applied, so an origin near INT_MIN/INT_MAX cannot overflow.
		const double y = (static_cast<double>(grid.first_y) - j) * step;
		for (int i = 0; i < columns; i++) {
			const double x = (static_cast<double>(grid.first_x) + i) * step;
			uint8_t inside = 0;
			for (int64_t t = 0; t + 8 < count; t += 9) {
				const float *p = triangles + t;
				if (!projection_degenerate(p) && covers_point(p, x, y, epsilon)) {
					inside = 1;
					break;
				}
			}
			mask[static_cast<int64_t>(j) * columns + i] = inside;
		}
	}
}

} // namespace GardenSceneryKernels
