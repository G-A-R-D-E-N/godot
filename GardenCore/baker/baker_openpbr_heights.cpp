/**************************************************************************/
/*  baker_openpbr_heights.cpp                                             */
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

#include "baker_openpbr_heights.h"

#include "baker_cpu_backend.h"
#include "baker_dds_codec.h"

#include "core/io/file_access.h"
#include "GardenCore/gpak/gpak_stex_packer.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/io/marshalls.h"
#include "core/object/worker_thread_pool.h"
#include "core/templates/hash_set.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace GardenBaker {

namespace {

constexpr uint32_t HEIGHT_GSTF_FLAG_ZSTD_MIPS = 1u;
constexpr uint32_t HEIGHT_GSTF_MIP_COMPRESSED_BIT = 0x80000000u;
constexpr int HEIGHT_FORMAT_VERSION = 2;

enum HeightStatus : int {
	HEIGHT_PENDING = 0,
	HEIGHT_BAKED = 1,
	HEIGHT_FLAT = 2,
	HEIGHT_NOT_ONE_SURFACE = 3,
	HEIGHT_UNUSABLE = 4,
	HEIGHT_FAILED = 5,
};

struct HeightBatchItem {
	String virtual_path, sidecar_virtual_path, settings_override;
	PackedByteArray dds_bytes, normal_rgba8;
	int normal_width = 0, normal_height = 0;
	uint32_t streaming_min = 0, streaming_max = 0;
	int zstd_level = 3, dds_max_dim = 0, max_dim = 1024, min_dim = 16;
	double low_cut = 1.0 / 64.0, min_relief = 0.25, clip_tail = 0.01, max_residual = 0.6;
	bool dx = true, single_pass_bc4 = true;
	BakeFormat output_format = FORMAT_BC4;
	float rdo_lambda = 0.0f;

	HeightStatus status = HEIGHT_PENDING;
	String error, sidecar_json;
	int width = 0, height = 0, mip_count = 0, godot_format = -1;
	double scale = 0.0, reference_offset = 0.5, height_reference = 0.5;
	double slope_residual = 0.0, relief_texels = 0.0;

