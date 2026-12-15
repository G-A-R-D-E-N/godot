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

struct JointCoverageStats {
	std::vector<double> cov;
	std::vector<double> mean;
	std::vector<double> near_cov;
	int w = 2;
};

struct AlignedProfileQuery {
	const std::vector<uint8_t> *px = nullptr;
	int width = 0;
	int height = 0;
	bool rows = false;
	int count = 0;
	int phase = 0;
	int segments = 16;
};

struct StaggerQuery {
	const std::vector<uint8_t> *px = nullptr;
	int width = 0;
	int height = 0;
	bool rows = false;
	int bricks = 0;
	int courses = 0;
	int brick_phase = 0;
	int course_phase = 0;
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

void compute_segment_thresholds(const std::vector<double> &p_peak, int p_n, int p_sg, const HexOptions &p_o, std::vector<double> &r_thr) {
	r_thr.assign(static_cast<size_t>(p_sg), 0.0);
	std::vector<double> col(static_cast<size_t>(p_n), 0.0);
	for (int s = 0; s < p_sg; s++) {
		double max_val = -std::numeric_limits<double>::max();
		for (int t = 0; t < p_n; t++) {
			col[static_cast<size_t>(t)] = p_peak[static_cast<size_t>(t) * p_sg + s];
			max_val = std::max(max_val, col[static_cast<size_t>(t)]);
		}
		const double med = median_inplace(col);
		for (int t = 0; t < p_n; t++) {
			col[static_cast<size_t>(t)] = std::abs(p_peak[static_cast<size_t>(t) * p_sg + s] - med);
		}
		const double sig = 1.4826 * median_inplace(col) + 1e-6;
		r_thr[static_cast<size_t>(s)] = med + std::min(p_o.joint_sigma * sig, p_o.joint_peak_fraction * (max_val - med));
	}
}

JointCoverageStats compute_joint_coverage(const std::vector<double> &p_g, int p_n, int p_sg, const HexOptions &p_o) {
	JointCoverageStats st;
	st.w = std::max(2, p_n / 128);
	const int span = 2 * st.w;
	const int reach = std::max(1, st.w / 2);

	std::vector<double> box(static_cast<size_t>(p_n) * p_sg, 0.0);
	for (int t = 0; t < p_n; t++) {
		for (int s = 0; s < p_sg; s++) {
			double sum = 0.0;
			for (int d = 0; d < st.w; d++) {
				sum += p_g[static_cast<size_t>(pos_mod(t - st.w / 2 + d, p_n)) * p_sg + s];
			}
			box[static_cast<size_t>(t) * p_sg + s] = sum / static_cast<double>(st.w);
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

	std::vector<double> thr;
	compute_segment_thresholds(peak, p_n, p_sg, p_o, thr);

	st.cov.assign(static_cast<size_t>(p_n), 0.0);
	st.mean.assign(static_cast<size_t>(p_n), 0.0);
	for (int t = 0; t < p_n; t++) {
		int cnt = 0;
		double sum = 0.0;
		for (int s = 0; s < p_sg; s++) {
			const double l = peak[static_cast<size_t>(t) * p_sg + s];
			cnt += (l > thr[static_cast<size_t>(s)]) ? 1 : 0;
			sum += l;
		}
		st.cov[static_cast<size_t>(t)] = static_cast<double>(cnt) / static_cast<double>(p_sg);
		st.mean[static_cast<size_t>(t)] = sum / static_cast<double>(p_sg);
	}

	st.near_cov.assign(static_cast<size_t>(p_n), 0.0);
	for (int t = 0; t < p_n; t++) {
		double m = -std::numeric_limits<double>::max();
		for (int d = -reach; d <= reach; d++) {
			m = std::max(m, st.cov[static_cast<size_t>(pos_mod(t + d, p_n))]);
		}
		st.near_cov[static_cast<size_t>(t)] = m;
	}
	return st;
}

JointComb search_comb_for_k(const JointCoverageStats &p_st, int p_n, int p_k, double p_pitch) {
	const int phases = static_cast<int>(std::ceil(p_pitch));
	int best_phase = -1;
	double best_min = 0.0;
	double best_mean = 0.0;
	for (int ph = 0; ph < phases; ph++) {
		double mn = std::numeric_limits<double>::max();
		double sum = 0.0;
		for (int i = 0; i < p_k; i++) {
			const double c = p_st.near_cov[static_cast<size_t>(pos_mod(round_half_up(ph + i * p_pitch), p_n))];
			mn = std::min(mn, c);
			sum += c;
		}
		const double avg = sum / static_cast<double>(p_k);
		if (best_phase < 0 || mn > best_min || (mn == best_min && avg > best_mean)) {
			best_phase = ph;
			best_min = mn;
			best_mean = avg;
		}
	}

	int refined = best_phase;
	int refined_dist = std::numeric_limits<int>::max();
	double refined_sum = -std::numeric_limits<double>::max();
	for (int q = best_phase - p_st.w; q <= best_phase + p_st.w; q++) {
		double sum = 0.0;
		for (int i = 0; i < p_k; i++) {
			sum += p_st.mean[static_cast<size_t>(pos_mod(round_half_up(q + i * p_pitch), p_n))];
		}
		const int dist = std::abs(q - best_phase);
		if (sum > refined_sum || (sum == refined_sum && dist < refined_dist)) {
			refined = q;
			refined_sum = sum;
			refined_dist = dist;
		}
	}
	const int norm_phase = refined >= 0 ? (refined % phases) : (refined + phases);
	return { true, p_k, norm_phase, best_min, best_mean };
}

int count_joint_lines(const std::vector<double> &p_cov, int p_n, double p_line_cov) {
	if (p_n <= 0 || static_cast<size_t>(p_n) > p_cov.size() || !std::isfinite(p_line_cov)) {
		return 0;
	}
	const bool first = p_cov[0] >= p_line_cov;
	const bool last = p_cov[static_cast<size_t>(p_n - 1)] >= p_line_cov;
	int lines = 0;
	for (int t = 0; t < p_n;) {
		if (!(p_cov[static_cast<size_t>(t)] >= p_line_cov)) {
			t++;
			continue;
		}
		while (t < p_n && p_cov[static_cast<size_t>(t)] >= p_line_cov) {
			t++;
		}
		lines++;
	}
	return (lines > 1 && first && last) ? (lines - 1) : lines;
}

JointAxis joint_profile(const std::vector<double> &p_g, int p_n, int p_sg, const HexOptions &p_o) {
	JointAxis axis;
	const JointCoverageStats st = compute_joint_coverage(p_g, p_n, p_sg, p_o);
	for (int k = 2; k <= p_o.joint_max_count; k++) {
		const double pitch = static_cast<double>(p_n) / static_cast<double>(k);
		if (pitch < 4.0 * st.w) {
			break;
		}
		const JointComb comb = search_comb_for_k(st, p_n, k, pitch);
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
	axis.line_count = count_joint_lines(st.cov, p_n, p_o.joint_line_coverage);
	return axis;
}

std::vector<double> aligned_profile(const AlignedProfileQuery &p_q, int &r_aligned) {
	const int length = p_q.rows ? p_q.height : p_q.width;
	const int other = p_q.rows ? p_q.width : p_q.height;
	const int channel = p_q.rows ? 0 : 1;
	const int m = std::max(1, p_q.segments / p_q.count);
	const double pitch = static_cast<double>(length) / static_cast<double>(p_q.count);
	r_aligned = p_q.count * m;

	std::vector<int> seg(static_cast<size_t>(length), 0);
	std::vector<int> cnt(static_cast<size_t>(r_aligned), 0);
	for (int t = 0; t < length; t++) {
		const int p = pos_mod(t - p_q.phase, length);
		const int c = static_cast<int>(std::floor(p / pitch)) % p_q.count;
		const int sub = std::min(static_cast<int>(std::floor((p - c * pitch) / pitch * m)), m - 1);
		seg[static_cast<size_t>(t)] = c * m + sub;
		cnt[static_cast<size_t>(seg[static_cast<size_t>(t)])]++;
	}

	const std::vector<uint8_t> &px = *p_q.px;
	std::vector<double> acc(static_cast<size_t>(other) * r_aligned, 0.0);
	for (int t = 0; t < length; t++) {
		for (int x = 0; x < other; x++) {
			const size_t i = p_q.rows ? ((static_cast<size_t>(t) * p_q.width + x) * 4u) : ((static_cast<size_t>(x) * p_q.width + t) * 4u);
			acc[static_cast<size_t>(x) * r_aligned + seg[static_cast<size_t>(t)]] += slope_lut_val(px[i + channel]);
		}
	}
	for (int x = 0; x < other; x++) {
		for (int q = 0; q < r_aligned; q++) {
			acc[static_cast<size_t>(x) * r_aligned + q] /= static_cast<double>(std::max(cnt[static_cast<size_t>(q)], 1));
		}
	}
	return acc;
}

double sample_tooth_slope(const StaggerQuery &p_q, int p_t, int p_tooth, int p_w, int p_along) {
	const int channel = p_q.rows ? 0 : 1;
	const std::vector<uint8_t> &px = *p_q.px;
	double sum = 0.0;
	for (int d = -p_w; d <= p_w; d++) {
		const int x = pos_mod(p_tooth + d, p_along);
		const size_t at = p_q.rows ? ((static_cast<size_t>(p_t) * p_q.width + x) * 4u) : ((static_cast<size_t>(x) * p_q.width + p_t) * 4u);
		sum += slope_lut_val(px[at + channel]);
	}
	return sum;
}

int stagger_parity(const StaggerQuery &p_q, const HexOptions &p_o) {
	const int along = p_q.rows ? p_q.width : p_q.height;
	const int across = p_q.rows ? p_q.height : p_q.width;
	const int w = std::max(2, along / 128);
	const double course_pitch = static_cast<double>(across) / static_cast<double>(p_q.courses);
	const double half = static_cast<double>(along) / (2.0 * p_q.bricks);

	std::vector<int> teeth(static_cast<size_t>(2 * p_q.bricks));
	for (int i = 0; i < 2 * p_q.bricks; i++) {
		teeth[static_cast<size_t>(i)] = pos_mod(round_half_up(p_q.brick_phase + i * half), along);
	}

	double same = 0.0;
	double cross = 0.0;
	for (int t = 0; t < across; t++) {
		const int p = pos_mod(t - p_q.course_phase, across);
		const int c = static_cast<int>(std::floor(p / course_pitch)) % p_q.courses;
		const double inside = p - c * course_pitch;
		if (inside < w || inside > course_pitch - w) {
			continue;
		}
		for (int i = 0; i < 2 * p_q.bricks; i++) {
			const double sum = sample_tooth_slope(p_q, t, teeth[static_cast<size_t>(i)], w, along);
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
	return (cross >= same * p_o.joint_bond_contrast) ? 1 : -1;
}

void build_axis_slope_profiles(const std::vector<uint8_t> &p_px, int p_w, int p_h, int p_sg, std::vector<double> &r_gu, std::vector<double> &r_gv) {
	r_gu.assign(static_cast<size_t>(p_w) * p_sg, 0.0);
	r_gv.assign(static_cast<size_t>(p_h) * p_sg, 0.0);
	const int seg_w = p_w / p_sg;
	const int seg_h = p_h / p_sg;
	for (int y = 0; y < p_h; y++) {
		const int su = y / seg_h;
		for (int x = 0; x < p_w; x++) {
			const size_t i = (static_cast<size_t>(y) * p_w + x) * 4u;
			r_gu[static_cast<size_t>(x) * p_sg + su] += slope_lut_val(p_px[i + 0]);
			r_gv[static_cast<size_t>(y) * p_sg + (x / seg_w)] += slope_lut_val(p_px[i + 1]);
		}
	}
	for (double &val : r_gu) {
		val /= static_cast<double>(seg_h);
	}
	for (double &val : r_gv) {
		val /= static_cast<double>(seg_w);
	}
}

bool is_even_bond_pair(int p_primary, int p_secondary, const JointComb &p_bond) {
	if (p_primary < 2 || p_secondary != 0 || !p_bond.valid) {
		return false;
	}
	return p_bond.k >= 4 && (p_bond.k % 2) == 0 && (p_primary % 2) == 0;
}

void apply_bond_reduction(const JointAxis &p_u, const JointAxis &p_v, HexGridResult &r_res) {
	if (is_even_bond_pair(r_res.v, r_res.u, p_u.bond)) {
		r_res.u = p_u.bond.k / 2;
		r_res.phase_u = p_u.bond.phase;
		r_res.v /= 2;
		r_res.bond = 1;
		r_res.score = std::min(r_res.score, p_u.bond.min_val);
		return;
	}
	if (is_even_bond_pair(r_res.u, r_res.v, p_v.bond)) {
		r_res.v = p_v.bond.k / 2;
		r_res.phase_v = p_v.bond.phase;
		r_res.u /= 2;
		r_res.bond = 2;
		r_res.score = std::min(r_res.score, p_v.bond.min_val);
	}
}

int determine_joint_kind(const JointAxis &p_u, const JointAxis &p_v, const HexGridResult &p_res, const HexOptions &p_o) {
	int kind = (p_res.u >= 2 || p_res.v >= 2) ? 1 : 0;
	if (kind == 1 && p_res.bond == 0) {
		const bool cross_u = (p_res.v >= 2 && p_res.u == 0 && p_u.best4 >= p_o.joint_bond_coverage);
		const bool cross_v = (p_res.u >= 2 && p_res.v == 0 && p_v.best4 >= p_o.joint_bond_coverage);
		if (cross_u || cross_v) {
			return 2;
		}
	}
	if (kind == 0 && (p_u.line_count >= 2 || p_v.line_count >= 2)) {
		return 2;
	}
	return kind;
}

HexGridResult classify_joint_axes(const JointAxis &p_u, const JointAxis &p_v, const HexOptions &p_o) {
	HexGridResult res;
	res.u = p_u.grid.valid ? p_u.grid.k : 0;
	res.v = p_v.grid.valid ? p_v.grid.k : 0;
	res.phase_u = p_u.grid.valid ? p_u.grid.phase : 0;
	res.phase_v = p_v.grid.valid ? p_v.grid.phase : 0;
	const double score_u = p_u.grid.valid ? p_u.grid.min_val : std::numeric_limits<double>::max();
	const double score_v = p_v.grid.valid ? p_v.grid.min_val : std::numeric_limits<double>::max();
	res.score = std::min(score_u, score_v);
	apply_bond_reduction(p_u, p_v, res);
	res.kind = determine_joint_kind(p_u, p_v, res, p_o);
	return res;
}

} // namespace

HexGridResult measure_hex_joints(const std::vector<uint8_t> &p_px, int p_w, int p_h, const HexOptions &p_o) {
	HexGridResult out;
	const int sg = p_o.joint_segments;
	if (p_w < p_o.joint_min_side || p_h < p_o.joint_min_side || sg < 1 || (p_w % sg) != 0 || (p_h % sg) != 0) {
		return out;
	}

	std::vector<double> gu, gv;
	build_axis_slope_profiles(p_px, p_w, p_h, sg, gu, gv);
	JointAxis u = joint_profile(gu, p_w, sg, p_o);
	JointAxis v = joint_profile(gv, p_h, sg, p_o);
	const JointComb u1 = u.grid;
	const JointComb v1 = v.grid;
	if (v1.valid) {
		int sa = 0;
		const AlignedProfileQuery q{ &p_px, p_w, p_h, true, v1.k, v1.phase, sg };
		const std::vector<double> aligned = aligned_profile(q, sa);
		u = joint_profile(aligned, p_w, sa, p_o);
	}
	if (u1.valid) {
		int sb = 0;
		const AlignedProfileQuery q{ &p_px, p_w, p_h, false, u1.k, u1.phase, sg };
		const std::vector<double> aligned = aligned_profile(q, sb);
		v = joint_profile(aligned, p_h, sb, p_o);
	}

	HexGridResult res = classify_joint_axes(u, v, p_o);
	if (res.kind != 1) {
		out.kind = res.kind;
		return out;
	}

	res.cell_phase_u = static_cast<double>(res.phase_u) / static_cast<double>(p_w);
	res.cell_phase_v = static_cast<double>(res.phase_v) / static_cast<double>(p_h);
	if (res.bond == 0) {
		return res;
	}

	const bool rows = (res.bond == 1);
	const int bricks = rows ? res.u : res.v;
	const int courses = rows ? (2 * res.v) : (2 * res.u);
	const int along = rows ? p_w : p_h;
	const int brick_phase = rows ? res.phase_u : res.phase_v;
	const int course_phase = rows ? res.phase_v : res.phase_u;
	const StaggerQuery sq{ &p_px, p_w, p_h, rows, bricks, courses, brick_phase, course_phase };
	const int odd = stagger_parity(sq, p_o);
	if (odd < 0) {
		out.kind = 2;
		return out;
	}
	double first = (brick_phase + odd * along / (2.0 * bricks)) / static_cast<double>(along);
	first -= std::floor(first);
	if (rows) {
		res.cell_phase_u = first;
	} else {
		res.cell_phase_v = first;
	}
	return res;
}

} // namespace GardenBaker
