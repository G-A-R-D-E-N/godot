/**************************************************************************/
/*  baker_mesh_packer.h                                                   */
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

#include "baker_rsrc_writer.h"

#include "core/math/aabb.h"
#include "core/string/ustring.h"
#include "core/variant/variant.h"

#include <cstdint>
#include <vector>

namespace GardenBaker {

struct MeshLodSpec {
	float edge_length = 0.0f;
	PackedInt32Array indices;
};

struct MeshCustomChannelSpec {
	bool present = false;
	int32_t format = 0; // RenderingServerEnums::ArrayCustomFormat
	PackedByteArray bytes;
	PackedFloat32Array floats;
};

struct MeshSurfaceSpec {
	int32_t primitive = 3; // PRIMITIVE_TRIANGLES
	PackedVector3Array vertices;
	PackedVector3Array normals;
	PackedFloat32Array tangents;
	PackedColorArray colors;
	PackedVector2Array uvs;
	PackedVector2Array uv2s;
	MeshCustomChannelSpec custom[4];
	PackedInt32Array bones;
	PackedFloat32Array weights;
	PackedInt32Array indices;
	std::vector<MeshLodSpec> lods;
	bool has_aabb = false;
	AABB aabb;
	int32_t material_index = -1;
	String name;
};

// Pure CPU ArrayMesh surface packer matching RenderingServer::mesh_create_surface_data_from_arrays.
// Thread-safe and touches zero RenderingServer state.
bool pack_array_mesh_surface(
		const MeshSurfaceSpec &p_surf,
		const RsrcRef &p_material_ref,
		RsrcValue &r_surface_dict,
		String &r_error);

} // namespace GardenBaker
