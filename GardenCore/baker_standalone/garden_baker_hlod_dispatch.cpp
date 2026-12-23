/**************************************************************************/
/*  garden_baker_hlod_dispatch.cpp                                        */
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

#include "garden_baker_world_dispatch.h"

#include "baker_hlod_ao_self.h"
#include "baker_hlod_atlas_rebake.h"
#include "baker_hlod_layer.h"
#include "baker_hlod_layers_pack.h"
#include "baker_hlod_mega_chunks.h"
#include "baker_hlod_mips.h"
#include "baker_lod_select.h"
#include "baker_nif_geom.h"

#include "core/io/image.h"

namespace GardenBakerWorldApi {

namespace {

Dictionary make_hlod_error(const std::string &p_msg) {
	Dictionary err;
	err["ok"] = false;
	err["error_message"] = String::utf8(p_msg.c_str());
	return err;
}

bool hlod_select_spec_valid(const Dictionary &p_spec) {
	const PackedInt32Array levels = p_spec.get("levels", PackedInt32Array());
	const int64_t n = levels.size();
	if (n <= 0) {
		return false;
	}
	const PackedInt32Array parents = p_spec.get("parents", PackedInt32Array());
	const PackedVector3Array smin = p_spec.get("subtree_min", PackedVector3Array());
	const PackedVector3Array smax = p_spec.get("subtree_max", PackedVector3Array());
	const PackedVector3Array nmin = p_spec.get("node_min", PackedVector3Array());
	const PackedVector3Array nmax = p_spec.get("node_max", PackedVector3Array());
	const PackedByteArray has_rec = p_spec.get("has_record", PackedByteArray());
	const PackedInt32Array coff = p_spec.get("children_offsets", PackedInt32Array());
	return parents.size() == n && smin.size() == n && smax.size() == n && nmin.size() == n && nmax.size() == n &&
			has_rec.size() == n && coff.size() == n + 1;
}

Dictionary run_select_nodes(const Dictionary &p_spec) {
	if (!hlod_select_spec_valid(p_spec)) {
		return make_hlod_error("select_nodes requires matching non-empty levels/parents/subtree_min/subtree_max/node_min/node_max/has_record and children_offsets of length n+1");
	}
	Dictionary out;
	out["ok"] = true;
	out["indices"] = GardenBaker::select_hlod_nodes_batch(p_spec);
	return out;
}

Dictionary run_layers_batch(const Dictionary &p_spec) {
	if (!p_spec.has("specs") || p_spec["specs"].get_type() != Variant::ARRAY) {
		return make_hlod_error("layers_batch requires 'specs' array");
	}
	const Array specs = p_spec["specs"];
	const Array layers = GardenBaker::bake_hlod_layers_batch(specs, int(p_spec.get("max_threads", 0)));
	int64_t failed_count = 0;
	for (int64_t i = 0; i < layers.size(); i++) {
		const PackedByteArray bytes = layers[i];
		if (bytes.is_empty()) {
			failed_count++;
		}
	}
	const bool size_mismatch = (layers.size() != specs.size());
	const bool all_ok = (!size_mismatch && failed_count == 0);
	Dictionary out;
	out["ok"] = all_ok;
	out["failed_count"] = failed_count;
	out["layers"] = layers;
	if (!all_ok) {
		out["error_message"] = String::utf8(size_mismatch ? "layers_batch returned unexpected layer count" : "One or more HLOD batch specs failed or were skipped");
	}
	return out;
}

Dictionary run_mega_chunks(const Dictionary &p_spec) {
	Dictionary out = GardenBaker::build_hlod_mega_chunks_v1(p_spec);
	if (!bool(out.get("ok", false))) {
		return out;
	}
	const Array results = out.get("results", Array());
	for (int64_t i = 0; i < results.size(); i++) {
		if (results[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary res = results[i];
		if (!bool(res.get("ok", false))) {
			out["ok"] = false;
			const String msg = String(res.get("error_message", ""));
			out["error_message"] = msg.is_empty() ? String("One or more mega_chunks surface jobs failed") : msg;
			return out;
		}
	}
	if (out.has("dag") && out["dag"].get_type() == Variant::DICTIONARY) {
		const Dictionary dag = out["dag"];
		if (!bool(dag.get("ok", false))) {
			out["ok"] = false;
			const String msg = String(dag.get("error_message", ""));
			out["error_message"] = msg.is_empty() ? String("mega_chunks DAG build failed") : msg;
		}
	}
	return out;
}

Dictionary run_decode_dds(const Dictionary &p_spec) {
	Ref<Image> img;
	img.instantiate();
	if (img->load_dds_from_buffer(p_spec.get("dds_bytes", PackedByteArray())) != OK || img->decompress() != OK) {
		return make_hlod_error("decode_dds requires 'dds_bytes' holding a 2D BC1/BC2/BC3/BC4/BC5/BC7 DDS");
	}
	PackedByteArray rgba8 = img->get_data();
	if (rgba8.resize(int64_t(img->get_width()) * img->get_height() * 4) != OK) {
		return make_hlod_error("decode_dds ran out of memory");
	}
	Dictionary out;
	out["ok"] = true;
	out["width"] = img->get_width();
	out["height"] = img->get_height();
	out["rgba8"] = rgba8;
	return out;
}

Dictionary run_unwrap(const Dictionary &p_spec) {
	std::vector<GardenBaker::MeshSurfaceSpec> surfaces(1);
	surfaces[0].vertices = p_spec.get("positions", PackedVector3Array());
	surfaces[0].normals = p_spec.get("normals", PackedVector3Array());
	surfaces[0].indices = p_spec.get("indices", PackedInt32Array());
	for (int64_t i = 0; i < surfaces[0].normals.size(); i++) {
		surfaces[0].normals.write[i] = surfaces[0].normals[i].normalized();
	}
	Vector2i hint;
	if (!GardenBaker::nif_conv_detail::nif_unwrap_surfaces(surfaces, float(double(p_spec.get("texel_size", 0.0))), hint) || surfaces.empty()) {
		return make_hlod_error("unwrap requires matching 'positions' and 'normals', in-range triangle 'indices' with area and 'texel_size' > 0");
	}
	Dictionary out;
	out["ok"] = true;
	out["positions"] = surfaces[0].vertices;
	out["normals"] = surfaces[0].normals;
	out["uv2"] = surfaces[0].uv2s;
	out["indices"] = surfaces[0].indices;
	out["width"] = hint.x;
	out["height"] = hint.y;
	return out;
}

} // namespace

Dictionary dispatch_hlod_op(const std::string &p_op, const Dictionary &p_spec) {
	if (p_op == "layers") {
		return GardenBaker::bake_hlod_layers_v1(p_spec, nullptr);
	}
	if (p_op == "mega_chunks") {
		return run_mega_chunks(p_spec);
	}
	if (p_op == "mips") {
		return GardenBaker::bake_hlod_mips_v1(p_spec);
	}
	if (p_op == "ao_self") {
		return GardenBaker::bake_hlod_ao_self_v1(p_spec);
	}
	if (p_op == "atlas_rebake") {
		return GardenBaker::rebake_hlod_atlas_v1(p_spec);
	}
	if (p_op == "select_nodes") {
		return run_select_nodes(p_spec);
	}
	if (p_op == "layers_batch") {
		return run_layers_batch(p_spec);
	}
	if (p_op == "decode_dds") {
		return run_decode_dds(p_spec);
	}
	if (p_op == "unwrap") {
		return run_unwrap(p_spec);
	}
	return make_hlod_error("Unknown HLOD op: " + p_op);
}

} // namespace GardenBakerWorldApi
