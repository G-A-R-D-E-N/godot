/**************************************************************************/
/*  garden_baker_c_api.cpp                                                */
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

#include "garden_baker_c_api.h"

#include "GardenCore/gpak/gpak_writer.h"
#include "baker_anim_gpak.h"
#include "baker_audio_batch.h"
#include "baker_gpak_writer.h"
#include "garden_baker_anim_json.h"
#include "garden_baker_json.h"

#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

namespace {

using GardenBakerCApi::append_dict_json;
using GardenBakerCApi::append_json_string;
using GardenBakerCApi::base64_encode;
using GardenBakerCApi::make_error_json;
using GardenBakerCApi::parse_animation_entries_json;

char *alloc_c_string(const std::string &p_str) {
	char *buf = static_cast<char *>(std::malloc(p_str.size() + 1));
	if (buf == nullptr) {
		return nullptr;
	}
	if (!p_str.empty()) {
		std::memcpy(buf, p_str.data(), p_str.size());
	}
	buf[p_str.size()] = '\0';
	return buf;
}

bool set_result_json(char **r_result_json, const std::string &p_json) {
	if (r_result_json == nullptr) {
		return true;
	}
	char *buf = alloc_c_string(p_json);
	*r_result_json = buf;
	return buf != nullptr;
}

void set_error_json_noexcept(char **r_result_json, const char *p_msg) noexcept {
	if (r_result_json == nullptr) {
		return;
	}
	*r_result_json = nullptr;
	try {
		const char *msg = (p_msg != nullptr) ? p_msg : "Unhandled exception";
		set_result_json(r_result_json, make_error_json(msg));
	} catch (...) {
		*r_result_json = nullptr;
	}
}

void clear_out_params(uint8_t **r_out_bytes, size_t *r_out_size, char **r_result_json) {
	if (r_out_bytes != nullptr) {
		*r_out_bytes = nullptr;
	}
	if (r_out_size != nullptr) {
		*r_out_size = 0;
	}
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
}

bool copy_out_bytes(const PackedByteArray &p_bytes, uint8_t **r_out_bytes, size_t *r_out_size) {
	if (r_out_bytes == nullptr || r_out_size == nullptr) {
		return true;
	}
	const size_t n = static_cast<size_t>(p_bytes.size());
	if (n == 0) {
		*r_out_bytes = nullptr;
		*r_out_size = 0;
		return true;
	}
	uint8_t *buf = static_cast<uint8_t *>(std::malloc(n));
	if (buf == nullptr) {
		return false;
	}
	std::memcpy(buf, p_bytes.ptr(), n);
	*r_out_bytes = buf;
	*r_out_size = n;
	return true;
}

bool collect_c_strings(const char *const *p_arr, size_t p_count, const char *p_name, PackedStringArray &r_out, std::string &r_err) {
	if (p_count > 0 && p_arr == nullptr) {
		r_err = std::string(p_name) + " is null with non-zero count";
		return false;
	}
	for (size_t i = 0; i < p_count; i++) {
		if (p_arr[i] == nullptr) {
			r_err = std::string(p_name) + " contains null entry";
			return false;
		}
		r_out.push_back(String::utf8(p_arr[i]));
	}
	return true;
}

struct AudioWriterConfig {
	int64_t max_chunk_bytes = 0;
	String mount_prefix;
	bool is_delta = false;
	int zstd_level = 3;
};

bool build_audio_options(const garden_baker_audio_batch_options *p_options, Dictionary &r_opts, AudioWriterConfig &r_cfg, std::string &r_err) {
	if (p_options == nullptr) {
		return true;
	}
	r_opts["codec"] = p_options->codec;
	r_opts["wav_compression_mode"] = p_options->wav_compression_mode;
	r_opts["wave_size"] = (p_options->wave_size > 0) ? p_options->wave_size : 512;
	r_opts["skip_non_gnrl"] = (p_options->skip_non_gnrl != 0);
	r_opts["limit"] = p_options->limit;
	if (p_options->filter_utf8 != nullptr && p_options->filter_utf8[0] != '\0') {
		r_opts["filter"] = String::utf8(p_options->filter_utf8);
	}
	PackedStringArray loose;
	if (!collect_c_strings(p_options->loose_roots, p_options->loose_root_count, "loose_roots", loose, r_err)) {
		return false;
	}
	r_opts["loose_roots"] = loose;
	r_cfg.max_chunk_bytes = p_options->max_chunk_bytes;
	if (p_options->mount_prefix_utf8 != nullptr && p_options->mount_prefix_utf8[0] != '\0') {
		r_cfg.mount_prefix = String::utf8(p_options->mount_prefix_utf8);
	}
	r_cfg.is_delta = (p_options->is_delta != 0);
	r_cfg.zstd_level = p_options->zstd_level;
	if (p_options->progress_cb != nullptr) {
		auto cb = p_options->progress_cb;
		void *ud = p_options->progress_userdata;
		r_opts["progress_callback"] = Callable([cb, ud](const std::vector<Variant> &p_args) {
			const int64_t done = (p_args.size() > 0) ? int64_t(p_args[0]) : 0;
			const int64_t total = (p_args.size() > 1) ? int64_t(p_args[1]) : 0;
			const int64_t failed = (p_args.size() > 2) ? int64_t(p_args[2]) : 0;
			const int64_t written = (p_args.size() > 3) ? int64_t(p_args[3]) : 0;
			cb(done, total, failed, written, ud);
			return Variant();
		});
	}
	return true;
}

int32_t finalize_audio_writer(const Ref<GpakWriter> &p_writer, Dictionary &r_res, char **r_result_json) {
	bool ok = bool(r_res.get("ok", false));
	if (ok) {
		const Error fin_err = p_writer->finish();
		if (fin_err != OK) {
			ok = false;
			r_res["ok"] = false;
			const std::string msg = "GpakWriter finish failed (err " + std::to_string(static_cast<int>(fin_err)) + ")";
			r_res["first_error"] = String::utf8(msg.c_str());
		}
	} else {
		p_writer->abort();
	}
	r_res["written_chunks"] = p_writer->get_written_chunks();
	r_res["entry_count"] = static_cast<int64_t>(p_writer->get_entry_count());
	r_res["unique_blob_count"] = static_cast<int64_t>(p_writer->get_unique_blob_count());
	r_res["dedup_bytes_saved"] = static_cast<int64_t>(p_writer->get_dedup_bytes_saved());
	r_res["total_uncompressed_bytes"] = static_cast<int64_t>(p_writer->get_total_uncompressed_bytes());
	r_res["total_compressed_bytes"] = static_cast<int64_t>(p_writer->get_total_compressed_bytes());

	std::string json;
	append_dict_json(json, r_res);
	if (!set_result_json(r_result_json, json)) {
		return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
	}
	return ok ? 0 : 1;
}

Dictionary make_gpak_options_dict(const garden_baker_gpak_batch_options *p_options) {
	Dictionary opts;
	if (p_options != nullptr) {
		if (p_options->mount_prefix_utf8 != nullptr && p_options->mount_prefix_utf8[0] != '\0') {
			opts["mount_prefix"] = String::utf8(p_options->mount_prefix_utf8);
		}
		opts["is_delta"] = (p_options->is_delta != 0);
		opts["zstd_level"] = p_options->zstd_level;
		opts["max_threads"] = (p_options->max_threads >= 0) ? p_options->max_threads : 0;
	}
	return opts;
}

int32_t convert_gpak_entries(const garden_baker_gpak_entry *p_entries, size_t p_entry_count, Array &r_entries, std::string &r_err) {
	if (p_entry_count > 0 && p_entries == nullptr) {
		r_err = "entries is null with non-zero count";
		return 1;
	}
	for (size_t i = 0; i < p_entry_count; i++) {
		const garden_baker_gpak_entry &e = p_entries[i];
		if (e.virtual_path_utf8 == nullptr) {
			r_err = "Entry virtual_path_utf8 is null";
			return 1;
		}
		if (e.byte_count > 0 && e.bytes == nullptr) {
			r_err = "Entry bytes is null with non-zero byte_count";
			return 1;
		}
		PackedByteArray raw;
		if (e.byte_count > 0) {
			if (raw.resize(static_cast<int64_t>(e.byte_count)) != OK) {
				r_err = "Out of memory copying entry bytes";
				return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
			}
			std::memcpy(raw.ptrw(), e.bytes, e.byte_count);
		}
		Dictionary d;
		d["path"] = String::utf8(e.virtual_path_utf8);
		d["bytes"] = raw;
		d["compress"] = (e.compress != 0);
		r_entries.push_back(d);
	}
	return 0;
}

int32_t finalize_gpak_batch_result(const Dictionary &p_res, const String &p_out_path, uint8_t **r_out_bytes, size_t *r_out_size, char **r_result_json) {
	const bool ok = bool(p_res.get("ok", false));
	if (ok && p_out_path.is_empty() && p_res.has("bytes")) {
		if (!copy_out_bytes(PackedByteArray(p_res["bytes"]), r_out_bytes, r_out_size)) {
			set_result_json(r_result_json, make_error_json("Out of memory allocating output archive buffer"));
			return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
		}
	}
	std::string json;
	append_dict_json(json, p_res, true);
	if (!set_result_json(r_result_json, json)) {
		if (r_out_bytes != nullptr) {
			std::free(*r_out_bytes);
			*r_out_bytes = nullptr;
		}
		if (r_out_size != nullptr) {
			*r_out_size = 0;
		}
		return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
	}
	if (ok) {
		return 0;
	}
	const int err_code = int(p_res.get("error", 1));
	return err_code != 0 ? static_cast<int32_t>(err_code) : 1;
}

std::string build_compile_animations_json(const Dictionary &p_res) {
	std::string json = "{\"ok\":";
	json.append(bool(p_res.get("ok", false)) ? "true" : "false");
	json.append(",\"thread_count_used\":");
	json.append(std::to_string(int(p_res.get("thread_count_used", 0))));
	if (p_res.has("error_message")) {
		json.append(",\"error_message\":");
		append_json_string(json, String(p_res["error_message"]).std_string());
	}
	json.append(",\"results\":[");
	const Array results = p_res.get("results", Array());
	for (int64_t i = 0; i < results.size(); i++) {
		if (i > 0) {
			json.push_back(',');
		}
		const Dictionary item = results[i];
		const PackedByteArray bytes = item.get("bytes", PackedByteArray());
		json.append("{\"ok\":");
		json.append(bool(item.get("ok", false)) ? "true" : "false");
		json.append(",\"path\":");
		append_json_string(json, String(item.get("path", String())).std_string());
		json.append(",\"bytes_base64\":");
		append_json_string(json, base64_encode(bytes.ptr(), static_cast<size_t>(bytes.size())));
		json.append(",\"error\":");
		append_json_string(json, String(item.get("error", String())).std_string());
		json.push_back('}');
	}
	json.append("]}");
	return json;
}

} // namespace

