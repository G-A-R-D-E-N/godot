/**************************************************************************/
/*  lightmap_gi_gizmo_plugin.cpp                                          */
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

#include "lightmap_gi_gizmo_plugin.h"

#include "editor/editor_node.h"
#include "editor/editor_string_names.h"
#include "editor/settings/editor_settings.h"
#include "scene/3d/lightmap_gi.h"

LightmapGIGizmoPlugin::LightmapGIGizmoPlugin() {
	// NOTE: This gizmo only renders solid spheres for previewing indirect lighting on dynamic objects.
	// The wireframe representation for LightmapProbe nodes is handled in LightmapProbeGizmoPlugin.
	Color gizmo_color = EDITOR_GET("editors/3d_gizmos/gizmo_colors/lightmap_lines");
	probe_size = EDITOR_GET("editors/3d_gizmos/gizmo_settings/lightmap_gi_probe_size");

	gizmo_color.a = 0.1;
	create_material("lightmap_lines", gizmo_color);

	Ref<StandardMaterial3D> mat = memnew(StandardMaterial3D);
	mat->set_shading_mode(StandardMaterial3D::SHADING_MODE_UNSHADED);
	// Fade out probes when camera gets too close to them.
	mat->set_distance_fade(StandardMaterial3D::DISTANCE_FADE_PIXEL_DITHER);
	mat->set_distance_fade_min_distance(probe_size * 0.5);
	mat->set_distance_fade_max_distance(probe_size * 1.5);
	mat->set_flag(StandardMaterial3D::FLAG_ALBEDO_FROM_VERTEX_COLOR, true);
	mat->set_flag(StandardMaterial3D::FLAG_SRGB_VERTEX_COLOR, false);
	mat->set_flag(StandardMaterial3D::FLAG_DISABLE_FOG, true);

	add_material("lightmap_probe_material", mat);

	create_icon_material("baked_indirect_light_icon", EditorNode::get_singleton()->get_editor_theme()->get_icon(SNAME("GizmoLightmapGI"), EditorStringName(EditorIcons)));
}

bool LightmapGIGizmoPlugin::has_gizmo(Node3D *p_spatial) {
	return Object::cast_to<LightmapGI>(p_spatial) != nullptr;
}

String LightmapGIGizmoPlugin::get_gizmo_name() const {
	return "LightmapGI";
}

int LightmapGIGizmoPlugin::get_priority() const {
	return -1;
}

