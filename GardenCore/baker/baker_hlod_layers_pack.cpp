/**************************************************************************/
/*  baker_hlod_layers_pack.cpp                                            */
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

#include "baker_hlod_layers_pack.h"

#include "baker_cpu_bc.h"
#include "baker_cpu_mip.h"
#include "baker_types.h"
#include "core/object/worker_thread_pool.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace GardenBaker {
namespace {

constexpr int64_t MAX_HLOD_PIXELS = (int64_t(16384) * int64_t(16384)) / 4;
constexpr int MAX_HLOD_DIM = 16384;
constexpr int MIN_STRIP_BLOCK_ROWS = 4;

struct HlodLayerOutput {
	bool ok = false;
	String error;
	int width = 0;
	int height = 0;
	BakeFormat format = FORMAT_BC3;
	int64_t block_count = 0;
	Vector<int32_t> mip_dims;
	Vector<int64_t> mip_offsets;
	Vector<int64_t> mip_sizes;
	Vector<uint8_t> data;
};

struct HlodLayerWork {
	int width = 0;
	int height = 0;
	BakeFormat format = FORMAT_BC3;
	float rdo_lambda = 0.0f;
	uint32_t mip_flags = MIP_FLAG_NONE;
	float alpha_cov = 0.0f;
	std::vector<Vector<uint8_t>> rgba_levels;
	std::vector<int32_t> level_w;
	std::vector<int32_t> level_h;
	HlodLayerOutput out;
};

struct HlodEncodeTask {
	int layer_idx = 0;
	int width = 0;
	int strip_h = 0;
	BakeFormat format = FORMAT_BC3;
	float rdo_lambda = 0.0f;
	const uint8_t *src = nullptr;
	uint8_t *dst = nullptr;
	int64_t dst_bytes = 0;
};

struct HlodDispatchState {
	const std::vector<HlodEncodeTask> *tasks = nullptr;
	std::vector<uint8_t> *task_ok = nullptr;
};

bool is_block_format(BakeFormat p_fmt) {
	return p_fmt >= FORMAT_BC1 && p_fmt <= FORMAT_BC7;
}

int64_t format_block_bytes(BakeFormat p_fmt) {
	if (p_fmt == FORMAT_BC1 || p_fmt == FORMAT_BC4) {
		return 8;
	}
	return is_block_format(p_fmt) ? 16 : 0;
}

bool checked_rgba_pixels(int p_w, int p_h, int64_t &r_pixels) {
	if (p_w <= 0 || p_h <= 0 || p_w > MAX_HLOD_DIM || p_h > MAX_HLOD_DIM) {
		return false;
	}
	const int64_t px = int64_t(p_w) * int64_t(p_h);
	if (px <= 0 || px > MAX_HLOD_PIXELS) {
		return false;
	}
	r_pixels = px;
	return true;
}

bool checked_mip_bytes(int p_w, int p_h, BakeFormat p_fmt, int64_t &r_bytes, int64_t &r_blocks) {
	int64_t px = 0;
	if (!checked_rgba_pixels(p_w, p_h, px)) {
		return false;
	}
	if (is_block_format(p_fmt)) {
		const int64_t bx = (int64_t(p_w) + 3) / 4;
		const int64_t by = (int64_t(p_h) + 3) / 4;
		const int64_t blocks = bx * by;
		const int64_t bytes = blocks * format_block_bytes(p_fmt);
		if (bytes <= 0 || bytes > INT32_MAX) {
			return false;
		}
		r_blocks = blocks;
		r_bytes = bytes;
		return true;
	}
	const int64_t bpp = (p_fmt == FORMAT_R16) ? 2 : 4;
	const int64_t bytes = px * bpp;
	if (bytes <= 0 || bytes > INT32_MAX) {
		return false;
	}
	r_blocks = 0;
	r_bytes = bytes;
	return true;
}

bool fail_layer(HlodLayerWork &r_work, const String &p_msg) {
	r_work.out.ok = false;
	r_work.out.error = p_msg;
	return false;
}

bool copy_rgba8_checked(const PackedByteArray &p_src, int p_w, int p_h, Vector<uint8_t> &r_dst, String &r_err) {
	int64_t px = 0;
	if (!checked_rgba_pixels(p_w, p_h, px)) {
		r_err = "Invalid RGBA8 dimensions.";
		return false;
	}
	const int64_t expected = px * 4;
	if (int64_t(p_src.size()) != expected) {
		r_err = "RGBA8 buffer byte count does not match width*height*4.";
		return false;
	}
	if (r_dst.resize(static_cast<int>(expected)) != OK) {
		r_err = "Out of memory allocating RGBA8 level.";
		return false;
	}
	std::memcpy(r_dst.ptrw(), p_src.ptr(), static_cast<size_t>(expected));
	return true;
}

bool validate_floats_finite(const float *p_vals, int64_t p_count) {
	for (int64_t i = 0; i < p_count; i++) {
		if (!std::isfinite(p_vals[i])) {
			return false;
		}
	}
	return true;
}

bool quantize_float_to_rgba8(const float *p_src, int p_w, int p_h, Vector<uint8_t> &r_dst, String &r_err) {
	int64_t px = 0;
	if (!checked_rgba_pixels(p_w, p_h, px)) {
		r_err = "Invalid RGBAF dimensions.";
		return false;
	}
	const int64_t count = px * 4;
	if (!validate_floats_finite(p_src, count)) {
		r_err = "Non-finite float detected in RGBAF input.";
		return false;
	}
	if (r_dst.resize(static_cast<int>(count)) != OK) {
		r_err = "Out of memory allocating quantized RGBA8 level.";
		return false;
	}
	uint8_t *dst = r_dst.ptrw();
	for (int64_t i = 0; i < count; i++) {
		dst[i] = quantize_unorm8(p_src[i]);
	}
	return true;
}

bool copy_float_raw(const uint8_t *p_src, int64_t p_size, int64_t p_float_count, Vector<uint8_t> &r_raw, String &r_err) {
	const int64_t byte_count = p_float_count * 4;
	if (p_size != byte_count) {
		r_err = "RGBAF buffer size does not match width*height*16 bytes.";
		return false;
	}
	if (r_raw.resize(static_cast<int>(byte_count)) != OK) {
		r_err = "Out of memory copying RGBAF bytes.";
		return false;
	}
	std::memcpy(r_raw.ptrw(), p_src, static_cast<size_t>(byte_count));
	if (!validate_floats_finite(reinterpret_cast<const float *>(r_raw.ptr()), p_float_count)) {
		r_err = "Non-finite float detected in RGBAF input.";
		return false;
	}
	return true;
}

bool decode_float_variant(const Variant &p_val, int p_w, int p_h, Vector<uint8_t> &r_raw, String &r_err) {
	int64_t px = 0;
	if (!checked_rgba_pixels(p_w, p_h, px)) {
		r_err = "Invalid RGBAF dimensions.";
		return false;
	}
	if (p_val.get_type() == Variant::PACKED_FLOAT32_ARRAY) {
		const PackedFloat32Array f = p_val;
		return copy_float_raw(reinterpret_cast<const uint8_t *>(f.ptr()), int64_t(f.size()) * 4, px * 4, r_raw, r_err);
	}
	if (p_val.get_type() == Variant::PACKED_BYTE_ARRAY) {
		const PackedByteArray b = p_val;
		return copy_float_raw(b.ptr(), int64_t(b.size()), px * 4, r_raw, r_err);
	}
	r_err = "Unsupported float level variant type.";
	return false;
}

bool finalize_pyramid_levels(const MipPyramid &p_pyramid, HlodLayerWork &r_work) {
	const size_t n = static_cast<size_t>(p_pyramid.levels.size());
	r_work.rgba_levels.resize(n);
	r_work.level_w.resize(n);
	r_work.level_h.resize(n);
	for (size_t i = 0; i < n; i++) {
		const MipLevelRGBAF &lv = p_pyramid.levels[static_cast<int>(i)];
		r_work.level_w[i] = lv.width;
		r_work.level_h[i] = lv.height;
		finalize_mip_to_rgba8(lv, r_work.mip_flags, r_work.rgba_levels[i]);
		if (r_work.rgba_levels[i].is_empty()) {
			return fail_layer(r_work, "Out of memory finalizing generated mip level.");
		}
	}
	return true;
}

bool build_mips_from_src(const Vector<uint8_t> &p_raw, int32_t p_src_fmt, HlodLayerWork &r_work) {
	PackTextureJob job;
	job.out_width = r_work.width;
	job.out_height = r_work.height;
	job.format = r_work.format;
	job.mip_flags = r_work.mip_flags;
	job.alpha_coverage_threshold = r_work.alpha_cov;
	if (job.channel_sources.resize(1) != OK) {
		return fail_layer(r_work, "Out of memory creating mip source slot.");
	}
	job.channel_sources.write[0] = p_raw;
	for (int c = 0; c < 4; c++) {
		job.channels[c] = { 0, r_work.width, r_work.height, p_src_fmt, c, 0 };
	}
	MipLevelRGBAF mip0;
	assemble_pack_mip0(job, mip0);
	if (mip0.width <= 0 || mip0.height <= 0) {
		return fail_layer(r_work, "Failed to assemble mip0 for pyramid generation.");
	}
	MipPyramid pyramid;
	build_mip_pyramid(mip0, r_work.mip_flags, r_work.alpha_cov, pyramid);
	if (pyramid.levels.is_empty()) {
		return fail_layer(r_work, "Mip pyramid generation returned no levels.");
	}
	return finalize_pyramid_levels(pyramid, r_work);
}

bool decode_mip_entry(const Variant &p_entry, bool p_is_float, int p_w, int p_h, Vector<uint8_t> &r_dst, String &r_err) {
	if (p_is_float) {
		Vector<uint8_t> raw;
		return decode_float_variant(p_entry, p_w, p_h, raw, r_err) &&
				quantize_float_to_rgba8(reinterpret_cast<const float *>(raw.ptr()), p_w, p_h, r_dst, r_err);
	}
	if (p_entry.get_type() != Variant::PACKED_BYTE_ARRAY) {
		r_err = "rgba_levels entry must be a PackedByteArray.";
		return false;
	}
	return copy_rgba8_checked(PackedByteArray(p_entry), p_w, p_h, r_dst, r_err);
}

bool parse_mip_levels(const Array &p_levels, bool p_is_float, HlodLayerWork &r_work) {
	if (p_levels.is_empty() || p_levels.size() > compute_mip_count(r_work.width, r_work.height)) {
		return fail_layer(r_work, "Mip level count is invalid for dimensions.");
	}
	const size_t n = static_cast<size_t>(p_levels.size());
	r_work.rgba_levels.resize(n);
	r_work.level_w.resize(n);
	r_work.level_h.resize(n);
	int w = r_work.width;
	int h = r_work.height;
	for (size_t i = 0; i < n; i++) {
		String err;
		if (!decode_mip_entry(p_levels[static_cast<int>(i)], p_is_float, w, h, r_work.rgba_levels[i], err)) {
			return fail_layer(r_work, err);
		}
		r_work.level_w[i] = w;
		r_work.level_h[i] = h;
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
	}
	return true;
}

bool parse_single_rgba8(const Dictionary &p_spec, bool p_gen_mips, HlodLayerWork &r_work) {
	const Variant v = p_spec.get("rgba8", Variant());
	if (v.get_type() != Variant::PACKED_BYTE_ARRAY) {
		return fail_layer(r_work, "rgba8 must be a PackedByteArray.");
	}
	Vector<uint8_t> mip0;
	String err;
	if (!copy_rgba8_checked(PackedByteArray(v), r_work.width, r_work.height, mip0, err)) {
		return fail_layer(r_work, err);
	}
	if (p_gen_mips) {
		return build_mips_from_src(mip0, SRC_FMT_RGBA8, r_work);
	}
	r_work.rgba_levels.push_back(std::move(mip0));
	r_work.level_w.push_back(r_work.width);
	r_work.level_h.push_back(r_work.height);
	return true;
}

bool parse_single_rgbaf(const Dictionary &p_spec, bool p_gen_mips, HlodLayerWork &r_work) {
	Vector<uint8_t> raw;
	String err;
	if (!decode_float_variant(p_spec.get("rgbaf", Variant()), r_work.width, r_work.height, raw, err)) {
		return fail_layer(r_work, err);
	}
	if (p_gen_mips) {
		return build_mips_from_src(raw, SRC_FMT_RGBAF, r_work);
	}
	Vector<uint8_t> mip0;
	if (!quantize_float_to_rgba8(reinterpret_cast<const float *>(raw.ptr()), r_work.width, r_work.height, mip0, err)) {
		return fail_layer(r_work, err);
	}
	r_work.rgba_levels.push_back(std::move(mip0));
	r_work.level_w.push_back(r_work.width);
	r_work.level_h.push_back(r_work.height);
	return true;
}

bool parse_layer_header(const Dictionary &p_spec, HlodLayerWork &r_work) {
	r_work.width = int(p_spec.get("width", 0));
	r_work.height = int(p_spec.get("height", 0));
	int64_t px = 0;
	if (!checked_rgba_pixels(r_work.width, r_work.height, px)) {
		return fail_layer(r_work, "Invalid layer dimensions.");
	}
	const int fmt = int(p_spec.get("format", int(FORMAT_BC3)));
	if (!is_valid_bake_format(fmt)) {
		return fail_layer(r_work, "Invalid BakeFormat value.");
	}
	r_work.format = static_cast<BakeFormat>(fmt);
	r_work.rdo_lambda = float(p_spec.get("rdo_lambda", 0.0f));
	if (!std::isfinite(r_work.rdo_lambda) || r_work.rdo_lambda < 0.0f) {
		return fail_layer(r_work, "rdo_lambda must be finite and non-negative.");
	}
	r_work.mip_flags = static_cast<uint32_t>(int64_t(p_spec.get("mip_flags", 0)));
	r_work.alpha_cov = float(p_spec.get("alpha_coverage_threshold", 0.0f));
	if (!std::isfinite(r_work.alpha_cov) || r_work.alpha_cov < 0.0f || r_work.alpha_cov > 1.0f) {
		return fail_layer(r_work, "alpha_coverage_threshold must be finite in [0, 1].");
	}
	r_work.out.width = r_work.width;
	r_work.out.height = r_work.height;
	r_work.out.format = r_work.format;
	return true;
}

bool parse_layer_spec(const Variant &p_entry, HlodLayerWork &r_work) {
	if (p_entry.get_type() != Variant::DICTIONARY) {
		return fail_layer(r_work, "Layer entry must be a Dictionary.");
	}
	const Dictionary spec = p_entry;
	if (!parse_layer_header(spec, r_work)) {
		return false;
	}
	const int has_src = int(spec.has("rgba_levels")) + int(spec.has("float_levels")) +
			int(spec.has("rgba8")) + int(spec.has("rgbaf"));
	if (has_src != 1) {
		return fail_layer(r_work, "Layer must provide exactly one of rgba_levels, float_levels, rgba8, or rgbaf.");
	}
	const bool gen_mips = bool(spec.get("generate_mips", false));
	if (spec.has("rgba_levels")) {
		return parse_mip_levels(Array(spec["rgba_levels"]), false, r_work);
	}
	if (spec.has("float_levels")) {
		return parse_mip_levels(Array(spec["float_levels"]), true, r_work);
	}
	if (spec.has("rgba8")) {
		return parse_single_rgba8(spec, gen_mips, r_work);
	}
	return parse_single_rgbaf(spec, gen_mips, r_work);
}

bool allocate_layer_output(HlodLayerWork &r_work) {
	const int mips = static_cast<int>(r_work.rgba_levels.size());
	HlodLayerOutput &out = r_work.out;
	if (out.mip_dims.resize(mips * 2) != OK || out.mip_offsets.resize(mips) != OK || out.mip_sizes.resize(mips) != OK) {
		return fail_layer(r_work, "Out of memory allocating mip metadata.");
	}
	int64_t total_bytes = 0;
	int64_t total_blocks = 0;
	for (int i = 0; i < mips; i++) {
		const int w = r_work.level_w[i];
		const int h = r_work.level_h[i];
		int64_t lv_bytes = 0;
		int64_t lv_blocks = 0;
		if (!checked_mip_bytes(w, h, r_work.format, lv_bytes, lv_blocks)) {
			return fail_layer(r_work, "Mip byte size overflow.");
		}
		if (total_bytes > INT32_MAX - lv_bytes) {
			return fail_layer(r_work, "Total layer output exceeds 32-bit byte limit.");
		}
		out.mip_dims.write[i * 2 + 0] = w;
		out.mip_dims.write[i * 2 + 1] = h;
		out.mip_offsets.write[i] = total_bytes;
		out.mip_sizes.write[i] = lv_bytes;
		total_bytes += lv_bytes;
		total_blocks += lv_blocks;
	}
	if (out.data.resize(static_cast<int>(total_bytes)) != OK) {
		return fail_layer(r_work, "Out of memory allocating encoded mip buffer.");
	}
	out.block_count = total_blocks;
	return true;
}

void append_level_tasks(int p_layer_idx, HlodLayerWork &r_work, int p_mip, int p_max_strips, std::vector<HlodEncodeTask> &r_tasks) {
	const int w = r_work.level_w[p_mip];
	const int h = r_work.level_h[p_mip];
	const uint8_t *src_base = r_work.rgba_levels[p_mip].ptr();
	uint8_t *dst_base = r_work.out.data.ptrw() + r_work.out.mip_offsets[p_mip];
	const int64_t lv_bytes = r_work.out.mip_sizes[p_mip];
	const bool can_strip = is_block_format(r_work.format) && r_work.rdo_lambda == 0.0f;
	const int by_count = (h + 3) / 4;
	if (!can_strip || by_count < MIN_STRIP_BLOCK_ROWS || p_max_strips <= 1) {
		r_tasks.push_back({ p_layer_idx, w, h, r_work.format, r_work.rdo_lambda, src_base, dst_base, lv_bytes });
		return;
	}
	const int bx_count = (w + 3) / 4;
	const int64_t row_bytes = int64_t(bx_count) * format_block_bytes(r_work.format);
	const int strips = std::min(p_max_strips, by_count);
	const int strip_by = std::max(1, (by_count + strips - 1) / strips);
	for (int by0 = 0; by0 < by_count; by0 += strip_by) {
		const int by1 = std::min(by_count, by0 + strip_by);
		const int src_y = by0 * 4;
		const int strip_h = std::min(h - src_y, (by1 - by0) * 4);
		const uint8_t *src = src_base + int64_t(src_y) * int64_t(w) * 4;
		uint8_t *dst = dst_base + int64_t(by0) * row_bytes;
		r_tasks.push_back({ p_layer_idx, w, strip_h, r_work.format, 0.0f, src, dst, int64_t(by1 - by0) * row_bytes });
	}
}

void run_encode_task(const HlodEncodeTask &p_task, uint8_t &r_ok) {
	Vector<uint8_t> encoded;
	encode_mip_rgba8(p_task.src, p_task.width, p_task.strip_h, p_task.format, p_task.rdo_lambda, encoded);
	if (int64_t(encoded.size()) != p_task.dst_bytes) {
		r_ok = 0;
		return;
	}
	if (p_task.dst_bytes > 0) {
		std::memcpy(p_task.dst, encoded.ptr(), static_cast<size_t>(p_task.dst_bytes));
	}
	r_ok = 1;
}

void hlod_pack_worker(void *p_userdata, uint32_t p_index) {
	auto *state = static_cast<HlodDispatchState *>(p_userdata);
	run_encode_task((*state->tasks)[p_index], (*state->task_ok)[p_index]);
}

bool should_run_serial(WorkerThreadPool *p_pool, int p_count, int p_max_threads) {
	if (p_count <= 1 || p_max_threads == 1 || !p_pool || p_pool->get_thread_count() <= 1) {
		return true;
	}
	return p_pool->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID ||
			p_pool->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID;
}

void dispatch_encode_tasks(const std::vector<HlodEncodeTask> &p_tasks, int p_max_threads, std::vector<uint8_t> &r_ok) {
	const int count = static_cast<int>(p_tasks.size());
	r_ok.assign(static_cast<size_t>(count), 0);
	if (count <= 0) {
		return;
	}
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (should_run_serial(pool, count, p_max_threads)) {
		for (int i = 0; i < count; i++) {
			run_encode_task(p_tasks[i], r_ok[i]);
		}
		return;
	}
	const int cap = std::max(1, std::min(count, pool->get_thread_count()));
	const int tasks = p_max_threads > 0 ? std::clamp(p_max_threads, 1, cap) : cap;
	HlodDispatchState state{ &p_tasks, &r_ok };
	const WorkerThreadPool::GroupID gid = pool->add_native_group_task(
			&hlod_pack_worker,
			&state,
			count,
			tasks,
			true,
			SNAME("GardenBaker::bake_hlod_layers_v1"));
	pool->wait_for_group_task_completion(gid);
}

bool copy_layer_outputs(const HlodLayerOutput &p_out, Dictionary &r_dict) {
	PackedByteArray data;
	PackedInt32Array dims;
	PackedInt64Array offsets;
	PackedInt64Array sizes;
	if (data.resize(p_out.data.size()) != OK || dims.resize(p_out.mip_dims.size()) != OK ||
			offsets.resize(p_out.mip_offsets.size()) != OK || sizes.resize(p_out.mip_sizes.size()) != OK) {
		return false;
	}
	if (!p_out.data.is_empty()) {
		std::memcpy(data.ptrw(), p_out.data.ptr(), static_cast<size_t>(p_out.data.size()));
	}
	if (!p_out.mip_dims.is_empty()) {
		std::memcpy(dims.ptrw(), p_out.mip_dims.ptr(), static_cast<size_t>(p_out.mip_dims.size()) * sizeof(int32_t));
	}
	if (!p_out.mip_offsets.is_empty()) {
		std::memcpy(offsets.ptrw(), p_out.mip_offsets.ptr(), static_cast<size_t>(p_out.mip_offsets.size()) * sizeof(int64_t));
		std::memcpy(sizes.ptrw(), p_out.mip_sizes.ptr(), static_cast<size_t>(p_out.mip_sizes.size()) * sizeof(int64_t));
	}
	r_dict["data"] = data;
	r_dict["mip_dims"] = dims;
	r_dict["mip_offsets"] = offsets;
	r_dict["mip_sizes"] = sizes;
	return true;
}

Dictionary layer_result_to_dict(const HlodLayerOutput &p_out) {
	Dictionary d;
	d["ok"] = p_out.ok;
	d["error"] = p_out.error;
	d["width"] = p_out.width;
	d["height"] = p_out.height;
	d["format"] = int(p_out.format);
	d["mip_count"] = p_out.mip_sizes.size();
	d["block_count"] = p_out.block_count;
	d["byte_size"] = int64_t(p_out.data.size());
	d["data"] = PackedByteArray();
	d["mip_dims"] = PackedInt32Array();
	d["mip_offsets"] = PackedInt64Array();
	d["mip_sizes"] = PackedInt64Array();
	if (p_out.ok && !copy_layer_outputs(p_out, d)) {
		d["ok"] = false;
		d["error"] = "Out of memory building output arrays.";
	}
	return d;
}

Dictionary make_top_error(const String &p_msg) {
	Dictionary res;
	res["ok"] = false;
	res["error"] = p_msg;
	res["layers"] = Array();
	return res;
}

int compute_strip_limit(int p_max_threads) {
	if (p_max_threads == 1) {
		return 1;
	}
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	const int threads = pool ? std::max(1, pool->get_thread_count()) : 1;
	const int effective = p_max_threads > 0 ? std::min(p_max_threads, threads) : threads;
	return std::max(1, effective * 2);
}

void finalize_task_statuses(const std::vector<HlodEncodeTask> &p_tasks, const std::vector<uint8_t> &p_ok, std::vector<HlodLayerWork> &r_works) {
	for (size_t i = 0; i < p_tasks.size(); i++) {
		if (!p_ok[i]) {
			fail_layer(r_works[p_tasks[i].layer_idx], "Encoded strip byte size mismatch or allocation failure.");
		}
	}
}

void prepare_layer_works(const Array &p_specs, std::vector<HlodLayerWork> &r_works) {
	const int count = p_specs.size();
	r_works.resize(static_cast<size_t>(count));
	for (int i = 0; i < count; i++) {
		if (!parse_layer_spec(p_specs[i], r_works[i]) || !allocate_layer_output(r_works[i])) {
			continue;
		}
		r_works[i].out.ok = true;
	}
}

bool build_gpu_encode_job(const HlodLayerWork &p_work, int p_job_id, BakeJob &r_job) {
	int64_t total_rgba_bytes = 0;
	for (size_t m = 0; m < p_work.rgba_levels.size(); m++) {
		total_rgba_bytes += p_work.rgba_levels[m].size();
	}
	if (total_rgba_bytes <= 0 || total_rgba_bytes > INT32_MAX) {
		return false;
	}
	Vector<uint8_t> chain;
	if (chain.resize(static_cast<int>(total_rgba_bytes)) != OK) {
		return false;
	}
	uint8_t *dst = chain.ptrw();
	int64_t offset = 0;
	for (size_t m = 0; m < p_work.rgba_levels.size(); m++) {
		const int64_t sz = p_work.rgba_levels[m].size();
		if (sz > 0) {
			std::memcpy(dst + offset, p_work.rgba_levels[m].ptr(), static_cast<size_t>(sz));
			offset += sz;
		}
	}
	r_job.job_id = p_job_id;
	r_job.kind = JOB_ENCODE_RGBA8_MIPS;
	r_job.encode_mips.rgba8_mip_chain = std::move(chain);
	r_job.encode_mips.width = p_work.width;
	r_job.encode_mips.height = p_work.height;
	r_job.encode_mips.mip_count = static_cast<int>(p_work.rgba_levels.size());
	r_job.encode_mips.format = p_work.format;
	r_job.encode_mips.rdo_lambda = p_work.rdo_lambda;
	return true;
}

int dispatch_gpu_layers(
		IBakerBackend *p_backend,
		std::vector<HlodLayerWork> &r_works,
		std::vector<uint8_t> &r_encoded) {
	r_encoded.assign(r_works.size(), 0);
	if (p_backend == nullptr || !p_backend->is_gpu_backend()) {
		return 0;
	}
	Vector<BakeJob> jobs;
	std::vector<int> job_layers;
	for (size_t i = 0; i < r_works.size(); i++) {
		if (!r_works[i].out.ok || !is_block_format(r_works[i].format)) {
			continue;
		}
		BakeJob job;
		if (!build_gpu_encode_job(r_works[i], static_cast<int>(i), job)) {
			continue;
		}
		jobs.push_back(std::move(job));
		job_layers.push_back(static_cast<int>(i));
	}
	if (jobs.is_empty()) {
		return 0;
	}
	Vector<BakeJobResult> results;
	if (p_backend->execute_batch(jobs, results) != OK || results.size() != jobs.size()) {
		return 0;
	}
	int encoded_count = 0;
	for (int j = 0; j < results.size(); j++) {
		const int idx = job_layers[static_cast<size_t>(j)];
		const BakeJobResult &res = results[j];
		if (res.status != OK || res.data.size() != r_works[idx].out.data.size()) {
			continue;
		}
		if (!res.data.is_empty()) {
			std::memcpy(r_works[idx].out.data.ptrw(), res.data.ptr(), static_cast<size_t>(res.data.size()));
		}
		r_encoded[static_cast<size_t>(idx)] = 1;
		encoded_count++;
	}
	return encoded_count;
}

void append_cpu_fallback_tasks(
		std::vector<HlodLayerWork> &r_works,
		const std::vector<uint8_t> &p_encoded,
		int p_strip_limit,
		std::vector<HlodEncodeTask> &r_tasks) {
	for (size_t i = 0; i < r_works.size(); i++) {
		if (!r_works[i].out.ok || p_encoded[i]) {
			continue;
		}
		for (size_t m = 0; m < r_works[i].rgba_levels.size(); m++) {
			append_level_tasks(static_cast<int>(i), r_works[i], static_cast<int>(m), p_strip_limit, r_tasks);
		}
	}
}

Dictionary collect_batch_result(const std::vector<HlodLayerWork> &p_works, bool p_used_gpu) {
	Array out_layers;
	out_layers.resize(static_cast<int>(p_works.size()));
	bool all_ok = true;
	for (size_t i = 0; i < p_works.size(); i++) {
		const Dictionary entry = layer_result_to_dict(p_works[i].out);
		all_ok = all_ok && bool(entry["ok"]);
		out_layers[static_cast<int>(i)] = entry;
	}
	Dictionary res;
	res["ok"] = all_ok;
	res["error"] = all_ok ? String() : String("One or more HLOD layers failed.");
	res["backend"] = p_used_gpu ? String("vulkan_compute") : String("cpu");
	res["layers"] = out_layers;
	return res;
}

} // namespace

Dictionary bake_hlod_layers_v1(const Dictionary &p_spec, IBakerBackend *p_backend) {
	if (!p_spec.has("layers") || p_spec["layers"].get_type() != Variant::ARRAY) {
		return make_top_error("Spec must contain a 'layers' Array.");
	}
	const int max_threads = int(p_spec.get("max_threads", 0));
	if (max_threads < 0) {
		return make_top_error("max_threads must be >= 0.");
	}
	const bool use_gpu = bool(p_spec.get("use_gpu", true));
	std::vector<HlodLayerWork> works;
	prepare_layer_works(p_spec["layers"], works);
	std::vector<uint8_t> encoded;
	const int gpu_encoded = use_gpu ? dispatch_gpu_layers(p_backend, works, encoded) : 0;
	if (!use_gpu) {
		encoded.assign(works.size(), 0);
	}
	std::vector<HlodEncodeTask> tasks;
	append_cpu_fallback_tasks(works, encoded, compute_strip_limit(max_threads), tasks);
	std::vector<uint8_t> task_ok;
	dispatch_encode_tasks(tasks, max_threads, task_ok);
	finalize_task_statuses(tasks, task_ok, works);
	return collect_batch_result(works, gpu_encoded > 0);
}

} // namespace GardenBaker
