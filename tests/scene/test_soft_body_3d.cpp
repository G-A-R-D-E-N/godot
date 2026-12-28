/**************************************************************************/
/*  test_soft_body_3d.cpp                                                 */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_soft_body_3d)

#ifndef PHYSICS_3D_DISABLED

#include "scene/3d/physics/soft_body_3d.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/resources/material.h"
#include "scene/resources/mesh.h"

namespace TestSoftBody3D {

static Ref<ArrayMesh> create_blend_shape_mesh(int p_surface_count) {
	const PackedVector3Array vertices = { Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0) };
	const PackedInt32Array indices = { 0, 1, 2 };

	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = vertices;
	arrays[Mesh::ARRAY_INDEX] = indices;

	Array blend_arrays;
	blend_arrays.resize(Mesh::ARRAY_MAX);
	blend_arrays[Mesh::ARRAY_VERTEX] = vertices;
	TypedArray<Array> blend_shapes;
	blend_shapes.push_back(blend_arrays);

	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	mesh->add_blend_shape("Shape");
	for (int i = 0; i < p_surface_count; i++) {
		mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays, blend_shapes);
	}
	return mesh;
}

static void reenter_tree(Node *p_node) {
	Window *root = SceneTree::get_singleton()->get_root();
	root->remove_child(p_node);
	ERR_PRINT_OFF;
	root->add_child(p_node);
	ERR_PRINT_ON;
}

TEST_CASE("[SceneTree][SoftBody3D] Rejected mesh keeps blend shape weights changed just before replacement") {
	Ref<Mesh> source_mesh = create_blend_shape_mesh(1);
	Ref<Mesh> empty_mesh = memnew(ArrayMesh);
	Ref<Material> material = memnew(StandardMaterial3D);

	SoftBody3D *body = memnew(SoftBody3D);
	body->set_mesh(source_mesh);
	SceneTree::get_singleton()->get_root()->add_child(body);

	const Ref<Mesh> owned_mesh = body->get_mesh();
	REQUIRE(owned_mesh != source_mesh);

	body->set_blend_shape_value(0, 0.75f);
	body->set_surface_override_material(0, material);
	body->set_mesh(empty_mesh);
	reenter_tree(body);

	REQUIRE(body->get_mesh() == owned_mesh);
	CHECK(body->get_blend_shape_value(0) == doctest::Approx(0.75f));
	CHECK(body->get_surface_override_material(0) == material);

	memdelete(body);
}

#ifdef TOOLS_ENABLED
TEST_CASE("[Editor][SoftBody3D] Rejected mesh keeps every surface override") {
	Ref<Mesh> source_mesh = create_blend_shape_mesh(2);
	Ref<Mesh> empty_mesh = memnew(ArrayMesh);
	Ref<Material> first_material = memnew(StandardMaterial3D);
	Ref<Material> second_material = memnew(StandardMaterial3D);

	SoftBody3D *body = memnew(SoftBody3D);
	body->set_mesh(source_mesh);
	SceneTree::get_singleton()->get_root()->add_child(body);

	body->set_surface_override_material(0, first_material);
	body->set_surface_override_material(1, second_material);
	body->set_mesh(empty_mesh);
	reenter_tree(body);

	REQUIRE(body->get_mesh() == source_mesh);
	CHECK(body->get_surface_override_material(0) == first_material);
	CHECK(body->get_surface_override_material(1) == second_material);

	memdelete(body);
}
#endif // TOOLS_ENABLED

} // namespace TestSoftBody3D

#endif // PHYSICS_3D_DISABLED
