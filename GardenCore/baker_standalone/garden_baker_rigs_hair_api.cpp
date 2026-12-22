/**************************************************************************/
/*  garden_baker_rigs_hair_api.cpp                                        */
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

#include "garden_baker_rigs_hair_api.h"

#include "GardenCore/gpak/gpak_writer.h"
#include "baker_cpu_backend.h"
#include "baker_hair_strands.h"
#include "baker_npc_rig_batch.h"
#include "baker_skin_tint_batch.h"
#include "garden_baker_json.h"
#include "garden_baker_rigs_hair_json.h"

#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

namespace {

char *alloc_json_cstr(const std::string &p_str) {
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

bool write_result_json(char **r_result_json, const std::string &p_json) {
	if (r_result_json == nullptr) {
		return true;
	}
	char *buf = alloc_json_cstr(p_json);
	*r_result_json = buf;
	return buf != nullptr;
}

void write_error_noexcept(char **r_result_json, const char *p_msg) noexcept {
	if (r_result_json == nullptr) {
		return;
	}
	*r_result_json = nullptr;
	try {
		const char *msg = (p_msg != nullptr) ? p_msg : "Unhandled exception";
		write_result_json(r_result_json, GardenBakerCApi::make_error_json(msg));
	} catch (...) {
		*r_result_json = nullptr;
	}
}

void append_skin_item_json(std::string &r_out, const Dictionary &p_item) {
	r_out.append("{\"ok\":");
	r_out.append(bool(p_item.get("ok", false)) ? "true" : "false");
	r_out.append(",\"error\":");
	GardenBakerCApi::append_json_string(r_out, String(p_item.get("error", String())).std_string());
	r_out.append(",\"width\":");
	r_out.append(std::to_string(int(p_item.get("width", 0))));
	r_out.append(",\"height\":");
	r_out.append(std::to_string(int(p_item.get("height", 0))));
	r_out.append(",\"godot_format\":");
	r_out.append(std::to_string(int(p_item.get("godot_format", -1))));
	r_out.append(",\"mip_count\":");
	r_out.append(std::to_string(int(p_item.get("mip_count", 0))));
	if (p_item.has("rgba8")) {
		const PackedByteArray px = p_item["rgba8"];
		r_out.append(",\"rgba8_base64\":");
		GardenBakerCApi::append_json_string(r_out, GardenBakerCApi::base64_encode(px.ptr(), static_cast<size_t>(px.size())));
	}
	if (p_item.has("stex_bytes")) {
		const PackedByteArray stex = p_item["stex_bytes"];
		r_out.append(",\"stex_base64\":");
		GardenBakerCApi::append_json_string(r_out, GardenBakerCApi::base64_encode(stex.ptr(), static_cast<size_t>(stex.size())));
	}
	r_out.push_back('}');
}

std::string build_skin_tint_json(const Array &p_results, const Ref<GpakWriter> &p_writer, bool p_all_ok, const std::string &p_err) {
	std::string out = "{\"ok\":";
	out.append(p_all_ok ? "true" : "false");
	if (!p_err.empty()) {
		out.append(",\"error\":");
		GardenBakerCApi::append_json_string(out, p_err);
	}
	if (p_writer.is_valid()) {
		out.append(",\"written_chunks\":");
		GardenBakerCApi::append_variant_json(out, p_writer->get_written_chunks());
		out.append(",\"entry_count\":");
		out.append(std::to_string(static_cast<int64_t>(p_writer->get_entry_count())));
	}
	out.append(",\"results\":[");
	for (int64_t i = 0; i < p_results.size(); i++) {
		if (i > 0) {
			out.push_back(',');
		}
		append_skin_item_json(out, Dictionary(p_results[i]));
	}
	out.append("]}");
	return out;
}

bool open_optional_gpak(const GardenBakerCApi::SkinTintRequest &p_req, Ref<GpakWriter> &r_writer, std::string &r_err) {
	if (p_req.output_gpak_path.is_empty()) {
		return true;
	}
	r_writer.instantiate();
	const Error err = r_writer->open(p_req.output_gpak_path, 0, p_req.mount_prefix, p_req.is_delta, p_req.zstd_level);
	if (err != OK) {
		r_err = "Failed to open output GPAK writer (err " + std::to_string(static_cast<int>(err)) + ")";
		return false;
	}
	return true;
}

void mark_gpak_items_failed(Array &r_results, const std::string &p_reason) {
	const String err_msg = String::utf8(p_reason.c_str());
	for (int64_t i = 0; i < r_results.size(); i++) {
		Dictionary item = r_results[i];
		if (bool(item.get("ok", false)) && !item.has("rgba8")) {
			item["ok"] = false;
			item["error"] = err_msg;
			r_results[i] = item;
		}
	}
}

std::string finalize_optional_gpak(const Ref<GpakWriter> &p_writer, Array &r_results, bool &r_all_ok) {
	if (!p_writer.is_valid()) {
		return std::string();
	}
	if (!r_all_ok) {
		p_writer->abort();
		const std::string reason = "GPAK output discarded because one or more batch items failed";
		mark_gpak_items_failed(r_results, reason);
		return reason;
	}
	const Error ferr = p_writer->finish();
	if (ferr != OK) {
		r_all_ok = false;
		const std::string reason = "GpakWriter finish failed (err " + std::to_string(static_cast<int>(ferr)) + ")";
		mark_gpak_items_failed(r_results, reason);
		return reason;
	}
	return std::string();
}

} // namespace

extern "C" {

int32_t garden_baker_hair_bake_v1(
		const char *p_request_json,
		char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Dictionary spec;
		std::string err;
		if (!GardenBakerCApi::parse_hair_request_json(p_request_json, spec, err)) {
			write_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		const Dictionary res = GardenBaker::bake_hair_strands_v1(spec);
		if (!write_result_json(r_result_json, GardenBakerCApi::build_hair_result_json(res))) {
			return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
		}
		return bool(res.get("ok", false)) ? 0 : 1;
	} catch (const std::exception &e) {
		write_error_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		write_error_noexcept(r_result_json, "Unhandled exception in garden_baker_hair_bake_v1");
		return 1;
	}
}

int32_t garden_baker_skin_tint_batch_v1(
		const char *p_request_json,
		char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		GardenBakerCApi::SkinTintRequest req;
		std::string err;
		if (!GardenBakerCApi::parse_skin_tint_request_json(p_request_json, req, err)) {
			write_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		Ref<GpakWriter> writer;
		if (!open_optional_gpak(req, writer, err)) {
			write_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
			return 1;
		}
		GardenBaker::BakerCpuBackend backend;
		Array results = GardenBaker::execute_skin_tint_batch(&backend, req.items, writer);
		bool all_ok = true;
		for (int64_t i = 0; i < results.size(); i++) {
			all_ok = all_ok && bool(Dictionary(results[i]).get("ok", false));
		}
		const std::string fin_err = finalize_optional_gpak(writer, results, all_ok);
		if (!write_result_json(r_result_json, build_skin_tint_json(results, writer, all_ok, fin_err))) {
			return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
		}
		return all_ok ? 0 : 1;
	} catch (const std::exception &e) {
		write_error_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		write_error_noexcept(r_result_json, "Unhandled exception in garden_baker_skin_tint_batch_v1");
		return 1;
	}
}

int32_t garden_baker_npc_rig_batch_v1(
		const char *p_request_json,
		char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		GardenBakerCApi::NpcRigRequest req;
		std::string err;
		if (!GardenBakerCApi::parse_npc_rig_request_json(p_request_json, req, err)) {
			write_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		Dictionary res = GardenBaker::execute_npc_rigs_batch(req.radicle_lib_path, req.specs, req.max_threads);
		const int unbakeable = int(res.get("unbakeable", 0));
		const PackedStringArray errors = res.get("errors", PackedStringArray());
		const bool ok = (unbakeable == 0 && errors.is_empty());
		res["ok"] = ok;
		std::string json;
		GardenBakerCApi::append_dict_json(json, res);
		if (!write_result_json(r_result_json, json)) {
			return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
		}
		return ok ? 0 : 1;
	} catch (const std::exception &e) {
		write_error_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		write_error_noexcept(r_result_json, "Unhandled exception in garden_baker_npc_rig_batch_v1");
		return 1;
	}
}

} // extern "C"