	bool needs_bake = false;
	int baker_job_index = -1, fallback_job_index = -1;
	BakeJob baker_job;
	PackedByteArray stex_bytes;
};

struct HeightPackContext {
	HeightBatchItem *items = nullptr;
	const Vector<BakeJobResult> *bake_results = nullptr;
	const Vector<BakeJobResult> *fallback_results = nullptr;
};

bool fail_item(HeightBatchItem &r_item, HeightStatus p_status, const String &p_err) {
	r_item.status = p_status;
	r_item.error = p_err;
	return false;
}

String status_to_string(HeightStatus p_status) {
	static const char *kNames[] = { "failed", "baked", "flat", "not_one_surface", "unusable", "failed" };
	const int idx = static_cast<int>(p_status);
	return (idx >= 0 && idx <= 5) ? String(kNames[idx]) : String("failed");
}

bool is_pow2_pos(int p_v) {
	return p_v > 0 && (p_v & (p_v - 1)) == 0;
}

int pow2_clamped(int p_val, int p_max_pow2) {
	int v = 2;
	while (v < p_val && v < p_max_pow2) {
		v <<= 1;
	}
	return std::min(v, p_max_pow2);
}

void compute_solved_dims(int p_src_w, int p_src_h, int p_max_dim, int &r_w, int &r_h) {
	const int src_w = std::max(1, p_src_w);
	const int src_h = std::max(1, p_src_h);
	const int max_side = std::max(2, std::min(p_max_dim > 0 ? p_max_dim : 1024, 2048));
	int max_pow2 = 2;
	while ((max_pow2 << 1) <= max_side) {
		max_pow2 <<= 1;
	}
	const int factor = std::min(std::max(1, std::max(src_w, src_h) / max_side), std::min(src_w, src_h));
	r_w = pow2_clamped(std::max(1, src_w / factor), max_pow2);
	r_h = pow2_clamped(std::max(1, src_h / factor), max_pow2);
}

bool is_constant_normal_rg(const uint8_t *p_rgba, int p_w, int p_h) {
	const size_t count = static_cast<size_t>(p_w) * static_cast<size_t>(p_h);
	if (count == 0u || p_rgba == nullptr) {
		return true;
	}
	const uint8_t r0 = p_rgba[0];
	const uint8_t g0 = p_rgba[1];
	const uint8_t *px = p_rgba + 4u;
	for (size_t i = 1u; i < count; i++, px += 4u) {
		if (px[0] != r0 || px[1] != g0) {
			return false;
		}
	}
	return true;
}

void run_pool_or_serial(void (*p_cb)(void *, uint32_t), void *p_ud, int p_count, const char *p_label) {
	WorkerThreadPool *wtp = (p_count > 1) ? WorkerThreadPool::get_singleton() : nullptr;
	const bool can_pool = wtp != nullptr && wtp->get_thread_count() > 1 &&
			wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
	if (can_pool) {
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(p_cb, p_ud, p_count, -1, true, p_label);
		wtp->wait_for_group_task_completion(gid);
		return;
	}
	for (int i = 0; i < p_count; i++) {
		p_cb(p_ud, static_cast<uint32_t>(i));
	}
}

template <typename T>
T get_spec_opt(const Dictionary &p_spec, const char *p_primary, const char *p_alias, T p_default) {
	if (p_spec.has(p_primary)) {
		return static_cast<T>(p_spec[p_primary]);
	}
	if (p_alias != nullptr && p_spec.has(p_alias)) {
		return static_cast<T>(p_spec[p_alias]);
	}
	return p_default;
}

void parse_single_height_spec(const Dictionary &p_spec, bool p_route_bc4_via_gpu, HeightBatchItem &r_item) {
	r_item.dds_bytes = PackedByteArray(p_spec.get("dds_bytes", PackedByteArray()));
	r_item.normal_rgba8 = PackedByteArray(p_spec.get("normal_rgba8", PackedByteArray()));
	r_item.normal_width = int(p_spec.get("normal_width", 0));
	r_item.normal_height = int(p_spec.get("normal_height", 0));
	r_item.virtual_path = String(p_spec.get("virtual_path", String()));
	r_item.sidecar_virtual_path = String(p_spec.get("sidecar_virtual_path", String()));
	r_item.settings_override = String(p_spec.get("settings", String()));
	r_item.streaming_min = static_cast<uint32_t>(std::max<int64_t>(0, int64_t(p_spec.get("streaming_min", 0))));
	r_item.streaming_max = static_cast<uint32_t>(std::max<int64_t>(0, int64_t(p_spec.get("streaming_max", 0))));
	r_item.zstd_level = int(p_spec.get("zstd_level", 3));
	r_item.dds_max_dim = int(p_spec.get("dds_max_dim", 0));
	r_item.max_dim = std::max(2, get_spec_opt<int>(p_spec, "max_dim", "max_side", 1024));
	r_item.min_dim = std::max(2, get_spec_opt<int>(p_spec, "min_dim", "min_side", 16));
	r_item.low_cut = get_spec_opt<double>(p_spec, "low_cut", "low_cut_fraction", 1.0 / 64.0);
	if (!Math::is_finite(r_item.low_cut) || Math::abs(r_item.low_cut) > double(std::numeric_limits<float>::max())) {
		r_item.low_cut = 0.0;
	}
	r_item.min_relief = get_spec_opt<double>(p_spec, "relief", "min_relief_texels", 0.25);
	r_item.clip_tail = get_spec_opt<double>(p_spec, "clip", "clip_tail", 0.01);
	r_item.max_residual = get_spec_opt<double>(p_spec, "max_residual", "max_slope_residual", 0.6);
	r_item.dx = get_spec_opt<bool>(p_spec, "dx", "green_down", true);
	r_item.single_pass_bc4 = bool(p_spec.get("single_pass_bc4", true));
	r_item.rdo_lambda = float(p_spec.get("rdo_lambda", 0.0f));

	const int def_fmt = r_item.single_pass_bc4 ? int(FORMAT_BC4) : int(FORMAT_R32F);
	const int raw_fmt = int(p_spec.get("output_format", def_fmt));
	r_item.output_format = is_valid_height_format(raw_fmt) ? static_cast<BakeFormat>(raw_fmt) : static_cast<BakeFormat>(def_fmt);
	if (!r_item.single_pass_bc4 || (p_route_bc4_via_gpu && r_item.output_format == FORMAT_BC4 && r_item.rdo_lambda <= 0.0f)) {
		r_item.output_format = FORMAT_R32F;
	}
}

bool decode_dds_via_godot_image(const uint8_t *p_bytes, size_t p_size, HeightBatchItem &r_item, std::vector<uint8_t> &r_rgba) {
	int w = 0, h = 0;
	std::vector<uint8_t> px;
	switch (decode_dds_halved_rgba8(p_bytes, p_size, r_item.dds_max_dim, false, w, h, px)) {
		case DdsImageStatus::OK:
			break;
		case DdsImageStatus::OUT_OF_MEMORY:
			return fail_item(r_item, HEIGHT_FAILED, "out of memory decoding DDS normal map");
		case DdsImageStatus::DECOMPRESS_FAILED:
			return fail_item(r_item, HEIGHT_UNUSABLE, "failed to decompress DDS normal map");
		case DdsImageStatus::SHRINK_STALLED:
			return fail_item(r_item, HEIGHT_UNUSABLE, "failed to shrink DDS normal map");
		case DdsImageStatus::INVALID:
			return fail_item(r_item, HEIGHT_UNUSABLE, "unsupported or invalid DDS normal map");
	}
	r_item.width = w;
	r_item.height = h;
	if (!is_pow2_pos(w) || !is_pow2_pos(h) || w > 16384 || h > 16384 || std::min(w, h) < r_item.min_dim) {
		return fail_item(r_item, HEIGHT_UNUSABLE, "normal map dimensions are not power-of-two or below min_dim");
	}
	const size_t expected = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
	if (px.size() < expected) {
		return fail_item(r_item, HEIGHT_UNUSABLE, "decoded DDS normal buffer truncated");
	}
	px.resize(expected);
	r_rgba = std::move(px);
	return true;
}

bool decode_dds_normal_bytes(const uint8_t *p_bytes, size_t p_size, HeightBatchItem &r_item, std::vector<uint8_t> &r_rgba) {
	ParsedDdsHeader hdr;
	if (!parse_dds_header(p_bytes, p_size, hdr)) {
		return decode_dds_via_godot_image(p_bytes, p_size, r_item, r_rgba);
	}
	int skip = 0;
	if (r_item.dds_max_dim > 0) {
		int sw = hdr.orig_width;
		int sh = hdr.orig_height;
		while (skip + 1 < hdr.stored_mips && std::max(sw, sh) > r_item.dds_max_dim) {
			sw = std::max(1, sw >> 1);
			sh = std::max(1, sh >> 1);
			skip++;
		}
	}
	int w = std::max(1, hdr.orig_width >> skip);
	int h = std::max(1, hdr.orig_height >> skip);
	const bool shrink_uncompressed = r_item.dds_max_dim > 0 && hdr.block_bytes <= 4 && std::max(w, h) > r_item.dds_max_dim;
	if (shrink_uncompressed && !decode_dds_capped_rgba8(p_bytes, p_size, r_item.dds_max_dim, w, h, r_rgba)) {
		return fail_item(r_item, HEIGHT_UNUSABLE, "failed to decode DDS normal map");
	}
	r_item.width = w;
	r_item.height = h;
	if (!is_pow2_pos(w) || !is_pow2_pos(h) || std::min(w, h) < r_item.min_dim) {
		return fail_item(r_item, HEIGHT_UNUSABLE, "normal map dimensions are not power-of-two or below min_dim");
	}
	if (shrink_uncompressed) {
		return true;
	}
	const uint64_t off = static_cast<uint64_t>(hdr.data_offset) + dds_block_chain_bytes(hdr.orig_width, hdr.orig_height, 0, skip, hdr.block_bytes);
	const uint64_t lvl_bytes = dds_block_level_bytes(w, h, hdr.block_bytes);
	if (off + lvl_bytes > static_cast<uint64_t>(p_size)) {
		return fail_item(r_item, HEIGHT_UNUSABLE, "DDS normal mip payload truncated");
	}
	const BcDecodeRequest dec_req{ hdr.godot_format, p_bytes + off, static_cast<size_t>(lvl_bytes), w, h, hdr.signed_rgtc, hdr.swap_rb, hdr.grey };
	if (!decode_bc_level_to_rgba8(dec_req, r_rgba)) {
		return fail_item(r_item, HEIGHT_UNUSABLE, "failed to decode DDS normal map");
	}
	return true;
}

bool prepare_normal_pixels(HeightBatchItem &r_item, std::vector<uint8_t> &r_rgba) {
	if (!r_item.normal_rgba8.is_empty()) {
		r_item.width = r_item.normal_width;
		r_item.height = r_item.normal_height;
		if (!is_pow2_pos(r_item.width) || !is_pow2_pos(r_item.height) || r_item.width > 16384 || r_item.height > 16384 || std::min(r_item.width, r_item.height) < r_item.min_dim) {
			return fail_item(r_item, HEIGHT_UNUSABLE, "normal_rgba8 dimensions are not power-of-two or below min_dim");
		}
		const size_t expected = static_cast<size_t>(r_item.width) * static_cast<size_t>(r_item.height) * 4u;
		if (static_cast<size_t>(r_item.normal_rgba8.size()) < expected) {
			return fail_item(r_item, HEIGHT_UNUSABLE, "normal_rgba8 buffer shorter than dimensions");
		}
		r_rgba.assign(r_item.normal_rgba8.ptr(), r_item.normal_rgba8.ptr() + expected);
		return true;
	}
	if (!r_item.dds_bytes.is_empty()) {
		return decode_dds_normal_bytes(r_item.dds_bytes.ptr(), static_cast<size_t>(r_item.dds_bytes.size()), r_item, r_rgba);
	}
	return fail_item(r_item, HEIGHT_FAILED, "missing dds_bytes and normal_rgba8");
}

void finish_height_bake_job(HeightBatchItem &r_item, Vector<uint8_t> &&p_px_buf) {
	float max_res_f = r_item.max_residual > 0.0 ? static_cast<float>(r_item.max_residual) : 0.0f;
	if (max_res_f > 0.0f && static_cast<double>(max_res_f) < r_item.max_residual) {
		max_res_f = std::nextafter(max_res_f, std::numeric_limits<float>::infinity());
	}
	float min_rel_f = r_item.min_relief > 0.0 ? static_cast<float>(r_item.min_relief) : 0.0f;
	if (min_rel_f > 0.0f && static_cast<double>(min_rel_f) > r_item.min_relief) {
		min_rel_f = std::nextafter(min_rel_f, 0.0f);
	}

	r_item.baker_job.kind = JOB_NORMAL_TO_HEIGHT;
	NormalToHeightJob &nj = r_item.baker_job.normal_height;
	nj.normal_pixels = std::move(p_px_buf);
	nj.width = r_item.width;
	nj.height = r_item.height;
	nj.bytes_per_pixel = 4;
	nj.green_down = r_item.dx;
	nj.max_side = r_item.max_dim;
	nj.low_cut_fraction = static_cast<float>(r_item.low_cut);
	nj.clip_tail = static_cast<float>(r_item.clip_tail);
	nj.output_format = r_item.output_format;
	nj.rdo_lambda = r_item.rdo_lambda;
	nj.max_slope_residual = max_res_f;
	nj.min_relief_texels = min_rel_f;
	nj.generate_mipmaps = (r_item.output_format == FORMAT_BC4 || r_item.output_format == FORMAT_R16);
	r_item.needs_bake = true;
}

void build_height_bake_job(HeightBatchItem &r_item, const std::vector<uint8_t> &p_rgba) {
	Vector<uint8_t> px_buf;
	if (px_buf.resize(static_cast<int64_t>(p_rgba.size())) != OK) {
		fail_item(r_item, HEIGHT_FAILED, "out of memory allocating normal pixel buffer");
		return;
	}
	std::memcpy(px_buf.ptrw(), p_rgba.data(), p_rgba.size());
	finish_height_bake_job(r_item, std::move(px_buf));
}

void height_prep_cb(void *p_ud, uint32_t p_idx) {
	HeightBatchItem &item = static_cast<HeightBatchItem *>(p_ud)[p_idx];
	if (!item.normal_rgba8.is_empty()) {
		item.width = item.normal_width;
		item.height = item.normal_height;
		if (!is_pow2_pos(item.width) || !is_pow2_pos(item.height) || item.width > 16384 || item.height > 16384 || std::min(item.width, item.height) < item.min_dim) {
			fail_item(item, HEIGHT_UNUSABLE, "normal_rgba8 dimensions are not power-of-two or below min_dim");
			return;
		}
		const size_t expected = static_cast<size_t>(item.width) * static_cast<size_t>(item.height) * 4u;
		if (static_cast<size_t>(item.normal_rgba8.size()) < expected) {
			fail_item(item, HEIGHT_UNUSABLE, "normal_rgba8 buffer shorter than dimensions");
			return;
		}
		if (is_constant_normal_rg(item.normal_rgba8.ptr(), item.width, item.height)) {
			int solved_w = 0, solved_h = 0;
			compute_solved_dims(item.width, item.height, item.max_dim, solved_w, solved_h);
			item.width = solved_w;
			item.height = solved_h;
			fail_item(item, HEIGHT_FLAT, "flat normal map");
			return;
		}
		if (static_cast<size_t>(item.normal_rgba8.size()) == expected) {
			Vector<uint8_t> px_buf = item.normal_rgba8;
			finish_height_bake_job(item, std::move(px_buf));
			return;
		}
		Vector<uint8_t> px_buf;
		if (px_buf.resize(static_cast<int64_t>(expected)) != OK) {
			fail_item(item, HEIGHT_FAILED, "out of memory allocating normal pixel buffer");
			return;
		}
		std::memcpy(px_buf.ptrw(), item.normal_rgba8.ptr(), expected);
		finish_height_bake_job(item, std::move(px_buf));
		return;
	}
	std::vector<uint8_t> rgba;
	if (!prepare_normal_pixels(item, rgba)) {
		return;
	}
	if (is_constant_normal_rg(rgba.data(), item.width, item.height)) {
		int solved_w = 0, solved_h = 0;
		compute_solved_dims(item.width, item.height, item.max_dim, solved_w, solved_h);
		item.width = solved_w;
		item.height = solved_h;
		fail_item(item, HEIGHT_FLAT, "flat normal map");
		return;
	}
	build_height_bake_job(item, rgba);
}

void execute_backend_wave(IBakerBackend *p_backend, const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) {
	if (p_jobs.is_empty()) {
		return;
	}
	if (p_backend != nullptr) {
		p_backend->execute_batch(p_jobs, r_results);
		return;
	}
	BakerCpuBackend fallback;
	fallback.execute_batch(p_jobs, r_results);
}

void run_height_bake_wave(IBakerBackend *p_backend, std::vector<HeightBatchItem> &r_items, Vector<BakeJobResult> &r_results) {
	Vector<BakeJob> jobs;
	for (HeightBatchItem &it : r_items) {
		if (!it.needs_bake) {
			continue;
		}
		it.baker_job.job_id = static_cast<int32_t>(jobs.size());
		it.baker_job_index = static_cast<int>(jobs.size());
		jobs.push_back(it.baker_job);
		it.baker_job = BakeJob();
	}
	execute_backend_wave(p_backend, jobs, r_results);
}

void populate_metrics_from_bake(HeightBatchItem &r_item, const BakeJobResult &p_res) {
	r_item.width = p_res.width;
	r_item.height = p_res.height;
	r_item.scale = static_cast<double>(p_res.scale);
	r_item.reference_offset = static_cast<double>(p_res.reference_offset);
	r_item.slope_residual = static_cast<double>(p_res.slope_residual);
	r_item.relief_texels = r_item.scale * static_cast<double>(std::max(r_item.width, r_item.height));
	r_item.height_reference = (r_item.scale > 0.0)
			? std::clamp(0.5 - r_item.reference_offset / r_item.scale, 0.0, 1.0)
			: 0.5;
}

bool validate_height_thresholds(HeightBatchItem &r_item) {
	if (!std::isfinite(r_item.scale) || r_item.scale <= 0.0 || !std::isfinite(r_item.reference_offset)) {
		return fail_item(r_item, HEIGHT_FLAT, "unusable height scale");
	}
	if (!std::isfinite(r_item.slope_residual) || (r_item.max_residual > 0.0 && r_item.slope_residual > r_item.max_residual)) {
		return fail_item(r_item, HEIGHT_NOT_ONE_SURFACE, "slope residual exceeds max_residual");
	}
	if (!std::isfinite(r_item.relief_texels) || (r_item.min_relief > 0.0 && r_item.relief_texels < r_item.min_relief)) {
		return fail_item(r_item, HEIGHT_FLAT, "relief below min_relief");
	}
	return true;
}

bool normalize_r32f_to_r8(const Vector<uint8_t> &p_r32f, const HeightBatchItem &p_item, Vector<uint8_t> &r_r8) {
	const size_t count = static_cast<size_t>(p_item.width) * static_cast<size_t>(p_item.height);
	if (count == 0u || static_cast<size_t>(p_r32f.size()) != count * sizeof(float) || r_r8.resize(static_cast<int64_t>(count)) != OK) {
		return false;
	}
	const double low = p_item.reference_offset - p_item.scale * 0.5;
	const double inv_scale = 255.0 / p_item.scale;
	const uint8_t *src = p_r32f.ptr();
	uint8_t *dst = r_r8.ptrw();
	for (size_t i = 0; i < count; i++) {
		float raw = 0.0f;
		std::memcpy(&raw, src + i * sizeof(float), sizeof(float));
		const double v = (static_cast<double>(raw) - low) * inv_scale;
		const double clamped = std::clamp(std::isfinite(v) ? v : 0.0, 0.0, 255.0);
		dst[i] = static_cast<uint8_t>(std::rint(clamped));
	}
	return true;
}

struct R32fNormContext {
	HeightBatchItem *items = nullptr;
	const Vector<BakeJobResult> *bake_results = nullptr;
	std::vector<Vector<uint8_t>> *r8_outputs = nullptr;
};

void height_r32f_norm_cb(void *p_ud, uint32_t p_idx) {
	R32fNormContext &ctx = *static_cast<R32fNormContext *>(p_ud);
	HeightBatchItem &it = ctx.items[p_idx];
	if (!it.needs_bake || it.baker_job_index < 0 || it.output_format != FORMAT_R32F || it.baker_job_index >= ctx.bake_results->size()) {
		return;
	}
	const BakeJobResult &res = (*ctx.bake_results)[it.baker_job_index];
	if (res.status != OK) {
		return;
	}
	populate_metrics_from_bake(it, res);
	if (!validate_height_thresholds(it)) {
		return;
	}
	Vector<uint8_t> r8;
	if (!normalize_r32f_to_r8(res.data, it, r8)) {
		fail_item(it, HEIGHT_FAILED, "R32F height normalization failed");
		return;
	}
	(*ctx.r8_outputs)[p_idx] = std::move(r8);
}

void run_r32f_fallback_wave(IBakerBackend *p_backend, std::vector<HeightBatchItem> &r_items,
		const Vector<BakeJobResult> &p_bake_results, Vector<BakeJobResult> &r_fallback_results) {
	const int count = static_cast<int>(r_items.size());
	std::vector<Vector<uint8_t>> r8_outputs(static_cast<size_t>(count));
	R32fNormContext norm_ctx{ r_items.data(), &p_bake_results, &r8_outputs };
	run_pool_or_serial(&height_r32f_norm_cb, &norm_ctx, count, "GardenOpenPbrHeightsR32fNorm");

	Vector<BakeJob> pack_jobs;
	for (int i = 0; i < count; i++) {
		Vector<uint8_t> &r8 = r8_outputs[static_cast<size_t>(i)];
		if (r8.is_empty()) {
			continue;
		}
		HeightBatchItem &it = r_items[static_cast<size_t>(i)];
		BakeJob job;
		job.job_id = static_cast<int32_t>(pack_jobs.size());
		job.kind = JOB_PACK_TEXTURE;
		job.pack.out_width = it.width;
		job.pack.out_height = it.height;
		job.pack.format = FORMAT_BC4;
		job.pack.mip_flags = MIP_FLAG_NONE;
		job.pack.rdo_lambda = it.rdo_lambda;
		job.pack.channel_sources.push_back(r8);
		r8.clear();
		job.pack.channels[0] = { 0, it.width, it.height, SRC_FMT_R8, 0, 0 };
		for (int c = 1; c < 4; c++) {
			job.pack.channels[c] = { -1, 0, 0, SRC_FMT_R8, 0, 0 };
		}
		it.fallback_job_index = static_cast<int>(pack_jobs.size());
		pack_jobs.push_back(job);
	}
	execute_backend_wave(p_backend, pack_jobs, r_fallback_results);
}

const Vector<uint8_t> *resolve_height_payload(HeightBatchItem &r_item, const HeightPackContext &p_ctx, int &r_godot_fmt) {
	if (r_item.baker_job_index < 0 || r_item.baker_job_index >= p_ctx.bake_results->size()) {
		fail_item(r_item, HEIGHT_FAILED, "missing height bake result");
		return nullptr;
	}
	const BakeJobResult &res = (*p_ctx.bake_results)[r_item.baker_job_index];
	if (res.status != OK) {
		fail_item(r_item, HEIGHT_FAILED, String("height bake failed (") + String::num_int64(static_cast<int>(res.status)) + ")");
		return nullptr;
	}
	populate_metrics_from_bake(r_item, res);
	if (!validate_height_thresholds(r_item)) {
		return nullptr;
	}
	if (r_item.output_format != FORMAT_R32F) {
		r_godot_fmt = (r_item.output_format == FORMAT_R16) ? Image::FORMAT_R16 : Image::FORMAT_RGTC_R;
		return &res.data;
	}
	if (r_item.fallback_job_index < 0 || r_item.fallback_job_index >= p_ctx.fallback_results->size()) {
		fail_item(r_item, HEIGHT_FAILED, "R32F fallback BC4 encode missing");
		return nullptr;
	}
	const BakeJobResult &fres = (*p_ctx.fallback_results)[r_item.fallback_job_index];
	if (fres.status != OK) {
		fail_item(r_item, HEIGHT_FAILED, "R32F fallback BC4 encode failed");
		return nullptr;
	}
	r_godot_fmt = Image::FORMAT_RGTC_R;
	return &fres.data;
}

void height_pack_cb(void *p_ud, uint32_t p_idx) {
	const HeightPackContext &ctx = *static_cast<const HeightPackContext *>(p_ud);
	HeightBatchItem &item = ctx.items[p_idx];
	if (!item.needs_bake || item.status != HEIGHT_PENDING) {
		return;
	}
	int godot_fmt = Image::FORMAT_RGTC_R;
	const Vector<uint8_t> *payload = resolve_height_payload(item, ctx, godot_fmt);
	if (payload == nullptr) {
		return;
	}
	std::vector<uint32_t> level_sizes;
	if (payload->is_empty() || !gpak_try_stex_level_sizes(godot_fmt, item.width, item.height, static_cast<uint64_t>(payload->size()), level_sizes)) {
		fail_item(item, HEIGHT_FAILED, "unexpected height mip chain payload size");
		return;
	}
	const GpakStexPackRequest preq{
		godot_fmt, item.width, item.height, payload->ptr(),
		static_cast<uint64_t>(payload->size()), item.streaming_min, item.streaming_max, item.zstd_level
	};
	std::vector<uint8_t> stex_buf;
	if (gpak_pack_stex_v2(preq, stex_buf) != OK) {
		fail_item(item, HEIGHT_FAILED, "GSTF v2 packing failed");
		return;
	}
	if (item.stex_bytes.resize(static_cast<int64_t>(stex_buf.size())) != OK) {
		fail_item(item, HEIGHT_FAILED, "out of memory allocating STEX buffer");
		return;
	}
	std::memcpy(item.stex_bytes.ptrw(), stex_buf.data(), stex_buf.size());
	item.godot_format = godot_fmt;
	item.mip_count = static_cast<int>(level_sizes.size());
	item.status = HEIGHT_BAKED;
}

bool stex_v2_has_compressed_mips(const PackedByteArray &p_stex) {
	const int64_t sz = p_stex.size();
	if (sz < 44) {
		return false;
	}
	const uint8_t *b = p_stex.ptr();
	if (std::memcmp(b, "GSTF", 4) != 0 || decode_uint32(b + 4) < 2u) {
		return false;
	}
	const uint64_t level_count = static_cast<uint64_t>(decode_uint32(b + 24)) + 1ULL;
	const uint64_t table_end = 28ULL + level_count * 8ULL;
	if (table_end + 16ULL > static_cast<uint64_t>(sz) || (decode_uint32(b + table_end) & HEIGHT_GSTF_FLAG_ZSTD_MIPS) == 0u) {
		return false;
	}
	for (uint64_t i = 0; i < level_count; i++) {
		if ((decode_uint32(b + 28ULL + i * 8ULL + 4ULL) & HEIGHT_GSTF_MIP_COMPRESSED_BIT) != 0u) {
			return true;
		}
	}
	return false;
}

String build_sidecar_json(const HeightBatchItem &p_item) {
	const double inv_longest = 1.0 / static_cast<double>(std::max(1, std::max(p_item.width, p_item.height)));
	const String settings = !p_item.settings_override.is_empty()
			? p_item.settings_override
			: String("v") + String::num_int64(HEIGHT_FORMAT_VERSION) + " max " + String::num_int64(p_item.max_dim) +
					" min " + String::num_int64(p_item.min_dim) + " lowcut " + String::num_scientific(p_item.low_cut) +
					" relief " + String::num_scientific(p_item.min_relief) + " clip " + String::num_scientific(p_item.clip_tail) +
					" resid " + String::num_scientific(p_item.max_residual) + (p_item.dx ? " dx" : " gl");
	Dictionary encoding, domain, generator, root;
	encoding["S"] = p_item.scale;
	encoding["reference_offset"] = p_item.reference_offset;
	domain["width"] = p_item.width;
	domain["height"] = p_item.height;
	domain["dx"] = inv_longest;
	domain["dy"] = inv_longest;
	generator["name"] = "Fo4OpenPbrHeights";
	generator["settings"] = settings;
	generator["slope_residual"] = p_item.slope_residual;
	root["png16_encoding"] = encoding;
	root["domain"] = domain;
	root["generator"] = generator;
	return JSON::stringify(root, "", false, true);
}

bool validate_batch_commit_paths(HeightBatchItem &r_item, const HashSet<String> &p_seen_paths) {
	if (r_item.virtual_path.is_empty()) {
		return fail_item(r_item, HEIGHT_FAILED, "empty virtual_path with GpakWriter");
	}
	if (r_item.virtual_path == r_item.sidecar_virtual_path) {
		return fail_item(r_item, HEIGHT_FAILED, "virtual_path collides with sidecar_virtual_path");
	}
	if (p_seen_paths.has(r_item.virtual_path)) {
		return fail_item(r_item, HEIGHT_FAILED, "duplicate virtual_path in batch");
	}
	if (r_item.sidecar_virtual_path.is_empty()) {
		return true;
	}
	if (p_seen_paths.has(r_item.sidecar_virtual_path)) {
		return fail_item(r_item, HEIGHT_FAILED, "duplicate sidecar_virtual_path in batch");
	}
	const CharString sc_utf8 = r_item.sidecar_virtual_path.utf8();
	if (!gpak_validate_virtual_path_utf8(reinterpret_cast<const uint8_t *>(sc_utf8.get_data()), static_cast<size_t>(sc_utf8.length()))) {
		return fail_item(r_item, HEIGHT_FAILED, "invalid sidecar_virtual_path");
	}
	return true;
}

void commit_height_to_writer(HeightBatchItem &r_item, GpakWriter *p_writer, HashSet<String> &r_seen_paths) {
	if (!validate_batch_commit_paths(r_item, r_seen_paths)) {
		r_item.stex_bytes.clear();
		return;
	}
	const GpakWriter::CompressionMode mode = stex_v2_has_compressed_mips(r_item.stex_bytes)
			? GpakWriter::COMPRESSION_RAW
			: GpakWriter::COMPRESSION_ZSTD;
	const Error add_err = p_writer->add_bytes(r_item.virtual_path, r_item.stex_bytes, mode);
	if (add_err != OK) {
		fail_item(r_item, HEIGHT_FAILED, vformat("gpak add_bytes failed (%d)", static_cast<int>(add_err)));
		r_item.stex_bytes.clear();
		return;
	}
	r_seen_paths.insert(r_item.virtual_path);
	if (!r_item.sidecar_virtual_path.is_empty()) {
		const Error sc_err = p_writer->add_bytes(r_item.sidecar_virtual_path, r_item.sidecar_json.to_utf8_buffer(), GpakWriter::COMPRESSION_ZSTD);
		if (sc_err != OK) {
			fail_item(r_item, HEIGHT_FAILED, vformat("gpak add_bytes sidecar failed (%d)", static_cast<int>(sc_err)));
			r_item.stex_bytes.clear();
			return;
		}
		r_seen_paths.insert(r_item.sidecar_virtual_path);
	}
	r_item.stex_bytes.clear();
}

Dictionary build_height_item_result(HeightBatchItem &r_item, GpakWriter *p_writer, HashSet<String> &r_seen_paths) {
	if (r_item.status == HEIGHT_BAKED) {
		r_item.sidecar_json = build_sidecar_json(r_item);
		if (p_writer != nullptr) {
			commit_height_to_writer(r_item, p_writer, r_seen_paths);
		}
	} else if (p_writer != nullptr) {
		r_item.stex_bytes.clear();
	}

	Dictionary d;
	d["ok"] = (r_item.status == HEIGHT_BAKED);
	d["status"] = status_to_string(r_item.status);
	d["error"] = r_item.error;
	d["width"] = r_item.width;
	d["height"] = r_item.height;
	d["mip_count"] = r_item.mip_count;
	d["godot_format"] = r_item.godot_format;
	d["scale"] = r_item.scale;
	d["reference_offset"] = r_item.reference_offset;
	d["height_reference"] = r_item.height_reference;
	d["residual"] = r_item.slope_residual;
	d["relief_texels"] = r_item.relief_texels;
	d["sidecar_json"] = r_item.sidecar_json;
	if (p_writer == nullptr) {
		d["stex_bytes"] = r_item.stex_bytes;
	}
	return d;
}

} // namespace

