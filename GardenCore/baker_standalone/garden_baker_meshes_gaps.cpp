/**************************************************************************/
/*  garden_baker_meshes_gaps.cpp                                          */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/**************************************************************************/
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

#include "garden_baker_meshes_gaps.h"

#include "baker_hex_tiling.h"
#include "baker_scene_emitter.h"
#include "baker_vertex_occlusion.h"
#include "garden_baker_json.h"
#include "garden_baker_meshes_gaps_coerce.h"
#include "garden_baker_meshes_json.h"
#include "scene/resources/surface_tool.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <locale>
#include <sstream>
#include <string>

extern bool (*array_mesh_lightmap_unwrap_callback)(
		float p_texel_size,
		const float *p_vertices,
		const float *p_normals,
		int p_vertex_count,
		const int *p_indices,
		int p_index_count,
		const uint8_t *p_cache_data,
		bool *r_use_cache,
		uint8_t **r_mesh_cache,
		int *r_mesh_cache_size,
		float **r_uv,
		int **r_vertex,
		int *r_vertex_count,
		int **r_index,
		int *r_index_count,
		int *r_size_hint_x,
		int *r_size_hint_y);

namespace {

bool set_json_out(char **r_out, const std::string &p_json) {
	if (r_out == nullptr) {
		return true;
	}
	char *buf = static_cast<char *>(std::malloc(p_json.size() + 1));
	if (buf == nullptr) {
		*r_out = nullptr;
		return false;
	}
	if (!p_json.empty()) {
		std::memcpy(buf, p_json.data(), p_json.size());
	}
	buf[p_json.size()] = '\0';
	*r_out = buf;
	return true;
}

void set_exc_out(char **r_out, const char *p_msg) noexcept {
	if (r_out == nullptr) {
		return;
	}
	*r_out = nullptr;
	try {
		set_json_out(r_out, GardenBakerCApi::make_error_json(p_msg != nullptr ? p_msg : "Unhandled exception"));
	} catch (...) {
		*r_out = nullptr;
	}
}

int32_t open_writer(const GardenBakerMeshes::WriterOptions &p_opts, Ref<GpakWriter> &r_writer, std::string &r_err) {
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

void append_f32_array_json(std::string &r_out, const PackedFloat32Array &p_arr) {
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << '[';
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			oss << ',';
		}
		const float v = p_arr[i];
		if (std::isfinite(v)) {
			oss << v;
		} else {
			oss << "null";
		}
	}
	oss << ']';
	r_out.append(oss.str());
}

void append_occ_item_json(std::string &r_out, const Variant &p_val) {
	if (p_val.get_type() == Variant::PACKED_FLOAT32_ARRAY) {
		append_f32_array_json(r_out, PackedFloat32Array(p_val));
		return;
	}
	if (p_val.get_type() == Variant::ARRAY) {
		const Array arr = p_val;
		r_out.push_back('[');
		for (int64_t i = 0; i < arr.size(); i++) {
			if (i > 0) {
				r_out.push_back(',');
			}
			append_occ_item_json(r_out, arr[i]);
		}
		r_out.push_back(']');
		return;
	}
	GardenBakerCApi::append_variant_json(r_out, p_val);
}

int32_t finish_scenes_json(const Array &p_results, const Ref<GpakWriter> &p_writer, char **r_out) {
	bool all_ok = false;
	std::string json = GardenBakerMeshes::build_batch_result_json(std::string(), p_results, p_writer.is_valid() ? p_writer.ptr() : nullptr, all_ok);
	if (p_writer.is_valid()) {
		if (all_ok || p_writer->get_entry_count() > 0) {
			const Error fin_err = p_writer->finish();
			if (fin_err != OK) {
				set_json_out(r_out, GardenBakerCApi::make_error_json("GpakWriter finish failed (err " + std::to_string(static_cast<int>(fin_err)) + ")"));
				return static_cast<int32_t>(fin_err);
			}
		} else {
			p_writer->abort();
		}
		json = GardenBakerMeshes::build_batch_result_json(std::string(), p_results, p_writer.ptr(), all_ok);
	}
	return set_json_out(r_out, json) ? (all_ok ? 0 : 1) : static_cast<int32_t>(ERR_OUT_OF_MEMORY);
}

} // namespace

