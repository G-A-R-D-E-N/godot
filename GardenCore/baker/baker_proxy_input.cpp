/**************************************************************************/
/*  baker_proxy_input.cpp                                                 */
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

#include "baker_proxy_input.h"

#include <cmath>
#include <cstdint>

namespace GardenScenery {

namespace {

constexpr int64_t MAX_SIZE = 8192;
constexpr int64_t MAX_SAMPLES_PER_AXIS = 64;
constexpr int64_t MAX_PROXY_AO_RAYS = 4096;
constexpr int64_t MAX_TEXTURE_SIDE = 16384;

bool finite_non_negative(double v) {
	return std::isfinite(v) && v >= 0;
}

const char *read_texture(const Dictionary &p_material, const char *p_key, ProxySourceData &r_source, ProxyTexture &r_texture) {
	if (!present(p_material, p_key)) {
		return nullptr;
	}
	const Dictionary texture = p_material.get(p_key, Variant());
	const int64_t width = texture.get("width", 0);
	const int64_t height = texture.get("height", 0);
	if (width < 1 || height < 1 || width > MAX_TEXTURE_SIDE || height > MAX_TEXTURE_SIDE) {
		return "proxy bake texture size is out of range";
	}
	const PackedByteArray rgba = texture.get("rgba", Variant());
	if (rgba.size() < width * height * 4) {
		return "a proxy bake texture is smaller than its size";
	}
	r_source.texels.push_back(rgba);
	r_texture = { r_source.texels.back().ptr(), static_cast<int32_t>(width), static_cast<int32_t>(height) };
	return nullptr;
}

const char *read_triple(const Dictionary &p_material, const char *p_key, double (&r_values)[3]) {
	if (!present(p_material, p_key)) {
		return nullptr;
	}
	const PackedFloat64Array values = p_material.get(p_key, Variant());
	if (values.size() != 3) {
		return "a proxy bake material colour needs three values";
	}
	for (int i = 0; i < 3; i++) {
		r_values[i] = values[i];
	}
	return nullptr;
}

const char *read_material(const Dictionary &p_material, ProxySourceData &r_source, ProxyMaterial &r_material) {
	struct Slot {
		const char *key;
		ProxyTexture *texture;
	};
	const Slot slots[] = {
		{ "albedo", &r_material.albedo },
		{ "normal", &r_material.normal },
		{ "smooth_spec", &r_material.smooth_spec },
		{ "overlay_palette", &r_material.overlay_palette },
		{ "emission_mask", &r_material.emission_mask },
	};
	for (const Slot &slot : slots) {
		if (const char *problem = read_texture(p_material, slot.key, r_source, *slot.texture)) {
			return problem;
		}
	}
	r_material.overlay_row = p_material.get("overlay_row", 0.0);
	r_material.base_weight = p_material.get("base_weight", 0.0);
	r_material.alpha_threshold = p_material.get("alpha_threshold", 0.0);
	r_material.smoothness = p_material.get("smoothness", 0.0);
	r_material.specular = p_material.get("specular", 0.0);
	r_material.flags = p_material.get("flags", 0);
	if (const char *problem = read_triple(p_material, "emission", r_material.emission)) {
		return problem;
	}
	return read_triple(p_material, "specular_from_diffuse", r_material.specular_from_diffuse);
}

const char *read_materials(const Dictionary &p_source, ProxySourceData &r_source) {
	const Array table = p_source.get("material_table", Variant());
	r_source.material_table.resize(static_cast<size_t>(table.size()));
	for (int i = 0; i < table.size(); i++) {
		const Variant &entry = table[i];
		if (entry.get_type() != Variant::DICTIONARY) {
			return "proxy bake source is incomplete";
		}
		if (const char *problem = read_material(entry, r_source, r_source.material_table[static_cast<size_t>(i)])) {
			return problem;
		}
	}
	return nullptr;
}

const char *read_source_arrays(const Dictionary &p_source, ProxySourceData &r_source) {
	r_source.triangles = p_source.get("triangles", Variant());
	r_source.uvs = p_source.get("uvs", Variant());
	r_source.normals = p_source.get("normals", Variant());
	r_source.tangents = p_source.get("tangents", Variant());
	r_source.colours = p_source.get("colours", Variant());
	r_source.materials = p_source.get("materials", Variant());
	r_source.srgb_to_linear = p_source.get("srgb_to_linear", Variant());
	const int64_t count = r_source.materials.size();
	if (count > INT32_MAX || r_source.triangles.size() != count * 9 || r_source.uvs.size() != count * 6 ||
			r_source.normals.size() != count * 9 || r_source.tangents.size() != count * 12 ||
			r_source.colours.size() != count * 12 || r_source.srgb_to_linear.size() != 256) {
		return "proxy bake source arrays disagree on the triangle count";
	}
	return nullptr;
}

const char *read_occluders(const Dictionary &p_source, ProxySourceData &r_source) {
	if (!present(p_source, "occluders")) {
		return nullptr;
	}
	if (const char *problem = read_tree(p_source.get("occluders", Variant()), r_source.occluders)) {
		return problem;
	}
	r_source.occluder_alpha = p_source.get("occluder_alpha", Variant());
	if (r_source.occluder_alpha.size() != r_source.occluders.ids.size()) {
		return "proxy bake needs one alpha flag per occluder triangle";
	}
	return nullptr;
}

const char *read_source(const Dictionary &p_source, ProxySourceData &r_source) {
	if (const char *problem = read_source_arrays(p_source, r_source)) {
		return problem;
	}
	if (const char *problem = read_tree(p_source.get("surface", Variant()), r_source.surface)) {
		return problem;
	}
	if (const char *problem = read_occluders(p_source, r_source)) {
		return problem;
	}
	return read_materials(p_source, r_source);
}

const char *read_mesh(const Dictionary &p_mesh, ProxyMeshData &r_mesh) {
	r_mesh.positions = p_mesh.get("positions", Variant());
	r_mesh.normals = p_mesh.get("normals", Variant());
	r_mesh.tangents = p_mesh.get("tangents", Variant());
	r_mesh.uvs = p_mesh.get("uvs", Variant());
	r_mesh.indices = p_mesh.get("indices", Variant());
	const int64_t vertices = r_mesh.positions.size() / 3;
	if (vertices > INT32_MAX || r_mesh.indices.size() > INT32_MAX || r_mesh.positions.size() != vertices * 3 ||
			r_mesh.normals.size() != vertices * 3 || r_mesh.tangents.size() != vertices * 4 || r_mesh.uvs.size() != vertices * 2) {
		return "proxy bake mesh arrays disagree on the vertex count";
	}
	if (r_mesh.indices.size() % 3 != 0) {
		return "proxy bake mesh index count is not a multiple of three";
	}
	if (present(p_mesh, "cover_normals")) {
		r_mesh.cover_normals = p_mesh.get("cover_normals", Variant());
		if (r_mesh.cover_normals.size() != r_mesh.indices.size() * 3) {
			return "proxy bake mesh arrays disagree on the vertex count";
		}
	}
	return nullptr;
}

const char *read_params(const Dictionary &p_settings, ProxyRequest &r_request) {
	const int64_t size = p_settings.get("size", 0);
	const int64_t samples = p_settings.get("samples_per_axis", 0);
	const int64_t ao_rays = p_settings.get("ao_rays", 0);
	if (size < 1 || size > MAX_SIZE || samples < 1 || samples > MAX_SAMPLES_PER_AXIS || ao_rays < 0 || ao_rays > MAX_PROXY_AO_RAYS) {
		return "proxy bake size or sample count is out of range";
	}
	ProxyParams &params = r_request.params;
	params.size = static_cast<int32_t>(size);
	params.samples_per_axis = static_cast<int32_t>(samples);
	params.ao_rays = static_cast<int32_t>(ao_rays);
	params.flags = p_settings.get("flags", 0);
	params.reach = p_settings.get("reach", 0.0);
	params.span = p_settings.get("span", 0.0);
	params.ao_reach = p_settings.get("ao_reach", 0.0);
	params.ao_bias = p_settings.get("ao_bias", 0.0);
	r_request.emits = p_settings.get("emits", false);
	const bool coverage = (params.flags & BAKE_COVERAGE_BIT) != 0;
	const bool ao_ok = params.ao_reach > 0 && std::isfinite(params.ao_reach) && finite_non_negative(params.ao_bias);
	if (!finite_non_negative(params.reach) || (coverage && !finite_non_negative(params.span)) || (params.ao_rays > 0 && !ao_ok)) {
		return "proxy bake distance is out of range";
	}
	return nullptr;
}

const char *check_source(const ProxySource &s) {
	if (s.triangle_count > 0 && s.material_table == nullptr) {
		return "proxy bake source is incomplete";
	}
	for (int i = 0; i < s.triangle_count; i++) {
		if (s.materials[i] < 0 || s.materials[i] >= s.material_count) {
			return "proxy bake material index is out of range";
		}
	}
	if (!valid_bvh(s.surface, s.triangle_count)) {
		return "proxy bake surface tree is malformed";
	}
	if (s.occluders.triangle_count > 0 && s.occluder_alpha == nullptr) {
		return "proxy bake source is incomplete";
	}
	if (!valid_bvh(s.occluders, s.occluders.triangle_count)) {
		return "proxy bake occluder tree is malformed";
	}
	return nullptr;
}

const char *check_mesh(const ProxyMesh &m) {
	if (m.index_count > 0 && m.vertex_count == 0) {
		return "proxy bake mesh is incomplete";
	}
	for (int i = 0; i < m.index_count; i++) {
		if (m.indices[i] < 0 || m.indices[i] >= m.vertex_count) {
			return "proxy bake index is out of range";
		}
	}
	return nullptr;
}

} // namespace

bool present(const Dictionary &p_dictionary, const char *p_key) {
	return p_dictionary.get(p_key, Variant()).get_type() != Variant::NIL;
}

Bvh TreeData::view() const {
	return { reinterpret_cast<const BvhNode *>(nodes.ptr()), triangles.ptr(), ids.ptr(),
		static_cast<int32_t>(nodes.size() / static_cast<int64_t>(sizeof(BvhNode))), static_cast<int32_t>(ids.size()) };
}

ProxySource ProxySourceData::view() const {
	ProxySource s;
	s.triangles = triangles.ptr();
	s.uvs = uvs.ptr();
	s.normals = normals.ptr();
	s.tangents = tangents.ptr();
	s.colours = colours.ptr();
	s.materials = materials.ptr();
	s.material_table = material_table.empty() ? nullptr : material_table.data();
	s.srgb_to_linear = srgb_to_linear.ptr();
	s.surface = surface.view();
	s.occluders = occluders.view();
	s.occluder_alpha = occluder_alpha.ptr();
	s.triangle_count = static_cast<int32_t>(materials.size());
	s.material_count = static_cast<int32_t>(material_table.size());
	return s;
}

ProxyMesh ProxyMeshData::view() const {
	ProxyMesh m;
	m.positions = positions.ptr();
	m.normals = normals.ptr();
	m.tangents = tangents.ptr();
	m.uvs = uvs.ptr();
	m.indices = indices.ptr();
	m.cover_normals = cover_normals.ptr();
	m.vertex_count = static_cast<int32_t>(positions.size() / 3);
	m.index_count = static_cast<int32_t>(indices.size());
	return m;
}

const char *read_tree(const Variant &p_tree, TreeData &r_tree) {
	if (p_tree.get_type() != Variant::DICTIONARY) {
		return "a proxy bake tree is malformed";
	}
	const Dictionary tree = p_tree;
	r_tree.nodes = tree.get("nodes", Variant());
	r_tree.triangles = tree.get("triangles", Variant());
	r_tree.ids = tree.get("ids", Variant());
	const int64_t node_bytes = sizeof(BvhNode);
	if (r_tree.nodes.size() % node_bytes != 0 || r_tree.nodes.size() / node_bytes > INT32_MAX || r_tree.ids.size() > INT32_MAX ||
			r_tree.triangles.size() != r_tree.ids.size() * 9) {
		return "a proxy bake tree is malformed";
	}
	return nullptr;
}

const char *read_proxy_request(const Dictionary &p_source, const Dictionary &p_mesh, const Dictionary &p_settings, ProxyRequest &r_request) {
	if (const char *problem = read_params(p_settings, r_request)) {
		return problem;
	}
	if (const char *problem = read_source(p_source, r_request.source)) {
		return problem;
	}
	if (const char *problem = read_mesh(p_mesh, r_request.mesh)) {
		return problem;
	}
	if (const char *problem = check_source(r_request.source.view())) {
		return problem;
	}
	return check_mesh(r_request.mesh.view());
}

} // namespace GardenScenery
