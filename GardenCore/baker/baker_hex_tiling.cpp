/**************************************************************************/
/*  baker_hex_tiling.cpp                                                  */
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

#include "baker_hex_tiling.h"

#include "baker_dds_codec.h"
#include "baker_hex_fields.h"
#include "baker_hex_joints.h"

#include "core/object/worker_thread_pool.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace GardenBaker {

namespace {


inline bool is_pow2_pos(int p_v) {
	return p_v > 0 && (p_v & (p_v - 1)) == 0;
}

// Largest power of two <= p_v, for p_v >= 1.
inline int floor_pow2(int p_v) {
	int r = 1;
	while (r <= p_v / 2) {
		r *= 2;
	}
	return r;
}

struct HexLatticeResult {
	bool ok = false;
	int a = 0;
	int b = 0;
	int d = 0;
	double min_corr = 0.0;
	double far_corr = 0.0;
	bool flat = true;
	bool height_exact = false;
	double seam = 0.0;
	double density = 1.0;
	HexGridResult grid;
};

double min_channel_corr(const std::vector<const HexChannel *> &p_channels, double p_u, double p_v) {
	double corr = std::numeric_limits<double>::max();
	for (const HexChannel *ch : p_channels) {
		corr = std::min(corr, ch->at(p_u, p_v));
	}
	return corr;
}

double evaluate_lattice_candidate(const std::vector<const HexChannel *> &p_channels, int p_a, int p_b, int p_d, double p_min_corr) {
	const int n = p_a * p_d;
	double mn = std::numeric_limits<double>::max();
	for (int i = 0; i < p_a; i++) {
		for (int j = 0; j < p_d; j++) {
			if (i == 0 && j == 0) {
				continue;
			}
			const double u = static_cast<double>(i) / static_cast<double>(p_a);
			const double v = static_cast<double>(j * p_a - i * p_b) / static_cast<double>(n);
			mn = std::min(mn, min_channel_corr(p_channels, u, v));
			if (mn < p_min_corr) {
				return mn;
			}
		}
	}
	return mn;
}

void collect_structured_channels(
		const HexField &p_normal,
		const HexField *p_albedo,
		const HexOptions &p_o,
		std::vector<const HexChannel *> &r_structured,
		HexLatticeResult &r_out) {
	double far_val = -std::numeric_limits<double>::max();
	double seam = 0.0;
	double density = 1.0;
	bool height_exact = !p_normal.channels.empty();
	const HexField *fields[2] = { &p_normal, p_albedo };
	for (int f = 0; f < 2; f++) {
		if (fields[f] == nullptr || fields[f]->flat) {
			continue;
		}
		seam = std::max(seam, fields[f]->seam);
		density = std::min(density, fields[f]->density);
		for (const HexChannel &ch : fields[f]->channels) {
			const double fv = ch.far_max(p_o.far_radius_tiles);
			far_val = std::max(far_val, fv);
			if (fv >= p_o.max_stochastic_corr) {
				r_structured.push_back(&ch);
			} else if (f == 0) {
				height_exact = false;
			}
		}
	}
	r_out.far_corr = far_val;
	r_out.seam = seam;
	r_out.density = density;
	r_out.height_exact = height_exact;
}

void search_best_lattice(const std::vector<const HexChannel *> &p_structured, const HexOptions &p_o, HexLatticeResult &r_out) {
	int min_w = p_structured[0]->width;
	int min_h = p_structured[0]->height;
	for (const HexChannel *ch : p_structured) {
		min_w = std::min(min_w, ch->width);
		min_h = std::min(min_h, ch->height);
	}
	const int half_w = min_w / 2;
	const int half_h = min_h / 2;
	if (half_w < 1 || half_h < 1) {
		return;
	}
	const int64_t dim_cap = static_cast<int64_t>(half_w) * static_cast<int64_t>(half_h);
	const int max_n = static_cast<int>(std::min<int64_t>(p_o.max_offsets, dim_cap));
	int best_a = 0, best_b = 0, best_d = 0;
	double best_c = -std::numeric_limits<double>::max();
	for (int n = 2; n <= max_n; n++) {
		for (int a = 1; a <= n; a++) {
			const int d = ((n % a) == 0) ? (n / a) : 0;
			if (d == 0 || a > half_w || d > half_h) {
				continue;
			}
			for (int b = 0; b < a; b++) {
				const double mn = evaluate_lattice_candidate(p_structured, a, b, d, p_o.min_lattice_corr);
				if (mn >= p_o.min_lattice_corr && (a * d > best_a * best_d || (a * d == best_a * best_d && mn > best_c))) {
					best_a = a;
					best_b = b;
					best_d = d;
					best_c = mn;
				}
			}
		}
	}
	r_out.a = best_a;
	r_out.b = best_b;
	r_out.d = best_d;
	r_out.min_corr = best_a > 0 ? best_c : 0.0;
	r_out.height_exact = best_a > 0 && r_out.height_exact;
}

HexLatticeResult detect_lattice(const HexField &p_normal, const HexField *p_albedo, const HexOptions &p_o) {
	HexLatticeResult out;
	out.ok = true;
	if (p_normal.flat) {
		out.flat = true;
		return out;
	}
	out.flat = false;
	out.grid = p_normal.grid;

	std::vector<const HexChannel *> structured;
	collect_structured_channels(p_normal, p_albedo, p_o, structured, out);
	if (structured.empty()) {
		out.height_exact = false;
		return out;
	}
	search_best_lattice(structured, p_o, out);
	return out;
}

struct HexJob {
	PackedByteArray normal_dds_bytes;
	PackedByteArray albedo_dds_bytes;
	PackedByteArray normal_rgba8;
	int normal_w = 0;
	int normal_h = 0;
	PackedByteArray albedo_rgba8;
	int albedo_w = 0;
	int albedo_h = 0;
	HexOptions options;
	HexLatticeResult result;
};

bool load_rgba8_input(const PackedByteArray &p_buf, int p_w, int p_h, std::vector<uint8_t> &r_out) {
	if (p_w < 1 || p_h < 1 || p_w > 16384 || p_h > 16384 || !is_pow2_pos(p_w) || !is_pow2_pos(p_h)) {
		return false;
	}
	const uint64_t needed = static_cast<uint64_t>(p_w) * static_cast<uint64_t>(p_h) * 4ULL;
	if (static_cast<uint64_t>(p_buf.size()) < needed) {
		return false;
	}
	r_out.assign(p_buf.ptr(), p_buf.ptr() + static_cast<size_t>(needed));
	return true;
}

void run_hex_job(HexJob &r_job) {
	std::vector<uint8_t> norm_px;
	int nw = 0, nh = 0;
	if (!r_job.normal_rgba8.is_empty()) {
		nw = r_job.normal_w;
		nh = r_job.normal_h;
		if (!load_rgba8_input(r_job.normal_rgba8, nw, nh, norm_px)) {
			return;
		}
	} else if (!r_job.normal_dds_bytes.is_empty()) {
		if (!load_dds_mip_rgba8_from_bytes(r_job.normal_dds_bytes.ptr(), static_cast<size_t>(r_job.normal_dds_bytes.size()), 0, nw, nh, norm_px) || !is_pow2_pos(nw) || !is_pow2_pos(nh)) {
			return;
		}
	} else {
		return;
	}

	HexField normal_field;
	if (hex_normal_field(norm_px, nw, nh, 4, r_job.options.max_side, r_job.options, normal_field) != OK) {
		return;
	}
	HexField albedo_field;
	const HexField *albedo_ptr = nullptr;
	std::vector<uint8_t> alb_px;
	int aw = 0, ah = 0;
	if (!r_job.albedo_rgba8.is_empty()) {
		aw = r_job.albedo_w;
		ah = r_job.albedo_h;
		if (!load_rgba8_input(r_job.albedo_rgba8, aw, ah, alb_px)) {
			return;
		}
	} else if (!r_job.albedo_dds_bytes.is_empty()) {
		if (!load_dds_mip_rgba8_from_bytes(r_job.albedo_dds_bytes.ptr(), static_cast<size_t>(r_job.albedo_dds_bytes.size()), r_job.options.max_side, aw, ah, alb_px) || !is_pow2_pos(aw) || !is_pow2_pos(ah)) {
			return;
		}
	}
	if (!alb_px.empty()) {
		if (hex_albedo_field(alb_px, aw, ah, 4, r_job.options.max_side, albedo_field) != OK) {
			return;
		}
		albedo_ptr = &albedo_field;
	}

	r_job.result = detect_lattice(normal_field, albedo_ptr, r_job.options);
}

struct HexBatchCtx {
	HexJob *jobs = nullptr;
};

void hex_job_cb(void *p_ud, uint32_t p_idx) {
	run_hex_job(static_cast<HexBatchCtx *>(p_ud)->jobs[p_idx]);
}

HexJob parse_hex_job_spec(const Dictionary &p_s) {
	HexJob j;
	j.normal_dds_bytes = PackedByteArray(p_s.get("normal_dds_bytes", PackedByteArray()));
	j.albedo_dds_bytes = PackedByteArray(p_s.get("albedo_dds_bytes", PackedByteArray()));
	j.normal_rgba8 = PackedByteArray(p_s.get("normal_rgba8", PackedByteArray()));
	j.normal_w = int(p_s.get("normal_width", 0));
	j.normal_h = int(p_s.get("normal_height", 0));
	j.albedo_rgba8 = PackedByteArray(p_s.get("albedo_rgba8", PackedByteArray()));
	j.albedo_w = int(p_s.get("albedo_width", 0));
	j.albedo_h = int(p_s.get("albedo_height", 0));
	j.options.max_side = floor_pow2(std::max(16, int(p_s.get("max_side", 256))));
	j.options.min_lattice_corr = double(p_s.get("min_lattice_correlation", 0.5));
	j.options.max_stochastic_corr = double(p_s.get("max_stochastic_correlation", 0.2));
	j.options.far_radius_tiles = double(p_s.get("far_radius_tiles", 0.125));
	j.options.max_offsets = std::max(2, int(p_s.get("max_offsets", 64)));
	j.options.slab_grids = bool(p_s.get("slab_grids", true));
	j.options.joint_segments = std::max(1, int(p_s.get("joint_segments", 16)));
	j.options.joint_sigma = double(p_s.get("joint_sigma", 3.0));
	j.options.joint_peak_fraction = double(p_s.get("joint_peak_fraction", 0.5));
	j.options.joint_grid_coverage = double(p_s.get("joint_grid_coverage", 0.6));
	j.options.joint_bond_coverage = double(p_s.get("joint_bond_coverage", 0.35));
	j.options.joint_line_coverage = double(p_s.get("joint_line_coverage", 0.75));
	j.options.joint_max_count = std::max(2, int(p_s.get("joint_max_count", 32)));
	j.options.joint_min_side = std::max(16, int(p_s.get("joint_min_side", 128)));
	j.options.joint_bond_contrast = double(p_s.get("joint_bond_contrast", 1.25));
	return j;
}

Dictionary build_hex_result_dict(const HexLatticeResult &p_r) {
	Dictionary d;
	d["ok"] = p_r.ok;
	d["a"] = p_r.a;
	d["b"] = p_r.b;
	d["d"] = p_r.d;
	d["min_correlation"] = p_r.min_corr;
	d["far_correlation"] = p_r.far_corr;
	d["flat"] = p_r.flat;
	d["height_exact"] = p_r.height_exact;
	d["seam"] = p_r.seam;
	d["density"] = p_r.density;
	d["grid_kind"] = p_r.grid.kind;
	d["grid_u"] = p_r.grid.u;
	d["grid_v"] = p_r.grid.v;
	d["grid_phase_u"] = p_r.grid.phase_u;
	d["grid_phase_v"] = p_r.grid.phase_v;
	d["grid_score"] = p_r.grid.score;
	d["grid_bond"] = p_r.grid.bond;
	d["grid_cell_phase_u"] = p_r.grid.cell_phase_u;
	d["grid_cell_phase_v"] = p_r.grid.cell_phase_v;
	return d;
}

uint64_t estimate_hex_job_bytes(const HexJob &p_job) {
	uint64_t bytes = 0;
	if (!p_job.normal_rgba8.is_empty() && p_job.normal_w > 0 && p_job.normal_h > 0) {
		bytes += static_cast<uint64_t>(p_job.normal_w) * static_cast<uint64_t>(p_job.normal_h) * 4ULL;
	} else if (!p_job.normal_dds_bytes.is_empty()) {
		// Conservative 4K RGBA8 estimate for a DDS of unknown dimensions.
		bytes += 64ULL * 1024ULL * 1024ULL;
	}
	if (!p_job.albedo_rgba8.is_empty() && p_job.albedo_w > 0 && p_job.albedo_h > 0) {
		bytes += static_cast<uint64_t>(p_job.albedo_w) * static_cast<uint64_t>(p_job.albedo_h) * 4ULL;
	} else if (!p_job.albedo_dds_bytes.is_empty()) {
		const uint64_t side = static_cast<uint64_t>(std::max(16, p_job.options.max_side));
		bytes += side * side * 4ULL;
	}
	return std::max<uint64_t>(bytes, 1024ULL * 1024ULL);
}

int compute_hex_wave_size(const std::vector<HexJob> &p_jobs, int p_base) {
	constexpr int HEX_MAX_WAVE_JOBS = 8;
	constexpr uint64_t HEX_WAVE_MEMORY_BUDGET = 256ULL * 1024ULL * 1024ULL;
	const int count = static_cast<int>(p_jobs.size());
	uint64_t wave_bytes = 0;
	int wave = 0;
	while (p_base + wave < count && wave < HEX_MAX_WAVE_JOBS) {
		const uint64_t job_bytes = estimate_hex_job_bytes(p_jobs[static_cast<size_t>(p_base + wave)]);
		if (wave > 0 && wave_bytes + job_bytes > HEX_WAVE_MEMORY_BUDGET) {
			break;
		}
		wave_bytes += job_bytes;
		wave++;
	}
	return std::max(1, wave);
}

} // namespace

Array execute_hex_lattice_batch(const Array &p_specs) {
	const int count = p_specs.size();
	Array out;
	if (count == 0) {
		return out;
	}

	std::vector<HexJob> jobs(static_cast<size_t>(count));
	for (int i = 0; i < count; i++) {
		jobs[static_cast<size_t>(i)] = parse_hex_job_spec(p_specs[i]);
	}

	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const bool use_pool = count > 1 && wtp != nullptr && wtp->get_thread_count() > 1 &&
			wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
	if (use_pool) {
		for (int base = 0; base < count;) {
			const int wave = compute_hex_wave_size(jobs, base);
			HexBatchCtx ctx{ jobs.data() + base };
			WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&hex_job_cb, &ctx, wave, -1, true, "GardenHexTiling");
			wtp->wait_for_group_task_completion(gid);
			base += wave;
		}
	} else {
		for (int i = 0; i < count; i++) {
			run_hex_job(jobs[static_cast<size_t>(i)]);
		}
	}

	out.resize(count);
	for (int i = 0; i < count; i++) {
		out[i] = build_hex_result_dict(jobs[static_cast<size_t>(i)].result);
	}
	return out;
}

} // namespace GardenBaker
