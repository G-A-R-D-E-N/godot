/**************************************************************************/
/*  baker_hex_joints.cpp                                                  */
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

#include "baker_hex_joints.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace GardenBaker {

namespace {

struct JointComb {
	bool valid = false;
	int k = 0;
	int phase = 0;
	double min_val = 0.0;
	double mean_val = 0.0;
};

struct JointAxis {
	JointComb grid;
	JointComb bond;
	double best = 0.0;
	double best4 = 0.0;
	int line_count = 0;
};

inline int pos_mod(int p_x, int p_n) {
	const int m = p_x % p_n;
	return m < 0 ? m + p_n : m;
}

inline int round_half_up(double p_x) {
	return static_cast<int>(std::floor(p_x + 0.5));
}

inline double slope_lut_val(uint8_t p_v) {
	return std::abs(2.0 * (static_cast<double>(p_v) / 255.0) - 1.0);
}

double median_inplace(std::vector<double> &r_vals) {
	const size_t n = r_vals.size();
	std::sort(r_vals.begin(), r_vals.end());
	return (n & 1u) ? r_vals[n >> 1] : 0.5 * (r_vals[(n >> 1) - 1] + r_vals[n >> 1]);
}

JointAxis joint_profile(const std::vector<double> &p_g, int p_n, int p_sg, const HexOptions &p_o) {
	JointAxis axis;
	const int w = std::max(2, p_n / 128);
	const int span = 2 * w;
	const int reach = std::max(1, w / 2);
	std::vector<double> box(static_cast<size_t>(p_n) * p_sg, 0.0);
	for (int t = 0; t < p_n; t++) {
		for (int s = 0; s < p_sg; s++) {
			double sum = 0.0;
			for (int d = 0; d < w; d++) {
				sum += p_g[static_cast<size_t>(pos_mod(t - w / 2 + d, p_n)) * p_sg + s];
			}
			box[static_cast<size_t>(t) * p_sg + s] = sum / static_cast<double>(w);
		}
	}
	std::vector<double> peak(static_cast<size_t>(p_n) * p_sg, 0.0);
	for (int t = 0; t < p_n; t++) {
		const size_t lo = static_cast<size_t>(pos_mod(t - span, p_n)) * p_sg;
		const size_t hi = static_cast<size_t>(pos_mod(t + span, p_n)) * p_sg;
		for (int s = 0; s < p_sg; s++) {
			peak[static_cast<size_t>(t) * p_sg + s] = box[static_cast<size_t>(t) * p_sg + s] - std::max(box[lo + s], box[hi + s]);
		}
	}
	std::vector<double> thr(static_cast<size_t>(p_sg), 0.0);
	std::vector<double> col(static_cast<size_t>(p_n), 0.0);
	for (int s = 0; s < p_sg; s++) {
		double max_val = -std::numeric_limits<double>::max();
		for (int t = 0; t < p_n; t++) {
			col[static_cast<size_t>(t)] = peak[static_cast<size_t>(t) * p_sg + s];
			max_val = std::max(max_val, col[static_cast<size_t>(t)]);
		}
		const double med = median_inplace(col);
		for (int t = 0; t < p_n; t++) {
			col[static_cast<size_t>(t)] = std::abs(peak[static_cast<size_t>(t) * p_sg + s] - med);
		}
		const double sig = 1.4826 * median_inplace(col) + 1e-6;
		thr[static_cast<size_t>(s)] = med + std::min(p_o.joint_sigma * sig, p_o.joint_peak_fraction * (max_val - med));
	}
	std::vector<double> cov(static_cast<size_t>(p_n), 0.0);
	std::vector<double> mean(static_cast<size_t>(p_n), 0.0);
	for (int t = 0; t < p_n; t++) {
		int cnt = 0;
		double sum = 0.0;
		for (int s = 0; s < p_sg; s++) {
			const double l = peak[static_cast<size_t>(t) * p_sg + s];
			if (l > thr[static_cast<size_t>(s)]) {
				cnt++;
			}
			sum += l;
		}
		cov[static_cast<size_t>(t)] = static_cast<double>(cnt) / static_cast<double>(p_sg);
		mean[static_cast<size_t>(t)] = sum / static_cast<double>(p_sg);
	}
	std::vector<double> near_cov(static_cast<size_t>(p_n), 0.0);
	for (int t = 0; t < p_n; t++) {
		double m = -std::numeric_limits<double>::max();
		for (int d = -reach; d <= reach; d++) {
			m = std::max(m, cov[static_cast<size_t>(pos_mod(t + d, p_n))]);
		}
		near_cov[static_cast<size_t>(t)] = m;
	}
	for (int k = 2; k <= p_o.joint_max_count; k++) {
		const double pitch = static_cast<double>(p_n) / static_cast<double>(k);
		if (pitch < 4.0 * w) {
			break;
		}
		const int phases = static_cast<int>(std::ceil(pitch));
		int best_phase = -1;
		double best_min = 0.0;
		double best_mean = 0.0;
		for (int ph = 0; ph < phases; ph++) {
			double mn = std::numeric_limits<double>::max();
			double sum = 0.0;
			for (int i = 0; i < k; i++) {
				const double c = near_cov[static_cast<size_t>(pos_mod(round_half_up(ph + i * pitch), p_n))];
				mn = std::min(mn, c);
				sum += c;
			}
			const double avg = sum / static_cast<double>(k);
			if (best_phase < 0 || mn > best_min || (mn == best_min && avg > best_mean)) {
				best_phase = ph;
				best_min = mn;
				best_mean = avg;
			}
		}
		int refined = best_phase;
		int refined_dist = std::numeric_limits<int>::max();
		double refined_sum = -std::numeric_limits<double>::max();
		for (int q = best_phase - w; q <= best_phase + w; q++) {
			double sum = 0.0;
			for (int i = 0; i < k; i++) {
				sum += mean[static_cast<size_t>(pos_mod(round_half_up(q + i * pitch), p_n))];
			}
			const int dist = std::abs(q - best_phase);
			if (sum > refined_sum || (sum == refined_sum && dist < refined_dist)) {
				refined = q;
				refined_sum = sum;
				refined_dist = dist;
			}
		}
		JointComb comb{ true, k, refined >= 0 ? (refined % phases) : (refined + phases), best_min, best_mean };
		if (comb.min_val >= p_o.joint_grid_coverage) {
			axis.grid = comb;
		}
		if (comb.min_val >= p_o.joint_bond_coverage) {
			axis.bond = comb;
		}
		axis.best = std::max(axis.best, comb.min_val);
		if (k >= 4) {
			axis.best4 = std::max(axis.best4, comb.min_val);
		}
	}
	const bool first = cov[0] >= p_o.joint_line_coverage;
	const bool last = cov[static_cast<size_t>(p_n - 1)] >= p_o.joint_line_coverage;
	int lines = 0;
	for (int t = 0; t < p_n;) {
		if (cov[static_cast<size_t>(t)] < p_o.joint_line_coverage) {
			t++;
			continue;
		}
		while (t < p_n && cov[static_cast<size_t>(t)] >= p_o.joint_line_coverage) {
			t++;
		}
		lines++;
	}
	if (lines > 1 && first && last) {
		lines--;
	}
	axis.line_count = lines;
	return axis;
}

std::vector<double> aligned_profile(const std::vector<uint8_t> &p_px, int p_w, int p_h, bool p_rows, int p_count, int p_phase, int p_segments, int &r_aligned) {
	const int length = p_rows ? p_h : p_w;
	const int other = p_rows ? p_w : p_h;
	const int channel = p_rows ? 0 : 1;
	const int m = std::max(1, p_segments / p_count);
	const double pitch = static_cast<double>(length) / static_cast<double>(p_count);
	r_aligned = p_count * m;
	std::vector<int> seg(static_cast<size_t>(length), 0);
	std::vector<int> cnt(static_cast<size_t>(r_aligned), 0);
	for (int t = 0; t < length; t++) {
		const int p = pos_mod(t - p_phase, length);
		const int c = static_cast<int>(std::floor(p / pitch)) % p_count;
		const int sub = std::min(static_cast<int>(std::floor((p - c * pitch) / pitch * m)), m - 1);
		seg[static_cast<size_t>(t)] = c * m + sub;
		cnt[static_cast<size_t>(seg[static_cast<size_t>(t)])]++;
	}
	std::vector<double> acc(static_cast<size_t>(other) * r_aligned, 0.0);
	for (int t = 0; t < length; t++) {
		for (int x = 0; x < other; x++) {
			const size_t i = p_rows ? ((static_cast<size_t>(t) * p_w + x) * 4u) : ((static_cast<size_t>(x) * p_w + t) * 4u);
			acc[static_cast<size_t>(x) * r_aligned + seg[static_cast<size_t>(t)]] += slope_lut_val(p_px[i + channel]);
		}
	}
	for (int x = 0; x < other; x++) {
		for (int q = 0; q < r_aligned; q++) {
			acc[static_cast<size_t>(x) * r_aligned + q] /= static_cast<double>(std::max(cnt[static_cast<size_t>(q)], 1));
		}
	}
	return acc;
}

int stagger_parity(const std::vector<uint8_t> &p_px, int p_w, int p_h, bool p_rows, int p_bricks, int p_courses, int p_brick_phase, int p_course_phase, const HexOptions &p_o) {
	const int along = p_rows ? p_w : p_h;
	const int across = p_rows ? p_h : p_w;
	const int channel = p_rows ? 0 : 1;
	const int w = std::max(2, along / 128);
	const double course_pitch = static_cast<double>(across) / static_cast<double>(p_courses);
	const double half = static_cast<double>(along) / (2.0 * p_bricks);
	std::vector<int> teeth(static_cast<size_t>(2 * p_bricks));
	for (int i = 0; i < 2 * p_bricks; i++) {
		teeth[static_cast<size_t>(i)] = pos_mod(round_half_up(p_brick_phase + i * half), along);
	}
	double same = 0.0;
	double cross = 0.0;
	for (int t = 0; t < across; t++) {
		const int p = pos_mod(t - p_course_phase, across);
		const int c = static_cast<int>(std::floor(p / course_pitch)) % p_courses;
		const double inside = p - c * course_pitch;
		if (inside < w || inside > course_pitch - w) {
			continue;
		}
		for (int i = 0; i < 2 * p_bricks; i++) {
			double sum = 0.0;
			for (int d = -w; d <= w; d++) {
				const int x = pos_mod(teeth[static_cast<size_t>(i)] + d, along);
				const size_t at = p_rows ? ((static_cast<size_t>(t) * p_w + x) * 4u) : ((static_cast<size_t>(x) * p_w + t) * 4u);
				sum += slope_lut_val(p_px[at + channel]);
			}
			if ((i & 1) == (c & 1)) {
				same += sum;
			} else {
				cross += sum;
			}
		}
	}
	if (same <= 0.0 && cross <= 0.0) {
		return -1;
	}
	if (same >= cross * p_o.joint_bond_contrast) {
		return 0;
	}
	if (cross >= same * p_o.joint_bond_contrast) {
		return 1;
	}
	return -1;
}

} // namespace

