/**************************************************************************/
/*  baker_hlod_atlas_rebake.cpp                                           */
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

#include "baker_hlod_atlas_rebake.h"

#include "baker_hlod_atlas_rebake_internal.h"
#include "garden_texture_baker.h"

#include "core/object/worker_thread_pool.h"
#include "core/variant/variant.h"

namespace GardenBaker {
namespace {

using namespace hlod_rebake_detail;

struct ParsedFloatImage {
	bool present = false;
	int width = 0;
	int height = 0;
	PackedFloat32Array data;
};

struct ParsedRgba8Image {
	bool present = false;
	int width = 0;
	int height = 0;
	PackedByteArray rgba;
};

struct RebakeOutputs {
	PackedFloat32Array normal;
	PackedFloat32Array mean_normals;
	PackedFloat32Array smooth_spec;
	PackedByteArray written;
};

struct OverlayOutputs {
	PackedFloat32Array albedo;
	PackedFloat32Array normal;
	PackedFloat32Array smooth_spec;
};

Dictionary make_error(const char *p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = String(p_msg);
	return out;
}

bool is_numeric(const Variant &p_v) {
	const Variant::Type t = p_v.get_type();
	return t == Variant::INT || t == Variant::FLOAT;
}

bool read_int_opt(const Dictionary &p_spec, const char *p_key, int p_default, int &r_out) {
	r_out = p_default;
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant v = p_spec.get(p_key, Variant());
	if (v.get_type() != Variant::INT) {
		return false;
	}
	const int64_t raw = int64_t(v);
	if (raw < INT32_MIN || raw > INT32_MAX) {
		return false;
	}
	r_out = int(raw);
	return true;
}

bool read_double_opt(const Dictionary &p_spec, const char *p_key, double p_default, double &r_out) {
	r_out = p_default;
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant v = p_spec.get(p_key, Variant());
	if (!is_numeric(v)) {
		return false;
	}
	r_out = double(v);
	return std::isfinite(r_out);
}

bool read_bool_opt(const Dictionary &p_spec, const char *p_key, bool p_default, bool &r_out) {
	r_out = p_default;
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant v = p_spec.get(p_key, Variant());
	if (v.get_type() != Variant::BOOL) {
		return false;
	}
	r_out = bool(v);
	return true;
}

bool all_finite(const float *p_ptr, int64_t p_count) {
	for (int64_t i = 0; i < p_count; i++) {
		if (!std::isfinite(p_ptr[i])) {
			return false;
		}
	}
	return true;
}

bool checked_rgba_elements(int p_w, int p_h, int64_t &r_count) {
	if (p_w < 1 || p_h < 1 || p_w > k_max_source_dim || p_h > k_max_source_dim) {
		return false;
	}
	int64_t pixels = 0;
	return checked_mul_i64(p_w, p_h, pixels) && checked_mul_i64(pixels, 4, r_count);
}

struct ParsedImageHeader {
	bool present = false;
	int width = 0;
	int height = 0;
	int64_t expected = 0;
	Dictionary dict;
};

bool parse_image_header(const Dictionary &p_spec, const char *p_key, ParsedImageHeader &r_hdr) {
	r_hdr = {};
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant v = p_spec.get(p_key, Variant());
	if (v.get_type() == Variant::NIL) {
		return true;
	}
	if (v.get_type() != Variant::DICTIONARY) {
		return false;
	}
	r_hdr.dict = v;
	if (r_hdr.dict.is_empty()) {
		return true;
	}
	const bool dims_ok = read_int_opt(r_hdr.dict, "width", 0, r_hdr.width) &&
			read_int_opt(r_hdr.dict, "height", 0, r_hdr.height) &&
			checked_rgba_elements(r_hdr.width, r_hdr.height, r_hdr.expected);
	r_hdr.present = dims_ok;
	return dims_ok;
}

bool parse_float_image(const Dictionary &p_spec, const char *p_key, ParsedFloatImage &r_out) {
	r_out = {};
	ParsedImageHeader hdr;
	if (!parse_image_header(p_spec, p_key, hdr)) {
		return false;
	}
	if (!hdr.present) {
		return true;
	}
	const Variant data_v = hdr.dict.get("data", Variant());
	if (data_v.get_type() != Variant::PACKED_FLOAT32_ARRAY) {
		return false;
	}
	r_out.data = data_v;
	if (int64_t(r_out.data.size()) != hdr.expected || !all_finite(r_out.data.ptr(), hdr.expected)) {
		return false;
	}
	r_out.width = hdr.width;
	r_out.height = hdr.height;
	r_out.present = true;
	return true;
}

bool parse_rgba8_image(const Dictionary &p_spec, const char *p_key, ParsedRgba8Image &r_out) {
	r_out = {};
	ParsedImageHeader hdr;
	if (!parse_image_header(p_spec, p_key, hdr)) {
		return false;
	}
	if (!hdr.present) {
		return true;
	}
	const Variant data_v = hdr.dict.get("rgba", Variant());
	if (data_v.get_type() != Variant::PACKED_BYTE_ARRAY) {
		return false;
	}
	r_out.rgba = data_v;
	if (int64_t(r_out.rgba.size()) < hdr.expected) {
		return false;
	}
	r_out.width = hdr.width;
	r_out.height = hdr.height;
	r_out.present = true;
	return true;
}

bool can_dispatch_parallel(WorkerThreadPool *p_pool, int p_count, int p_max_threads) {
	if (p_count <= 1 || p_max_threads == 1 || !p_pool || p_pool->get_thread_count() <= 1) {
		return false;
	}
	return p_pool->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			p_pool->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

void dispatch_group(void *p_ctx, int p_count, int p_max_threads, void (*p_worker)(void *, uint32_t), const char *p_label) {
	if (p_count <= 0) {
		return;
	}
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (!can_dispatch_parallel(pool, p_count, p_max_threads)) {
		for (int i = 0; i < p_count; i++) {
			p_worker(p_ctx, uint32_t(i));
		}
		return;
	}
	const int cap = std::max(1, std::min(p_count, pool->get_thread_count()));
	const int tasks = p_max_threads > 0 ? std::clamp(p_max_threads, 1, cap) : cap;
	const WorkerThreadPool::GroupID gid = pool->add_native_group_task(p_worker, p_ctx, p_count, tasks, true, p_label);
	pool->wait_for_group_task_completion(gid);
}

bool read_rebake_uv_arrays(const Dictionary &p_spec, PackedFloat32Array &r_atlas, PackedFloat32Array &r_source, PackedInt32Array &r_indices) {
	const Variant a_v = p_spec.get("atlas_uvs", PackedFloat32Array());
	const Variant s_v = p_spec.get("source_uvs", PackedFloat32Array());
	const Variant i_v = p_spec.get("indices", PackedInt32Array());
	if (a_v.get_type() != Variant::PACKED_FLOAT32_ARRAY || s_v.get_type() != Variant::PACKED_FLOAT32_ARRAY || i_v.get_type() != Variant::PACKED_INT32_ARRAY) {
		return false;
	}
	r_atlas = a_v;
	r_source = s_v;
	r_indices = i_v;
	if ((r_atlas.size() % 2) != 0 || (r_source.size() % 2) != 0 || (r_indices.size() % 3) != 0) {
		return false;
	}
	return all_finite(r_atlas.ptr(), r_atlas.size()) && all_finite(r_source.ptr(), r_source.size());
}

bool validate_rebake_indices(const PackedInt32Array &p_indices, int64_t p_atlas_len, int64_t p_source_len) {
	const int64_t min_verts = std::min(p_atlas_len, p_source_len) / 2;
	const int32_t *ptr = p_indices.ptr();
	for (int64_t i = 0; i < p_indices.size(); i++) {
		if (ptr[i] < 0 || int64_t(ptr[i]) >= min_verts) {
			return false;
		}
	}
	return true;
}

bool alloc_rebake_outputs(int p_size, RebakeOutputs &r_out) {
	int64_t pixels = 0;
	int64_t floats = 0;
	if (!checked_mul_i64(p_size, p_size, pixels) || !checked_mul_i64(pixels, 4, floats)) {
		return false;
	}
	return r_out.normal.resize(floats) == OK &&
			r_out.mean_normals.resize(floats) == OK &&
			r_out.smooth_spec.resize(floats) == OK &&
			r_out.written.resize(pixels) == OK;
}

void run_gutter_passes(RebakeScene &r_scene, int p_passes, int p_max_threads) {
	if (p_passes <= 0) {
		return;
	}
	const int64_t pixels = int64_t(r_scene.size) * int64_t(r_scene.size);
	std::vector<uint8_t> front(r_scene.out.written, r_scene.out.written + size_t(pixels));
	std::vector<uint8_t> next(size_t(pixels), 0);
	const int bands = (r_scene.size + k_raster_band_rows - 1) / k_raster_band_rows;
	for (int pass = 0; pass < p_passes; pass++) {
		GutterContext ctx{ r_scene.size, front.data(), next.data(), r_scene.out };
		dispatch_group(&ctx, bands, p_max_threads, &gutter_band_worker, "GardenBakerHlodAtlasGutter");
		front.swap(next);
	}
}

bool load_rebake_pyramids(const Dictionary &p_spec, RebakeScene &r_scene) {
	ParsedFloatImage norm_src;
	ParsedFloatImage spec_src;
	if (!parse_float_image(p_spec, "normal_source", norm_src) || !parse_float_image(p_spec, "smooth_spec_source", spec_src)) {
		return false;
	}
	if (norm_src.present && !build_normal_pyramid({ norm_src.width, norm_src.height, norm_src.data.ptr() }, r_scene.normal_levels)) {
		return false;
	}
	if (spec_src.present && !build_box_pyramid({ spec_src.width, spec_src.height, spec_src.data.ptr() }, r_scene.smooth_spec_levels)) {
		return false;
	}
	return true;
}

Dictionary pack_rebake_result(int p_size, int64_t p_tri_count, const RebakeOutputs &p_out) {
	Dictionary res;
	res["ok"] = true;
	res["mode"] = "rebake";
	res["size"] = p_size;
	res["triangles"] = p_tri_count;
	res["normal"] = p_out.normal;
	res["mean_normals"] = p_out.mean_normals;
	res["smooth_spec"] = p_out.smooth_spec;
	res["written"] = p_out.written;
	return res;
}

Dictionary run_rebake_mode(const Dictionary &p_spec, int p_size, int p_max_threads) {
	int gutter_passes = k_default_gutter_passes;
	if (!read_int_opt(p_spec, "gutter_passes", k_default_gutter_passes, gutter_passes) || gutter_passes < 0 || gutter_passes > k_max_gutter_passes) {
		return make_error("Invalid gutter_passes");
	}
	PackedFloat32Array atlas_uvs;
	PackedFloat32Array source_uvs;
	PackedInt32Array indices;
	if (!read_rebake_uv_arrays(p_spec, atlas_uvs, source_uvs, indices) || !validate_rebake_indices(indices, atlas_uvs.size(), source_uvs.size())) {
		return make_error("Invalid UV or index arrays");
	}
	RebakeScene scene;
	scene.size = p_size;
	if (!load_rebake_pyramids(p_spec, scene)) {
		return make_error("Invalid source images");
	}
	RebakeOutputs out;
	if (!alloc_rebake_outputs(p_size, out)) {
		return make_error("Failed to allocate atlas buffers");
	}
	scene.out = { p_size, out.normal.ptrw(), out.mean_normals.ptrw(), out.smooth_spec.ptrw(), out.written.ptrw() };
	init_rebake_buffers(scene.out);
	const int64_t tri_count = indices.size() / 3;
	prepare_rebake_tris(scene, atlas_uvs.ptr(), source_uvs.ptr(), indices.ptr(), tri_count);
	bin_tris_to_bands(scene);
	dispatch_group(&scene, int(scene.band_tris.size()), p_max_threads, &raster_band_worker, "GardenBakerHlodAtlasRaster");
	run_gutter_passes(scene, gutter_passes, p_max_threads);
	return pack_rebake_result(p_size, tri_count, out);
}

bool parse_overlay_colors(const Dictionary &p_spec, OverlayLook &r_look) {
	return read_double_opt(p_spec, "base_r", 1.0, r_look.base_r) &&
			read_double_opt(p_spec, "base_g", 1.0, r_look.base_g) &&
			read_double_opt(p_spec, "base_b", 1.0, r_look.base_b) &&
			read_double_opt(p_spec, "base_a", 1.0, r_look.base_a) &&
			read_double_opt(p_spec, "scale", 1.0, r_look.scale) &&
			read_double_opt(p_spec, "palette_color_row", 1.0, r_look.palette_color_row);
}

bool parse_overlay_flags(const Dictionary &p_spec, OverlayLook &r_look) {
	return read_bool_opt(p_spec, "palette_color", false, r_look.palette_color) &&
			read_bool_opt(p_spec, "palette_alpha", false, r_look.palette_alpha) &&
			read_bool_opt(p_spec, "use_vertex_color", false, r_look.use_vertex_color) &&
			read_bool_opt(p_spec, "use_vertex_alpha", false, r_look.use_vertex_alpha) &&
			read_double_opt(p_spec, "vertex_r", 1.0, r_look.vertex_r) &&
			read_double_opt(p_spec, "vertex_g", 1.0, r_look.vertex_g);
}

bool parse_overlay_tail(const Dictionary &p_spec, OverlayLook &r_look) {
	const bool ok = read_double_opt(p_spec, "vertex_b", 1.0, r_look.vertex_b) &&
			read_double_opt(p_spec, "vertex_a", 1.0, r_look.vertex_a) &&
			read_int_opt(p_spec, "samples_per_axis", k_default_samples_per_axis, r_look.samples_per_axis) &&
			read_double_opt(p_spec, "min_coverage", k_default_min_coverage, r_look.min_coverage);
	if (!ok) {
		return false;
	}
	return r_look.samples_per_axis >= 1 && r_look.samples_per_axis <= k_max_samples_per_axis &&
			r_look.min_coverage >= 0.0 && r_look.min_coverage <= 1.0;
}

bool alloc_overlay_outputs(int p_size, OverlayOutputs &r_out) {
	int64_t pixels = 0;
	int64_t floats = 0;
	if (!checked_mul_i64(p_size, p_size, pixels) || !checked_mul_i64(pixels, 4, floats)) {
		return false;
	}
	return r_out.albedo.resize(floats) == OK &&
			r_out.normal.resize(floats) == OK &&
			r_out.smooth_spec.resize(floats) == OK;
}

Dictionary pack_overlay_result(const char *p_mode, int p_size, const OverlayOutputs &p_out) {
	Dictionary res;
	res["ok"] = true;
	res["mode"] = String(p_mode);
	res["size"] = p_size;
	res["albedo"] = p_out.albedo;
	res["normal"] = p_out.normal;
	res["smooth_spec"] = p_out.smooth_spec;
	res["coverage"] = compute_overlay_coverage(p_out.albedo.ptr(), p_size);
	return res;
}

Dictionary run_overlay_mode(const Dictionary &p_spec, int p_size, int p_max_threads, bool p_raw) {
	OverlayLook look;
	look.raw_alpha = p_raw;
	if (!parse_overlay_colors(p_spec, look) || !parse_overlay_flags(p_spec, look) || !parse_overlay_tail(p_spec, look)) {
		return make_error("Invalid overlay parameters");
	}
	ParsedRgba8Image src_img;
	ParsedRgba8Image pal_img;
	if (!parse_rgba8_image(p_spec, "source", src_img) || !parse_rgba8_image(p_spec, "palette", pal_img)) {
		return make_error("Invalid overlay textures");
	}
	if (src_img.present) {
		look.source = { src_img.width, src_img.height, src_img.rgba.ptr() };
	}
	if (pal_img.present) {
		look.palette = { pal_img.width, pal_img.height, pal_img.rgba.ptr() };
	}
	OverlayOutputs out;
	if (!alloc_overlay_outputs(p_size, out)) {
		return make_error("Failed to allocate overlay atlas buffers");
	}
	const int64_t floats = int64_t(p_size) * int64_t(p_size) * 4;
	std::vector<double> sums(static_cast<size_t>(floats), 0.0);
	std::vector<OverlayAccum> row_accum(static_cast<size_t>(p_size));
	const std::array<float, 256> lut = build_srgb_byte_lut();
	OverlayContext ctx{ &look, &lut, sums.data(), row_accum.data(), {}, { p_size, out.albedo.ptrw(), out.normal.ptrw(), out.smooth_spec.ptrw() } };
	dispatch_group(&ctx, p_size, p_max_threads, &overlay_sample_row_worker, "GardenBakerHlodOverlaySample");
	ctx.global_mean = reduce_overlay_rows(row_accum.data(), p_size);
	dispatch_group(&ctx, p_size, p_max_threads, &overlay_resolve_row_worker, "GardenBakerHlodOverlayResolve");
	return pack_overlay_result(p_raw ? "overlay_raw" : "overlay", p_size, out);
}

Dictionary run_palette_mode(const Dictionary &p_spec, int p_size, int p_max_threads) {
	ParsedRgba8Image pal_img;
	if (!parse_rgba8_image(p_spec, "palette", pal_img) || !pal_img.present) {
		return make_error("Missing or invalid palette texture");
	}
	OverlayOutputs out;
	if (!alloc_overlay_outputs(p_size, out)) {
		return make_error("Failed to allocate palette atlas buffers");
	}
	OverlayLook look;
	look.palette = { pal_img.width, pal_img.height, pal_img.rgba.ptr() };
	const std::array<float, 256> lut = build_srgb_byte_lut();
	OverlayContext ctx{ &look, &lut, nullptr, nullptr, {}, { p_size, out.albedo.ptrw(), out.normal.ptrw(), out.smooth_spec.ptrw() } };
	dispatch_group(&ctx, p_size, p_max_threads, &palette_row_worker, "GardenBakerHlodPaletteBake");
	return pack_overlay_result("palette", p_size, out);
}

bool read_mode_opt(const Dictionary &p_spec, String &r_mode) {
	r_mode = "rebake";
	if (!p_spec.has("mode")) {
		return true;
	}
	const Variant mode_v = p_spec.get("mode", Variant());
	if (mode_v.get_type() != Variant::STRING) {
		return false;
	}
	r_mode = String(mode_v);
	return true;
}

bool parse_common_spec(const Dictionary &p_spec, int &r_size, int &r_max_threads, String &r_mode) {
	if (!read_int_opt(p_spec, "size", k_default_atlas_size, r_size) || r_size < 1 || r_size > k_max_atlas_size) {
		return false;
	}
	return read_int_opt(p_spec, "max_threads", 0, r_max_threads) && r_max_threads >= 0 && read_mode_opt(p_spec, r_mode);
}

} // namespace

Dictionary rebake_hlod_atlas_v1(const Dictionary &p_spec) {
	int size = k_default_atlas_size;
	int max_threads = 0;
	String mode;
	if (!parse_common_spec(p_spec, size, max_threads, mode)) {
		return make_error("Invalid size, max_threads, or mode");
	}
	if (mode == "rebake") {
		return run_rebake_mode(p_spec, size, max_threads);
	}
	if (mode == "overlay") {
		return run_overlay_mode(p_spec, size, max_threads, false);
	}
	if (mode == "overlay_raw") {
		return run_overlay_mode(p_spec, size, max_threads, true);
	}
	if (mode == "palette") {
		return run_palette_mode(p_spec, size, max_threads);
	}
	return make_error("Unknown mode");
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::rebake_hlod_atlas_v1(const Dictionary &p_spec) {
	return GardenBaker::rebake_hlod_atlas_v1(p_spec);
}
