/**************************************************************************/
/*  garden_baker_meshes_api.cpp                                           */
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

#include "garden_baker_meshes_api.h"

#include "baker_cpu_backend.h"
#include "baker_dds_batch.h"
#include "baker_nif_converter.h"
#include "baker_openpbr_heights.h"
#include "baker_openpbr_slots.h"
#include "garden_baker_json.h"
#include "garden_baker_meshes_json.h"

#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

namespace {

bool set_result_json(char **r_result_json, const std::string &p_json) {
	if (r_result_json == nullptr) {
		return true;
	}
	char *buf = static_cast<char *>(std::malloc(p_json.size() + 1));
	if (buf == nullptr) {
		*r_result_json = nullptr;
		return false;
	}
	if (!p_json.empty()) {
		std::memcpy(buf, p_json.data(), p_json.size());
	}
	buf[p_json.size()] = '\0';
	*r_result_json = buf;
	return true;
}

void set_error_noexcept(char **r_result_json, const char *p_msg) noexcept {
	if (r_result_json == nullptr) {
		return;
	}
	*r_result_json = nullptr;
	try {
		set_result_json(r_result_json, GardenBakerCApi::make_error_json(p_msg != nullptr ? p_msg : "Unhandled exception"));
	} catch (...) {
		*r_result_json = nullptr;
	}
}

int32_t open_optional_writer(const GardenBakerMeshes::WriterOptions &p_opts, Ref<GpakWriter> &r_writer, std::string &r_err) {
	if (p_opts.output_gpak_path.is_empty()) {
		return 0;
	}
	r_writer.instantiate();
	const Error err = r_writer->open(
			p_opts.output_gpak_path,
			p_opts.max_chunk_bytes,
			p_opts.mount_prefix,
			p_opts.is_delta,
			p_opts.zstd_level);
	if (err != OK) {
		r_writer = Ref<GpakWriter>();
		r_err = "Failed to open output GPAK writer (err " + std::to_string(static_cast<int>(err)) + ")";
		return static_cast<int32_t>(err);
	}
	return 0;
}

int32_t finish_and_emit_json(
		const std::string &p_mode,
		const Array &p_results,
		const Ref<GpakWriter> &p_writer,
		char **r_result_json) {
	bool all_ok = false;
	std::string json = GardenBakerMeshes::build_batch_result_json(p_mode, p_results, p_writer.is_valid() ? p_writer.ptr() : nullptr, all_ok);
	if (p_writer.is_valid()) {
		if (all_ok || p_writer->get_entry_count() > 0) {
			const Error fin_err = p_writer->finish();
			if (fin_err != OK) {
				set_result_json(r_result_json, GardenBakerCApi::make_error_json("GpakWriter finish failed (err " + std::to_string(static_cast<int>(fin_err)) + ")"));
				return static_cast<int32_t>(fin_err);
			}
		} else {
			p_writer->abort();
		}
		json = GardenBakerMeshes::build_batch_result_json(p_mode, p_results, p_writer.ptr(), all_ok);
	}
	if (!set_result_json(r_result_json, json)) {
		return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
	}
	return all_ok ? 0 : 1;
}

void configure_cpu_backend(const Dictionary &p_req, GardenBaker::BakerCpuBackend &r_backend) {
	if (p_req.has("vram_budget_mb")) {
		r_backend.set_vram_budget_mb(int(p_req["vram_budget_mb"]));
	}
}

int32_t run_openpbr_mode(
		const std::string &p_mode,
		const Array &p_specs,
		const Ref<GpakWriter> &p_writer,
		GardenBaker::BakerCpuBackend &r_backend,
		Array &r_results) {
	if (p_mode == "slots") {
		r_results = GardenBaker::execute_openpbr_slots_batch(&r_backend, p_specs, p_writer);
		return 0;
	}
	if (p_mode == "haze_retro") {
		r_results = GardenBaker::execute_openpbr_haze_retro_batch(&r_backend, p_specs, p_writer);
		return 0;
	}
	if (p_mode == "heights") {
		r_results = GardenBaker::execute_openpbr_heights_batch(&r_backend, p_specs, p_writer);
		return 0;
	}
	return static_cast<int32_t>(ERR_INVALID_PARAMETER);
}

} // namespace

