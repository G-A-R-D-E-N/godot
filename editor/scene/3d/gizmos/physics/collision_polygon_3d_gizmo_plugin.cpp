/**************************************************************************/
/*  collision_polygon_3d_gizmo_plugin.cpp                                 */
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

#include "collision_polygon_3d_gizmo_plugin.h"

#include "core/math/geometry_2d.h"
#include "scene/3d/physics/collision_polygon_3d.h"

CollisionPolygon3DGizmoPlugin::CollisionPolygon3DGizmoPlugin() {
	create_collision_material("shape_material", 2.0);
	create_collision_material("shape_material_arraymesh", 0.0625);

	create_collision_material("shape_material_disabled", 0.0625);
	create_collision_material("shape_material_arraymesh_disabled", 0.015625);
}

void CollisionPolygon3DGizmoPlugin::create_collision_material(const String &p_name, float p_alpha) {
	Vector<Ref<StandardMaterial3D>> mats;
	mats.reserve(4);

	const Color collision_color(1.0, 1.0, 1.0, p_alpha);

	for (int i = 0; i < 4; i++) {
		bool instantiated = i < 2;

		Ref<StandardMaterial3D> material;
		material.instantiate();

		Color color = collision_color;
		color.a *= instantiated ? 0.25 : 1.0;

		material->set_albedo(color);
		material->set_shading_mode(StandardMaterial3D::SHADING_MODE_UNSHADED);
		material->set_transparency(StandardMaterial3D::TRANSPARENCY_ALPHA);
		material->set_render_priority(StandardMaterial3D::RENDER_PRIORITY_MIN + 1);
		material->set_cull_mode(StandardMaterial3D::CULL_BACK);
		material->set_flag(StandardMaterial3D::FLAG_DISABLE_FOG, true);
		material->set_flag(StandardMaterial3D::FLAG_ALBEDO_FROM_VERTEX_COLOR, true);
		material->set_flag(StandardMaterial3D::FLAG_SRGB_VERTEX_COLOR, true);

		mats.push_back(material);
	}

	materials[p_name] = mats;
}

bool CollisionPolygon3DGizmoPlugin::has_gizmo(Node3D *p_spatial) {
	return Object::cast_to<CollisionPolygon3D>(p_spatial) != nullptr;
}

String CollisionPolygon3DGizmoPlugin::get_gizmo_name() const {
	return "CollisionPolygon3D";
}

int CollisionPolygon3DGizmoPlugin::get_priority() const {
	return -1;
}

