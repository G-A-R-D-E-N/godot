/**************************************************************************/
/*  garden_render_hooks.h                                                 */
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

#include "GardenCore/rendering/gi_stack/gi_epochs.h"

#include "core/math/basis.h"
#include "core/math/color.h"
#include "core/math/projection.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2.h"
#include "core/math/vector2i.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"
#include "core/variant/dictionary.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/rendering_server_enums.h"
#include "servers/rendering/rendering_server_types.h"

#include "modules/modules_enabled.gen.h"

#ifdef MODULE_GARDENCORE_ENABLED
#include "GardenCore/rendering/gi_stack/ddgi_light_tracker.h"
#endif

namespace RendererRD {

#ifdef MODULE_GARDENCORE_ENABLED

class RayScene;

// ---- GI / ReSTIR GI module hooks ----

struct RtgiShadeInputs {
	RID ddgi_ubo;
	RID probe_data;
	RID irradiance;
	RID distance;
	RID sky_texture;
	float sky_color_or_orientation[3] = {};
	uint32_t sky_flags = 0;
	float sky_border_size[2] = {};
	float sky_energy = 1.0f;
	float bounce_energy = 0.0f;
	float emission_exposure = 1.0f;
	bool valid = false;
};

struct RtgiFrameInputs {
	RenderSceneBuffersRD *buffers = nullptr;
	Size2i screen_size;
	Size2i trace_size;
	Size2i slot_size;
	int32_t trace_scale = 1;
	float ray_fraction = 1.0f;
	RID depth;
	RID normal_roughness;
	RID geo_position;
	RID geo_normal;
	RID previous_geo_position;
	RID previous_geo_normal;
	RID candidate_first;
	RID candidate_second;
	RID tile_texture;
	Projection projection;
	Projection previous_projection;
	Projection drawn_projection;
	Projection previous_drawn_projection;
	Transform3D camera_transform;
	Transform3D previous_camera_transform;
	Projection view_to_previous_clip;
	uint32_t frame_index = 0;
	GIEpochs::Snapshot epochs = {};
	const GIEpochs *dirty_source = nullptr;
	bool history_cut = false;
	bool hardware = false;
	int32_t debug_view = -1;
	RayScene *ray_scene = nullptr;
	RtgiShadeInputs shade;
	const DDGILightTracker::Event *events = nullptr;
	uint32_t event_count = 0;
	uint32_t events_lost = 0;
	bool directional_jump = false;
	uint32_t restart_quiet_frames = 0;
};

enum RtgiOutputMode : uint32_t {
	RTGI_OUTPUT_PLAIN,
	RTGI_OUTPUT_MODULE,
};

struct RtgiResampleOutput {
	RID radiance;
	RID coverage;
	bool valid = false;
	bool denoise = false;
	bool history_cut = false;
	uint32_t history_cap = 0;
	RtgiOutputMode mode = RTGI_OUTPUT_PLAIN;
	uint32_t n_target = 0;
};

class RtgiResampleBackend {
public:
	virtual ~RtgiResampleBackend() {}

	virtual bool is_active() const = 0;
	virtual bool wants_all_tiles() const { return true; }
	virtual bool wants_replay() const { return false; }
	virtual bool begin_frame(const RtgiFrameInputs &p_inputs) = 0;
	virtual void resample(const RtgiFrameInputs &p_inputs, RtgiResampleOutput &r_output) = 0;
	virtual void release(RenderSceneBuffersRD *p_buffers) = 0;
	virtual void get_status(Dictionary &r_status) const = 0;
	virtual const char *get_name() const = 0;
};

class GIModuleHooks {
	RtgiResampleBackend *rtgi_backend = nullptr;

	GIModuleHooks() {}

public:
	static GIModuleHooks *get_singleton() {
		static GIModuleHooks instance;
		return &instance;
	}

	void register_rtgi_backend(RtgiResampleBackend *p_backend) {
		rtgi_backend = p_backend;
	}

	void unregister_all() {
		rtgi_backend = nullptr;
	}

	void release_all() {
		if (rtgi_backend) {
			rtgi_backend->release(nullptr);
		}
	}

	RtgiResampleBackend *get_rtgi_backend() const { return rtgi_backend; }
};

#endif // MODULE_GARDENCORE_ENABLED

// ---- Direct illumination resampler hooks ----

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

// ---- Volumetric media renderer hooks ----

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
	static constexpr int LEAST_UPDATES = 15;
	static constexpr uint64_t NOTHING_HELD = UINT64_MAX;

