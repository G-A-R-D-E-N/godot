/**************************************************************************/
/*  direct_resampler_hooks.h                                              */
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

#include "core/math/projection.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2.h"
#include "core/templates/rid.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"

namespace RendererRD {

struct DirectFrameView {
	Ref<RenderSceneBuffersRD> render_buffers;
	RID depth;
	RID normal_roughness;
	RID cluster_buffer;
	RID omni_buffer;
	RID spot_buffer;
	Projection projection;
	Transform3D camera;
	Vector2 jitter;
	Vector3 region_half;
	uint32_t cluster_size = 32;
	uint32_t cluster_max_elements = 512;
	float z_far = 1.0f;
	uint64_t frame = 0;
};

struct DirectDebugRest {
	Vector3 eye;
	uint32_t still = 0;
	uint32_t printed = 0;

	bool due(const Transform3D &p_camera, uint32_t p_frames) {
		if (p_camera.origin.distance_squared_to(eye) > 0.0625f) {
			eye = p_camera.origin;
			still = 0;
			return false;
		}
		still++;
		return still == p_frames && printed++ < 8;
	}

	bool armed(uint32_t p_frames) const {
		return still == p_frames && printed < 8;
	}

	bool counting(uint32_t p_arm, uint32_t p_print) const {
		return printed < 8 && still + 1 >= p_arm && still + 1 < p_print;
	}
};

class DirectResampler {
	static inline DirectResampler *singleton = nullptr;

public:
	struct Input : DirectFrameView {
		RID lamp_buffer;
		RID history_slots;
		RID history_factors;
		RID history_guide;
		Transform3D history_camera;
		Projection history_projection;
		Vector2 history_jitter;
	};

	struct Output {
		RID entries;
		RID record;
		RID emitter_samples;
		uint32_t head_entries = 0;
		uint32_t tail_samples = 0;
		uint32_t tail_visibility = 0;
	};

	virtual bool is_enabled() const = 0;
	virtual bool run(const Input &p_input, Output &r_output) = 0;
	virtual void release(const Ref<RenderSceneBuffersRD> &p_render_buffers) = 0;
	virtual void free_device_resources() = 0;
	virtual ~DirectResampler() {}

	static void set_singleton(DirectResampler *p_singleton) { singleton = p_singleton; }
	static DirectResampler *get_singleton() { return singleton; }
};

} // namespace RendererRD