extern "C" {

int32_t garden_baker_dds_bake_batch_v1(const char *p_request_json, char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Dictionary req;
		GardenBakerMeshes::WriterOptions wopts;
		Array raw_specs;
		std::string err;
		if (!GardenBakerMeshes::parse_request_object(p_request_json, req, err) ||
				!GardenBakerMeshes::extract_writer_options(req, wopts, err) ||
				!GardenBakerMeshes::extract_specs_array(req, raw_specs, err)) {
			set_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		Array specs;
		for (int64_t i = 0; i < raw_specs.size(); i++) {
			Dictionary conv;
			if (!GardenBakerMeshes::convert_dds_spec(Dictionary(raw_specs[i]), conv, err)) {
				set_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
				return static_cast<int32_t>(ERR_INVALID_PARAMETER);
			}
			specs.push_back(conv);
		}
		Ref<GpakWriter> writer;
		const int32_t open_rc = open_optional_writer(wopts, writer, err);
		if (open_rc != 0) {
			set_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
			return open_rc;
		}
		GardenBaker::BakerCpuBackend backend;
		configure_cpu_backend(req, backend);
		const Array results = GardenBaker::execute_dds_stex_batch(&backend, specs, writer);
		return finish_and_emit_json(std::string(), results, writer, r_result_json);
	} catch (const std::exception &e) {
		set_error_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_error_noexcept(r_result_json, "Unhandled exception in garden_baker_dds_bake_batch_v1");
		return 1;
	}
}

int32_t garden_baker_nif_convert_batch_v1(const char *p_request_json, char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Dictionary req;
		GardenBakerMeshes::WriterOptions wopts;
		Array raw_specs;
		std::string err;
		if (!GardenBakerMeshes::parse_request_object(p_request_json, req, err) ||
				!GardenBakerMeshes::extract_writer_options(req, wopts, err) ||
				!GardenBakerMeshes::extract_specs_array(req, raw_specs, err)) {
			set_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		if (!req.has("radicle_lib_path") || req["radicle_lib_path"].get_type() != Variant::STRING ||
				String(req["radicle_lib_path"]).is_empty()) {
			set_result_json(r_result_json, GardenBakerCApi::make_error_json("radicle_lib_path is required and must be a non-empty string"));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		Array specs;
		for (int64_t i = 0; i < raw_specs.size(); i++) {
			Dictionary conv;
			const int32_t rc = GardenBakerMeshes::convert_nif_spec(Dictionary(raw_specs[i]), conv, err);
			if (rc != 0) {
				set_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
				return rc;
			}
			specs.push_back(conv);
		}
		Ref<GpakWriter> writer;
		const int32_t open_rc = open_optional_writer(wopts, writer, err);
		if (open_rc != 0) {
			set_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
			return open_rc;
		}
		const Array results = GardenBaker::execute_nif_batch_to_gpak(String(req["radicle_lib_path"]), specs, writer, { wopts.cluster_tree_path, wopts.cluster_tree_names_root });
		return finish_and_emit_json(std::string(), results, writer, r_result_json);
	} catch (const std::exception &e) {
		set_error_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_error_noexcept(r_result_json, "Unhandled exception in garden_baker_nif_convert_batch_v1");
		return 1;
	}
}

int32_t garden_baker_openpbr_pack_v1(const char *p_request_json, char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Dictionary req;
		GardenBakerMeshes::WriterOptions wopts;
		Array raw_specs;
		std::string err;
		if (!GardenBakerMeshes::parse_request_object(p_request_json, req, err) ||
				!GardenBakerMeshes::extract_writer_options(req, wopts, err) ||
				!GardenBakerMeshes::extract_specs_array(req, raw_specs, err)) {
			set_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		if (!req.has("mode") || req["mode"].get_type() != Variant::STRING) {
			set_result_json(r_result_json, GardenBakerCApi::make_error_json("mode is required ('slots', 'haze_retro', or 'heights')"));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		const std::string mode = String(req["mode"]).std_string();
		if (mode != "slots" && mode != "haze_retro" && mode != "heights") {
			set_result_json(r_result_json, GardenBakerCApi::make_error_json("unsupported mode '" + mode + "' (expected 'slots', 'haze_retro', or 'heights')"));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		Array specs;
		for (int64_t i = 0; i < raw_specs.size(); i++) {
			Dictionary conv;
			if (!GardenBakerMeshes::convert_openpbr_spec(Dictionary(raw_specs[i]), mode, conv, err)) {
				set_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
				return static_cast<int32_t>(ERR_INVALID_PARAMETER);
			}
			specs.push_back(conv);
		}
		Ref<GpakWriter> writer;
		const int32_t open_rc = open_optional_writer(wopts, writer, err);
		if (open_rc != 0) {
			set_result_json(r_result_json, GardenBakerCApi::make_error_json(err));
			return open_rc;
		}
		GardenBaker::BakerCpuBackend backend;
		configure_cpu_backend(req, backend);
		Array results;
		run_openpbr_mode(mode, specs, writer, backend, results);
		return finish_and_emit_json(mode, results, writer, r_result_json);
	} catch (const std::exception &e) {
		set_error_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_error_noexcept(r_result_json, "Unhandled exception in garden_baker_openpbr_pack_v1");
		return 1;
	}
}

} // extern "C"