extern "C" {

int32_t garden_baker_detect_hex_lattice_batch_v1(const char *p_request_json, char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Dictionary req;
		Array raw_specs;
		std::string err;
		if (!GardenBakerMeshes::parse_request_object(p_request_json, req, err) ||
				!GardenBakerMeshes::extract_specs_array(req, raw_specs, err)) {
			set_json_out(r_result_json, GardenBakerCApi::make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		Array specs;
		for (int64_t i = 0; i < raw_specs.size(); i++) {
			Dictionary conv;
			if (!GardenBakerMeshesGaps::convert_hex_spec(Dictionary(raw_specs[i]), conv, err)) {
				set_json_out(r_result_json, GardenBakerCApi::make_error_json(err));
				return static_cast<int32_t>(ERR_INVALID_PARAMETER);
			}
			specs.push_back(conv);
		}
		const Array results = GardenBaker::execute_hex_lattice_batch(specs);
		bool all_ok = false;
		const std::string json = GardenBakerMeshes::build_batch_result_json(std::string(), results, nullptr, all_ok);
		return set_json_out(r_result_json, json) ? (all_ok ? 0 : 1) : static_cast<int32_t>(ERR_OUT_OF_MEMORY);
	} catch (const std::exception &e) {
		set_exc_out(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_exc_out(r_result_json, "Unhandled exception in garden_baker_detect_hex_lattice_batch_v1");
		return 1;
	}
}

int32_t garden_baker_bake_mesh_scenes_batch_v1(const char *p_request_json, char **r_result_json) {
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
			set_json_out(r_result_json, GardenBakerCApi::make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		Array specs;
		for (int64_t i = 0; i < raw_specs.size(); i++) {
			Dictionary conv;
			if (!GardenBakerMeshesGaps::convert_scene_spec(Dictionary(raw_specs[i]), conv, err)) {
				set_json_out(r_result_json, GardenBakerCApi::make_error_json(err));
				return static_cast<int32_t>(ERR_INVALID_PARAMETER);
			}
			specs.push_back(conv);
		}
		Ref<GpakWriter> writer;
		const int32_t open_rc = open_writer(wopts, writer, err);
		if (open_rc != 0) {
			set_json_out(r_result_json, GardenBakerCApi::make_error_json(err));
			return open_rc;
		}
		const Array results = GardenBaker::execute_mesh_scenes_batch(specs, writer);
		return finish_scenes_json(results, writer, r_result_json);
	} catch (const std::exception &e) {
		set_exc_out(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_exc_out(r_result_json, "Unhandled exception in garden_baker_bake_mesh_scenes_batch_v1");
		return 1;
	}
}

int32_t garden_baker_bake_vertex_occlusion_batch_v1(const char *p_request_json, char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Dictionary req;
		Array raw_specs;
		std::string err;
		if (!GardenBakerMeshes::parse_request_object(p_request_json, req, err) ||
				!GardenBakerMeshes::extract_specs_array(req, raw_specs, err)) {
			set_json_out(r_result_json, GardenBakerCApi::make_error_json(err));
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		Array specs;
		for (int64_t i = 0; i < raw_specs.size(); i++) {
			Dictionary conv;
			if (!GardenBakerMeshesGaps::convert_occlusion_spec(Dictionary(raw_specs[i]), conv, err)) {
				set_json_out(r_result_json, GardenBakerCApi::make_error_json(err));
				return static_cast<int32_t>(ERR_INVALID_PARAMETER);
			}
			specs.push_back(conv);
		}
		const Array results = GardenBaker::bake_vertex_occlusion_batch(specs);
		std::string json = "{\"ok\":true,\"backend\":\"cpu\",\"results\":[";
		for (int64_t i = 0; i < results.size(); i++) {
			if (i > 0) {
				json.push_back(',');
			}
			append_occ_item_json(json, results[i]);
		}
		json.append("]}");
		return set_json_out(r_result_json, json) ? 0 : static_cast<int32_t>(ERR_OUT_OF_MEMORY);
	} catch (const std::exception &e) {
		set_exc_out(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_exc_out(r_result_json, "Unhandled exception in garden_baker_bake_vertex_occlusion_batch_v1");
		return 1;
	}
}

int32_t garden_baker_nif_batch_capabilities_v1(const char *p_request_json, char **r_result_json) {
	(void)p_request_json;
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		garden_baker_install_real_nif_geom();
		const bool lods_ok = SurfaceTool::simplify_scale_func != nullptr && SurfaceTool::simplify_with_attrib_func != nullptr;
		const bool unwrap_ok = array_mesh_lightmap_unwrap_callback != nullptr;
		const bool geom_ok = lods_ok && unwrap_ok;
		std::string json = "{\"ok\":true,\"backend\":\"cpu\"";
		json.append(",\"nif_batch_geometry_passes_supported\":").append(geom_ok ? "true" : "false");
		json.append(",\"mesh_lods_supported\":").append(lods_ok ? "true" : "false");
		json.append(",\"lightmap_unwrap_supported\":").append(unwrap_ok ? "true" : "false");
		json.append(",\"cluster_trees_supported\":true");
		json.append(",\"meshoptimizer_linked\":").append(lods_ok ? "true" : "false");
		json.append(",\"xatlas_linked\":").append(unwrap_ok ? "true" : "false");
		json.append(",\"hex_lattice_supported\":true");
		json.append(",\"mesh_scenes_batch_supported\":true");
		json.append(",\"vertex_occlusion_batch_supported\":true");
		json.append(",\"scenery_geometry_linked\":true");
		json.append(",\"material_utils_linked\":false");
		json.append(",\"material_utils_reason\":\"Excluded: requires garden_texture_baker.h (RenderingDevice) and baker_skin_scatter*.cpp (Wave 3)\"}");
		return set_json_out(r_result_json, json) ? 0 : static_cast<int32_t>(ERR_OUT_OF_MEMORY);
	} catch (const std::exception &e) {
		set_exc_out(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_exc_out(r_result_json, "Unhandled exception in garden_baker_nif_batch_capabilities_v1");
		return 1;
	}
}

} // extern "C"
