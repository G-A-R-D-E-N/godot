/**************************************************************************/
/*  baker_gpak_writer.cpp                                                 */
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

#include "baker_gpak_writer.h"

#include "baker_gpak_writer_internal.h"
#include "core/crypto/crypto_core.h"
#include "core/object/worker_thread_pool.h"

#include <zstd.h>

#include <unordered_set>

namespace GardenBaker {

namespace {

using GpakBatchInternal::ByteSink;
using GpakBatchInternal::PackInputItem;
using GpakBatchInternal::PackLayout;
using GpakBatchInternal::PackOptions;
using GpakBatchInternal::PackStats;
using GpakBatchInternal::PreparedItem;

struct PackWorkerContext {
	const PackInputItem *inputs = nullptr;
	PreparedItem *outputs = nullptr;
	int zstd_level = 3;
};

struct MemorySink : ByteSink {
	PackedByteArray buffer;
	uint64_t cursor = 0;
	Error err = OK;

	bool write_bytes(const uint8_t *p_data, uint64_t p_size) override {
		if (p_size == 0) {
			return true;
		}
		if (p_size > static_cast<uint64_t>(buffer.size()) - cursor) {
			err = ERR_OUT_OF_MEMORY;
			return false;
		}
		memcpy(buffer.ptrw() + cursor, p_data, static_cast<size_t>(p_size));
		cursor += p_size;
		return true;
	}