	static bool take_update(int p_per_second, uint64_t p_now_usec, uint64_t &r_last_usec) {
		if (p_per_second <= 0) {
			return true;
		}
		uint64_t interval = 1000000u / uint64_t(MAX(p_per_second, LEAST_UPDATES));
		uint64_t passed = p_now_usec - r_last_usec;
		if (passed < interval) {
			return false;
		}
		r_last_usec = passed < 2u * interval ? r_last_usec + interval : p_now_usec;
		return true;
	}

	static uint64_t add_held(int p_per_second, uint64_t p_passed_usec, uint64_t p_held_usec) {
		return p_held_usec == NOTHING_HELD ? NOTHING_HELD : p_held_usec + MIN(p_passed_usec, 1000000u / uint64_t(MAX(p_per_second, LEAST_UPDATES)));
	}

	static bool holds_splats(int p_per_second, uint64_t p_held_usec) {
		return p_per_second > 0 && p_held_usec < 3u * 1000000u / uint64_t(MAX(p_per_second, LEAST_UPDATES)) + 100000u;
	}

	virtual bool begin_splats() = 0;
	virtual bool get_splat_target(RID p_instance, MediaSplatTarget &r_target) const = 0;
	virtual void free_device_resources() = 0;
	virtual ~MediaRenderer() {}

	static void set_singleton(MediaRenderer *p_singleton) { singleton = p_singleton; }
	static MediaRenderer *get_singleton() { return singleton; }
};

#ifdef MODULE_GARDENCORE_ENABLED
// ---- Decoupled scene-environment & ray-scene hooks (avoid mutual include cycles) ----

struct GardenEnvSnapshot {
	RSE::EnvironmentBG background = RSE::ENV_BG_CLEAR_COLOR;
	Color bg_color;
	RID sky;
	float bg_intensity = 1.0f;
	float bg_energy_multiplier = 1.0f;
	Basis sky_orientation;
	RSE::EnvironmentAmbientSource ambient_source = RSE::ENV_AMBIENT_SOURCE_BG;
	Color ambient_light;
	float ambient_light_energy = 1.0f;
	float ambient_sky_contribution = 1.0f;
	float sky_baked_exposure = 1.0f;
	bool physical_light_units = false;
};

bool garden_query_env_snapshot(RID p_environment, GardenEnvSnapshot &r_out);
bool garden_is_using_physical_light_units();

void garden_ray_scene_mesh_surface_added(RID p_mesh, uint32_t p_surface_index, const RenderingServerTypes::SurfaceData &p_surface_data);
void garden_ray_scene_mesh_cleared(RID p_mesh);
void garden_ray_scene_material_changed(RID p_material);
void garden_ray_scene_material_freed(RID p_material);
void garden_ray_scene_shader_changed();
bool garden_ray_scene_is_needed();
bool garden_ray_scene_shell_material_range(RID p_instance, uint32_t &r_offset, uint32_t &r_count);
void garden_light_storage_write_direct_dump_lamps(LocalVector<float> &r_values, uint32_t p_slots);
#else
inline void garden_ray_scene_material_changed(RID) {}
inline void garden_ray_scene_material_freed(RID) {}
inline void garden_ray_scene_shader_changed() {}
inline RID garden_create_default_direct_resampled_texture() {
	RenderingDevice::TextureFormat record_format;
	record_format.format = RenderingDevice::DATA_FORMAT_R32G32_UINT;
	record_format.texture_type = RenderingDevice::TEXTURE_TYPE_2D_ARRAY;
	record_format.width = 1;
	record_format.height = 1;
	record_format.array_layers = 1;
	record_format.usage_bits = RenderingDevice::TEXTURE_USAGE_SAMPLING_BIT | RenderingDevice::TEXTURE_USAGE_CAN_UPDATE_BIT;
	Vector<uint8_t> zero;
	zero.resize_initialized(8);
	RID tex = RenderingDevice::get_singleton()->texture_create(record_format, RenderingDevice::TextureView(), Vector<Vector<uint8_t>>{ zero });
	RenderingDevice::get_singleton()->set_resource_name(tex, "Default Direct Resampled Texture");
	return tex;
}
#endif

} // namespace RendererRD
