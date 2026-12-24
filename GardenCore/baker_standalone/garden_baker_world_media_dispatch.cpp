/**************************************************************************/
/*  garden_baker_world_media_dispatch.cpp                                 */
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

#include "garden_baker_world_media_dispatch.h"

#include "baker_cpu_fft.h"
#include "baker_cubemap_layer.h"
#include "baker_detail_mask.h"
#include "baker_exterior_cell_refs.h"
#include "baker_hex_fft.h"
#include "baker_sun_cookie.h"
#include "garden_baker_world_extras_parse.h"

#include <string>

namespace GardenBakerWorldExtras {

namespace {

Dictionary run_normal_to_height(const Dictionary &p_spec) {
	GardenBaker::NormalToHeightJob job;
	std::string err;
	if (!read_bytes_field(p_spec, "normal_pixels", job.normal_pixels, err)) {
		return make_extras_error(err);
	}
	job.width = int(p_spec.get("width", 0));
	job.height = int(p_spec.get("height", 0));
	job.bytes_per_pixel = int(p_spec.get("bytes_per_pixel", 4));
	job.green_down = bool(p_spec.get("green_down", true));
	job.max_side = int(p_spec.get("max_side", 1024));
	job.low_cut_fraction = float(double(p_spec.get("low_cut_fraction", 0.0)));
	job.clip_tail = float(double(p_spec.get("clip_tail", 0.01)));
	const int out_fmt = int(p_spec.get("output_format", GardenBaker::FORMAT_R16));
	if (job.width <= 0 || job.height <= 0 || job.normal_pixels.is_empty()) {
		return make_extras_error("normal_to_height requires positive width, height, and normal_pixels");
	}
	GardenBaker::NormalHeightSolveOutput solved;
	const Error rc = GardenBaker::solve_normal_to_height_cpu(job, solved);
	if (rc != OK) {
		return make_extras_error("solve_normal_to_height_cpu failed with error " + std::to_string(int(rc)));
	}
	PackedByteArray encoded;
	if (out_fmt == GardenBaker::FORMAT_R32F) {
		GardenBaker::encode_heights_to_r32f(solved.raw_heights, encoded);
	} else {
		GardenBaker::encode_heights_to_r16(solved.normalized_heights, encoded);
	}
	Dictionary res;
	res["ok"] = true;
	res["op"] = "normal_to_height";
	res["width"] = solved.width;
	res["height"] = solved.height;
	res["scale"] = double(solved.scale);
	res["reference_offset"] = double(solved.reference_offset);
	res["slope_residual"] = double(solved.slope_residual);
	res["output_format"] = out_fmt;
	res["bytes"] = encoded;
	if (bool(p_spec.get("include_floats", false))) {
		res["normalized_heights"] = solved.normalized_heights;
		res["raw_heights"] = solved.raw_heights;
	}
	return res;
}

Dictionary run_hex_fft2(const Dictionary &p_spec) {
	const int width = int(p_spec.get("width", 0));
	const int height = int(p_spec.get("height", 0));
	const bool inverse = bool(p_spec.get("inverse", false));
	PackedFloat64Array re;
	PackedFloat64Array im;
	std::string err;
	if (!read_f64_field(p_spec, "re", re, err) || !read_f64_field(p_spec, "im", im, err)) {
		return make_extras_error(err);
	}
	const int64_t expected = static_cast<int64_t>(width) * static_cast<int64_t>(height);
	if (width <= 0 || height <= 0 || re.size() != expected || im.size() != expected) {
		return make_extras_error("hex_fft2 requires power-of-two width/height and matching re/im arrays");
	}
	const Error rc = GardenBaker::hex_fft2(re.ptrw(), im.ptrw(), width, height, inverse);
	if (rc != OK) {
		return make_extras_error("hex_fft2 failed with error " + std::to_string(int(rc)));
	}
	Dictionary res;
	res["ok"] = true;
	res["op"] = "hex_fft2";
	res["width"] = width;
	res["height"] = height;
	res["inverse"] = inverse;
	res["re"] = re;
	res["im"] = im;
	return res;
}

Dictionary run_cubemap_layer(const Dictionary &p_spec) {
	PackedByteArray rgba;
	PackedFloat64Array layer;
	std::string err;
	if (!read_bytes_field(p_spec, "rgba", rgba, err) || !read_f64_field(p_spec, "layer", layer, err)) {
		return make_extras_error(err);
	}
	const int width = int(p_spec.get("width", 0));
	const int height = int(p_spec.get("height", 0));
	const int layer_w = int(p_spec.get("layer_width", 0));
	const int layer_h = int(p_spec.get("layer_height", 0));
	const bool chain = bool(p_spec.get("chain", false));
	const PackedByteArray out = GardenBaker::bake_cubemap_layer(rgba, width, height, layer, layer_w, layer_h, chain);
	if (out.is_empty()) {
		return make_extras_error("bake_cubemap_layer rejected input dimensions or buffers");
	}
	Dictionary res;
	res["ok"] = true;
	res["op"] = "cubemap_layer";
	res["rgba"] = out;
	return res;
}

Dictionary run_cubemap_atlas_layer(const Dictionary &p_spec) {
	PackedByteArray rgba;
	PackedFloat64Array layer;
	GardenBaker::CubemapAtlasLayerArgs args;
	std::string err;
	const bool ok = read_bytes_field(p_spec, "rgba", rgba, err) &&
			read_f64_field(p_spec, "layer", layer, err) &&
			read_i32_field(p_spec, "source_levels", args.source_levels, err) &&
			read_f32_field(p_spec, "source_uvs", args.source_uvs, err);
	if (!ok) {
		return make_extras_error(err);
	}
	args.layer_width = int(p_spec.get("layer_width", 0));
	args.layer_height = int(p_spec.get("layer_height", 0));
	args.diffuse_width = int(p_spec.get("diffuse_width", 0));
	args.atlas_width = int(p_spec.get("atlas_width", 0));
	args.atlas_height = int(p_spec.get("atlas_height", 0));
	args.clamp = bool(p_spec.get("clamp", false));
	const PackedByteArray out = GardenBaker::bake_cubemap_atlas_layer(rgba, layer, args);
	if (out.is_empty()) {
		return make_extras_error("bake_cubemap_atlas_layer rejected input dimensions or buffers");
	}
	Dictionary res;
	res["ok"] = true;
	res["op"] = "cubemap_atlas_layer";
	res["rgba"] = out;
	return res;
}

bool convert_sun_patch(const Variant &p_val, Dictionary &r_out, std::string &r_err) {
	if (p_val.get_type() != Variant::DICTIONARY) {
		r_err = "sun_cookie patch must be an object";
		return false;
	}
	const Dictionary src = p_val;
	PackedVector3Array verts;
	PackedInt32Array indices;
	if (!read_vec3_array_field(src, "vertices", verts, r_err) || !read_i32_field(src, "indices", indices, r_err)) {
		return false;
	}
	r_out = Dictionary();
	r_out["alpha"] = double(src.get("alpha", 0.0));
	r_out["vertices"] = verts;
	r_out["indices"] = indices;
	return true;
}

Dictionary run_sun_cookie(const Dictionary &p_spec) {
	Dictionary spec = p_spec;
	std::string err;
	if (p_spec.has("to_light")) {
		PackedFloat64Array tl;
		if (!read_f64_field(p_spec, "to_light", tl, err) || tl.size() != 3) {
			return make_extras_error("sun_cookie to_light must have 3 finite numbers");
		}
		spec["to_light"] = Vector3(static_cast<real_t>(tl[0]), static_cast<real_t>(tl[1]), static_cast<real_t>(tl[2]));
	}
	if (!p_spec.has("patches") || p_spec["patches"].get_type() != Variant::ARRAY) {
		return make_extras_error("sun_cookie requires 'patches' array");
	}
	const Array raw_patches = p_spec["patches"];
	Array patches;
	for (int64_t i = 0; i < raw_patches.size(); i++) {
		Dictionary patch;
		if (!convert_sun_patch(raw_patches[i], patch, err)) {
			return make_extras_error(err);
		}
		patches.push_back(patch);
	}
	spec["patches"] = patches;
	if (p_spec.has("holes") && p_spec["holes"].get_type() == Variant::ARRAY) {
		const Array raw_holes = p_spec["holes"];
		Array holes;
		for (int64_t i = 0; i < raw_holes.size(); i++) {
			Dictionary holder;
			holder["h"] = raw_holes[i];
			PackedVector3Array hv;
			if (!read_vec3_array_field(holder, "h", hv, err)) {
				return make_extras_error(err);
			}
			holes.push_back(hv);
		}
		spec["holes"] = holes;
	}
	Dictionary out = GardenBaker::bake_sun_cookie(spec);
	if (!bool(out.get("ok", false))) {
		out["error"] = "bake_sun_cookie rejected input parameters or geometry";
	}
	return out;
}

} // namespace

Dictionary dispatch_water_fft_cpu(const Dictionary &p_root) {
	const Dictionary spec = (p_root.has("spec") && p_root["spec"].get_type() == Variant::DICTIONARY) ? Dictionary(p_root["spec"]) : p_root;
	std::string op = p_root.has("op") ? String(p_root["op"]).std_string() : "";
	if (op.empty() && spec.has("normal_pixels")) {
		op = "normal_to_height";
	}
	if (op == "normal_to_height") {
		return run_normal_to_height(spec);
	}
	if (op == "hex_fft2") {
		return run_hex_fft2(spec);
	}
	if (op == "water_wave") {
		return make_extras_error("water/ocean wave FFT (baker_gpu_wave*.cpp) requires RenderingDevice GPU backend; CPU FFT only provides normal_to_height and hex_fft2");
	}
	return make_extras_error("Unsupported FFT op: " + op);
}

Dictionary dispatch_detail_mask_bake(const Dictionary &p_root) {
	const Dictionary src = (p_root.has("spec") && p_root["spec"].get_type() == Variant::DICTIONARY) ? Dictionary(p_root["spec"]) : p_root;
	Dictionary spec = src;
	std::string err;
	const bool ok = read_dict_f64_opt(src, "heights", spec, err) &&
			read_dict_f64_opt(src, "world_to_local", spec, err) &&
			read_dict_f64_opt(src, "bounds_min", spec, err) &&
			read_dict_f64_opt(src, "bounds_max", spec, err) &&
			read_dict_f64_opt(src, "scales", spec, err) &&
			read_dict_i32_opt(src, "kinds", spec, err) &&
			read_dict_i32_opt(src, "mesh_indices", spec, err) &&
			read_dict_f64_opt(src, "mesh_triangles", spec, err) &&
			read_dict_i32_opt(src, "mesh_tri_offsets", spec, err);
	if (!ok) {
		return make_extras_error(err);
	}
	return GardenBaker::bake_detail_mask_v1(spec);
}

Dictionary dispatch_cubemap_sun_bake(const Dictionary &p_root) {
	const Dictionary spec = (p_root.has("spec") && p_root["spec"].get_type() == Variant::DICTIONARY) ? Dictionary(p_root["spec"]) : p_root;
	const std::string op = p_root.has("op") ? String(p_root["op"]).std_string() : "";
	if (op == "cubemap_layer") {
		return run_cubemap_layer(spec);
	}
	if (op == "cubemap_atlas_layer") {
		return run_cubemap_atlas_layer(spec);
	}
	if (op == "sun_cookie") {
		return run_sun_cookie(spec);
	}
	return make_extras_error("Unsupported cubemap/sun op (expected cubemap_layer, cubemap_atlas_layer, or sun_cookie): " + op);
}

Dictionary dispatch_exterior_cell_refs(const Dictionary &p_root) {
	const Dictionary spec = (p_root.has("spec") && p_root["spec"].get_type() == Variant::DICTIONARY) ? Dictionary(p_root["spec"]) : p_root;
	return GardenBaker::read_exterior_cell_refs_v1(spec);
}

} // namespace GardenBakerWorldExtras
