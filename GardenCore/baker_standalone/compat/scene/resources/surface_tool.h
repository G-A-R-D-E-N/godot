/**************************************************************************/
/*  surface_tool.h                                                        */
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

#include "core/math/math_types.h"
#include "core/object/ref_counted.h"
#include "core/variant/array.h"
#include "scene/resources/mesh.h"

#include <cstddef>
#include <cstdint>
#include <vector>

// Standalone SurfaceTool backed by real vertex indexing and thirdparty/meshoptimizer hooks.
class SurfaceTool : public RefCounted {
public:
	enum SimplifyOptions {
		SIMPLIFY_LOCK_BORDER = 1 << 0,
		SIMPLIFY_SPARSE = 1 << 1,
		SIMPLIFY_ERROR_ABSOLUTE = 1 << 2,
		SIMPLIFY_PRUNE = 1 << 3,
		SIMPLIFY_REGULARIZE = 1 << 4,
	};

	struct Vertex {
		Vector3 vertex;
		Vector3 normal;
		Plane tangent;
		Color color;
		Vector2 uv;
		Vector2 uv2;
		bool has_normal = false;
		bool has_tangent = false;
		bool has_color = false;
		bool has_uv = false;
		bool has_uv2 = false;
	};

	typedef float (*SimplifyScaleFunc)(
			const float *p_vertex_positions,
			size_t p_vertex_count,
			size_t p_vertex_positions_stride);

	typedef size_t (*SimplifyWithAttribFunc)(
			unsigned int *p_destination,
			const unsigned int *p_indices,
			size_t p_index_count,
			const float *p_vertex_positions,
			size_t p_vertex_count,
			size_t p_vertex_positions_stride,
			const float *p_vertex_attributes,
			size_t p_vertex_attributes_stride,
			const float *p_attribute_weights,
			size_t p_attribute_count,
			const unsigned char *p_vertex_lock,
			size_t p_target_index_count,
			float p_target_error,
			unsigned int p_options,
			float *p_result_error);

	static inline SimplifyScaleFunc simplify_scale_func = nullptr;
	static inline SimplifyWithAttribFunc simplify_with_attrib_func = nullptr;

private:
	Mesh::PrimitiveType primitive = Mesh::PRIMITIVE_TRIANGLES;
	Vertex current;
	std::vector<Vertex> vertices;
	std::vector<int32_t> indices;

public:
	void begin(Mesh::PrimitiveType p_primitive);
	void set_color(const Color &p_color);
	void set_uv(const Vector2 &p_uv);
	void set_uv2(const Vector2 &p_uv2);
	void set_normal(const Vector3 &p_normal);
	void set_tangent(const Plane &p_tangent);
	void add_vertex(const Vector3 &p_vertex);
	void index();
	Array get_vertex_array() const;
	Array commit_to_arrays();
};

void garden_baker_install_real_nif_geom();
