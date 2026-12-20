/**************************************************************************/
/*  baker_hair_strands.cpp                                                */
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

#include "baker_hair_strands.h"
#include "baker_hair_parse_internal.h"

#include "core/math/vector3.h"
#include "core/object/worker_thread_pool.h"

#include <cstring>
#include <limits>

namespace GardenBaker {
namespace {

using namespace HairInternal;

struct SampledStrand {
	bool valid = false;
	StrandRootData root;
	std::vector<float> pts;
	std::vector<float> attr;
	Vec3d colour_sum;
	double colour_weight = 0.0;
	double key = 0.0;
	uint32_t order = 0;
};

struct StrandSpan {
	double u = 0.0, sv0 = 0.0, sv1 = 0.0, s0 = 0.0, s1 = 0.0;
	double wb = 0.0, lift = 0.0, key = 0.0;
	int ga = 0, gb = 0;
	uint16_t colour_seed = 0;
};

struct SampleJob {
	const CardSurface *surface = nullptr;
	const std::vector<Card> *cards = nullptr;
	const std::vector<std::vector<Vec3d>> *guides = nullptr;
	const std::vector<int32_t> *card_offsets = nullptr;
	const std::vector<int32_t> *card_shares = nullptr;
	const HairOptions *opt = nullptr;
	std::vector<SampledStrand> *out = nullptr;
};

struct BindJob {
	const TriGrid *grid = nullptr;
	const float *rest = nullptr;
	int32_t *tri = nullptr;
	float *bary = nullptr;
	double reach = 0.03;
};

struct PackedHair {
	PackedFloat32Array guide_rest, guide_frames, strand_rest, point_attr;
	PackedByteArray stiffness, roots;
	PackedVector3Array guide_roots;
	PackedInt32Array strand_tri, guide_tri;
	PackedFloat32Array strand_bary, guide_bary;
};

void run_group_task(void (*p_fn)(void *, uint32_t), void *p_ud, int p_count, const char *p_label) {
	if (p_count <= 0) {
		return;
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const bool can_pool = p_count > 1 && wtp != nullptr && wtp->get_thread_count() > 1 &&
			wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
	if (!can_pool) {
		for (int i = 0; i < p_count; i++) {
			p_fn(p_ud, uint32_t(i));
		}
		return;
	}
	const int tasks = std::max(1, std::min(p_count, wtp->get_thread_count()));
	const WorkerThreadPool::GroupID gid = wtp->add_native_group_task(p_fn, p_ud, p_count, tasks, true, p_label);
	wtp->wait_for_group_task_completion(gid);
}

int pick_cdf(const std::vector<double> &p_cdf, double p_target) {
	int lo = 0, hi = int(p_cdf.size()) - 1;
	while (lo < hi) {
		const int mid = (lo + hi) >> 1;
		if (p_cdf[size_t(mid)] < p_target) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return lo;
}

int snap_roots(std::vector<std::vector<Vec3d>> &r_guides, const SkinSurface *p_skin, const HairOptions &p_opt) {
	if (p_skin == nullptr) {
		return 0;
	}
	int snapped = 0;
	for (auto &g : r_guides) {
		Vec3d q, n;
		if (!p_skin->nearest(g[0], p_opt.snap_max, q, n)) {
			continue;
		}
		const Vec3d d = q + n * p_opt.snap_lift - g[0];
		const double denom = double(g.size() - 1);
		for (size_t k = 0; k < g.size(); k++) {
			g[k] += d * std::max(0.0, 1.0 - double(k) / denom / p_opt.snap_fade);
		}
		snapped++;
	}
	return snapped;
}

void write_bytes_le(uint8_t *p_dst, const void *p_src, size_t p_n) {
	std::memcpy(p_dst, p_src, p_n);
}

void locate_job_card_k(const std::vector<int32_t> &p_offsets, uint32_t p_idx, size_t &r_ci, uint32_t &r_k) {
	size_t lo = 0, hi = p_offsets.size() - 1;
	while (lo < hi) {
		const size_t mid = (lo + hi + 1) >> 1;
		if (uint32_t(p_offsets[mid]) <= p_idx) {
			lo = mid;
		} else {
			hi = mid - 1;
		}
	}
	r_ci = lo;
	r_k = p_idx - uint32_t(p_offsets[lo]);
}

StrandSpan setup_strand_span(const Card &p_c, const HairOptions &p_opt, int32_t p_share, uint32_t p_k) {
	StrandRng rng(p_opt.seed, uint32_t(p_c.index), p_k);
	const double pick = (double(p_k) + 1.0 - rng.next_double()) / double(p_share);
	const int col = pick_cdf(p_c.col_cdf, pick * p_c.col_cdf.back());
	StrandSpan sp;
	sp.u = double(p_c.p0 + col) + rng.next_double();
	sp.sv0 = double(p_c.q0 + p_c.first[size_t(col)]);
	sp.sv1 = double(p_c.q0 + p_c.last[size_t(col)] + 1);
	const double span = std::max(p_c.vh1 - p_c.vh0, 1e-9);
	sp.s0 = std::clamp((sp.sv0 - p_c.vh0) / span, 0.0, 1.0);
	sp.s1 = std::clamp((sp.sv1 - p_c.vh0) / span, 0.0, 1.0);
	sp.ga = sp.gb = p_c.g0;
	if (p_c.ug.size() > 1) {
		const double f = std::clamp((sp.u - p_c.ug.front()) / (p_c.ug.back() - p_c.ug.front()), 0.0, 1.0) * double(p_c.ug.size() - 1);
		const size_t gk = std::min(size_t(std::floor(f)), p_c.ug.size() - 2);
		sp.wb = f - double(gk);
		sp.ga = p_c.g0 + int(gk);
		sp.gb = sp.ga + 1;
	}
	sp.lift = (rng.next_double() * 2.0 - 1.0) * p_opt.lift;
	sp.colour_seed = uint16_t(rng.next_u32() & 0xFFFFu);
	sp.key = radical_inverse(p_k) + rng.next_double() * 1e-9;
	return sp;
}

void write_point_attrs(const SampleJob &p_job, const Card &p_c, double p_u, double p_q, int p_j, SampledStrand &r_dst) {
	const Located at = locate_on_card(*p_job.surface, p_c, p_u, p_q);
	const Vec2d tx = to_tex(p_c.orient, p_u, p_q);
	const double alpha = double(p_job.surface->alpha_at(tx.x, tx.y)) * double(at.v_alpha);
	if (alpha >= p_job.opt->alpha_cut) {
		r_dst.colour_sum += p_job.surface->colour_at(tx.x, tx.y) * alpha;
		r_dst.colour_weight += alpha;
	}
	const size_t o = size_t(p_j) * k_attribute_floats;
	const Vec3d nf{ double(float(at.nrm.x)), double(float(at.nrm.y)), double(float(at.nrm.z)) };
	r_dst.attr[o] = float(at.uv.x);
	r_dst.attr[o + 1] = float(at.uv.y);
	r_dst.attr[o + 2] = float(at.c0.x);
	r_dst.attr[o + 3] = float(at.c0.y);
	r_dst.attr[o + 4] = float(nf.x);
	r_dst.attr[o + 5] = float(nf.y);
	r_dst.attr[o + 6] = float(nf.z);
	r_dst.attr[o + 7] = pack_tangent(nf, at.tan, at.sign);
}

Vec3d sample_strand_point(const SampleJob &p_job, const Card &p_c, const StrandSpan &p_sp, int p_j, SampledStrand &r_dst) {
	const HairOptions &opt = *p_job.opt;
	const double t = double(p_j) / double(opt.strand_points - 1);
	const double f = (p_sp.s0 + (p_sp.s1 - p_sp.s0) * t) * double(opt.guide_points - 1);
	const int gk = std::clamp(int(std::floor(f)), 0, opt.guide_points - 2);
	const double fr = f - double(gk);
	const auto &a = (*p_job.guides)[size_t(p_sp.ga)], &b = (*p_job.guides)[size_t(p_sp.gb)];
	const Vec3d pa = a[size_t(gk)].lerp(a[size_t(gk + 1)], fr), pb = b[size_t(gk)].lerp(b[size_t(gk + 1)], fr);
	Vec3d p = pa.lerp(pb, p_sp.wb);
	const Vec3d across = pb - pa, along = a[size_t(gk + 1)] - a[size_t(gk)], n = along.cross(across);
	if (across.len() > 1e-6 && along.len() > 1e-6 && n.len() > 1e-12) {
		p += n.normalized() * p_sp.lift;
	}
	r_dst.pts[size_t(p_j) * 3] = float(p.x);
	r_dst.pts[size_t(p_j) * 3 + 1] = float(p.y);
	r_dst.pts[size_t(p_j) * 3 + 2] = float(p.z);
	write_point_attrs(p_job, p_c, p_sp.u, p_sp.sv0 + (p_sp.sv1 - p_sp.sv0) * t, p_j, r_dst);
	return p;
}

void sample_strand_worker(void *p_ud, uint32_t p_idx) {
	auto *job = static_cast<SampleJob *>(p_ud);
	size_t ci = 0;
	uint32_t k = 0;
	locate_job_card_k(*job->card_offsets, p_idx, ci, k);
	const Card &c = (*job->cards)[ci];
	const HairOptions &opt = *job->opt;
	const StrandSpan sp = setup_strand_span(c, opt, (*job->card_shares)[ci], k);
	SampledStrand &dst = (*job->out)[p_idx];
	dst.pts.resize(size_t(opt.strand_points) * 3);
	dst.attr.resize(size_t(opt.strand_points) * k_attribute_floats);
	Vec3d prev;
	double length = 0.0;
	for (int j = 0; j < opt.strand_points; j++) {
		const Vec3d p = sample_strand_point(*job, c, sp, j, dst);
		length += j > 0 ? (p - prev).len() : 0.0;
		prev = p;
	}
	if (length < opt.min_length) {
		return;
	}
	const bool near_a = sp.wb < 0.5;
	dst.root = { near_a ? sp.ga : sp.gb, near_a ? sp.gb : sp.ga, near_a ? sp.gb : sp.ga,
		float(near_a ? 1.0 - sp.wb : sp.wb), float(near_a ? sp.wb : 1.0 - sp.wb), 0.0f,
		float(opt.root_width), float(opt.tip_width), sp.colour_seed, uint16_t(c.index & 0xFFFF) };
	dst.key = sp.key;
	dst.order = p_idx;
	dst.valid = true;
}

void bind_point_worker(void *p_ud, uint32_t p_idx) {
	auto *job = static_cast<BindJob *>(p_ud);
	const size_t o = size_t(p_idx) * 3;
	const Vec3d q{ double(job->rest[o]), double(job->rest[o + 1]), double(job->rest[o + 2]) };
	int32_t tri = -1;
	double u = 0.0, v = 0.0;
	job->grid->nearest(q, job->reach, tri, u, v);
	job->tri[p_idx] = tri;
	job->bary[size_t(p_idx) * 2] = float(u);
	job->bary[size_t(p_idx) * 2 + 1] = float(v);
}

void pack_single_guide(const std::vector<Vec3d> &p_pts, int p_g, const HairOptions &p_opt, float *r_rp, float *r_fp, uint8_t *r_sp) {
	const int gnv = p_opt.guide_points, segs = gnv - 1;
	for (int k = 0; k < gnv; k++) {
		const int d = (p_g * gnv + k) * 3;
		r_rp[d] = float(p_pts[size_t(k)].x);
		r_rp[d + 1] = float(p_pts[size_t(k)].y);
		r_rp[d + 2] = float(p_pts[size_t(k)].z);
		if (k == segs) {
			continue;
		}
		const Vec3d dir = p_pts[size_t(k + 1)] - p_pts[size_t(k)];
		const Quatd q = direction_frame(dir.len_sq() > 1e-14 ? dir.normalized() : Vec3d{ 0.0, -1.0, 0.0 });
		const int f = (p_g * segs + k) * 4;
		r_fp[f] = float(q.x);
		r_fp[f + 1] = float(q.y);
		r_fp[f + 2] = float(q.z);
		r_fp[f + 3] = float(q.w);
		r_sp[p_g * segs + k] = k < p_opt.stiff_segments ? p_opt.stiff_strength : p_opt.soft_strength;
	}
}

bool pack_guides(const std::vector<std::vector<Vec3d>> &p_guides, const HairOptions &p_opt, PackedHair &r_p) {
	const int gc = int(p_guides.size()), gnv = p_opt.guide_points, segs = gnv - 1;
	if (r_p.guide_rest.resize(gc * gnv * 3) != OK || r_p.guide_frames.resize(gc * segs * 4) != OK || r_p.stiffness.resize(gc * segs) != OK || r_p.guide_roots.resize(gc) != OK) {
		return false;
	}
	for (int g = 0; g < gc; g++) {
		const auto &pts = p_guides[size_t(g)];
		r_p.guide_roots.set(g, Vector3(float(pts[0].x), float(pts[0].y), float(pts[0].z)));
		pack_single_guide(pts, g, p_opt, r_p.guide_rest.ptrw(), r_p.guide_frames.ptrw(), r_p.stiffness.ptrw());
	}
	return true;
}

bool pack_strands(const std::vector<const SampledStrand *> &p_sorted, const HairOptions &p_opt, PackedHair &r_p) {
	const int sc = int(p_sorted.size()), nv = p_opt.strand_points;
	if (r_p.strand_rest.resize(sc * nv * 3) != OK || r_p.point_attr.resize(sc * nv * k_attribute_floats) != OK || r_p.roots.resize(sc * k_strand_record_bytes) != OK) {
		return false;
	}
	float *rp = r_p.strand_rest.ptrw(), *ap = r_p.point_attr.ptrw();
	uint8_t *bp = r_p.roots.ptrw();
	for (int i = 0; i < sc; i++) {
		const SampledStrand &s = *p_sorted[size_t(i)];
		write_bytes_le(reinterpret_cast<uint8_t *>(rp + size_t(i) * size_t(nv) * 3), s.pts.data(), s.pts.size() * sizeof(float));
		write_bytes_le(reinterpret_cast<uint8_t *>(ap + size_t(i) * size_t(nv) * k_attribute_floats), s.attr.data(), s.attr.size() * sizeof(float));
		uint8_t *rec = bp + size_t(i) * k_strand_record_bytes;
		const uint32_t gi[3] = { uint32_t(s.root.g0), uint32_t(s.root.g1), uint32_t(s.root.g2) };
		const float wf[5] = { s.root.w0, s.root.w1, s.root.w2, s.root.root_width, s.root.tip_width };
		const uint16_t meta[2] = { s.root.colour_seed, s.root.clump_id };
		write_bytes_le(rec, gi, sizeof(gi));
		write_bytes_le(rec + 12, wf, sizeof(wf));
		write_bytes_le(rec + 32, meta, sizeof(meta));
	}
	return true;
}

bool bind_array(const TriGrid &p_grid, const PackedFloat32Array &p_rest, double p_reach, PackedInt32Array &r_tri, PackedFloat32Array &r_bary) {
	const int n = p_rest.size() / 3;
	if (r_tri.resize(n) != OK || r_bary.resize(n * 2) != OK) {
		return false;
	}
	BindJob job{ &p_grid, p_rest.ptr(), r_tri.ptrw(), r_bary.ptrw(), p_reach };
	run_group_task(&bind_point_worker, &job, n, "GardenBakerHairBind");
	return true;
}

struct HairInputs {
	HairOptions opt;
	CardSurface surface;
	PackedByteArray rgba_keep;
	SkinSurface skin;
	bool has_skin = false;
};

struct SampleOutput {
	std::vector<SampledStrand> raw;
	std::vector<const SampledStrand *> kept;
	int natural = 0;
	Vec3d mean_color;
};

struct HairStats {
	AxisStats axis;
	int kept = 0;
	int guides = 0;
	int snapped = 0;
	int natural = 0;
	int drawn = 0;
	Vec3d mean_color;
};

void collect_cards_and_guides(const CardInput &p_in, AxisStats &r_st, std::vector<Card> &r_cards, std::vector<std::vector<Vec3d>> &r_guides) {
	for (const auto &tris : weld_cards(*p_in.surface)) {
		Card card;
		if (!analyse_card(p_in, tris, int(r_cards.size()), r_st, card)) {
			continue;
		}
		card.g0 = int(r_guides.size());
		for (auto &g : card.guides) {
			r_guides.push_back(std::move(g));
		}
		card.guides.clear();
		r_cards.push_back(std::move(card));
	}
}

int compute_card_shares(const std::vector<Card> &p_cards, const HairOptions &p_opt, std::vector<int32_t> &r_shares, std::vector<int32_t> &r_offsets, int &r_natural) {
	const double mean_width = 0.5 * (p_opt.root_width + p_opt.tip_width);
	std::vector<double> real(p_cards.size(), 0.0);
	double real_sum = 0.0;
	for (size_t i = 0; i < p_cards.size(); i++) {
		const double denom = std::max({ p_cards[i].mean_length, p_opt.min_length, 1e-9 }) * mean_width;
		const double demand = p_opt.coverage * p_cards[i].weight / denom;
		real[i] = (std::isfinite(demand) && demand > 0.0) ? demand : 0.0;
		real_sum += real[i];
	}
	r_shares.assign(p_cards.size(), 0);
	r_offsets.assign(p_cards.size(), 0);
	if (!std::isfinite(real_sum) || real_sum <= 0.0) {
		r_natural = std::isfinite(real_sum) ? 0 : std::numeric_limits<int>::max();
		return 0;
	}
	r_natural = int(std::llround(std::min(real_sum, double(std::numeric_limits<int>::max()))));
	const double fit = real_sum > double(p_opt.budget) ? double(p_opt.budget) / real_sum : 1.0;
	double carry = 0.0;
	int want = 0;
	for (size_t i = 0; i < p_cards.size(); i++) {
		r_offsets[i] = want;
		carry += real[i] * fit;
		const int upto = int(std::floor(carry + 0.5));
		r_shares[i] = upto - want;
		want = upto;
	}
	return want;
}

PackedVector3Array copy_guide_roots(const std::vector<std::vector<Vec3d>> &p_guides) {
	PackedVector3Array out;
	out.resize(int(p_guides.size()));
	for (size_t g = 0; g < p_guides.size(); g++) {
		out.set(int(g), Vector3(float(p_guides[g][0].x), float(p_guides[g][0].y), float(p_guides[g][0].z)));
	}
	return out;
}

Dictionary build_result_dict(const PackedHair &p_h, const HairStats &p_st) {
	Dictionary out;
	out["ok"] = true;
	out["error"] = String();
	out["outcome"] = String("built");
	out["strand_rest"] = p_h.strand_rest;
	out["guide_rest"] = p_h.guide_rest;
	out["guide_frames"] = p_h.guide_frames;
	out["stiffness"] = p_h.stiffness;
	out["roots"] = p_h.roots;
	out["point_attributes"] = p_h.point_attr;
	out["strand_triangle"] = p_h.strand_tri;
	out["strand_bary"] = p_h.strand_bary;
	out["guide_triangle"] = p_h.guide_tri;
	out["guide_bary"] = p_h.guide_bary;
	out["mean_color"] = Vector3(float(p_st.mean_color.x), float(p_st.mean_color.y), float(p_st.mean_color.z));
	out["natural"] = p_st.natural;
	out["guide_roots"] = p_h.guide_roots;
	out["cards"] = p_st.axis.cards;
	out["kept"] = p_st.kept;
	out["too_big"] = p_st.axis.too_big;
	out["no_hair"] = p_st.axis.no_hair;
	out["short"] = p_st.axis.short_cards;
	out["guides"] = p_st.guides;
	out["snapped"] = p_st.snapped;
	out["drawn"] = p_st.drawn;
	return out;
}

bool parse_all_inputs(const Dictionary &p_spec, HairInputs &r_in, Dictionary &r_fail) {
	String err;
	if (!parse_hair_options(p_spec, r_in.opt, err)) {
		r_fail = make_hair_fail(err, "invalid options");
		return false;
	}
	if (!parse_hair_surface(p_spec, r_in.surface, r_in.rgba_keep, err)) {
		r_fail = make_hair_fail(err, "invalid surface");
		return false;
	}
	if (!parse_hair_skin(p_spec, r_in.skin, r_in.has_skin, err)) {
		r_fail = make_hair_fail(err, "invalid skin");
		return false;
	}
	return true;
}

void sample_and_collect(const CardSurface &p_s, const std::vector<Card> &p_cards, const std::vector<std::vector<Vec3d>> &p_guides, const HairOptions &p_opt, SampleOutput &r_out) {
	std::vector<int32_t> shares, offsets;
	const int want = compute_card_shares(p_cards, p_opt, shares, offsets, r_out.natural);
	r_out.raw.resize(size_t(std::max(0, want)));
	SampleJob sjob{ &p_s, &p_cards, &p_guides, &offsets, &shares, &p_opt, &r_out.raw };
	run_group_task(&sample_strand_worker, &sjob, want, "GardenBakerHairSample");
	Vec3d col_sum;
	double col_w = 0.0;
	for (const auto &s : r_out.raw) {
		if (s.valid) {
			col_sum += s.colour_sum;
			col_w += s.colour_weight;
			r_out.kept.push_back(&s);
		}
	}
	std::sort(r_out.kept.begin(), r_out.kept.end(), [](const SampledStrand *a, const SampledStrand *b) {
		return a->key != b->key ? a->key < b->key : a->order < b->order;
	});
	r_out.mean_color = col_w > 0.0 ? (col_sum / col_w) : Vec3d{ 1.0, 1.0, 1.0 };
}

bool pack_and_bind(const CardSurface &p_s, const std::vector<std::vector<Vec3d>> &p_guides, const std::vector<const SampledStrand *> &p_kept, const HairOptions &p_opt, PackedHair &r_p) {
	if (!pack_guides(p_guides, p_opt, r_p) || !pack_strands(p_kept, p_opt, r_p)) {
		return false;
	}
	TriGrid grid;
	grid.build(p_s.pos, p_s.tri, p_opt.bind_cell);
	return bind_array(grid, r_p.strand_rest, p_opt.bind_reach, r_p.strand_tri, r_p.strand_bary) &&
			bind_array(grid, r_p.guide_rest, p_opt.bind_reach, r_p.guide_tri, r_p.guide_bary);
}

} // namespace

Dictionary bake_hair_strands_v1(const Dictionary &p_spec) {
	HairInputs in;
	Dictionary fail;
	if (!parse_all_inputs(p_spec, in, fail)) {
		return fail;
	}
	AxisStats st;
	std::vector<Card> cards;
	std::vector<std::vector<Vec3d>> guides;
	const SkinSurface *skin_ptr = in.has_skin ? &in.skin : nullptr;
	const CardInput c_in{ &in.surface, skin_ptr, &in.opt };
	collect_cards_and_guides(c_in, st, cards, guides);
	if (cards.empty() || guides.size() > size_t(k_max_guides)) {
		return make_hair_axis_fail(cards.empty() ? "no card kept" : "over 65535 guides", st, int(cards.size()), int(guides.size()), 0, PackedVector3Array());
	}
	const int snapped = snap_roots(guides, skin_ptr, in.opt);
	SampleOutput sout;
	sample_and_collect(in.surface, cards, guides, in.opt, sout);
	if (sout.kept.empty()) {
		return make_hair_axis_fail("no strand drawn", st, int(cards.size()), int(guides.size()), snapped, copy_guide_roots(guides));
	}
	PackedHair packed;
	if (!pack_and_bind(in.surface, guides, sout.kept, in.opt, packed)) {
		return make_hair_fail("out of memory packing hair buffers", "out of memory");
	}
	const HairStats stats{ st, int(cards.size()), int(guides.size()), snapped, sout.natural, int(sout.kept.size()), sout.mean_color };
	return build_result_dict(packed, stats);
}

} // namespace GardenBaker
