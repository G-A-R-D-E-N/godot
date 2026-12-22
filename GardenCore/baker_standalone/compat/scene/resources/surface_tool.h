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

// Standalone compile shim for baker_nif_geom.h.
// Both simplify callbacks stay nullptr so nif_geometry_passes_supported() returns false;
// unwrap_texel_size > 0 requests are explicitly rejected by garden_baker_nif_convert_batch_v1.
class SurfaceTool : public RefCounted {
public:
	static inline void (*simplify_scale_func)(void) = nullptr;
	static inline void (*simplify_with_attrib_func)(void) = nullptr;

	void begin(Mesh::PrimitiveType p_primitive) { (void)p_primitive; }
	void set_color(const Color &p_color) { (void)p_color; }
	void set_uv(const Vector2 &p_uv) { (void)p_uv; }
	void set_uv2(const Vector2 &p_uv2) { (void)p_uv2; }
	void set_normal(const Vector3 &p_normal) { (void)p_normal; }
	void set_tangent(const Plane &p_tangent) { (void)p_tangent; }
	void add_vertex(const Vector3 &p_vertex) { (void)p_vertex; }
	void index() {}
	Array get_vertex_array() const { return Array(); }
	Array commit_to_arrays() {
		Array out;
		out.resize(Mesh::ARRAY_MAX);
		return out;
	}
};
