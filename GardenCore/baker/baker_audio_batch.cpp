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
#include "baker_radicle_abi.h"

#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace GardenBaker {

namespace {

static constexpr uint64_t AUDIO_WAVE_MAX_BYTES = 64ULL * 1024ULL * 1024ULL;
static constexpr uint64_t AUDIO_ENTRY_MAX_BYTES = 512ULL * 1024ULL * 1024ULL;

// Extensions the batch packs. Each is listed separately so Radicle filters by extension.
static const char *const AUDIO_EXTENSIONS[] = { ".fuz", ".xwm", ".wav" };
static constexpr int AUDIO_EXTENSION_COUNT = 3;

bool can_use_worker_pool(int p_count) {
	WorkerThreadPool *wtp = (p_count > 1) ? WorkerThreadPool::get_singleton() : nullptr;
	return wtp != nullptr && wtp->get_thread_count() > 1 &&
			wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

uint64_t now_ms() {
	return OS::get_singleton() ? OS::get_singleton()->get_ticks_msec() : 0ULL;
}

bool normalize_game_path(const String &p_raw, String &r_norm) {
	const String trimmed = p_raw.strip_edges();
	if (trimmed.is_empty() || trimmed.contains(":")) {
		return false;
	}
	if (trimmed.begins_with("/") || trimmed.begins_with("\\")) {
		return false;
	}
	String s = trimmed.replace("\\", "/");
	while (s.begins_with("/")) {
		s = s.substr(1);
	}
	while (s.ends_with("/")) {
		s = s.substr(0, s.length() - 1);
	}
	if (s.is_empty()) {
		return false;
	}
	const PackedStringArray parts = s.split("/");
	for (int i = 0; i < parts.size(); i++) {
		const String &seg = parts[i];
		if (seg.is_empty() || seg == "." || seg == "..") {
			return false;
		}
	}
	r_norm = s.to_lower();
	return true;
}

bool is_audio_archive_path(const String &p_norm_path) {
	const bool audio_ext = p_norm_path.ends_with(".fuz") || p_norm_path.ends_with(".xwm") || p_norm_path.ends_with(".wav");
	return audio_ext && (p_norm_path.begins_with("sound/") || p_norm_path.begins_with("music/"));
}

struct AudioBatchOptions {
	GfuzCodec codec = GFUZ_CODEC_NATIVE_XWM;
	String filter_lower;
	int64_t limit = -1;
	PackedStringArray loose_roots;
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

// Owns the Radicle asset handle and one winners-only list per audio extension.
// Member order matters: lists must be destroyed before the assets they read from.
struct AudioListing {
	RadicleAssetsGuard assets;
	RadicleAssetListGuard lists[AUDIO_EXTENSION_COUNT];
};

struct AudioWorkEntry {
	String norm_path;
	String virtual_path;
	const radicle_asset_list *list = nullptr;
	size_t list_index = 0;
	uint64_t est_bytes = 0;
};

struct AudioWaveResult {
	AudioEncodeStatus status = AUDIO_ENCODE_ERROR;
	GpakWriter::PreparedBlob prepared;
	uint64_t gfuz_bytes = 0;
	String error;
};

struct AudioWaveContext {
	const RadicleAbi *abi = nullptr;
	const radicle_assets *assets = nullptr;
	const AudioWorkEntry *entries = nullptr;
	AudioWaveResult *results = nullptr;
	GfuzCodec codec = GFUZ_CODEC_NATIVE_XWM;
	GpakWriter::CompressionMode wav_compression = GpakWriter::COMPRESSION_ZSTD;
	int zstd_level = 3;
};

// Each archive is opened once here so a non-GNRL (DX10) archive is skipped or rejected before Radicle indexes it.
bool precheck_archives(
		const RadicleAbi *p_abi,
		const PackedStringArray &p_ba2_paths,
		bool p_skip_non_gnrl,
		PackedStringArray &r_usable,
		String &r_error) {
	for (int i = 0; i < p_ba2_paths.size(); i++) {
		const CharString path_utf8 = p_ba2_paths[i].utf8();
		radicle_ba2 *ba2 = nullptr;
		const RadicleStatus open_status = p_abi->fn_ba2_open(path_utf8.get_data(), &ba2);
		RadicleBa2Guard guard(p_abi, ba2);
		if (open_status != RADICLE_STATUS_OK || ba2 == nullptr) {
			r_error = vformat("could not open BA2 '%s': %s", p_ba2_paths[i], p_abi->last_error_string(open_status));
			return false;
		}
		radicle_ba2_info info = {};
		const RadicleStatus info_status = p_abi->fn_ba2_get_info(ba2, &info);
		if (info_status != RADICLE_STATUS_OK) {
			r_error = vformat("could not read BA2 '%s': %s", p_ba2_paths[i], p_abi->last_error_string(info_status));
			return false;
		}
		if (info.kind == RADICLE_BA2_KIND_TEXTURE) {
			if (p_skip_non_gnrl) {
				continue;
			}
			r_error = vformat("BA2 '%s' is not a GNRL archive", p_ba2_paths[i]);
			return false;
		}
		r_usable.push_back(p_ba2_paths[i]);
	}
	return true;
}

bool open_audio_assets(
		const RadicleAbi *p_abi,
		const PackedStringArray &p_archives,
		const PackedStringArray &p_loose_roots,
		AudioListing &r_listing,
		String &r_error) {
	// Radicle gives earlier roots and later archives priority, so keep caller order.
	const RadicleUtf8Array roots(p_loose_roots);
	const RadicleUtf8Array archives(p_archives);
	radicle_assets *assets = nullptr;
	const RadicleStatus status = p_abi->fn_assets_open_roots(roots.data(), roots.size(), archives.data(), archives.size(), &assets);
	if (status != RADICLE_STATUS_OK) {
		r_error = vformat("radicle asset open failed: %s", p_abi->last_error_string(status));
		return false;
	}
	r_listing.assets.abi = p_abi;
	r_listing.assets.reset(assets);
	return true;
}

// Winners only: loose files and the highest-priority archive copy of each path.
bool build_audio_work_plan(
		const RadicleAbi *p_abi,
		const AudioBatchOptions &p_opt,
		AudioListing &r_listing,
		std::vector<AudioWorkEntry> &r_plan,
		String &r_error) {
	const radicle_assets *assets = r_listing.assets.ptr;
	for (int e = 0; e < AUDIO_EXTENSION_COUNT; e++) {
		radicle_asset_list *list = nullptr;
		const RadicleStatus status = p_abi->fn_assets_list(assets, nullptr, AUDIO_EXTENSIONS[e], 0, &list);
		if (status != RADICLE_STATUS_OK) {
			r_error = vformat("radicle asset list failed: %s", p_abi->last_error_string(status));
			return false;
		}
		RadicleAssetListGuard &guard = r_listing.lists[e];
		guard.abi = p_abi;
		guard.reset(list);

		const size_t count = p_abi->fn_asset_list_count(list);
		for (size_t i = 0; i < count; i++) {
			radicle_asset_list_entry le = {};
			if (p_abi->fn_asset_list_get(list, i, &le) != RADICLE_STATUS_OK || le.path == nullptr) {
				r_error = "radicle asset list entry unreadable";
				return false;
			}
			const String norm = String::utf8(le.path).replace("\\", "/").to_lower();
			String vpath;
			if (!audio_candidate_accepted(norm, p_opt.filter_lower, vpath)) {
				continue;
			}
			AudioWorkEntry we;
			we.norm_path = norm;
			we.virtual_path = vpath;
			we.list = list;
			we.list_index = i;
			we.est_bytes = le.size;
			r_plan.push_back(std::move(we));
		}
	}

	std::sort(r_plan.begin(), r_plan.end(), [](const AudioWorkEntry &p_a, const AudioWorkEntry &p_b) {
		return p_a.norm_path < p_b.norm_path;
	});
	if (p_opt.limit > 0 && static_cast<int64_t>(r_plan.size()) > p_opt.limit) {
		r_plan.resize(static_cast<size_t>(p_opt.limit));
	}
	return true;
}

bool decode_audio_with_radicle(const RadicleAbi *p_abi, AudioByteSpan p_raw, DecodedAudioPcm &r_out) {
	uint8_t *pcm = nullptr;
	size_t pcm_size = 0;
	uint32_t rate = 0;
	uint16_t channels = 0;
	uint16_t bits = 0;
	int32_t container = 0;
	size_t bad_packets = 0;
	const RadicleStatus status = p_abi->fn_audio_decode_sound(p_raw.data, p_raw.size, &pcm, &pcm_size, &rate, &channels, &bits, &container, &bad_packets);
	RadicleBytesGuard pcm_guard(p_abi, pcm);
	if (status != RADICLE_STATUS_OK) {
		const CharString msg = p_abi->last_error_string(status).utf8();
		r_out.error.assign(msg.get_data(), static_cast<size_t>(msg.length()));
		return false;
	}
	if (rate > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
		r_out.error = "decoded sample rate out of range";
		return false;
	}
	r_out.sample_rate = static_cast<int32_t>(rate);
	r_out.channels = channels;
	r_out.bits_per_sample = bits;
	r_out.pcm.assign(pcm, pcm + pcm_size);
	return true;
}

void process_single_audio_item(const AudioWaveContext &p_ctx, uint32_t p_idx) {
	const AudioWorkEntry &entry = p_ctx.entries[p_idx];
	AudioWaveResult &out = p_ctx.results[p_idx];

	if (!audio_entry_size_within_limit(entry.est_bytes)) {
		out.status = AUDIO_ENCODE_ERROR;
		out.error = "audio entry exceeds size limit";
		return;
	}

	uint8_t *raw = nullptr;
	size_t raw_size = 0;
	const RadicleStatus read_status = p_ctx.abi->fn_asset_list_read(p_ctx.assets, entry.list, entry.list_index, &raw, &raw_size);
	RadicleBytesGuard raw_guard(p_ctx.abi, raw);
	if (read_status != RADICLE_STATUS_OK) {
		out.status = AUDIO_ENCODE_ERROR;
		out.error = p_ctx.abi->last_error_string(read_status);
		return;
	}
	if (!audio_entry_size_within_limit(static_cast<uint64_t>(raw_size))) {
		out.status = AUDIO_ENCODE_ERROR;
		out.error = "audio entry exceeds size limit";
		return;
	}

	const CharString norm_utf8 = entry.norm_path.utf8();
	const std::string norm_std(norm_utf8.get_data(), static_cast<size_t>(norm_utf8.length()));
	const RadicleAbi *abi = p_ctx.abi;
	AudioEncodeResult enc = encode_audio_entry_to_gfuz(
			norm_std,
			AudioByteSpan{ raw, raw_size },
			p_ctx.codec,
			[abi](AudioByteSpan p_bytes, DecodedAudioPcm &r_pcm) { return decode_audio_with_radicle(abi, p_bytes, r_pcm); });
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
	d["bytes_written"] = static_cast<int64_t>(p_stats.bytes_written);
	d["first_error"] = p_stats.first_error;
	d["elapsed_ms"] = static_cast<int64_t>(now_ms() - p_start_ms);
	return d;
}

} // namespace

bool build_virtual_gfuz_path(const String &p_game_path, String &r_virtual_path) {
	String canonical;
	if (!normalize_game_path(p_game_path, canonical)) {
		return false;
	}
	const int slash = canonical.rfind("/");
	const int dot = canonical.rfind(".");
	if (dot > slash && dot + 1 < canonical.length()) {
		const String no_ext = canonical.substr(0, dot);
		const String ext = canonical.substr(dot + 1);
		r_virtual_path = "audio/" + no_ext + "_" + ext + ".gfuz";
	} else {
		r_virtual_path = "audio/" + canonical + ".gfuz";
	}
	return true;
}

bool audio_candidate_accepted(const String &p_norm_path, const String &p_filter_lower, String &r_virtual_path) {
	if (!is_audio_archive_path(p_norm_path)) {
		return false;
	}
	if (!p_filter_lower.is_empty() && !p_norm_path.contains(p_filter_lower)) {
		return false;
	}
	return build_virtual_gfuz_path(p_norm_path, r_virtual_path);
}

bool audio_entry_size_within_limit(uint64_t p_bytes) {
	return p_bytes <= AUDIO_ENTRY_MAX_BYTES;
}

Dictionary execute_ba2_audio_batch(
		const String &p_radicle_lib_path,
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

	const RadicleAbi *abi = nullptr;
	if (!acquire_radicle_abi(p_radicle_lib_path, abi, stats.first_error)) {
		return make_audio_result_dict(false, 0, stats, start_ms);
	}

	const AudioBatchOptions opt = parse_audio_options(p_options);
	PackedStringArray usable_archives;
	if (!precheck_archives(abi, p_ba2_paths, opt.skip_non_gnrl, usable_archives, stats.first_error)) {
		return make_audio_result_dict(false, 0, stats, start_ms);
	}

	AudioListing listing;
	if (!open_audio_assets(abi, usable_archives, opt.loose_roots, listing, stats.first_error)) {
		return make_audio_result_dict(false, 0, stats, start_ms);
	}
	std::vector<AudioWorkEntry> plan;
	if (!build_audio_work_plan(abi, opt, listing, plan, stats.first_error)) {
		return make_audio_result_dict(false, 0, stats, start_ms);
	}

	const int64_t total = static_cast<int64_t>(plan.size());
	if (total == 0) {
		return make_audio_result_dict(true, 0, stats, start_ms);
	}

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
		AudioWaveContext ctx;
		ctx.abi = abi;
		ctx.assets = listing.assets.ptr;
		ctx.entries = plan.data() + cursor;
		ctx.results = wave_res.data();
		ctx.codec = opt.codec;
		ctx.wav_compression = opt.wav_compression;
		ctx.zstd_level = zstd_level;

		if (can_use_worker_pool(wave_len)) {
			WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
			const WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&audio_wave_worker_cb, &ctx, wave_len, -1, true, "GardenAudioRadiclePack");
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
