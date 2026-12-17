/**************************************************************************/
/*  baker_resource_batch.cpp                                              */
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

#include "baker_resource_batch.h"

#include "GardenCore/gpak/gpak_resource_saver.h"
#include "core/io/resource_saver.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace GardenBaker {

namespace {

static constexpr int RESOURCE_WAVE_SIZE = 256;
static constexpr uint32_t UNSUPPORTED_RES_SAVER_FLAGS =
		ResourceSaver::FLAG_BUNDLE_RESOURCES | ResourceSaver::FLAG_REPLACE_SUBRESOURCE_PATHS | ResourceSaver::FLAG_CHANGE_PATH;

bool can_use_worker_pool_res(int p_count) {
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

uint64_t now_ms_res() {
	return OS::get_singleton() ? OS::get_singleton()->get_ticks_msec() : 0ULL;
}

String normalize_effective_res_path(const String &p_mount_prefix, const String &p_virtual_path) {
	String base_prefix = p_mount_prefix;
	if (base_prefix.is_empty()) {
		base_prefix = "res://";
	} else if (!base_prefix.contains("://")) {
		base_prefix = "res://" + base_prefix.trim_prefix("/");
	}
	return base_prefix.ends_with("/") ? (base_prefix + p_virtual_path) : (base_prefix + "/" + p_virtual_path);
}

struct ResourceWaveItem {
	String virtual_path;
	Ref<Resource> resource;
	bool ok = false;
	uint64_t raw_bytes = 0;
	GpakWriter::PreparedBlob prepared;
	String error;
};

struct ResourceWaveContext {
	ResourceWaveItem *items = nullptr;
	String mount_prefix;
	GpakWriter::CompressionMode mode = GpakWriter::COMPRESSION_ZSTD;
	uint32_t saver_flags = 0;
	int zstd_level = 3;
};

void process_single_resource_item(const ResourceWaveContext &p_ctx, uint32_t p_idx) {
	ResourceWaveItem &it = p_ctx.items[p_idx];
	if (it.resource.is_null()) {
		it.error = "null resource";
		return;
	}
	const String ext = it.virtual_path.get_extension().to_lower();
	if (ext == "tres" || ext == "tscn") {
		it.error = "text resource extension unsupported in binary gpak batch";
		return;
	}
	const String eff_path = normalize_effective_res_path(p_ctx.mount_prefix, it.virtual_path);
	std::vector<uint8_t> serialized;
	const Error ser_err = gpak_serialize_resource_binary_to_memory(eff_path, it.resource, p_ctx.saver_flags, serialized);
	if (ser_err != OK) {
		it.error = vformat("serialize failed (%d)", static_cast<int>(ser_err));
		return;
	}
	it.raw_bytes = static_cast<uint64_t>(serialized.size());
	const Error prep_err = GpakWriter::prepare_blob_bytes(it.virtual_path, std::move(serialized), p_ctx.mode, p_ctx.zstd_level, it.prepared);
	if (prep_err != OK) {
		it.error = vformat("gpak prepare failed (%d)", static_cast<int>(prep_err));
		return;
	}
	it.ok = true;
}

void resource_wave_worker_cb(void *p_ud, uint32_t p_idx) {
	process_single_resource_item(*static_cast<const ResourceWaveContext *>(p_ud), p_idx);
}

struct ResourceBatchTally {
	int64_t total = 0;
	int64_t done = 0;
	int64_t failed = 0;
	uint64_t bytes = 0;
	String first_error;
	PackedStringArray errors;
};

Dictionary make_resource_result_dict(bool p_ok, const ResourceBatchTally &p_tally, uint64_t p_start_ms) {
	Dictionary d;
	d["ok"] = p_ok;
	d["total"] = p_tally.total;
	d["done"] = p_tally.done;
	d["failed"] = p_tally.failed;
	d["bytes_written"] = static_cast<int64_t>(p_tally.bytes);
	d["first_error"] = p_tally.first_error;
	d["errors"] = p_tally.errors;
	d["elapsed_ms"] = static_cast<int64_t>(now_ms_res() - p_start_ms);
	return d;
}

Dictionary make_resource_error_dict(const String &p_error, uint64_t p_start_ms) {
	ResourceBatchTally tally;
	tally.first_error = p_error;
	return make_resource_result_dict(false, tally, p_start_ms);
}

} // namespace

Dictionary execute_resources_batch(
		const PackedStringArray &p_virtual_paths,
		const Array &p_resources,
		const Ref<GpakWriter> &p_writer,
		int p_compression_mode,
		int p_saver_flags) {
	const uint64_t start_ms = now_ms_res();
	const uint64_t session_id = p_writer.is_valid() ? p_writer->get_session_id() : 0;
	if (p_writer.is_null() || !p_writer->is_opened()) {
		return make_resource_error_dict("GpakWriter is null or not open", start_ms);
	}
	if (p_virtual_paths.size() != p_resources.size()) {
		return make_resource_error_dict("virtual_paths and resources size mismatch", start_ms);
	}
	if (p_compression_mode != GpakWriter::COMPRESSION_RAW && p_compression_mode != GpakWriter::COMPRESSION_ZSTD) {
		return make_resource_error_dict("invalid compression_mode", start_ms);
	}
	const uint32_t saver_flags = static_cast<uint32_t>(p_saver_flags);
	if ((saver_flags & UNSUPPORTED_RES_SAVER_FLAGS) != 0U) {
		return make_resource_error_dict("unsupported ResourceSaver flags for gpak batch", start_ms);
	}

	const int total = p_virtual_paths.size();
	if (total == 0) {
		return make_resource_result_dict(true, ResourceBatchTally(), start_ms);
	}

	const String mount_prefix = p_writer->get_mount_prefix();
	const int zstd_level = p_writer->get_zstd_level();
	const GpakWriter::CompressionMode mode = static_cast<GpakWriter::CompressionMode>(p_compression_mode);
	int64_t done = 0;
	int64_t failed = 0;
	uint64_t bytes_written = 0;
	String first_error;
	PackedStringArray errors;

	for (int base = 0; base < total; base += RESOURCE_WAVE_SIZE) {
		const int wave_len = std::min(RESOURCE_WAVE_SIZE, total - base);
		std::vector<ResourceWaveItem> wave(static_cast<size_t>(wave_len));
		for (int i = 0; i < wave_len; i++) {
			wave[static_cast<size_t>(i)].virtual_path = p_virtual_paths[base + i];
			wave[static_cast<size_t>(i)].resource = p_resources[base + i];
		}

		ResourceWaveContext ctx{ wave.data(), mount_prefix, mode, saver_flags, zstd_level };
		if (can_use_worker_pool_res(wave_len)) {
			WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
			const WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&resource_wave_worker_cb, &ctx, wave_len, -1, true, "GardenResGpakPack");
			wtp->wait_for_group_task_completion(gid);
		} else {
			for (int i = 0; i < wave_len; i++) {
				process_single_resource_item(ctx, static_cast<uint32_t>(i));
			}
		}

		for (int i = 0; i < wave_len; i++) {
			ResourceWaveItem &it = wave[static_cast<size_t>(i)];
			if (!it.ok) {
				failed++;
				const String msg = it.virtual_path + ": " + it.error;
				errors.push_back(msg);
				if (first_error.is_empty()) {
					first_error = msg;
				}
				continue;
			}
			const Error add_err = p_writer->add_prepared_blob(it.prepared, true, session_id);
			it.prepared.store_bytes.clear();
			it.prepared.store_bytes.shrink_to_fit();
			if (add_err != OK) {
				failed++;
				const String msg = vformat("%s: gpak add_prepared_blob failed (%d)", it.virtual_path, static_cast<int>(add_err));
				errors.push_back(msg);
				if (first_error.is_empty()) {
					first_error = msg;
				}
			} else {
				done++;
				bytes_written += it.raw_bytes;
			}
		}
	}

	const ResourceBatchTally tally{ total, done, failed, bytes_written, first_error, errors };
	return make_resource_result_dict(failed == 0, tally, start_ms);
}

} // namespace GardenBaker