Array execute_openpbr_heights_batch(IBakerBackend *p_backend, const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	const int count = p_specs.size();
	Array out;
	if (count == 0) {
		return out;
	}

	const bool route_bc4_via_gpu = (p_backend != nullptr && p_backend->is_gpu_backend());
	std::vector<HeightBatchItem> items(static_cast<size_t>(count));
	for (int i = 0; i < count; i++) {
		const Dictionary spec = p_specs[i];
		parse_single_height_spec(spec, route_bc4_via_gpu, items[static_cast<size_t>(i)]);
	}
	run_pool_or_serial(&height_prep_cb, items.data(), count, "GardenOpenPbrHeightsPrep");

	Vector<BakeJobResult> bake_results;
	run_height_bake_wave(p_backend, items, bake_results);

	Vector<BakeJobResult> fallback_results;
	run_r32f_fallback_wave(p_backend, items, bake_results, fallback_results);

	HeightPackContext pack_ctx{ items.data(), &bake_results, &fallback_results };
	run_pool_or_serial(&height_pack_cb, &pack_ctx, count, "GardenOpenPbrHeightsPack");

	GpakWriter *writer_ptr = p_writer.is_valid() ? p_writer.ptr() : nullptr;
	HashSet<String> seen_paths;
	out.resize(count);
	for (int i = 0; i < count; i++) {
		out[i] = build_height_item_result(items[static_cast<size_t>(i)], writer_ptr, seen_paths);
	}
	return out;
}

} // namespace GardenBaker
