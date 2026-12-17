/**************************************************************************/
/*  baker_proxy_input.h                                                   */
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

#include "baker_proxy_bake.h"

#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include <vector>

// Invariant: each reader returns null on success, else the message for the caller. Views point into the owning struct.
namespace GardenScenery {

struct TreeData {
	PackedByteArray nodes;
	PackedFloat64Array triangles;
	PackedInt32Array ids;

	Bvh view() const;
};

struct ProxySourceData {
	PackedFloat64Array triangles;
	PackedFloat32Array uvs;
	PackedFloat32Array normals;
	PackedFloat32Array tangents;
	PackedFloat32Array colours;
	PackedInt32Array materials;
	PackedFloat32Array srgb_to_linear;
	std::vector<ProxyMaterial> material_table;
	std::vector<PackedByteArray> texels;
	TreeData surface;
	TreeData occluders;
	PackedByteArray occluder_alpha;

	ProxySource view() const;
};

struct ProxyMeshData {
	PackedFloat32Array positions;
	PackedFloat32Array normals;
	PackedFloat32Array tangents;
	PackedFloat32Array uvs;
	PackedInt32Array indices;
	PackedFloat32Array cover_normals;

	ProxyMesh view() const;
};

struct ProxyRequest {
	ProxySourceData source;
	ProxyMeshData mesh;
	ProxyParams params;
	bool emits{ false };
};

bool present(const Dictionary &p_dictionary, const char *p_key);

const char *read_tree(const Variant &p_tree, TreeData &r_tree);

const char *read_proxy_request(const Dictionary &p_source, const Dictionary &p_mesh, const Dictionary &p_settings, ProxyRequest &r_request);

} // namespace GardenScenery