	Error get_error() const override { return err; }
};

Dictionary make_error_result(Error p_err, const String &p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = static_cast<int>(p_err);
	out["error_message"] = p_msg;
	out["entry_count"] = static_cast<int64_t>(0);
	out["blob_count"] = static_cast<int64_t>(0);
	out["dedup_bytes_saved"] = static_cast<int64_t>(0);
	out["uncompressed_bytes"] = static_cast<int64_t>(0);
	out["compressed_bytes"] = static_cast<int64_t>(0);
	out["archive_bytes"] = static_cast<int64_t>(0);
	out["thread_count_used"] = 0;
	return out;
}

Dictionary make_ok_result(const PackStats &p_stats, const String &p_output_path, const PackedByteArray &p_bytes) {
	Dictionary out;
	out["ok"] = true;
	out["error"] = static_cast<int>(OK);
	out["error_message"] = String();
	if (p_output_path.is_empty()) {
		out["bytes"] = p_bytes;
	} else {
		out["output_path"] = p_output_path;
	}
	out["entry_count"] = static_cast<int64_t>(p_stats.entry_count);
	out["blob_count"] = static_cast<int64_t>(p_stats.blob_count);
	out["dedup_bytes_saved"] = static_cast<int64_t>(p_stats.dedup_bytes_saved);
	out["uncompressed_bytes"] = static_cast<int64_t>(p_stats.uncompressed_bytes);
	out["compressed_bytes"] = static_cast<int64_t>(p_stats.compressed_bytes);
	out["archive_bytes"] = static_cast<int64_t>(p_stats.archive_bytes);
	out["thread_count_used"] = p_stats.thread_count_used;
	return out;
}

Error parse_options(const Dictionary &p_options, PackOptions &r_opt, String &r_err) {
	const CharString prefix_utf8 = String(p_options.get("mount_prefix", String())).utf8();
	const uint64_t prefix_len = static_cast<uint64_t>(prefix_utf8.length());
	const auto *prefix_ptr = reinterpret_cast<const uint8_t *>(prefix_utf8.get_data());
	if (prefix_len > UINT32_MAX || (prefix_len > 0 && !gpak_is_valid_utf8_no_nul(prefix_ptr, static_cast<size_t>(prefix_len)))) {
		r_err = "Invalid mount_prefix option";
		return ERR_INVALID_PARAMETER;
	}
	const int zstd_level = int(p_options.get("zstd_level", 3));
	if (zstd_level < ZSTD_minCLevel() || zstd_level > ZSTD_maxCLevel()) {
		r_err = "zstd_level out of supported range";
		return ERR_INVALID_PARAMETER;
	}
	const int max_threads = int(p_options.get("max_threads", 0));
	if (max_threads < 0) {
		r_err = "max_threads must be >= 0";
		return ERR_INVALID_PARAMETER;
	}
	r_opt.mount_prefix_utf8.assign(prefix_utf8.get_data(), static_cast<size_t>(prefix_len));
	r_opt.is_delta = bool(p_options.get("is_delta", false));
	r_opt.zstd_level = zstd_level;
	r_opt.max_threads = max_threads;
	return OK;
}

Error parse_compress_flag(const Dictionary &p_dict, bool &r_compress, String &r_err) {
	r_compress = true;
	if (!p_dict.has("compress")) {
		return OK;
	}
	const Variant cval = p_dict["compress"];
	if (cval.get_type() != Variant::BOOL) {
		r_err = "Entry 'compress' must be bool";
		return ERR_INVALID_PARAMETER;
	}
	r_compress = bool(cval);
	return OK;
}

Error parse_single_entry(const Variant &p_raw, PackInputItem &r_item, String &r_err) {
	if (p_raw.get_type() != Variant::DICTIONARY) {
		r_err = "Entry must be a Dictionary";
		return ERR_INVALID_PARAMETER;
	}
	const Dictionary dict = p_raw;
	if (!dict.has("path") || dict["path"].get_type() != Variant::STRING) {
		r_err = "Entry missing String 'path'";
		return ERR_INVALID_PARAMETER;
	}
	if (!dict.has("bytes") || dict["bytes"].get_type() != Variant::PACKED_BYTE_ARRAY) {
		r_err = "Entry missing PackedByteArray 'bytes'";
		return ERR_INVALID_PARAMETER;
	}
	const CharString path_utf8 = String(dict["path"]).utf8();
	const auto *path_ptr = reinterpret_cast<const uint8_t *>(path_utf8.get_data());
	const size_t path_len = static_cast<size_t>(path_utf8.length());
	if (!gpak_validate_virtual_path_utf8(path_ptr, path_len)) {
		r_err = "Invalid virtual path";
		return ERR_INVALID_PARAMETER;
	}
	r_item.path_utf8.assign(path_utf8.get_data(), path_len);
	r_item.raw_bytes = PackedByteArray(dict["bytes"]);
	return parse_compress_flag(dict, r_item.compress, r_err);
}

Error parse_entries(const Array &p_entries, std::vector<PackInputItem> &r_items, String &r_err) {
	const int64_t count = p_entries.size();
	r_items.clear();
	r_items.reserve(static_cast<size_t>(count));
	std::unordered_set<std::string> seen_paths;
	seen_paths.reserve(static_cast<size_t>(count));
	for (int64_t i = 0; i < count; i++) {
		PackInputItem item;
		const Error err = parse_single_entry(p_entries[i], item, r_err);
		if (err != OK) {
			return err;
		}
		if (!seen_paths.insert(item.path_utf8).second) {
			r_err = vformat("Duplicate virtual path at index %d", i);
			return ERR_ALREADY_EXISTS;
		}
		r_items.push_back(std::move(item));
	}
	return OK;
}

bool try_zstd_compress(const uint8_t *p_src, size_t p_size, int p_level, std::vector<uint8_t> &r_dst) {
	thread_local struct TlsZstdCtx {
		ZSTD_CCtx *cctx = nullptr;
		~TlsZstdCtx() {
			if (cctx != nullptr) {
				ZSTD_freeCCtx(cctx);
			}
		}
	} tls;
	if (tls.cctx == nullptr) {
		tls.cctx = ZSTD_createCCtx();
	}
	const size_t bound = ZSTD_compressBound(p_size);
	if (tls.cctx == nullptr || ZSTD_isError(bound)) {
		return false;
	}
	r_dst.resize(bound);
	const size_t csize = ZSTD_compressCCtx(tls.cctx, r_dst.data(), bound, p_src, p_size, p_level);
	if (ZSTD_isError(csize) || csize >= p_size) {
		r_dst.clear();
		return false;
	}
	r_dst.resize(csize);
	return true;
}

void prepare_single_item(const PackInputItem &p_in, int p_zstd_level, PreparedItem &r_out) {
	const auto *path_ptr = reinterpret_cast<const uint8_t *>(p_in.path_utf8.data());
	r_out.path_hash = gpak_fnv1a_64(path_ptr, p_in.path_utf8.size());
	const uint64_t raw_size = static_cast<uint64_t>(p_in.raw_bytes.size());
	const uint8_t *raw_ptr = (raw_size > 0) ? p_in.raw_bytes.ptr() : nullptr;
	r_out.uncompressed_size = raw_size;

	CryptoCore::SHA256Context sha;
	if (sha.start() != OK || (raw_size > 0 && sha.update(raw_ptr, static_cast<size_t>(raw_size)) != OK) || sha.finish(r_out.sha256) != OK) {
		r_out.status = FAILED;
		r_out.error = "SHA-256 failed";
		return;
	}
	if (raw_size == 0) {
		r_out.codec = GPAK_CODEC_RAW;
		r_out.payload_crc32 = 0;
		return;
	}
	if (p_in.compress && raw_size >= GPAK_ZSTD_MIN_COMPRESS_SIZE &&
			try_zstd_compress(raw_ptr, static_cast<size_t>(raw_size), p_zstd_level, r_out.compressed_bytes)) {
		r_out.codec = GPAK_CODEC_ZSTD;
		r_out.payload_crc32 = gpak_crc32(r_out.compressed_bytes.data(), r_out.compressed_bytes.size());
		return;
	}
	r_out.codec = GPAK_CODEC_RAW;
	r_out.payload_crc32 = gpak_crc32(raw_ptr, static_cast<size_t>(raw_size));
}

void prepare_worker_cb(void *p_userdata, uint32_t p_idx) {
	auto *ctx = static_cast<PackWorkerContext *>(p_userdata);
	prepare_single_item(ctx->inputs[p_idx], ctx->zstd_level, ctx->outputs[p_idx]);
}

bool can_use_worker_pool(size_t p_count, int p_max_threads) {
	if (p_count <= 1 || p_max_threads == 1) {
		return false;
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (wtp == nullptr || wtp->get_thread_count() <= 1) {
		return false;
	}
	return wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

Error run_prepare_phase(const std::vector<PackInputItem> &p_inputs, int p_zstd_level, int p_max_threads, std::vector<PreparedItem> &r_outputs, int &r_threads_used, String &r_err) {
	r_outputs.assign(p_inputs.size(), PreparedItem{});
	r_threads_used = 1;
	PackWorkerContext ctx{ p_inputs.data(), r_outputs.data(), p_zstd_level };
	if (can_use_worker_pool(p_inputs.size(), p_max_threads)) {
		WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
		const int pool_threads = wtp->get_thread_count();
		const int tasks = (p_max_threads > 0 && p_max_threads < pool_threads) ? p_max_threads : -1;
		r_threads_used = (tasks > 0) ? tasks : pool_threads;
		const WorkerThreadPool::GroupID gid = wtp->add_native_group_task(
				&prepare_worker_cb, &ctx, static_cast<int>(p_inputs.size()), tasks, true, "GardenGpakPack");
		wtp->wait_for_group_task_completion(gid);
	} else {
		for (uint32_t i = 0; i < static_cast<uint32_t>(p_inputs.size()); i++) {
			prepare_worker_cb(&ctx, i);
		}
	}
	for (const PreparedItem &item : r_outputs) {
		if (item.status != OK) {
			r_err = item.error;
			return item.status;
		}
	}
	return OK;
}

} // namespace

Dictionary execute_gpak_batch_v1(const Array &p_entries, const String &p_output_path, const Dictionary &p_options) {
	PackOptions options;
	String err_msg;
	Error err = parse_options(p_options, options, err_msg);
	if (err != OK) {
		return make_error_result(err, err_msg);
	}
	std::vector<PackInputItem> inputs;
	err = parse_entries(p_entries, inputs, err_msg);
	if (err != OK) {
		return make_error_result(err, err_msg);
	}
	std::vector<PreparedItem> prepared;
	int threads_used = 1;
	err = run_prepare_phase(inputs, options.zstd_level, options.max_threads, prepared, threads_used, err_msg);
	if (err != OK) {
		return make_error_result(err, err_msg);
	}
	PackLayout layout;
	err = GpakBatchInternal::build_layout(inputs, prepared, options, threads_used, layout);
	if (err != OK) {
		return make_error_result(err, "Archive layout overflow or invalid entry count");
	}
	if (!p_output_path.is_empty()) {
		err = GpakBatchInternal::write_archive_to_file_atomic(layout, p_output_path, err_msg);
		return (err == OK) ? make_ok_result(layout.stats, p_output_path, PackedByteArray()) : make_error_result(err, err_msg);
	}
	MemorySink sink;
	if (sink.buffer.resize(static_cast<int64_t>(layout.total_size)) != OK) {
		return make_error_result(ERR_OUT_OF_MEMORY, "Failed to allocate output archive buffer");
	}
	err = GpakBatchInternal::emit_archive(layout, sink);
	return (err == OK) ? make_ok_result(layout.stats, String(), sink.buffer) : make_error_result(err, "Failed to emit archive bytes");
}

} // namespace GardenBaker
