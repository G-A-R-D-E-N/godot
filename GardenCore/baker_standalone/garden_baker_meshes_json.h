/**************************************************************************/
/*  garden_baker_meshes_json.h                                            */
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

#pragma once

#include "GardenCore/gpak/gpak_writer.h"
#include "core/variant/variant.h"

#include <string>

namespace GardenBakerMeshes {

struct WriterOptions {
	String output_gpak_path;
	int64_t max_chunk_bytes = 0;
	String mount_prefix;
	bool is_delta = false;
	int zstd_level = 3;
	String cluster_tree_path;
	String cluster_tree_names_root;
};

bool parse_request_object(const char *p_json, Dictionary &r_req, std::string &r_err);
bool extract_writer_options(const Dictionary &p_req, WriterOptions &r_opts, std::string &r_err);
bool extract_specs_array(const Dictionary &p_req, Array &r_raw_specs, std::string &r_err);

bool read_i32_array(const Variant &p_val, PackedInt32Array &r_out, std::string &r_err);
bool read_f32_array(const Variant &p_val, PackedFloat32Array &r_out, std::string &r_err);
Dictionary clone_dict_basic(const Dictionary &p_src, const char *p_skip_key = nullptr);

bool convert_dds_spec(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err);
bool convert_openpbr_spec(const Dictionary &p_raw, const std::string &p_mode, Dictionary &r_out, std::string &r_err);
int32_t convert_nif_spec(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err);

std::string build_batch_result_json(
		const std::string &p_mode,
		const Array &p_results,
		const GpakWriter *p_writer,
		bool &r_all_ok);

} // namespace GardenBakerMeshes
