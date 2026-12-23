/**************************************************************************/
/*  test_raycast_occlusion_cull.h                                         */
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

#include "core/os/os.h"
#include "servers/rendering/renderer_scene_occlusion_cull.h"

#include "tests/test_macros.h"

namespace TestRaycastOcclusionCull {

static bool wall_hides_box(const PackedInt32Array &p_indices, bool p_front_faces_only, const Transform3D &p_transform = Transform3D()) {
	RendererSceneOcclusionCull *culler = RendererSceneOcclusionCull::get_singleton();
	const RID scenario = RID::from_uint64(101);
	const RID instance = RID::from_uint64(102);
	const RID buffer = RID::from_uint64(103);
	const RID wall = culler->occluder_allocate();
	culler->occluder_initialize(wall);
	culler->occluder_set_mesh(wall, { Vector3(-9, -9, -5), Vector3(-9, 9, -5), Vector3(9, 9, -5), Vector3(9, -9, -5) }, p_indices);
	culler->add_scenario(scenario);
	culler->scenario_set_instance(scenario, instance, wall, p_transform, true);
	culler->add_buffer(buffer);
	culler->buffer_set_scenario(buffer, scenario);
	culler->buffer_set_size(buffer, Vector2i(32, 32));
	culler->set_front_faces_only(p_front_faces_only);

	Projection projection;
	projection.set_perspective(70, 1, 0.1, 100);
	const real_t box[6] = { -0.5, -0.5, -20, 0.5, 0.5, -19 };
	const bool jitter = RendererSceneOcclusionCull::HZBuffer::occlusion_jitter_enabled;
	RendererSceneOcclusionCull::HZBuffer::occlusion_jitter_enabled = false;
	bool hidden = false;
	for (int i = 0; i < 50; i++) {
		culler->buffer_update(buffer, Transform3D(), projection, false);
		uint64_t timeout = 0;
		hidden = culler->buffer_get_ptr(buffer)->is_occluded(box, Vector3(), Transform3D(), projection, 0.1, false, timeout);
		OS::get_singleton()->delay_usec(2000);
	}

	RendererSceneOcclusionCull::HZBuffer::occlusion_jitter_enabled = jitter;
	culler->set_front_faces_only(false);
	culler->remove_buffer(buffer);
	culler->scenario_remove_instance(scenario, instance);
	culler->remove_scenario(scenario);
	culler->free_occluder(wall);
	return hidden;
}

TEST_CASE("[RaycastOcclusionCull] A wall seen from behind only hides things if back faces count") {
	const PackedInt32Array front = { 0, 1, 2, 0, 2, 3 };
	const PackedInt32Array back = { 0, 2, 1, 0, 3, 2 };

	CHECK(wall_hides_box(front, false));
	CHECK(wall_hides_box(back, false));
	CHECK(wall_hides_box(front, true));
	CHECK_FALSE(wall_hides_box(back, true));
}

TEST_CASE("[RaycastOcclusionCull] A mirrored wall keeps its front side") {
	const PackedInt32Array front = { 0, 1, 2, 0, 2, 3 };
	const PackedInt32Array back = { 0, 2, 1, 0, 3, 2 };
	const Transform3D mirrored(Basis::from_scale(Vector3(-1, 1, 1)));

	CHECK(wall_hides_box(front, false, mirrored));
	CHECK(wall_hides_box(back, false, mirrored));
	CHECK_FALSE(wall_hides_box(front, true, mirrored));
	CHECK(wall_hides_box(back, true, mirrored));
}

} // namespace TestRaycastOcclusionCull
