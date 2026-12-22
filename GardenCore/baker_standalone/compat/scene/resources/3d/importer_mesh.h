/**************************************************************************/
/*  importer_mesh.h                                                       */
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

#pragma once

#include "core/object/ref_counted.h"
#include "core/variant/array.h"
#include "core/variant/packed_arrays.h"
#include "scene/resources/mesh.h"

#include <vector>

// Standalone ImporterMesh backed by thirdparty/meshoptimizer for real LOD generation.
class ImporterMesh : public RefCounted {
public:
	struct SurfaceLod {
		float distance = 0.0f;
		PackedInt32Array indices;
	};

	struct Surface {
		Mesh::PrimitiveType primitive = Mesh::PRIMITIVE_TRIANGLES;
		Array arrays;
		std::vector<SurfaceLod> lods;
	};

private:
	std::vector<Surface> surfaces;

public:
	void add_surface(Mesh::PrimitiveType p_primitive, const Array &p_arrays);
	void generate_lods(float p_normal_merge_angle, const Array &p_skin_pose_transform_array);
	int get_surface_lod_count(int p_surface) const;
	float get_surface_lod_size(int p_surface, int p_lod) const;
	PackedInt32Array get_surface_lod_indices(int p_surface, int p_lod) const;
};
