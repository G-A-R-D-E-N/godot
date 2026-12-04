/**************************************************************************/
/*  media_renderer_hooks.h                                                */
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
#include "core/templates/rid.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"

namespace RendererRD {

static constexpr float MEDIA_MAX_KELVIN = 6000.0f;

struct MediaFrameView {
	Ref<RenderSceneBuffersRD> render_buffers;
	RID color;
	RID reactive;
	uint32_t reactive_state = 0;
	RID depth;
	RID cluster_buffer;
	RID omni_buffer;
	RID spot_buffer;
	RID area_buffer;
	RID shadow_atlas;
	RID volumetric_fog;
	RID aerial_perspective;
	RID water_fog_mask;
	RID directional_light_buffer;
	RID directional_shadow_atlas;
	RID lamp_buffer;
	RID lamp_exclude_buffer;
	Projection projection;
	Transform3D camera;
	Size2i size;
	uint32_t cluster_size = 32;
	uint32_t cluster_max_elements = 512;
	float z_near = 0.05f;
	float z_far = 1.0f;
	float volumetric_fog_inv_length = 1.0f;
	float volumetric_fog_detail_spread = 1.0f;
	float aerial_perspective_inv_distance = 0.0f;
	float aerial_perspective_exposure = 1.0f;
	float emissive_exposure_normalization = 1.0f;
	float display_exposure = 1.0f;
	RID display_exposure_texture;
	Vector3 ambient_light;
	RID sky_radiance;
	Basis world_to_sky;
	Vector2 sky_border = Vector2(0.0f, 1.0f);
	float ambient_sky_mix = 0.0f;
	float ambient_sky_energy = 0.0f;
	Vector3 fog_light_color;
	float fog_density = 0.0f;
	float fog_height = 0.0f;
	float fog_height_density = 0.0f;
	float fog_depth_curve = 1.0f;
	float fog_depth_begin = 0.0f;
	float fog_depth_end = 1.0f;
	uint32_t directional_light_count = 0;
	uint32_t omni_count = 0;
	uint32_t spot_count = 0;
	bool use_fog = false;
	bool use_depth_fog = false;
	bool volumetric_fog_enabled = false;
	bool aerial_perspective_enabled = false;
	uint64_t frame = 0;
};

struct MediaSplatTarget {
	RID accum_buffer;
	uint32_t accum_offset = 0xFFFFFFFFu;
	uint32_t heat_offset = 0xFFFFFFFFu;
	Vector3i lattice;
	Transform3D world_to_lattice;
	float splat_scale = 4096.0f;
};

class MediaRenderer {
	static inline MediaRenderer *singleton = nullptr;

public:
	virtual bool has_work() const = 0;
	virtual void render(const MediaFrameView &p_view) = 0;
	virtual bool begin_splats() = 0;
	virtual bool get_splat_target(RID p_instance, MediaSplatTarget &r_target) const = 0;
	virtual void free_device_resources() = 0;
	virtual ~MediaRenderer() {}

	static void set_singleton(MediaRenderer *p_singleton) { singleton = p_singleton; }
	static MediaRenderer *get_singleton() { return singleton; }
};

} // namespace RendererRD