void LightmapGIGizmoPlugin::redraw(EditorNode3DGizmo *p_gizmo) {
	Ref<Material> icon = get_material("baked_indirect_light_icon", p_gizmo);
	LightmapGI *baker = Object::cast_to<LightmapGI>(p_gizmo->get_node_3d());
	Ref<LightmapGIData> data = baker->get_light_data();

	p_gizmo->clear();

	p_gizmo->add_unscaled_billboard(icon, 0.05);

	if (data.is_null() || !p_gizmo->is_selected()) {
		return;
	}

	Vector<Vector3> points = data->get_capture_points();
	if (points.is_empty()) {
		return;
	}
	const int point_count = points.size();
	Vector<Color> sh = data->get_capture_sh();
	if (sh.size() != point_count * 9) {
		return;
	}

	Ref<Material> material_lines = get_material("lightmap_lines", p_gizmo);
	Ref<Material> material_probes = get_material("lightmap_probe_material", p_gizmo);

	Vector<Vector3> lines;
	HashSet<Vector2i> lines_found;

	Vector<int> tetrahedrons = data->get_capture_tetrahedra();
	const int tetra_size = tetrahedrons.size();
	const int *tetra_ptr = tetrahedrons.ptr();
	const Vector3 *points_ptr = points.ptr();
	const Color *sh_ptr = sh.ptr();
	lines_found.reserve(tetra_size);

	for (int i = 0; i < tetra_size; i += 4) {
		for (int j = 0; j < 4; j++) {
			for (int k = j + 1; k < 4; k++) {
				Vector2i pair;
				pair.x = tetra_ptr[i + j];
				pair.y = tetra_ptr[i + k];

				if (pair.y < pair.x) {
					SWAP(pair.x, pair.y);
				}
				if (lines_found.has(pair)) {
					continue;
				}
				lines_found.insert(pair);
				lines.push_back(points_ptr[pair.x]);
				lines.push_back(points_ptr[pair.y]);
			}
		}
	}

	p_gizmo->add_lines(lines, material_lines);

	constexpr int stack_count = 8;
	constexpr int sector_count = 16;
	constexpr int verts_per_probe = (stack_count + 1) * (sector_count + 1);
	constexpr int indices_per_probe = (stack_count - 1) * sector_count * 6;

	float sector_step = (Math::PI * 2.0) / sector_count;
	float stack_step = Math::PI / stack_count;

	float radius = probe_size * 0.5f;

	if (!Math::is_zero_approx(radius)) {
		LocalVector<Vector3> vertices;
		LocalVector<Color> colors;
		LocalVector<int> indices;
		vertices.reserve(uint32_t(point_count) * verts_per_probe);
		colors.reserve(uint32_t(point_count) * verts_per_probe);
		indices.reserve(uint32_t(point_count) * indices_per_probe);

		Vector3 sphere_offsets[verts_per_probe];
		Vector3 sphere_normals[verts_per_probe];
		int v_idx = 0;
		for (int i = 0; i <= stack_count; ++i) {
			float stack_angle = Math::PI / 2 - i * stack_step;
			float xy = radius * Math::cos(stack_angle);
			float z = radius * Math::sin(stack_angle);

			for (int j = 0; j <= sector_count; ++j) {
				float sector_angle = j * sector_step;

				float x = xy * Math::cos(sector_angle);
				float y = xy * Math::sin(sector_angle);

				Vector3 n = Vector3(x, z, y);
				sphere_offsets[v_idx] = n;
				n.normalize();
				sphere_normals[v_idx] = n;
				v_idx++;
			}
		}

		// L2 Spherical Harmonics evaluation and diffuse convolution coefficients.
		const float sh_coeffs[5] = {
			static_cast<float>(sqrt(1.0 / (4.0 * Math::PI)) * Math::PI),
			static_cast<float>(sqrt(3.0 / (4.0 * Math::PI)) * Math::PI * 2.0 / 3.0),
			static_cast<float>(sqrt(15.0 / (4.0 * Math::PI)) * Math::PI * 1.0 / 4.0),
			static_cast<float>(sqrt(5.0 / (16.0 * Math::PI)) * Math::PI * 1.0 / 4.0),
			static_cast<float>(sqrt(15.0 / (16.0 * Math::PI)) * Math::PI * 1.0 / 4.0)
		};

		for (int p = 0; p < point_count; p++) {
			int vertex_base = vertices.size();
			const Vector3 &probe_pos = points_ptr[p];
			const Color *sh_base = sh_ptr + p * 9;
			Vector3 sh_col[9];
			for (int i = 0; i < 9; i++) {
				sh_col[i].x = sh_base[i].r;
				sh_col[i].y = sh_base[i].g;
				sh_col[i].z = sh_base[i].b;
			}

			for (int v = 0; v < verts_per_probe; v++) {
				vertices.push_back(probe_pos + sphere_offsets[v]);
				const Vector3 &n = sphere_normals[v];

				const Vector3 light = (sh_coeffs[0] * sh_col[0] +
						sh_coeffs[1] * sh_col[1] * n.y +
						sh_coeffs[1] * sh_col[2] * n.z +
						sh_coeffs[1] * sh_col[3] * n.x +
						sh_coeffs[2] * sh_col[4] * n.x * n.y +
						sh_coeffs[2] * sh_col[5] * n.y * n.z +
						sh_coeffs[3] * sh_col[6] * (3.0 * n.z * n.z - 1.0) +
						sh_coeffs[2] * sh_col[7] * n.x * n.z +
						sh_coeffs[4] * sh_col[8] * (n.x * n.x - n.y * n.y));

				colors.push_back(Color(light.x, light.y, light.z, 1));
			}

			for (int i = 0; i < stack_count; ++i) {
				int k1 = i * (sector_count + 1); // beginning of current stack
				int k2 = k1 + sector_count + 1; // beginning of next stack

				for (int j = 0; j < sector_count; ++j, ++k1, ++k2) {
					// 2 triangles per sector excluding first and last stacks
					// k1 => k2 => k1+1
					if (i != 0) {
						indices.push_back(vertex_base + k1);
						indices.push_back(vertex_base + k2);
						indices.push_back(vertex_base + k1 + 1);
					}

					// k1+1 => k2 => k2+1
					if (i != (stack_count - 1)) {
						indices.push_back(vertex_base + k1 + 1);
						indices.push_back(vertex_base + k2);
						indices.push_back(vertex_base + k2 + 1);
					}
				}
			}
		}

		Array array;
		array.resize(RSE::ARRAY_MAX);
		array[RSE::ARRAY_VERTEX] = Vector<Vector3>(vertices);
		array[RSE::ARRAY_INDEX] = Vector<int>(indices);
		array[RSE::ARRAY_COLOR] = Vector<Color>(colors);

		Ref<ArrayMesh> mesh;
		mesh.instantiate();
		mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, array, Array(), Dictionary(), 0); //no compression
		mesh->surface_set_material(0, material_probes);

		p_gizmo->add_mesh(mesh);
	}
}