extern "C" {

uint32_t garden_baker_abi_version(void) {
	return GARDEN_BAKER_ABI_VERSION;
}

void garden_baker_free_string(char *p_str) {
	std::free(p_str);
}

void garden_baker_free_bytes(uint8_t *p_bytes) {
	std::free(p_bytes);
}

int32_t garden_baker_pack_audio_batch(
		const char *p_radicle_lib_path,
		const char *const *p_ba2_paths,
		size_t p_ba2_count,
		const char *p_output_gpak_path,
		const garden_baker_audio_batch_options *p_options,
		char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		if (p_radicle_lib_path == nullptr || p_radicle_lib_path[0] == '\0') {
			set_result_json(r_result_json, make_error_json("radicle_lib_path is empty"));
			return 1;
		}
		if (p_output_gpak_path == nullptr || p_output_gpak_path[0] == '\0') {
			set_result_json(r_result_json, make_error_json("output_gpak_path is empty"));
			return 1;
		}
		PackedStringArray ba2_paths;
		std::string err;
		if (!collect_c_strings(p_ba2_paths, p_ba2_count, "ba2_paths", ba2_paths, err)) {
			set_result_json(r_result_json, make_error_json(err));
			return 1;
		}
		Dictionary opts;
		AudioWriterConfig cfg;
		if (!build_audio_options(p_options, opts, cfg, err)) {
			set_result_json(r_result_json, make_error_json(err));
			return 1;
		}
		Ref<GpakWriter> writer;
		writer.instantiate();
		const Error open_err = writer->open(String::utf8(p_output_gpak_path), cfg.max_chunk_bytes, cfg.mount_prefix, cfg.is_delta, cfg.zstd_level);
		if (open_err != OK) {
			set_result_json(r_result_json, make_error_json("Failed to open output GPAK writer (err " + std::to_string(static_cast<int>(open_err)) + ")"));
			return static_cast<int32_t>(open_err);
		}
		Dictionary res = GardenBaker::execute_ba2_audio_batch(String::utf8(p_radicle_lib_path), ba2_paths, opts, writer);
		return finalize_audio_writer(writer, res, r_result_json);
	} catch (const std::exception &e) {
		set_error_json_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_error_json_noexcept(r_result_json, "Unhandled exception in garden_baker_pack_audio_batch");
		return 1;
	}
}

