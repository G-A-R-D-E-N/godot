/**************************************************************************/
/*  baker_cluster_trees.cpp                                               */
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

#include "baker_cluster_trees.h"

#include "baker_cluster_limits.h"

#include "core/crypto/crypto_core.h"
#include "core/io/file_access.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_layer_merge.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_tree_file.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <string>

namespace GardenBaker {

using RendererRD::VisbufClusterDag;
using RendererRD::VisbufLayerMerge;
using RendererRD::VisbufResidentVertexGpu;
using RendererRD::VisbufTreeFile;
using RendererRD::VisbufTreePackEntry;
using RendererRD::VisbufTreePackHead;

namespace {

constexpr int32_t PRIMITIVE_TRIANGLES = 3;
constexpr uint32_t WHITE = 0xFFFFFFFFU;

class Digest {
	std::vector<uint8_t> bytes;

public:
	void add(const void *p_data, size_t p_size) {
		const uint8_t *data = static_cast<const uint8_t *>(p_data);
		bytes.insert(bytes.end(), data, data + p_size);
	}
	template <typename T>
	void add_value(const T &p_value) { add(&p_value, sizeof(p_value)); }
	template <typename T>
	void add_list(const std::vector<T> &p_list) { add(p_list.data(), p_list.size() * sizeof(T)); }
	void finish(uint8_t r_hash[16]) const { CryptoCore::md5(bytes.data(), bytes.size(), r_hash); }
};

struct SolidSurface {
	uint32_t number = 0;
	bool two_sided = false;
	std::vector<VisbufResidentVertexGpu> vertices;
	std::vector<ClusterLimitCorner> corners;
	std::vector<uint32_t> indices;
	uint8_t hash[16] = {};
};

uint8_t to_byte(double p_value) {
	return static_cast<uint8_t>(CLAMP(p_value * 255.0, 0.0, 255.0));
}

void unfold_normal(const Vector3 &p_normal, float r_normal[3]) {
	const Vector2 packed = p_normal.octahedron_encode();
	const double x = Math::is_finite(packed.x) ? static_cast<uint16_t>(CLAMP(packed.x * 65535.0, 0.0, 65535.0)) / 65535.0 * 2.0 - 1.0 : -1.0;
	const double y = Math::is_finite(packed.y) ? static_cast<uint16_t>(CLAMP(packed.y * 65535.0, 0.0, 65535.0)) / 65535.0 * 2.0 - 1.0 : -1.0;
	const double z = 1.0 - std::fabs(x) - std::fabs(y);
	const double fold = std::max(-z, 0.0);
	double n[3] = { x + (x >= 0.0 ? -fold : fold), y + (y >= 0.0 ? -fold : fold), z };
	const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
	for (int i = 0; i < 3; i++) {
		r_normal[i] = static_cast<float>(n[i] / length);
	}
}

uint32_t fold_normal(const float p_normal[3]) {
	const float inverse = 1.0f / (std::fabs(p_normal[0]) + std::fabs(p_normal[1]) + std::fabs(p_normal[2]));
	float x = p_normal[0] * inverse;
	float y = p_normal[1] * inverse;
	if (p_normal[2] < 0.0f) {
		const float turned_x = (1.0f - std::fabs(y)) * (x >= 0.0f ? 1.0f : -1.0f);
		const float turned_y = (1.0f - std::fabs(x)) * (y >= 0.0f ? 1.0f : -1.0f);
		x = turned_x;
		y = turned_y;
	}
	const int32_t ix = CLAMP(static_cast<int32_t>(std::round(x * 32767.0f)), -32767, 32767);
	const int32_t iy = CLAMP(static_cast<int32_t>(std::round(y * 32767.0f)), -32767, 32767);
	return static_cast<uint32_t>(static_cast<uint16_t>(static_cast<int16_t>(ix))) | (static_cast<uint32_t>(static_cast<uint16_t>(static_cast<int16_t>(iy))) << 16U);
}

bool is_solid_shader(const String &p_shader) {
	return !p_shader.contains("blend") && !p_shader.contains("transmission") && !p_shader.contains("effect");
}

bool read_surface(const SceneSpec &p_scene, const MeshSurfaceSpec &p_spec, uint32_t p_number, SolidSurface &r_surface) {
	const int32_t vertex_count = static_cast<int32_t>(p_spec.vertices.size());
	const int32_t index_count = static_cast<int32_t>(p_spec.indices.size());
	const String shader = p_spec.material_index >= 0 ? p_scene.materials[static_cast<size_t>(p_spec.material_index)].shader_path : String();
	if (p_spec.primitive != PRIMITIVE_TRIANGLES || vertex_count == 0 || !p_spec.bones.is_empty() || !is_solid_shader(shader)) {
		return false;
	}
	r_surface.number = p_number;
	r_surface.two_sided = shader.contains("double_sided");
	r_surface.vertices.resize(static_cast<size_t>(vertex_count));
	r_surface.corners.resize(static_cast<size_t>(vertex_count));
	const Vector3 average = p_spec.material_index >= 0 ? p_scene.materials[static_cast<size_t>(p_spec.material_index)].tree_color : MaterialSpec().tree_color;
	const float color[3] = { static_cast<float>(average.x), static_cast<float>(average.y), static_cast<float>(average.z) };
	const bool has_normals = p_spec.normals.size() == vertex_count;
	const bool has_uvs = p_spec.uvs.size() == vertex_count;
	const bool has_colors = p_spec.colors.size() == vertex_count;
	for (int32_t i = 0; i < vertex_count; i++) {
		VisbufResidentVertexGpu &vertex = r_surface.vertices[static_cast<size_t>(i)];
		ClusterLimitCorner &corner = r_surface.corners[static_cast<size_t>(i)];
		vertex = {};
		const Vector3 at = p_spec.vertices[i];
		vertex.px = corner.position[0] = static_cast<float>(at.x);
		vertex.py = corner.position[1] = static_cast<float>(at.y);
		vertex.pz = corner.position[2] = static_cast<float>(at.z);
		corner.normal[1] = 1.0f;
		std::memcpy(corner.color, color, sizeof(color));
		if (has_normals) {
			unfold_normal(p_spec.normals[i], corner.normal);
		}
		vertex.normal_oct = fold_normal(corner.normal);
		if (has_uvs) {
			vertex.u = static_cast<float>(p_spec.uvs[i].x);
			vertex.v = static_cast<float>(p_spec.uvs[i].y);
		}
		vertex.color_rgba8 = WHITE;
		if (has_colors) {
			const Color tint = p_spec.colors[i];
			vertex.color_rgba8 = static_cast<uint32_t>(to_byte(tint.r)) | (static_cast<uint32_t>(to_byte(tint.g)) << 8U) | (static_cast<uint32_t>(to_byte(tint.b)) << 16U) | (static_cast<uint32_t>(to_byte(tint.a)) << 24U);
		}
	}
	const int32_t corner_count = index_count > 0 ? index_count : vertex_count;
	for (int32_t i = 0; i + 2 < corner_count; i += 3) {
		int32_t corners[3];
		bool usable = true;
		for (int32_t c = 0; c < 3; c++) {
			corners[c] = index_count > 0 ? p_spec.indices[i + c] : i + c;
			usable = usable && corners[c] >= 0 && corners[c] < vertex_count;
		}
		if (usable) {
			r_surface.indices.insert(r_surface.indices.end(), corners, corners + 3);
		}
	}
	Digest digest;
	digest.add_value(vertex_count);
	digest.add_value(index_count);
	digest.add_value(r_surface.two_sided);
	digest.add_value(color);
	digest.add_list(r_surface.vertices);
	digest.add_list(r_surface.indices);
	digest.finish(r_surface.hash);
	return r_surface.indices.size() >= 3U;
}

bool build_tree(const std::vector<SolidSurface> &p_surfaces, ClusterTree &r_tree, const char *&r_fault) {
	std::vector<VisbufResidentVertexGpu> vertices;
	std::vector<ClusterLimitCorner> corners;
	std::vector<uint32_t> indices, vertex_surface;
	std::vector<uint8_t> two_sided;
	LocalVector<VisbufTreeFile::SetSurface> sets;
	sets.resize(static_cast<uint32_t>(p_surfaces.size()));
	Digest digest;
	for (size_t s = 0; s < p_surfaces.size(); s++) {
		const SolidSurface &surface = p_surfaces[s];
		VisbufTreeFile::SetSurface &set = sets[s];
		set.mesh_surface = surface.number;
		set.source_vertices = static_cast<uint32_t>(surface.vertices.size());
		set.source_triangles = static_cast<uint32_t>(surface.indices.size() / 3U);
		set.first_vertex = static_cast<uint32_t>(vertices.size());
		std::memcpy(set.source_hash, surface.hash, sizeof(set.source_hash));
		digest.add_value(surface.number);
		digest.add(surface.hash, sizeof(surface.hash));
		for (const uint32_t index : surface.indices) {
			indices.push_back(set.first_vertex + index);
		}
		vertices.insert(vertices.end(), surface.vertices.begin(), surface.vertices.end());
		corners.insert(corners.end(), surface.corners.begin(), surface.corners.end());
		vertex_surface.resize(vertices.size(), static_cast<uint32_t>(s));
		two_sided.push_back(surface.two_sided ? 1U : 0U);
	}
	VisbufClusterDag::Config config;
	config.lock_open_edges = false;
	config.lost_area_weight = 1.0f;
	config.fills_groups = true;
	config.lost_share_weight = 4.0f;
	config.vertex_surface = vertex_surface.data();
	const uint64_t settings = VisbufTreeFile::hash_settings(config) + ClusterLimits::VERSION;
	digest.add_value(settings);
	digest.finish(r_tree.set_hash);

	VisbufClusterDag::Result dag;
	if (!VisbufLayerMerge::build(vertices.data(), static_cast<uint32_t>(vertices.size()), indices.data(), static_cast<uint32_t>(indices.size()), dag, config)) {
		r_fault = dag.fault != nullptr ? dag.fault : "no cluster tree";
		return false;
	}
	ClusterLimits limits;
	limits.measure(dag, corners, vertex_surface, two_sided);
	limits.apply(dag);

	LocalVector<uint8_t> bytes;
	if (!VisbufTreeFile::write_set(dag, sets, r_tree.set_hash, settings, bytes)) {
		r_fault = "the cluster tree cannot be written";
		return false;
	}
	LocalVector<VisbufTreeFile::View> blocks;
	if (!VisbufTreeFile::open_set(bytes.ptr(), bytes.size(), blocks)) {
		r_fault = "the cluster tree cannot be read back";
		return false;
	}
	r_fault = VisbufTreeFile::check_set(blocks);
	if (r_fault != nullptr) {
		return false;
	}
	r_tree.block_count = blocks.size();
	r_tree.source_triangles = static_cast<uint32_t>(indices.size() / 3U);
	r_tree.bytes.assign(bytes.ptr(), bytes.ptr() + bytes.size());
	return true;
}

bool is_node_visible(const SceneSpec &p_scene, int32_t p_node) {
	for (int32_t depth = 0; p_node >= 0 && depth < static_cast<int32_t>(p_scene.nodes.size()); depth++) {
		const NodeSpec &node = p_scene.nodes[static_cast<size_t>(p_node)];
		if (!node.visible) {
			return false;
		}
		p_node = node.parent;
	}
	return true;
}

} // namespace

String get_cluster_tree_names_path(const String &p_pack_path) {
	return p_pack_path.get_basename() + "_names.txt";
}

bool build_cluster_trees(const SceneSpec &p_scene, const String &p_names_root, std::vector<ClusterTree> &r_trees, String &r_error) {
	std::vector<bool> used(p_scene.meshes.size(), false);
	for (size_t n = 0; n < p_scene.nodes.size(); n++) {
		const int32_t mesh = p_scene.nodes[n].mesh_index;
		if (mesh >= 0 && static_cast<size_t>(mesh) < used.size() && is_node_visible(p_scene, static_cast<int32_t>(n))) {
			used[static_cast<size_t>(mesh)] = true;
		}
	}
	for (size_t m = 0; m < used.size(); m++) {
		if (!used[m]) {
			continue;
		}
		std::vector<SolidSurface> surfaces;
		const std::vector<MeshSurfaceSpec> &specs = p_scene.meshes[m].surfaces;
		for (size_t s = 0; s < specs.size(); s++) {
			SolidSurface surface;
			if (read_surface(p_scene, specs[s], static_cast<uint32_t>(s), surface)) {
				surfaces.push_back(std::move(surface));
			}
		}
		if (surfaces.empty()) {
			continue;
		}
		ClusterTree tree;
		tree.mesh_path = p_names_root + p_scene.virtual_path + vformat("::ArrayMesh_%d", static_cast<int>(m));
		const char *fault = nullptr;
		if (!build_tree(surfaces, tree, fault)) {
			r_error = vformat("cluster tree of %s: %s", tree.mesh_path, String(fault));
			return false;
		}
		const CharString name = tree.mesh_path.utf8();
		CryptoCore::md5(reinterpret_cast<const uint8_t *>(name.get_data()), static_cast<size_t>(name.length()), tree.mesh_key);
		r_trees.push_back(std::move(tree));
	}
	return true;
}

Error write_cluster_tree_pack(const String &p_path, const std::vector<ClusterTree> &p_trees) {
	const uint64_t index_start = sizeof(VisbufTreePackHead);
	uint64_t at = index_start + p_trees.size() * sizeof(VisbufTreePackEntry);
	std::map<std::string, uint64_t> places;
	std::vector<const ClusterTree *> stored;
	LocalVector<VisbufTreePackEntry> entries;
	std::string names;
	for (const ClusterTree &tree : p_trees) {
		const std::string set(reinterpret_cast<const char *>(tree.set_hash), sizeof(tree.set_hash));
		const auto [place, is_new] = places.emplace(set, at);
		if (is_new) {
			stored.push_back(&tree);
			at += tree.bytes.size();
		}
		VisbufTreePackEntry entry = {};
		std::memcpy(entry.mesh_key, tree.mesh_key, sizeof(entry.mesh_key));
		entry.start = place->second;
		entry.size = static_cast<uint32_t>(tree.bytes.size());
		entry.block_count = tree.block_count;
		entries.push_back(entry);
		const CharString name = tree.mesh_path.utf8();
		names.append(name.get_data(), static_cast<size_t>(name.length()));
		names.push_back('\n');
	}
	VisbufTreePackHead head = {};
	VisbufTreeFile::write_pack_index(entries, index_start, at, head);
	Error error = OK;
	const Ref<FileAccess> pack = FileAccess::open(p_path, FileAccess::WRITE, &error);
	if (pack.is_null()) {
		return error != OK ? error : ERR_CANT_CREATE;
	}
	bool written = pack->store_buffer(reinterpret_cast<const uint8_t *>(&head), sizeof(head));
	written = pack->store_buffer(reinterpret_cast<const uint8_t *>(entries.ptr()), entries.size() * sizeof(VisbufTreePackEntry)) && written;
	for (const ClusterTree *tree : stored) {
		written = pack->store_buffer(tree->bytes.data(), tree->bytes.size()) && written;
	}
	const Ref<FileAccess> list = FileAccess::open(get_cluster_tree_names_path(p_path), FileAccess::WRITE, &error);
	if (list.is_null()) {
		return error != OK ? error : ERR_CANT_CREATE;
	}
	written = list->store_buffer(reinterpret_cast<const uint8_t *>(names.data()), names.size()) && written;
	return written ? OK : ERR_FILE_CANT_WRITE;
}

} // namespace GardenBaker
