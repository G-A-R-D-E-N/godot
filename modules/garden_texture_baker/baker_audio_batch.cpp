/**************************************************************************/
/*  baker_audio_batch.cpp                                                 */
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

#include "baker_audio_batch.h"

#include "baker_audio_codec.h"
#include "baker_ba2_reader.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"
#include "core/templates/hash_map.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace GardenBaker {

namespace {

static constexpr uint64_t AUDIO_WAVE_MAX_BYTES = 64ULL * 1024ULL * 1024ULL;

bool can_use_worker_pool(int p_count) {
	WorkerThreadPool *wtp = (p_count > 1) ? WorkerThreadPool::get_singleton() : nullptr;
	return wtp != nullptr && wtp->get_thread_count() > 1 &&
			wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

uint64_t now_ms() {
	return OS::get_singleton() ? OS::get_singleton()->get_ticks_msec() : 0ULL;
}

struct AudioBatchOptions {
	GfuzCodec codec = GFUZ_CODEC_NATIVE_XWM;
	String filter_lower;
	int64_t limit = -1;
	PackedStringArray loose_roots;
	Dictionary loose_overrides;
	Callable progress_callback;
	int wave_size = 512;
	GpakWriter::CompressionMode wav_compression = GpakWriter::COMPRESSION_ZSTD;
	bool skip_non_gnrl = true;
};

AudioBatchOptions parse_audio_options(const Dictionary &p_options) {
	AudioBatchOptions opt;
	const int codec_int = int(p_options.get("codec", static_cast<int>(GFUZ_CODEC_NATIVE_XWM)));
	if (codec_int == GFUZ_CODEC_LOSSLESS_DELTA_BROTLI || codec_int == GFUZ_CODEC_IMA_ADPCM || codec_int == GFUZ_CODEC_NATIVE_XWM) {
		opt.codec = static_cast<GfuzCodec>(codec_int);
	}
	opt.filter_lower = String(p_options.get("filter", String())).to_lower();
	opt.limit = int64_t(p_options.get("limit", -1));
	opt.loose_roots = PackedStringArray(p_options.get("loose_roots", PackedStringArray()));
	opt.loose_overrides = Dictionary(p_options.get("loose_overrides", Dictionary()));
	const Variant cb_var = p_options.get("progress_callback", Variant());
	if (cb_var.get_type() == Variant::CALLABLE) {
		opt.progress_callback = cb_var;
	}
	opt.wave_size = std::clamp(int(p_options.get("wave_size", 512)), 1, 4096);
	const int wav_mode = int(p_options.get("wav_compression_mode", static_cast<int>(GpakWriter::COMPRESSION_ZSTD)));
	opt.wav_compression = (wav_mode == GpakWriter::COMPRESSION_RAW) ? GpakWriter::COMPRESSION_RAW : GpakWriter::COMPRESSION_ZSTD;
	opt.skip_non_gnrl = bool(p_options.get("skip_non_gnrl", true));
	return opt;
}

struct AudioWorkEntry {
	String norm_path;
	String virtual_path;
	bool is_loose = false;
	String loose_abs_path;
	uint32_t archive_idx = 0;
	uint32_t entry_idx = 0;
	uint64_t est_bytes = 0;
};

void insert_loose_entry(const String &p_norm, const String &p_abs, HashMap<String, AudioWorkEntry> &r_map) {
	String vpath;
	if (!is_audio_archive_path(p_norm) || !build_virtual_gfuz_path(p_norm, vpath)) {
		return;
	}
	AudioWorkEntry e;
	e.norm_path = p_norm;
	e.virtual_path = vpath;
	e.is_loose = true;
	e.loose_abs_path = p_abs;
	const int64_t sz = FileAccess::get_size(p_abs);
	e.est_bytes = sz > 0 ? static_cast<uint64_t>(sz) : 0ULL;
	r_map[p_norm] = std::move(e);
}

void scan_loose_subdir(const String &p_dir_abs, const String &p_rel_prefix, HashMap<String, AudioWorkEntry> &r_map) {
	Ref<DirAccess> dir = DirAccess::open(p_dir_abs);
	if (dir.is_null()) {
		return;
	}
	dir->list_dir_begin();
	for (String name = dir->get_next(); !name.is_empty(); name = dir->get_next()) {
		if (name == "." || name == "..") {
			continue;
		}
		const String child_abs = p_dir_abs.path_join(name);
		const String child_rel = p_rel_prefix + "/" + name.to_lower();
		if (dir->current_is_dir()) {
			if (!dir->is_link(child_abs)) {
				scan_loose_subdir(child_abs, child_rel, r_map);
			}
		} else if (!dir->is_link(child_abs)) {
			insert_loose_entry(child_rel, child_abs, r_map);
		}
	}
	dir->list_dir_end();
}

void scan_loose_root_audio(const String &p_root_abs, HashMap<String, AudioWorkEntry> &r_map) {
	Ref<DirAccess> root_dir = DirAccess::open(p_root_abs);
	if (root_dir.is_null()) {
		return;
	}
	root_dir->list_dir_begin();
	for (String name = root_dir->get_next(); !name.is_empty(); name = root_dir->get_next()) {
		if (root_dir->current_is_dir()) {
			const String lower = name.to_lower();
			const String top_abs = p_root_abs.path_join(name);
			if ((lower == "sound" || lower == "music") && !root_dir->is_link(top_abs)) {
				scan_loose_subdir(top_abs, lower, r_map);
			}
		}
	}
	root_dir->list_dir_end();
}

void apply_loose_overrides(const AudioBatchOptions &p_opt, HashMap<String, AudioWorkEntry> &r_map) {
	for (int i = p_opt.loose_roots.size() - 1; i >= 0; i--) {
		if (!p_opt.loose_roots[i].is_empty()) {
			scan_loose_root_audio(p_opt.loose_roots[i], r_map);
		}
	}
	const Array keys = p_opt.loose_overrides.keys();
	for (int i = 0; i < keys.size(); i++) {
		String norm;
		const String abs_path = String(p_opt.loose_overrides[keys[i]]);
		if (!abs_path.is_empty() && normalize_ba2_game_path(String(keys[i]), norm)) {
			insert_loose_entry(norm, abs_path, r_map);
		}
	}
}

bool build_audio_work_plan(
		const PackedStringArray &p_ba2_paths,
		const AudioBatchOptions &p_opt,
		std::vector<Ba2ArchiveIndex> &r_archives,
		std::vector<AudioWorkEntry> &r_plan,
		String &r_error) {
	HashMap<String, AudioWorkEntry> merged;
	r_archives.reserve(static_cast<size_t>(p_ba2_paths.size()));

	for (int i = 0; i < p_ba2_paths.size(); i++) {
		Ba2ArchiveIndex idx;
		if (index_ba2_gnrl_archive(p_ba2_paths[i], p_opt.skip_non_gnrl, true, idx, r_error) != OK) {
			return false;
		}
		if (idx.entries.empty()) {
			continue;
		}
		const uint32_t arch_id = static_cast<uint32_t>(r_archives.size());
		for (uint32_t j = 0; j < static_cast<uint32_t>(idx.entries.size()); j++) {
			const Ba2Entry &be = idx.entries[j];
			String vpath;
			if (!build_virtual_gfuz_path(be.normalized_path, vpath)) {
				continue;
			}
			AudioWorkEntry we;
			we.norm_path = be.normalized_path;
			we.virtual_path = vpath;
			we.archive_idx = arch_id;
			we.entry_idx = j;
			we.est_bytes = be.unpacked_total;
			merged[be.normalized_path] = std::move(we);
		}
		r_archives.push_back(std::move(idx));
	}

	apply_loose_overrides(p_opt, merged);

	r_plan.reserve(static_cast<size_t>(merged.size()));
	for (const KeyValue<String, AudioWorkEntry> &kv : merged) {
		if (!p_opt.filter_lower.is_empty() && !kv.key.contains(p_opt.filter_lower)) {
			continue;
		}
		r_plan.push_back(kv.value);
	}
	std::sort(r_plan.begin(), r_plan.end(), [](const AudioWorkEntry &p_a, const AudioWorkEntry &p_b) {
		return p_a.norm_path < p_b.norm_path;
	});
	if (p_opt.limit > 0 && static_cast<int64_t>(r_plan.size()) > p_opt.limit) {
		r_plan.resize(static_cast<size_t>(p_opt.limit));
	}
	return true;
}

struct AudioWaveResult {
	AudioEncodeStatus status = AUDIO_ENCODE_ERROR;
	GpakWriter::PreparedBlob prepared;
	uint64_t gfuz_bytes = 0;
	String error;
};

struct AudioWaveContext {
	const AudioWorkEntry *entries = nullptr;
	AudioWaveResult *results = nullptr;
	Ba2HandlePool *pool = nullptr;
	GfuzCodec codec = GFUZ_CODEC_NATIVE_XWM;
	GpakWriter::CompressionMode wav_compression = GpakWriter::COMPRESSION_ZSTD;
	int zstd_level = 3;
};

bool read_loose_file_bytes(const String &p_path, std::vector<uint8_t> &r_out, String &r_error) {
	Error err = OK;
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ | FileAccess::SKIP_PACK, &err);
	if (err != OK || f.is_null()) {
		r_error = vformat("could not open loose audio '%s' (%d)", p_path, static_cast<int>(err));
		return false;
	}
	const uint64_t len = f->get_length();
	if (len > BA2_MAX_EXTRACT_BYTES) {
		r_error = vformat("loose audio '%s' exceeds size limit", p_path);
		return false;
	}
	r_out.resize(static_cast<size_t>(len));
	if (len > 0 && f->get_buffer(r_out.data(), len) != len) {
		r_error = vformat("short read on loose audio '%s'", p_path);
		return false;
	}
	return true;
}

void process_single_audio_item(const AudioWaveContext &p_ctx, uint32_t p_idx) {
	const AudioWorkEntry &entry = p_ctx.entries[p_idx];
	AudioWaveResult &out = p_ctx.results[p_idx];

	std::unique_ptr<Ba2WorkerSlot> slot = p_ctx.pool->acquire();
	struct SlotReleaseGuard {
		Ba2HandlePool *pool;
		std::unique_ptr<Ba2WorkerSlot> &slot;
		~SlotReleaseGuard() { pool->release(std::move(slot)); }
	} guard{ p_ctx.pool, slot };

	if (entry.is_loose) {
		if (!read_loose_file_bytes(entry.loose_abs_path, slot->raw_buf, out.error)) {
			out.status = AUDIO_ENCODE_ERROR;
			return;
		}
	} else if (p_ctx.pool->read_entry(*slot, entry.archive_idx, entry.entry_idx, slot->raw_buf, out.error) != OK) {
		out.status = AUDIO_ENCODE_ERROR;
		return;
	}

	const CharString norm_utf8 = entry.norm_path.utf8();
	const std::string norm_std(norm_utf8.get_data(), static_cast<size_t>(norm_utf8.length()));
	AudioEncodeResult enc = encode_audio_entry_to_gfuz(
			norm_std,
			AudioByteSpan{ slot->raw_buf.empty() ? nullptr : slot->raw_buf.data(), slot->raw_buf.size() },
			p_ctx.codec);
	if (enc.status != AUDIO_ENCODE_OK) {
		out.status = enc.status;
		out.error = String::utf8(enc.error.c_str(), static_cast<int>(enc.error.size()));
		return;
	}

	const GpakWriter::CompressionMode gpak_mode = (enc.output_codec == GFUZ_CODEC_NATIVE_XWM)
			? GpakWriter::COMPRESSION_RAW
			: p_ctx.wav_compression;
	out.gfuz_bytes = static_cast<uint64_t>(enc.gfuz_bytes.size());
	const Error prep_err = GpakWriter::prepare_blob_bytes(
			entry.virtual_path,
			std::move(enc.gfuz_bytes),
			gpak_mode,
			p_ctx.zstd_level,
			out.prepared);
	if (prep_err != OK) {
		out.status = AUDIO_ENCODE_ERROR;
		out.error = vformat("gpak prepare_blob_bytes failed (%d)", static_cast<int>(prep_err));
		return;
	}
	out.status = AUDIO_ENCODE_OK;
}

void audio_wave_worker_cb(void *p_ud, uint32_t p_idx) {
	process_single_audio_item(*static_cast<const AudioWaveContext *>(p_ud), p_idx);
}

struct AudioCommitStats {
	int64_t done = 0;
	int64_t failed = 0;
	uint64_t bytes_written = 0;
	String first_error;
	PackedStringArray fallbacks;
};

void commit_audio_wave(
		const AudioWorkEntry *p_entries,
		AudioWaveResult *p_results,
		int p_wave_len,
		GpakWriter *p_writer,
		uint64_t p_session_id,
		AudioCommitStats &r_stats) {
	for (int i = 0; i < p_wave_len; i++) {
		const AudioWorkEntry &we = p_entries[i];
		AudioWaveResult &wr = p_results[i];
		if (wr.status == AUDIO_ENCODE_FALLBACK) {
			r_stats.fallbacks.push_back(we.norm_path);
			continue;
		}
		if (wr.status != AUDIO_ENCODE_OK) {
			r_stats.failed++;
			if (r_stats.first_error.is_empty()) {
				r_stats.first_error = we.norm_path + ": " + wr.error;
			}
			continue;
		}
		const Error add_err = p_writer->add_prepared_blob(wr.prepared, true, p_session_id);
		wr.prepared.store_bytes.clear();
		wr.prepared.store_bytes.shrink_to_fit();
		if (add_err != OK) {
			r_stats.failed++;
			if (r_stats.first_error.is_empty()) {
				r_stats.first_error = vformat("%s: gpak add_prepared_blob failed (%d)", we.virtual_path, static_cast<int>(add_err));
			}
		} else {
			r_stats.done++;
			r_stats.bytes_written += wr.gfuz_bytes;
		}
	}
}

Dictionary make_audio_result_dict(bool p_ok, int64_t p_total, const AudioCommitStats &p_stats, uint64_t p_start_ms) {
	Dictionary d;
	d["ok"] = p_ok;
	d["total"] = p_total;
	d["done"] = p_stats.done;
	d["failed"] = p_stats.failed;
	d["fallback_count"] = static_cast<int64_t>(p_stats.fallbacks.size());
	d["fallback_entries"] = p_stats.fallbacks;
	d["bytes_written"] = static_cast<int64_t>(p_stats.bytes_written);
	d["first_error"] = p_stats.first_error;
	d["elapsed_ms"] = static_cast<int64_t>(now_ms() - p_start_ms);
	return d;
}

} // namespace

