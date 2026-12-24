/**************************************************************************/
/*  test_raycast_occluder_instance.h                                      */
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

namespace TestRaycastOccluderInstance {

TEST_CASE("[RaycastOcclusionCull] An instance that is taken out and put back follows later changes of its occluder") {
	RendererSceneOcclusionCull *culler = RendererSceneOcclusionCull::get_singleton();
	const RID scenario = RID::from_uint64(201);
	const RID instance = RID::from_uint64(202);
	const RID buffer = RID::from_uint64(203);
	const RID wall = culler->occluder_allocate();
	const PackedVector3Array behind_camera = { Vector3(-9, -9, 5), Vector3(-9, 9, 5), Vector3(9, 9, 5), Vector3(9, -9, 5) };
	const PackedVector3Array before_camera = { Vector3(-9, -9, -5), Vector3(-9, 9, -5), Vector3(9, 9, -5), Vector3(9, -9, -5) };
	const PackedInt32Array indices = { 0, 1, 2, 0, 2, 3 };
	Projection projection;
	projection.set_perspective(70, 1, 0.1, 100);

	culler->occluder_initialize(wall);
	culler->occluder_set_mesh(wall, behind_camera, indices);
	culler->add_scenario(scenario);
	culler->add_buffer(buffer);
	culler->buffer_set_scenario(buffer, scenario);
	culler->buffer_set_size(buffer, Vector2i(32, 32));

	culler->scenario_set_instance(scenario, instance, wall, Transform3D(), true);
	culler->scenario_remove_instance(scenario, instance);
	culler->scenario_set_instance(scenario, instance, wall, Transform3D(), true);
	culler->buffer_update(buffer, Transform3D(), projection, false);

	culler->occluder_set_mesh(wall, before_camera, indices);

	const real_t box[6] = { -0.5, -0.5, -20, 0.5, 0.5, -19 };
	const bool jitter = RendererSceneOcclusionCull::HZBuffer::occlusion_jitter_enabled;
	RendererSceneOcclusionCull::HZBuffer::occlusion_jitter_enabled = false;
	bool hidden = false;
	for (int i = 0; i < 500 && !hidden; i++) {
		OS::get_singleton()->delay_usec(2000);
		culler->buffer_update(buffer, Transform3D(), projection, false);
		uint64_t timeout = 0;
		hidden = culler->buffer_get_ptr(buffer)->is_occluded(box, Vector3(), Transform3D(), projection, 0.1, false, timeout);
	}
	RendererSceneOcclusionCull::HZBuffer::occlusion_jitter_enabled = jitter;
	CHECK(hidden);

	culler->remove_buffer(buffer);
	culler->scenario_remove_instance(scenario, instance);
	culler->remove_scenario(scenario);
	culler->free_occluder(wall);
}

} // namespace TestRaycastOccluderInstance