void CollisionPolygon3DGizmoPlugin::redraw(EditorNode3DGizmo *p_gizmo) {
	CollisionPolygon3D *polygon = Object::cast_to<CollisionPolygon3D>(p_gizmo->get_node_3d());

	p_gizmo->clear();

	const bool disabled = polygon->is_disabled();
	const Ref<StandardMaterial3D> material =
			get_material(!disabled ? "shape_material" : "shape_material_disabled", p_gizmo);
	const Ref<StandardMaterial3D> material_arraymesh =
			get_material(!disabled ? "shape_material_arraymesh" : "shape_material_arraymesh_disabled", p_gizmo);

	const Color collision_color = disabled ? Color(1.0, 1.0, 1.0, 0.75) : polygon->get_debug_color();

	Vector<Vector2> points = polygon->get_polygon();
	const Vector2 *points_ptr = points.ptr();
	float depth = polygon->get_depth() * 0.5;

	Vector<Vector3> lines;
	const int points_size = points.size();
	lines.reserve(points_size * 6);

	for (int i = 0; i < points_size; i++) {
		int n = (i + 1) % points_size;
		const Vector2 &p = points_ptr[i];
		const Vector2 &pn = points_ptr[n];
		lines.push_back(Vector3(p.x, p.y, depth));
		lines.push_back(Vector3(pn.x, pn.y, depth));
		lines.push_back(Vector3(p.x, p.y, -depth));
		lines.push_back(Vector3(pn.x, pn.y, -depth));
		lines.push_back(Vector3(p.x, p.y, depth));
		lines.push_back(Vector3(p.x, p.y, -depth));
	}

	if (polygon->get_debug_fill_enabled()) {
		Ref<ArrayMesh> array_mesh;
		array_mesh.instantiate();

		Vector<Vector<Vector2>> decomp = Geometry2D::decompose_polygon_in_convex(points);
		int total_cap_verts = 0;
		int total_cap_indices = 0;
		for (int i = 0; i < decomp.size(); i++) {
			const int convex_size = decomp[i].size();
			total_cap_verts += convex_size;
			if (convex_size >= 3) {
				total_cap_indices += (convex_size - 1) * 3;
			}
		}

		Vector<Vector3> verts;
		Vector<Color> colors;
		Vector<int> indices;
		verts.reserve(points_size * 2 + total_cap_verts * 2);
		colors.reserve(points_size * 2 + total_cap_verts * 2);
		indices.reserve(points_size * 6 + total_cap_indices * 2);

		// Determine orientation of the 2D polygon's vertices to determine
		// which direction to draw outer polygons.
		float signed_area = 0.0f;
		for (int i = 0; i < points_size; i++) {
			const int j = (i + 1) % points_size;
			signed_area += points_ptr[i].x * points_ptr[j].y - points_ptr[j].x * points_ptr[i].y;
		}

		// Generate triangles for the sides of the extruded polygon.
		for (int i = 0; i < points_size; i++) {
			verts.push_back(Vector3(points_ptr[i].x, points_ptr[i].y, depth));
			verts.push_back(Vector3(points_ptr[i].x, points_ptr[i].y, -depth));

			colors.push_back(collision_color);
			colors.push_back(collision_color);
		}

		const int verts_size = verts.size();
		const bool negative_area = signed_area < 0;
		for (int i = 0; i < verts_size; i += 2) {
			const int j = (i + 1) % verts_size;
			const int k = (i + 2) % verts_size;
			const int l = (i + 3) % verts_size;

			indices.push_back(i);
			if (negative_area) {
				indices.push_back(j);
				indices.push_back(k);
			} else {
				indices.push_back(k);
				indices.push_back(j);
			}

			indices.push_back(j);
			if (negative_area) {
				indices.push_back(l);
				indices.push_back(k);
			} else {
				indices.push_back(k);
				indices.push_back(l);
			}
		}

		// Generate triangles for the bottom cap of the extruded polygon.
		for (int i = 0; i < decomp.size(); i++) {
			const int index_offset = verts.size();

			const Vector<Vector2> &convex = decomp[i];
			const int convex_size = convex.size();
			const Vector2 *convex_ptr = convex.ptr();

			for (int j = 0; j < convex_size; j++) {
				verts.push_back(Vector3(convex_ptr[j].x, convex_ptr[j].y, -depth));
				colors.push_back(collision_color);
			}

			if (convex_size >= 3) {
				for (int j = 1; j < convex_size; j++) {
					const int k = (j + 1) % convex_size;

					indices.push_back(index_offset + 0);
					indices.push_back(index_offset + j);
					indices.push_back(index_offset + k);
				}
			}
		}

		// Generate triangles for the top cap of the extruded polygon.
		for (int i = 0; i < decomp.size(); i++) {
			const int index_offset = verts.size();

			const Vector<Vector2> &convex = decomp[i];
			const int convex_size = convex.size();
			const Vector2 *convex_ptr = convex.ptr();

			for (int j = 0; j < convex_size; j++) {
				verts.push_back(Vector3(convex_ptr[j].x, convex_ptr[j].y, depth));
				colors.push_back(collision_color);
			}

			if (convex_size >= 3) {
				for (int j = 1; j < convex_size; j++) {
					const int k = (j + 1) % convex_size;

					indices.push_back(index_offset + k);
					indices.push_back(index_offset + j);
					indices.push_back(index_offset + 0);
				}
			}
		}

		Array a;
		a.resize(Mesh::ARRAY_MAX);
		a[RSE::ARRAY_VERTEX] = verts;
		a[RSE::ARRAY_COLOR] = colors;
		a[RSE::ARRAY_INDEX] = indices;
		array_mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, a);

		p_gizmo->add_mesh(array_mesh, material_arraymesh);
	}

	p_gizmo->add_lines(lines, material, false, collision_color);
	p_gizmo->add_collision_segments(lines);
}
