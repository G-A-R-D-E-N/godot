/**************************************************************************/
/*  baker_dds_batch.cpp                                                   */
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

#include "baker_dds_batch.h"

#include "GardenCore/gpak/gpak_stex_packer.h"
#include "core/io/image.h"
#include "core/object/worker_thread_pool.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace GardenBaker {

namespace {

struct DdsBatchItem {
	PackedByteArray dds_bytes;
	String virtual_path;
	bool srgb = false;
	int max_dim = 0;
	uint32_t streaming_min = 0;
	uint32_t streaming_max = 0;
	int zstd_level = 3;
	bool need_thumbnail = true;

	bool ok = false;
	String error;
	int width = 0;
	int height = 0;
	int godot_format = -1;
	int block_bytes = 0;
	int mip_count = 0;
	bool rebuilt_linear_mips = false;
	GiThumbnailOut thumb;

	std::vector<uint8_t> block_chain;
	uint64_t mip0_bytes = 0;
	int baker_job_index = -1;
	bool is_partial_rebuild = false;
	BakeJob baker_job;
	PackedByteArray stex_bytes;
};

int compute_size_cap_skip(const ParsedDdsHeader &p_hdr, int p_max_dim) {
	if (p_max_dim <= 0) {
		return 0;
	}
	int skip = 0;
	int w = p_hdr.orig_width;
	int h = p_hdr.orig_height;
	while (skip + 1 < p_hdr.stored_mips && std::max(w, h) > p_max_dim) {
		w = std::max(1, w >> 1);
		h = std::max(1, h >> 1);
		skip++;
	}
	return skip;
}

void expand_luminance_to_rgba8(DdsBatchItem &r_item) {
	std::vector<uint8_t> rgba(r_item.block_chain.size() * 4, 255);
	for (size_t i = 0; i < r_item.block_chain.size(); i++) {
		std::memset(rgba.data() + i * 4, r_item.block_chain[i], 3);
	}
	r_item.block_chain.swap(rgba);
	r_item.godot_format = Image::FORMAT_RGBA8;
	r_item.block_bytes = 4;
	r_item.mip0_bytes *= 4;
}

bool load_and_slice_dds_chain(DdsBatchItem &r_item, bool &r_use_mips) {
	if (r_item.dds_bytes.is_empty()) {
		r_item.error = "missing dds_bytes";
		return false;
	}
	const uint8_t *raw_ptr = r_item.dds_bytes.ptr();
	const size_t raw_len = static_cast<size_t>(r_item.dds_bytes.size());

	ParsedDdsHeader hdr;
	if (!parse_dds_header(raw_ptr, raw_len, hdr)) {
		r_item.error = "unsupported or invalid DDS header";
		return false;
	}

	const int skip = compute_size_cap_skip(hdr, r_item.max_dim);
	const int top_w = std::max(1, hdr.orig_width >> skip);
	const int top_h = std::max(1, hdr.orig_height >> skip);
	const int levels = hdr.stored_mips - skip;
	if (top_w < 4 || top_h < 4 || (top_w & 3) != 0 || (top_h & 3) != 0) {
		r_item.error = "unsupported non-4x4-aligned DDS dimensions";
		return false;
	}

	const uint64_t start = static_cast<uint64_t>(hdr.data_offset) + dds_block_chain_bytes(hdr.orig_width, hdr.orig_height, 0, skip, hdr.block_bytes);
	if (start >= raw_len) {
		r_item.error = "DDS data offset past EOF";
		return false;
	}
	const uint64_t avail = raw_len - start;
	const uint64_t full_bytes = dds_block_chain_bytes(hdr.orig_width, hdr.orig_height, skip, levels, hdr.block_bytes);
	const uint64_t mip0_bytes = dds_block_level_bytes(top_w, top_h, hdr.block_bytes);
	r_use_mips = hdr.full_chain && levels > 1 && avail >= full_bytes;
	const uint64_t needed = r_use_mips ? full_bytes : mip0_bytes;
	if (avail < needed) {
		r_item.error = "DDS block payload truncated";
		return false;
	}

	r_item.width = top_w;
	r_item.height = top_h;
	r_item.godot_format = hdr.godot_format;
	r_item.block_bytes = hdr.block_bytes;
	r_item.mip_count = r_use_mips ? levels : 1;
	r_item.mip0_bytes = mip0_bytes;
	r_item.block_chain.assign(raw_ptr + start, raw_ptr + start + needed);
	if (hdr.signed_rgtc) {
		fix_signed_rgtc_inplace(r_item.block_chain.data(), r_item.block_chain.size(), hdr.godot_format);
	}
	if (hdr.swap_rb) {
		swap_rb_inplace(r_item.block_chain.data(), r_item.block_chain.size());
	}
	if (hdr.grey) {
		expand_luminance_to_rgba8(r_item);
	}
	return true;
}

void prepare_srgb_linear_mip_job(DdsBatchItem &r_item, BakeFormat p_bake_fmt) {
	uint64_t total_rgba_bytes = 0;
	for (int k = 0; k < r_item.mip_count; k++) {
		const int mw = std::max(1, r_item.width >> k);
		const int mh = std::max(1, r_item.height >> k);
		total_rgba_bytes += static_cast<uint64_t>(mw) * static_cast<uint64_t>(mh) * 4ULL;
	}
	Vector<uint8_t> rgba_chain;
	if (rgba_chain.resize(static_cast<int64_t>(total_rgba_bytes)) != OK) {
		return;
	}
	uint8_t *dst = rgba_chain.ptrw();
	uint64_t src_off = 0;
	uint64_t dst_off = 0;
	for (int k = 0; k < r_item.mip_count; k++) {
		const int mw = std::max(1, r_item.width >> k);
		const int mh = std::max(1, r_item.height >> k);
		const uint64_t lvl_blk = dds_block_level_bytes(mw, mh, r_item.block_bytes);
		std::vector<uint8_t> lvl_rgba;
		bool lvl_alpha = false;
		const BcDecodeRequest dec_req{ r_item.godot_format, r_item.block_chain.data() + src_off, static_cast<size_t>(lvl_blk), mw, mh, false };
		if (!decode_bc_level_to_rgba8(dec_req, lvl_rgba, &lvl_alpha)) {
			return;
		}
		if (r_item.godot_format == Image::FORMAT_DXT1 && lvl_alpha) {
			return;
		}
		std::memcpy(dst + dst_off, lvl_rgba.data(), lvl_rgba.size());
		src_off += lvl_blk;
		dst_off += lvl_rgba.size();
	}
	r_item.baker_job.kind = JOB_LINEAR_MIPS_TAIL;
	r_item.baker_job.linear_mips.rgba8_mip_chain = rgba_chain;
	r_item.baker_job.linear_mips.width = r_item.width;
	r_item.baker_job.linear_mips.height = r_item.height;
	r_item.baker_job.linear_mips.mip_count = r_item.mip_count;
	r_item.baker_job.linear_mips.format = p_bake_fmt;
	r_item.baker_job.linear_mips.skip_top_level_encode = true;
}

bool setup_partial_mip_rebuild(DdsBatchItem &r_item, BakeFormat p_bake_fmt) {
	std::vector<uint8_t> mip0_rgba;
	bool has_alpha = false;
	const BcDecodeRequest dec_req{ r_item.godot_format, r_item.block_chain.data(), static_cast<size_t>(r_item.mip0_bytes), r_item.width, r_item.height, false };
	if (!decode_bc_level_to_rgba8(dec_req, mip0_rgba, &has_alpha)) {
		r_item.error = "failed to decode partial DDS mip 0";
		return false;
	}
	if (r_item.godot_format == Image::FORMAT_DXT1 && has_alpha) {
		r_item.godot_format = Image::FORMAT_DXT5;
		r_item.block_bytes = 16;
		p_bake_fmt = FORMAT_BC3;
	}
	if (r_item.godot_format == Image::FORMAT_R8) {
		r_item.godot_format = Image::FORMAT_RGTC_R;
		r_item.block_bytes = 8;
	}
	Vector<uint8_t> src_buf;
	if (src_buf.resize(static_cast<int64_t>(mip0_rgba.size())) != OK) {
		r_item.error = "out of memory decoding partial DDS mip 0";
		return false;
	}
	std::memcpy(src_buf.ptrw(), mip0_rgba.data(), mip0_rgba.size());
	r_item.is_partial_rebuild = true;
	r_item.baker_job.kind = JOB_PACK_TEXTURE;
	r_item.baker_job.pack.out_width = r_item.width;
	r_item.baker_job.pack.out_height = r_item.height;
	r_item.baker_job.pack.format = p_bake_fmt;
	r_item.baker_job.pack.mip_flags = r_item.srgb ? MIP_FLAG_SRGB : MIP_FLAG_NONE;
	r_item.baker_job.pack.channel_sources.push_back(src_buf);
	for (int c = 0; c < 4; c++) {
		r_item.baker_job.pack.channels[c] = { 0, r_item.width, r_item.height, SRC_FMT_RGBA8, c, 0 };
	}
	return true;
}

void prepare_single_dds_item(DdsBatchItem &r_item) {
	bool use_mips = false;
	if (!load_and_slice_dds_chain(r_item, use_mips)) {
		return;
	}
	BakeFormat bake_fmt = FORMAT_BC7;
	const bool can_bake = bake_format_for_godot(r_item.godot_format, bake_fmt);
	if (!use_mips) {
		if (!can_bake) {
			r_item.error = "partial DDS mip chain requires fallback rebuild";
			return;
		}
		r_item.ok = setup_partial_mip_rebuild(r_item, bake_fmt);
		return;
	}
	if (r_item.srgb && can_bake && r_item.godot_format != Image::FORMAT_R8 && (r_item.width >= 2 || r_item.height >= 2)) {
		prepare_srgb_linear_mip_job(r_item, bake_fmt);
	}
	r_item.ok = true;
}

void pack_single_dds_item(DdsBatchItem &r_item, const Vector<BakeJobResult> &p_bake_results) {
	if (!r_item.ok) {
		return;
	}
	if (r_item.baker_job_index >= 0) {
		const BakeJobResult &res = p_bake_results[r_item.baker_job_index];
		if (res.status == OK && !res.data.is_empty()) {
			if (r_item.is_partial_rebuild) {
				r_item.block_chain.assign(res.data.ptr(), res.data.ptr() + res.data.size());
				r_item.mip_count = res.mip_count;
				r_item.rebuilt_linear_mips = r_item.srgb;
			} else if (static_cast<size_t>(res.data.size()) == r_item.block_chain.size() && r_item.mip0_bytes > 0 && r_item.mip0_bytes < r_item.block_chain.size()) {
				std::memcpy(
						r_item.block_chain.data() + r_item.mip0_bytes,
						res.data.ptr() + r_item.mip0_bytes,
						r_item.block_chain.size() - static_cast<size_t>(r_item.mip0_bytes));
				r_item.rebuilt_linear_mips = true;
			}
		} else if (r_item.is_partial_rebuild) {
			r_item.ok = false;
			r_item.error = "partial DDS mip rebuild failed";
			return;
		}
	}

	if (r_item.need_thumbnail) {
		// Signed RGTC endpoints were already normalized to unsigned in load_and_slice_dds_chain.
		const GiThumbnailRequest treq{
			r_item.godot_format,
			r_item.block_chain.data(),
			r_item.block_chain.size(),
			r_item.width,
			r_item.height,
			r_item.mip_count,
			r_item.block_bytes,
			false,
		};
		extract_gi_thumbnail(treq, r_item.thumb);
	}

	const GpakStexPackRequest preq{
		r_item.godot_format,
		r_item.width,
		r_item.height,
		r_item.block_chain.data(),
		static_cast<uint64_t>(r_item.block_chain.size()),
		r_item.streaming_min,
		r_item.streaming_max,
		r_item.zstd_level,
	};
	std::vector<uint8_t> stex_buf;
	if (gpak_pack_stex_v2(preq, stex_buf) != OK) {
		r_item.ok = false;
		r_item.error = "GSTF v2 packing failed";
		return;
	}
	if (r_item.stex_bytes.resize(static_cast<int64_t>(stex_buf.size())) != OK) {
		r_item.ok = false;
		r_item.error = "out of memory allocating STEX buffer";
		return;
	}
	std::memcpy(r_item.stex_bytes.ptrw(), stex_buf.data(), stex_buf.size());
}

struct PrepContext {
	DdsBatchItem *items = nullptr;
};

void prep_item_cb(void *p_ud, uint32_t p_idx) {
	prepare_single_dds_item(static_cast<PrepContext *>(p_ud)->items[p_idx]);
}

struct PackContext {
	DdsBatchItem *items = nullptr;
	const Vector<BakeJobResult> *results = nullptr;
};

void pack_item_cb(void *p_ud, uint32_t p_idx) {
	PackContext *ctx = static_cast<PackContext *>(p_ud);
	pack_single_dds_item(ctx->items[p_idx], *ctx->results);
}

bool can_use_worker_pool(int p_count) {
	if (p_count <= 1) {
		return false;
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (wtp == nullptr || wtp->get_thread_count() <= 1) {
		return false;
	}
	return wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

void parse_dds_batch_specs(const Array &p_specs, std::vector<DdsBatchItem> &r_items) {
	const int count = p_specs.size();
	r_items.resize(static_cast<size_t>(count));
	for (int i = 0; i < count; i++) {
		const Dictionary spec = p_specs[i];
		DdsBatchItem &it = r_items[static_cast<size_t>(i)];
		it.dds_bytes = PackedByteArray(spec.get("dds_bytes", PackedByteArray()));
		it.virtual_path = String(spec.get("virtual_path", String()));
		it.srgb = bool(spec.get("srgb", false));
		it.max_dim = int(spec.get("max_dim", 0));
		it.streaming_min = static_cast<uint32_t>(std::max<int64_t>(0, int64_t(spec.get("streaming_min", 0))));
		it.streaming_max = static_cast<uint32_t>(std::max<int64_t>(0, int64_t(spec.get("streaming_max", 0))));
		it.zstd_level = int(spec.get("zstd_level", 3));
		it.need_thumbnail = bool(spec.get("need_thumbnail", true));
	}
}

void run_dds_prep_phase(std::vector<DdsBatchItem> &r_items) {
	const int count = static_cast<int>(r_items.size());
	if (can_use_worker_pool(count)) {
		PrepContext prep_ctx{ r_items.data() };
		WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&prep_item_cb, &prep_ctx, count, -1, true, "GardenDdsPrep");
		wtp->wait_for_group_task_completion(gid);
		return;
	}
	for (int i = 0; i < count; i++) {
		prepare_single_dds_item(r_items[static_cast<size_t>(i)]);
	}
}

void run_dds_bake_wave(IBakerBackend *p_backend, std::vector<DdsBatchItem> &r_items, Vector<BakeJobResult> &r_results) {
	Vector<BakeJob> bake_jobs;
	for (DdsBatchItem &it : r_items) {
		if (!it.ok) {
			continue;
		}
		const bool is_lin = (it.baker_job.kind == JOB_LINEAR_MIPS_TAIL && !it.baker_job.linear_mips.rgba8_mip_chain.is_empty());
		const bool is_pack = (it.baker_job.kind == JOB_PACK_TEXTURE && !it.baker_job.pack.channel_sources.is_empty());
		if (is_lin || is_pack) {
			it.baker_job.job_id = static_cast<int32_t>(bake_jobs.size());
			it.baker_job_index = static_cast<int>(bake_jobs.size());
			bake_jobs.push_back(it.baker_job);
		}
	}
	if (!bake_jobs.is_empty() && p_backend != nullptr) {
		p_backend->execute_batch(bake_jobs, r_results);
	}
}

void run_dds_pack_phase(std::vector<DdsBatchItem> &r_items, const Vector<BakeJobResult> &p_bake_results) {
	const int count = static_cast<int>(r_items.size());
	if (can_use_worker_pool(count)) {
		PackContext pack_ctx{ r_items.data(), &p_bake_results };
		WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&pack_item_cb, &pack_ctx, count, -1, true, "GardenDdsStexPack");
		wtp->wait_for_group_task_completion(gid);
		return;
	}
	for (int i = 0; i < count; i++) {
		pack_single_dds_item(r_items[static_cast<size_t>(i)], p_bake_results);
	}
}

Dictionary build_dds_item_result(DdsBatchItem &r_item, GpakWriter *p_writer, uint64_t p_expected_session_id) {
	if (r_item.ok && p_writer != nullptr) {
		if (r_item.virtual_path.is_empty()) {
			r_item.ok = false;
			r_item.error = "empty virtual_path with GpakWriter";
		} else {
			const Error add_err = p_writer->add_bytes_for_session(r_item.virtual_path, r_item.stex_bytes, GpakWriter::COMPRESSION_RAW, p_expected_session_id);
			if (add_err != OK) {
				r_item.ok = false;
				r_item.error = vformat("gpak add_bytes failed (%d)", static_cast<int>(add_err));
			}
		}
		r_item.stex_bytes.clear();
	}
	Dictionary d;
	d["ok"] = r_item.ok;
	d["error"] = r_item.error;
	d["width"] = r_item.width;
	d["height"] = r_item.height;
	d["godot_format"] = r_item.godot_format;
	d["rebuilt_linear_mips"] = r_item.rebuilt_linear_mips;
	d["thumb_width"] = r_item.thumb.width;
	d["thumb_height"] = r_item.thumb.height;
	d["thumb_rgba8"] = r_item.thumb.rgba8;
	if (p_writer == nullptr) {
		d["stex_bytes"] = r_item.stex_bytes;
	}
	return d;
}

} // namespace

Array execute_dds_stex_batch(
		IBakerBackend *p_backend,
		const Array &p_specs,
		const Ref<GpakWriter> &p_writer) {
	const int count = p_specs.size();
	Array out;
	if (count == 0) {
		return out;
	}

	const uint64_t expected_session_id = p_writer.is_valid() ? p_writer->get_session_id() : 0;

	std::vector<DdsBatchItem> items;
	parse_dds_batch_specs(p_specs, items);
	run_dds_prep_phase(items);

	Vector<BakeJobResult> bake_results;
	run_dds_bake_wave(p_backend, items, bake_results);
	run_dds_pack_phase(items, bake_results);

	GpakWriter *writer_ptr = p_writer.is_valid() ? p_writer.ptr() : nullptr;
	out.resize(count);
	for (int i = 0; i < count; i++) {
		out[i] = build_dds_item_result(items[static_cast<size_t>(i)], writer_ptr, expected_session_id);
	}
	return out;
}

} // namespace GardenBaker