Dictionary execute_ba2_audio_batch(
		const PackedStringArray &p_ba2_paths,
		const Dictionary &p_options,
		const Ref<GpakWriter> &p_writer) {
	const uint64_t start_ms = now_ms();
	AudioCommitStats stats;
	const uint64_t session_id = p_writer.is_valid() ? p_writer->get_session_id() : 0;
	if (p_writer.is_null() || !p_writer->is_opened()) {
		stats.first_error = "GpakWriter is null or not open";
		return make_audio_result_dict(false, 0, stats, start_ms);
	}

	const AudioBatchOptions opt = parse_audio_options(p_options);
	std::vector<Ba2ArchiveIndex> archives;
	std::vector<AudioWorkEntry> plan;
	if (!build_audio_work_plan(p_ba2_paths, opt, archives, plan, stats.first_error)) {
		return make_audio_result_dict(false, 0, stats, start_ms);
	}

	const int64_t total = static_cast<int64_t>(plan.size());
	if (total == 0) {
		return make_audio_result_dict(true, 0, stats, start_ms);
	}

	Ba2HandlePool handle_pool(archives);
	const int zstd_level = p_writer->get_zstd_level();
	size_t cursor = 0;
	while (cursor < plan.size()) {
		size_t wave_end = cursor;
		uint64_t wave_bytes = 0;
		while (wave_end < plan.size() && static_cast<int>(wave_end - cursor) < opt.wave_size) {
			if (wave_end > cursor && wave_bytes + plan[wave_end].est_bytes > AUDIO_WAVE_MAX_BYTES) {
				break;
			}
			wave_bytes += plan[wave_end].est_bytes;
			wave_end++;
		}

		const int wave_len = static_cast<int>(wave_end - cursor);
		std::vector<AudioWaveResult> wave_res(static_cast<size_t>(wave_len));
		AudioWaveContext ctx{ plan.data() + cursor, wave_res.data(), &handle_pool, opt.codec, opt.wav_compression, zstd_level };

		if (can_use_worker_pool(wave_len)) {
			WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
			const WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&audio_wave_worker_cb, &ctx, wave_len, -1, true, "GardenAudioBa2Pack");
			wtp->wait_for_group_task_completion(gid);
		} else {
			for (int i = 0; i < wave_len; i++) {
				process_single_audio_item(ctx, static_cast<uint32_t>(i));
			}
		}

		commit_audio_wave(plan.data() + cursor, wave_res.data(), wave_len, p_writer.ptr(), session_id, stats);
		if (opt.progress_callback.is_valid()) {
			opt.progress_callback.call(stats.done, total, stats.failed, static_cast<int64_t>(stats.bytes_written));
		}
		cursor = wave_end;
	}

	return make_audio_result_dict(stats.failed == 0, total, stats, start_ms);
}

} // namespace GardenBaker
