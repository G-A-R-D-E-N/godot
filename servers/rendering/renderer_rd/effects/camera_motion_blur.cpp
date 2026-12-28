/**************************************************************************/
/*  camera_motion_blur.cpp                                                */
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

#include "camera_motion_blur.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

#include <cfloat>

using namespace RendererRD;

static constexpr float MIN_MOTION_PIXELS = 0.5f;

Transform3D CameraMotionBlur::PoseHistory::advance(double p_time, const Transform3D &p_transform, double p_shutter_seconds) {
	if (!poses.is_empty() && poses[poses.size() - 1].time >= p_time) {
		poses.clear();
	}
	const double open_time = p_time - p_shutter_seconds;
	uint32_t before = 0;
	while (before + 1 < poses.size() && poses[before + 1].time <= open_time) {
		before++;
	}
	for (uint32_t i = before; before > 0 && i < poses.size(); i++) {
		poses[i - before] = poses[i];
	}
	poses.resize(poses.size() - before);
	Pose pose;
	pose.time = p_time;
	pose.transform = p_transform;
	poses.push_back(pose);

	if (poses[0].time >= open_time) {
		return poses[0].transform;
	}
	const double weight = (open_time - poses[0].time) / (poses[1].time - poses[0].time);
	return poses[0].transform.interpolate_with(poses[1].transform, weight);
}

float CameraMotionBlur::max_motion_pixels(const Projection &p_projection, const Transform3D &p_transform, const Transform3D &p_open_transform, float p_sharp_distance, const Size2i &p_size) {
	const Transform3D to_open = p_open_transform.affine_inverse() * p_transform;
	const Vector2 half_size = Vector2(p_size) * 0.5;
	const Vector2 half_tangent = Vector2(1.0 / p_projection.columns[0][0], 1.0 / p_projection.columns[1][1]);
	float motion = 0.0f;
	for (int y = -1; y <= 1; y++) {
		for (int x = -1; x <= 1; x++) {
			const Vector3 direction = Vector3(x * half_tangent.x, y * half_tangent.y, -1.0);
			const Vector3 turned = to_open.basis.xform(direction);
			if (turned.z > -CMP_EPSILON) {
				return FLT_MAX;
			}
			const Vector2 moved = Vector2(turned.x / -turned.z / half_tangent.x, turned.y / -turned.z / half_tangent.y) - Vector2(x, y);
			motion = MAX(motion, float((moved * half_size).length()));
		}
	}
	const real_t pixels_per_tangent = MAX(half_size.x / half_tangent.x, half_size.y / half_tangent.y);
	const real_t widest = 1.0 + half_tangent.length();
	return motion + float(to_open.origin.length() / MAX(p_sharp_distance, 0.01f) * pixels_per_tangent * widest);
}

CameraMotionBlur::CameraMotionBlur() {
	Vector<String> modes;
	modes.push_back("");
	shader.initialize(modes);
	shader_version = shader.version_create();
	pipeline = RD::get_singleton()->compute_pipeline_create(shader.version_get_shader(shader_version, 0));
}

CameraMotionBlur::~CameraMotionBlur() {
	shader.version_free(shader_version);
}

RID CameraMotionBlur::process(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_color, const Size2i &p_size, const Projection &p_projection, const Transform3D &p_transform, double p_time, bool p_reset, const Settings &p_settings) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL_V(uniform_set_cache, RID());
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL_V(material_storage, RID());

	const ObjectID buffers_id = p_render_buffers->get_instance_id();
	if (histories.size() > 64 && !histories.has(buffers_id)) {
		histories.clear();
	}
	PoseHistory &history = histories[buffers_id];
	if (p_reset) {
		history.clear();
	}
	const Transform3D open_transform = history.advance(p_time, p_transform, p_settings.shutter_seconds);
	if (max_motion_pixels(p_projection, p_transform, open_transform, p_settings.sharp_distance, p_size) < MIN_MOTION_PIXELS) {
		return RID();
	}

	const RD::DataFormat format = p_render_buffers->get_base_data_format();
	ERR_FAIL_COND_V(format != RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RID());
	ERR_FAIL_COND_V(p_color.is_null() || p_size.width <= 0 || p_size.height <= 0, RID());
	ERR_FAIL_COND_V(pipeline.is_null() || !RD::get_singleton()->compute_pipeline_is_valid(pipeline), RID());

	const RID rd_shader = shader.version_get_shader(shader_version, 0);
	ERR_FAIL_COND_V(rd_shader.is_null(), RID());
	const RID blurred = p_render_buffers->get_work_texture(RB_SCOPE_CAMERA_MOTION_BLUR, p_size);
	ERR_FAIL_COND_V(blurred.is_null(), RID());
	const RID depth = p_render_buffers->get_depth_texture(0);
	ERR_FAIL_COND_V(depth.is_null(), RID());

	Projection correction;
	correction.set_depth_correction(true, true, false);
	const Projection corrected = correction * p_projection;

	PushConstant push_constant;
	memset(&push_constant, 0, sizeof(PushConstant));
	MaterialStorage::store_camera(corrected * Projection(open_transform.affine_inverse() * p_transform) * corrected.inverse(), push_constant.reprojection_matrix);
	push_constant.resolution[0] = p_size.width;
	push_constant.resolution[1] = p_size.height;
	push_constant.max_pixels = MAX(1.0f, p_settings.max_height_share * p_size.height);
	push_constant.sharp_depth = corrected.xform(Vector3(0, 0, -MAX(p_settings.sharp_distance, 0.01f))).z * 0.5 + 0.5;
	push_constant.samples = CLAMP(p_settings.samples, 2u, 32u);
	push_constant.least_samples = p_settings.samples_follow_motion ? MIN(3u, push_constant.samples) : push_constant.samples;

	const RID linear = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RID nearest = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RD::Uniform u_color(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, { linear, p_color });
	RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, { nearest, depth });
	RD::Uniform u_blurred(RD::UNIFORM_TYPE_IMAGE, 2, { blurred });
	const RID uniform_set = uniform_set_cache->get_cache(rd_shader, 0, u_color, u_depth, u_blurred);
	ERR_FAIL_COND_V(uniform_set.is_null(), RID());

	RD::get_singleton()->draw_command_begin_label("Camera Motion Blur");
	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, pipeline);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set, 0);
	RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(PushConstant));
	RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_size.width, p_size.height, 1);
	RD::get_singleton()->compute_list_end();
	RD::get_singleton()->draw_command_end_label();
	return blurred;
}