int32_t garden_baker_pack_resources_batch(
		const garden_baker_gpak_entry *p_entries,
		size_t p_entry_count,
		const char *p_output_path,
		const garden_baker_gpak_batch_options *p_options,
		uint8_t **r_out_bytes,
		size_t *r_out_size,
		char **r_result_json) {
	clear_out_params(r_out_bytes, r_out_size, r_result_json);
	try {
		Array entries;
		std::string err;
		const int32_t conv_rc = convert_gpak_entries(p_entries, p_entry_count, entries, err);
		if (conv_rc != 0) {
			set_result_json(r_result_json, make_error_json(err));
			return conv_rc;
		}
		const String out_path = (p_output_path != nullptr && p_output_path[0] != '\0') ? String::utf8(p_output_path) : String();
		const Dictionary res = GardenBaker::execute_gpak_batch_v1(entries, out_path, make_gpak_options_dict(p_options));
		return finalize_gpak_batch_result(res, out_path, r_out_bytes, r_out_size, r_result_json);
	} catch (const std::exception &e) {
		set_error_json_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_error_json_noexcept(r_result_json, "Unhandled exception in garden_baker_pack_resources_batch");
		return 1;
	}
}

int32_t garden_baker_pack_animations_v1(
		const char *p_entries_json_utf8,
		const char *p_output_path,
		const garden_baker_gpak_batch_options *p_options,
		uint8_t **r_out_bytes,
		size_t *r_out_size,
		char **r_result_json) {
	clear_out_params(r_out_bytes, r_out_size, r_result_json);
	try {
		Array entries;
		std::string err;
		if (!parse_animation_entries_json(p_entries_json_utf8, entries, err)) {
			set_result_json(r_result_json, make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		const String out_path = (p_output_path != nullptr && p_output_path[0] != '\0') ? String::utf8(p_output_path) : String();
		const Dictionary res = GardenBaker::execute_animation_batch_to_gpak_v1(entries, out_path, make_gpak_options_dict(p_options));
		return finalize_gpak_batch_result(res, out_path, r_out_bytes, r_out_size, r_result_json);
	} catch (const std::exception &e) {
		set_error_json_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_error_json_noexcept(r_result_json, "Unhandled exception in garden_baker_pack_animations_v1");
		return 1;
	}
}

int32_t garden_baker_compile_animations_v1(
		const char *p_entries_json_utf8,
		int32_t p_max_threads,
		int32_t p_compress_resource,
		char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Array entries;
		std::string err;
		if (!parse_animation_entries_json(p_entries_json_utf8, entries, err)) {
			set_result_json(r_result_json, make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		Dictionary opts;
		opts["max_threads"] = p_max_threads;
		opts["compress_resource"] = (p_compress_resource != 0);
		const Dictionary res = GardenBaker::execute_animation_clips_compile_v1(entries, opts);
		if (!set_result_json(r_result_json, build_compile_animations_json(res))) {
			return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
		}
		return bool(res.get("ok", false)) ? 0 : 1;
	} catch (const std::exception &e) {
		set_error_json_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_error_json_noexcept(r_result_json, "Unhandled exception in garden_baker_compile_animations_v1");
		return 1;
	}
}

} // extern "C"