HexGridResult measure_hex_joints(const std::vector<uint8_t> &p_px, int p_w, int p_h, const HexOptions &p_o) {
	HexGridResult out;
	const int sg = p_o.joint_segments;
	if (p_w < p_o.joint_min_side || p_h < p_o.joint_min_side || sg < 1 || (p_w % sg) != 0 || (p_h % sg) != 0) {
		return out;
	}
	std::vector<double> gu(static_cast<size_t>(p_w) * sg, 0.0);
	std::vector<double> gv(static_cast<size_t>(p_h) * sg, 0.0);
	const int seg_w = p_w / sg;
	const int seg_h = p_h / sg;
	for (int y = 0; y < p_h; y++) {
		const int su = y / seg_h;
		for (int x = 0; x < p_w; x++) {
			const size_t i = (static_cast<size_t>(y) * p_w + x) * 4u;
			gu[static_cast<size_t>(x) * sg + su] += slope_lut_val(p_px[i + 0]);
			gv[static_cast<size_t>(y) * sg + (x / seg_w)] += slope_lut_val(p_px[i + 1]);
		}
	}
	for (double &val : gu) {
		val /= static_cast<double>(seg_h);
	}
	for (double &val : gv) {
		val /= static_cast<double>(seg_w);
	}
	JointAxis u = joint_profile(gu, p_w, sg, p_o);
	JointAxis v = joint_profile(gv, p_h, sg, p_o);
	const JointComb u1 = u.grid;
	const JointComb v1 = v.grid;
	if (v1.valid) {
		int sa = 0;
		u = joint_profile(aligned_profile(p_px, p_w, p_h, true, v1.k, v1.phase, sg, sa), p_w, sa, p_o);
	}
	if (u1.valid) {
		int sb = 0;
		v = joint_profile(aligned_profile(p_px, p_w, p_h, false, u1.k, u1.phase, sg, sb), p_h, sb, p_o);
	}

	int a = u.grid.valid ? u.grid.k : 0;
	int b = v.grid.valid ? v.grid.k : 0;
	int pu = u.grid.valid ? u.grid.phase : 0;
	int pv = v.grid.valid ? v.grid.phase : 0;
	double score = std::min(u.grid.valid ? u.grid.min_val : std::numeric_limits<double>::max(),
			v.grid.valid ? v.grid.min_val : std::numeric_limits<double>::max());
	int bond = 0;
	if (b >= 2 && a == 0 && u.bond.valid && u.bond.k >= 4 && (u.bond.k % 2) == 0 && (b % 2) == 0) {
		a = u.bond.k / 2;
		pu = u.bond.phase;
		b = b / 2;
		bond = 1;
		score = std::min(score, u.bond.min_val);
	} else if (a >= 2 && b == 0 && v.bond.valid && v.bond.k >= 4 && (v.bond.k % 2) == 0 && (a % 2) == 0) {
		b = v.bond.k / 2;
		pv = v.bond.phase;
		a = a / 2;
		bond = 2;
		score = std::min(score, v.bond.min_val);
	}
	int kind = (a >= 2 || b >= 2) ? 1 : 0;
	if (kind == 1 && bond == 0 && ((b >= 2 && a == 0 && u.best4 >= p_o.joint_bond_coverage) || (a >= 2 && b == 0 && v.best4 >= p_o.joint_bond_coverage))) {
		kind = 2;
	}
	if (kind == 0 && (u.line_count >= 2 || v.line_count >= 2)) {
		kind = 2;
	}
	if (kind != 1) {
		out.kind = kind;
		return out;
	}

	double cell_u = static_cast<double>(pu) / static_cast<double>(p_w);
	double cell_v = static_cast<double>(pv) / static_cast<double>(p_h);
	if (bond != 0) {
		const bool rows = (bond == 1);
		const int bricks = rows ? a : b;
		const int courses = rows ? (2 * b) : (2 * a);
		const int along = rows ? p_w : p_h;
		const int brick_phase = rows ? pu : pv;
		const int course_phase = rows ? pv : pu;
		const int odd = stagger_parity(p_px, p_w, p_h, rows, bricks, courses, brick_phase, course_phase, p_o);
		if (odd < 0) {
			out.kind = 2;
			return out;
		}
		double first = (brick_phase + odd * along / (2.0 * bricks)) / static_cast<double>(along);
		first -= std::floor(first);
		if (rows) {
			cell_u = first;
		} else {
			cell_v = first;
		}
	}
	out = { kind, a, b, pu, pv, score, bond, cell_u, cell_v };
	return out;
}

} // namespace GardenBaker
