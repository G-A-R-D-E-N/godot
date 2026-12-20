/**************************************************************************/
/*  garden_texture_baker_spec_tint.cpp                                    */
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

#include "garden_texture_baker.h"

#include "baker_spec_tint.h"

#include <algorithm>

static std::vector<GardenBaker::SpecTintPart> spec_tint_parts_from(const Array &p_parts) {
	std::vector<GardenBaker::SpecTintPart> parts;
	parts.reserve(size_t(p_parts.size()));
	for (int i = 0; i < p_parts.size(); i++) {
		const Dictionary d = p_parts[i];
		GardenBaker::SpecTintPart part;
		const PackedFloat32Array uvs = d.get("uvs", PackedFloat32Array());
		part.uvs.assign(uvs.ptr(), uvs.ptr() + uvs.size());
		const PackedInt32Array tris = d.get("tris", PackedInt32Array());
		part.tris.assign(tris.ptr(), tris.ptr() + tris.size());
		const PackedFloat32Array scale = d.get("uv_scale", PackedFloat32Array());
		if (scale.size() == 2) {
			part.uv_scale[0] = scale[0];
			part.uv_scale[1] = scale[1];
		}
		const PackedFloat32Array offset = d.get("uv_offset", PackedFloat32Array());
		if (offset.size() == 2) {
			part.uv_offset[0] = offset[0];
			part.uv_offset[1] = offset[1];
		}
		part.clamp = bool(d.get("clamp", false));
		const PackedFloat64Array tint = d.get("tint", PackedFloat64Array());
		if (tint.size() == 3) {
			for (int c = 0; c < 3; c++) {
				part.tint[c] = tint[c];
			}
		}
		part.diffuse_group = int(d.get("diffuse_group", -1));
		const PackedFloat64Array weight = d.get("diffuse_weight", PackedFloat64Array());
		if (weight.size() == 3) {
			part.has_diffuse_weight = true;
			for (int c = 0; c < 3; c++) {
				part.diffuse_weight[c] = weight[c];
			}
		}
		parts.push_back(part);
	}
	return parts;
}

Dictionary GardenTextureBaker::spec_tint_group(
		const PackedByteArray &p_ss_rgba,
		int p_width,
		int p_height,
		const Array &p_parts,
		int p_diffuse_groups,
		double p_peak) {
	Dictionary out;
	out["ok"] = false;
	// Compare pixel counts, not byte counts, so width * height * 4 cannot overflow int64.
	if (p_width <= 0 || p_height <= 0 || p_ss_rgba.size() % 4 != 0 || p_ss_rgba.size() / 4 != int64_t(p_width) * p_height) {
		return out;
	}
	GardenBaker::SpecTintGroup group;
	const std::vector<GardenBaker::SpecTintPart> parts = spec_tint_parts_from(p_parts);
	if (!GardenBaker::bake_spec_tint_group(p_ss_rgba.ptr(), p_width, p_height, parts, p_diffuse_groups, p_peak, group)) {
		return out;
	}
	PackedByteArray spec;
	if (spec.resize(int64_t(group.spec.size())) != OK) {
		return out;
	}
	std::copy(group.spec.begin(), group.spec.end(), spec.ptrw());
	PackedFloat32Array smoothness;
	if (smoothness.resize(int64_t(group.smoothness.size())) != OK) {
		return out;
	}
	std::copy(group.smoothness.begin(), group.smoothness.end(), smoothness.ptrw());
	Array layers;
	for (const std::vector<double> &layer_values : group.diffuse_layers) {
		PackedFloat64Array layer;
		if (layer.resize(int64_t(layer_values.size())) != OK) {
			return out;
		}
		std::copy(layer_values.begin(), layer_values.end(), layer.ptrw());
		layers.push_back(layer);
	}
	Dictionary guard;
	guard["non_finite_triangles"] = group.guard.non_finite_triangles;
	guard["whole_tile_parts"] = group.guard.whole_tile_parts;
	guard["spread_triangles"] = group.guard.spread_triangles;
	out["ok"] = true;
	out["spec"] = spec;
	out["smoothness"] = smoothness;
	out["diffuse_layers"] = layers;
	out["guard"] = guard;
	return out;
}

PackedFloat64Array GardenTextureBaker::spec_full_layer(const PackedFloat32Array &p_smoothness, const PackedFloat64Array &p_weight) {
	PackedFloat64Array out;
	if (p_weight.size() != 3) {
		return out;
	}
	const std::vector<float> smoothness(p_smoothness.ptr(), p_smoothness.ptr() + p_smoothness.size());
	const double weight[3] = { p_weight[0], p_weight[1], p_weight[2] };
	const std::vector<double> layer = GardenBaker::spec_full_layer(smoothness, weight);
	out.resize(int(layer.size()));
	std::copy(layer.begin(), layer.end(), out.ptrw());
	return out;
}
