/**************************************************************************/
/*  ddgi.cpp                                                              */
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

#include "ddgi.h"

#include "GardenCore/rendering/garden_render_hooks.h"
#include "GardenCore/rendering/gi_stack/ddgi_light_tracker.h"
#include "GardenCore/rendering/gi_stack/gi_epochs.h"
#include "GardenCore/rendering/gi_stack/ray_scene.h"

#include "core/config/project_settings.h"
#include "core/math/random_pcg.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/os/spin_lock.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"
#include "servers/rendering/storage/camera_attributes_storage.h"
#include "servers/rendering/storage/utilities.h"

#include <type_traits>

using namespace RendererRD;

static bool trace_mode_lazy(int p_mode) {
	return p_mode == DDGI::TRACE_MODE_RTGI || p_mode == DDGI::TRACE_MODE_LIGHT_QUERY || p_mode == DDGI::TRACE_MODE_REFLECT;
}

static void light_query_landed(const Vector<uint8_t> &p_data, RID p_viewport, uint64_t p_generation, uint64_t p_dispatch_usec) {
	GiLightQuery::get_singleton()->store_results(p_viewport, p_generation, p_dispatch_usec, p_data.ptr(), uint64_t(p_data.size()));
}

bool DDGI::is_enabled() {
	return GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ddgi/enabled");
}

DDGI::Settings DDGI::get_project_settings() {
	static_assert(std::is_trivially_destructible<Settings>::value);
	static SpinLock cache_lock;
	static uint64_t cached_version = UINT64_MAX;
	static Settings cached;

	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (!ps) {
		return Settings();
	}
	const uint64_t version = ps->get_version();
	cache_lock.lock();
	if (cached_version == version) {
		const Settings copy = cached;
		cache_lock.unlock();
		return copy;
	}
	cache_lock.unlock();

	Settings settings;
	const int32_t horizontal = CLAMP(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ddgi/probe_grid_horizontal"), 8, 64);
	const int32_t vertical_limit = MAX_ATLAS_WIDTH / (DISTANCE_SIZE + 2) / horizontal;
	const int32_t vertical = CLAMP(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ddgi/probe_grid_vertical"), 4, vertical_limit);
	settings.dims = Vector3i(horizontal, vertical, horizontal);
	settings.level_count = CLAMP(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ddgi/levels"), 1, (int)MAX_LEVELS);
	settings.spacing = MAX(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ddgi/probe_spacing"), 0.1f);
	settings.rays_per_probe = CLAMP(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ddgi/rays_per_probe"), 32, (int)MAX_RAYS);
	settings.probes_per_frame = CLAMP(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ddgi/probes_per_frame"), 64, 16384);
	settings.hysteresis = CLAMP(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ddgi/hysteresis"), 0.0f, 0.999f);
	settings.normal_bias = GLOBAL_GET_CACHED(float, "rendering/global_illumination/ddgi/normal_bias");
	settings.view_bias = GLOBAL_GET_CACHED(float, "rendering/global_illumination/ddgi/view_bias");
	settings.change_threshold = CLAMP(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ddgi/change_threshold"), 0.05f, 1.0f);
	settings.light_change_reset = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ddgi/light_change_reset");
	settings.geometry_change_reset = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ddgi/geometry_change_reset");
	settings.geometry_change_margin = CLAMP(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ddgi/geometry_change_margin"), 0.0f, 8.0f);
	settings.geometry_change_min_size = CLAMP(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ddgi/geometry_change_min_size"), 0.0f, 16.0f);
	settings.energy = MAX(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ddgi/energy"), 0.0f);
	settings.bounce_energy = CLAMP(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ddgi/bounce_energy"), 0.0f, 1.0f);
	settings.specular_lobe = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ddgi/specular_fill_lobe");
	settings.debug_view = CLAMP(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ddgi/debug_view"), 0, (int)DEBUG_VIEW_PROBE_VISIBILITY);

	cache_lock.lock();
	cached = settings;
	cached_version = version;
	cache_lock.unlock();
	return settings;
}

void DDGI::Volume::allocate(const Settings &p_settings) {
	settings = p_settings;
	const Vector3i dims = settings.dims;

	RD::TextureFormat tf;
	tf.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
	tf.array_layers = settings.level_count;
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;

	tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	tf.width = dims.x * dims.y * (IRRADIANCE_SIZE + 2);
	tf.height = dims.z * (IRRADIANCE_SIZE + 2);
	irradiance = RD::get_singleton()->texture_create(tf, RD::TextureView());
	RD::get_singleton()->set_resource_name(irradiance, "DDGI Irradiance");

	tf.format = RD::DATA_FORMAT_R16G16_SFLOAT;
	tf.width = dims.x * dims.y * (DISTANCE_SIZE + 2);
	tf.height = dims.z * (DISTANCE_SIZE + 2);
	distance = RD::get_singleton()->texture_create(tf, RD::TextureView());
	RD::get_singleton()->set_resource_name(distance, "DDGI Distance");

	tf.format = RD::DATA_FORMAT_R32G32B32A32_UINT;
	tf.width = dims.x * dims.y;
	tf.height = dims.z;
	tf.array_layers = settings.level_count * 2;
	probe_data = RD::get_singleton()->texture_create(tf, RD::TextureView());
	RD::get_singleton()->set_resource_name(probe_data, "DDGI Probe Data");

	tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	tf.array_layers = settings.level_count;
	mean = RD::get_singleton()->texture_create(tf, RD::TextureView());
	RD::get_singleton()->set_resource_name(mean, "DDGI Mean");

	tf.array_layers = settings.level_count * 3;
	moment = RD::get_singleton()->texture_create(tf, RD::TextureView());
	RD::get_singleton()->set_resource_name(moment, "DDGI Moment");

	RD::get_singleton()->texture_clear(irradiance, Color(0, 0, 0, 0), 0, 1, 0, settings.level_count);
	RD::get_singleton()->texture_clear(distance, Color(0, 0, 0, 0), 0, 1, 0, settings.level_count);
	RD::get_singleton()->texture_clear(probe_data, Color(0, 0, 0, 0), 0, 1, 0, settings.level_count * 2);
	RD::get_singleton()->texture_clear(mean, Color(0, 0, 0, 0), 0, 1, 0, settings.level_count);
	RD::get_singleton()->texture_clear(moment, Color(0, 0, 0, 0), 0, 1, 0, settings.level_count * 3);

	RD::TextureFormat ray_format;
	ray_format.texture_type = RD::TEXTURE_TYPE_2D;
	ray_format.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	ray_format.width = settings.rays_per_probe * 2;
	ray_format.height = settings.probes_per_frame;
	ray_format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT;
	rays = RD::get_singleton()->texture_create(ray_format, RD::TextureView());
	RD::get_singleton()->set_resource_name(rays, "DDGI Rays");

	Vector<uint8_t> list_data;
	list_data.resize((LIST_HEADER + settings.probes_per_frame) * sizeof(uint32_t));
	list_data.fill(0);
	probe_list_buffer = RD::get_singleton()->storage_buffer_create(list_data.size(), list_data);
	RD::get_singleton()->set_resource_name(probe_list_buffer, "DDGI Probe List");
	Vector<uint8_t> groups_data;
	groups_data.resize(2 * (1 + Math::division_round_up(uint32_t(dims.x * dims.y * dims.z) * settings.level_count, 64u)) * 4 * sizeof(uint32_t));
	groups_data.fill(0);
	schedule_groups_buffer = RD::get_singleton()->storage_buffer_create(groups_data.size(), groups_data);
	RD::get_singleton()->set_resource_name(schedule_groups_buffer, "DDGI Schedule Groups");
	Vector<uint8_t> dispatch_data;
	dispatch_data.resize(sizeof(uint32_t) * 9);
	dispatch_data.fill(0);
	dispatch_buffer = RD::get_singleton()->storage_buffer_create(dispatch_data.size(), dispatch_data, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	RD::get_singleton()->set_resource_name(dispatch_buffer, "DDGI Dispatch");
	ubo = RD::get_singleton()->uniform_buffer_create(sizeof(UBO));
	reset_ubo = RD::get_singleton()->uniform_buffer_create(sizeof(ResetUBO));
	geometry_reset_ubo = RD::get_singleton()->uniform_buffer_create(sizeof(ResetUBO));
	RD::get_singleton()->set_resource_name(ubo, "DDGI UBO");
}

LocalVector<RD::Uniform> DDGI::Volume::gather_uniforms() const {
	LocalVector<RD::Uniform> uniforms;
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, probe_data));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, irradiance));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, distance));
	return uniforms;
}

LocalVector<RD::Uniform> DDGI::Volume::gather_medium_uniforms() const {
	LocalVector<RD::Uniform> uniforms;
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, probe_data));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, distance));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, mean));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, moment));
	return uniforms;
}

void DDGI::Volume::free_data() {
	RID *owned[] = { &irradiance, &distance, &probe_data, &mean, &moment, &rays, &probe_list_buffer, &schedule_groups_buffer, &dispatch_buffer, &ubo, &reset_ubo, &geometry_reset_ubo, &debug_texture, &light_query_buffer, &light_result_buffer };
	for (RID *rid : owned) {
		if (rid->is_valid()) {
			RD::get_singleton()->free_rid(*rid);
			*rid = RID();
		}
	}
	for (uint32_t l = 0; l < MAX_LEVELS; l++) {
		level_valid[l] = false;
	}
	debug_produced_frame = UINT64_MAX;
}

void DDGI::Volume::schedule(const Vector3 &p_camera_position) {
	frame++;
	if (frame == 0) {
		frame = 1;
	}

	const Vector3i dims = settings.dims;
	for (uint32_t l = 0; l < settings.level_count; l++) {
		const double spacing = double(settings.spacing) * double(1 << l);
		const Vector3i cell(int32_t(Math::floor(double(p_camera_position.x) / spacing)), int32_t(Math::floor(double(p_camera_position.y) / spacing)), int32_t(Math::floor(double(p_camera_position.z) / spacing)));
		const Vector3i target = cell - dims / 2;
		if (level_valid[l]) {
			const Vector3i delta = target - g_min[l];
			if (Math::abs(delta.x) <= 1 && Math::abs(delta.y) <= 1 && Math::abs(delta.z) <= 1) {
				continue;
			}
		}
		g_min[l] = target;
		level_valid[l] = true;
	}
}

void DDGI::Volume::fill_ubo(UBO &r_ubo, const Vector3 &p_camera_position) const {
	memset(&r_ubo, 0, sizeof(UBO));
	const Vector3i dims = settings.dims;
	for (uint32_t l = 0; l < settings.level_count; l++) {
		const double spacing = double(settings.spacing) * double(1 << l);
		LevelData &level = r_ubo.levels[l];
		for (int k = 0; k < 3; k++) {
			level.origin[k] = float(double(g_min[l][k]) * spacing - double(p_camera_position[k]));
			level.g_min[k] = g_min[l][k];
			level.slot_offset[k] = int32_t(Math::posmod(int64_t(g_min[l][k]), int64_t(dims[k])));
		}
		level.spacing = float(spacing);
	}

	r_ubo.dims[0] = dims.x;
	r_ubo.dims[1] = dims.y;
	r_ubo.dims[2] = dims.z;
	r_ubo.level_count = settings.level_count;
	r_ubo.irradiance_texel_size[0] = 1.0f / float(dims.x * dims.y * (IRRADIANCE_SIZE + 2));
	r_ubo.irradiance_texel_size[1] = 1.0f / float(dims.z * (IRRADIANCE_SIZE + 2));
	r_ubo.distance_texel_size[0] = 1.0f / float(dims.x * dims.y * (DISTANCE_SIZE + 2));
	r_ubo.distance_texel_size[1] = 1.0f / float(dims.z * (DISTANCE_SIZE + 2));
	r_ubo.normal_bias = settings.normal_bias;
	r_ubo.view_bias = settings.view_bias;
	r_ubo.energy = settings.energy;
	r_ubo.hysteresis = settings.hysteresis;

	RandomPCG rng(frame);
	const float u1 = rng.randf();
	const float u2 = rng.randf() * Math::TAU;
	const float u3 = rng.randf() * Math::TAU;
	const Quaternion rotation(Math::sqrt(1.0f - u1) * Math::sin(u2), Math::sqrt(1.0f - u1) * Math::cos(u2), Math::sqrt(u1) * Math::sin(u3), Math::sqrt(u1) * Math::cos(u3));
	MaterialStorage::store_transform(Transform3D(Basis(rotation.normalized()), Vector3()), r_ubo.ray_rotation);

	r_ubo.rays_per_probe = MIN(settings.rays_per_probe, MAX_RAYS);
	r_ubo.frame = frame;
	r_ubo.max_distance = settings.spacing * float(1 << (settings.level_count - 1)) * float(MAX(dims.x, MAX(dims.y, dims.z)));
	r_ubo.probe_capacity = settings.probes_per_frame;
	r_ubo.change_threshold = settings.change_threshold;
	r_ubo.specular_lobe = settings.specular_lobe ? 1u : 0u;
}

void DDGI::init(SkyRD *p_sky) {
	Vector<String> modes;
	modes.push_back("\n#define MODE_BLEND_IRRADIANCE\n");
	modes.push_back("\n#define MODE_BLEND_DISTANCE\n");
	modes.push_back("\n#define MODE_PROBE_STATE\n");
	modes.push_back("\n#define MODE_SCHEDULE_COUNT\n");
	modes.push_back("\n#define MODE_SCHEDULE_PLAN\n");
	modes.push_back("\n#define MODE_SCHEDULE_SELECT\n");
	modes.push_back("\n#define MODE_SCHEDULE_SCAN\n");
	modes.push_back("\n#define MODE_SCHEDULE_APPEND\n");
	modes.push_back("\n#define MODE_SCHEDULE_FINALIZE\n");
	modes.push_back("\n#define MODE_RESET_COUNTS\n");
	shader.initialize(modes);
	shader_version = shader.version_create();

	use_octmap_array = p_sky->sky_use_octmap_array;
	trace_defines = vformat("\n#define RAY_SCENE_BLAS_STACK_SIZE %d\n#define RAY_SCENE_TLAS_STACK_SIZE %d\n", RayScene::BLAS_MAX_DEPTH, RayScene::TLAS_MAX_DEPTH) + (use_octmap_array ? "\n#define USE_RADIANCE_OCTMAP_ARRAY\n" : "") + RayScene::alpha_shader_defines();
}

void DDGI::order_pipelines() {
	if (pipelines_ordered || !shader_version.is_valid() || !is_enabled()) {
		return;
	}
	for (int i = 0; i < MODE_MAX; i++) {
		pipelines[i].create_compute_pipeline(shader.version_get_shader(shader_version, i));
	}
	pipelines_ordered = true;
}

Vector<ShaderRD::VariantDefine> DDGI::_trace_modes() {
	Vector<ShaderRD::VariantDefine> trace_modes;
	trace_modes.push_back(ShaderRD::VariantDefine(TRACE_GROUP_BASE, "\n#define MODE_PROBE_TRACE\n", true));
	trace_modes.push_back(ShaderRD::VariantDefine(TRACE_GROUP_BASE, "\n#define MODE_DEBUG_RAYS\n", true));
	trace_modes.push_back(ShaderRD::VariantDefine(TRACE_GROUP_BASE, "\n#define MODE_SURFEL_TRACE\n", true));
	trace_modes.push_back(ShaderRD::VariantDefine(TRACE_GROUP_RTGI, "\n#define MODE_RTGI\n", false));
	trace_modes.push_back(ShaderRD::VariantDefine(TRACE_GROUP_LIGHT_QUERY, "\n#define MODE_LIGHT_QUERY\n" + GiLightQuery::shader_defines() + vformat("#define GI_LIGHT_QUERY_MAX_LIGHTS %d\n", int64_t(RayScene::MAX_LIGHTS)), false));
	trace_modes.push_back(ShaderRD::VariantDefine(TRACE_GROUP_REFLECT, "\n#define MODE_REFLECT\n", false));
	return trace_modes;
}

void DDGI::_ensure_trace() {
	if (trace_shader_version.is_valid()) {
		return;
	}
	trace_shader.initialize(_trace_modes(), trace_defines);
	trace_shader_version = trace_shader.version_create();
	for (int i = 0; i < TRACE_MODE_MAX; i++) {
		if (trace_mode_lazy(i)) {
			continue;
		}
		trace_pipelines[i].create_compute_pipeline(trace_shader.version_get_shader(trace_shader_version, i));
	}
}

bool DDGI::_ensure_trace_hw() {
	if (trace_shader_hw_version.is_valid()) {
		return trace_hw_valid;
	}
	trace_shader_hw.initialize(_trace_modes(), trace_defines + "\n#define SHADER_GLSL_VERSION_460\n#extension GL_EXT_ray_query : require\n#define RAY_SCENE_HW\n" + RayScene::position_fetch_shader_defines());
	trace_shader_hw_version = trace_shader_hw.version_create();
	trace_hw_valid = trace_shader_hw.version_is_valid(trace_shader_hw_version);
	if (trace_hw_valid) {
		for (int i = 0; i < TRACE_MODE_MAX; i++) {
			if (trace_mode_lazy(i)) {
				continue;
			}
			trace_pipelines_hw[i].create_compute_pipeline(trace_shader_hw.version_get_shader(trace_shader_hw_version, i));
		}
		for (int i = 0; i < TRACE_MODE_MAX; i++) {
			trace_hw_valid = trace_hw_valid && (trace_mode_lazy(i) || trace_pipelines_hw[i].get_rid().is_valid());
		}
	}
	return trace_hw_valid;
}

bool DDGI::_trace_usable(RayScene *p_ray_scene) {
	if (!p_ray_scene->uses_hardware()) {
		_ensure_trace();
		return true;
	}
	if (_ensure_trace_hw()) {
		return true;
	}
	p_ray_scene->refuse_hardware("the hardware trace shader or its pipelines could not be made");
	return false;
}

void DDGI::free() {
	for (int i = 0; i < MODE_MAX; i++) {
		pipelines[i].free();
	}
	pipelines_ordered = false;
	if (shader_version.is_valid()) {
		shader.version_free(shader_version);
		shader_version = RID();
	}
	for (int i = 0; i < TRACE_MODE_MAX; i++) {
		trace_pipelines[i].free();
	}
	if (trace_shader_version.is_valid()) {
		trace_shader.version_free(trace_shader_version);
		trace_shader_version = RID();
	}
	for (int i = 0; i < TRACE_MODE_MAX; i++) {
		trace_pipelines_hw[i].free();
	}
	if (trace_shader_hw_version.is_valid()) {
		trace_shader_hw.version_free(trace_shader_hw_version);
		trace_shader_hw_version = RID();
		trace_hw_valid = false;
	}
	if (reflect_ubo.is_valid()) {
		RD::get_singleton()->free_rid(reflect_ubo);
		reflect_ubo = RID();
	}
}

void DDGI::update(const Ref<RenderSceneBuffersRD> &p_render_buffers, const Vector3 &p_camera_position, bool p_reset) {
	Ref<Volume> volume;
	if (p_render_buffers->has_custom_data(RB_SCOPE_DDGI)) {
		volume = p_render_buffers->get_custom_data(RB_SCOPE_DDGI);
	}
	if (!is_enabled()) {
		if (volume.is_valid()) {
			p_render_buffers->set_custom_data(RB_SCOPE_DDGI, Ref<RenderBufferCustomDataRD>());
		}
		DDGILightTracker::geometry_begin(false);
		return;
	}

	order_pipelines();

	const Settings settings = get_project_settings();
	RayScene *ray_scene = RayScene::get_singleton();
	const uint32_t alpha_generation = ray_scene ? ray_scene->get_alpha_generation() : 0;
	if (volume.is_null() || volume->ubo.is_null() || !volume->settings.same_storage(settings) || (ray_scene && volume->alpha_generation != alpha_generation) || p_reset) {
		volume.instantiate();
		volume->allocate(settings);
		volume->alpha_generation = alpha_generation;
		p_render_buffers->set_custom_data(RB_SCOPE_DDGI, volume);
	}
	volume->settings = settings;
	volume->schedule(p_camera_position);

	UBO ubo;
	volume->fill_ubo(ubo, p_camera_position);
	RD::get_singleton()->buffer_update(volume->ubo, 0, sizeof(UBO), &ubo);
}

void DDGI::_dispatch(Mode p_mode, const Ref<Volume> &p_volume, uint32_t p_x_groups, int32_t p_indirect_offset) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	RID shader_rid = shader.version_get_shader(shader_version, p_mode);

	RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_volume->ubo);
	RD::Uniform u_list(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_volume->probe_list_buffer);
	RD::Uniform u_rays(RD::UNIFORM_TYPE_IMAGE, 2, p_volume->rays);
	RD::Uniform u_irradiance(RD::UNIFORM_TYPE_IMAGE, 3, p_volume->irradiance);
	RD::Uniform u_distance(RD::UNIFORM_TYPE_IMAGE, 4, p_volume->distance);
	RD::Uniform u_probe_data(RD::UNIFORM_TYPE_IMAGE, 5, p_volume->probe_data);

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, pipelines[p_mode].get_rid());
	RID uniform_set;
	if (p_mode == MODE_SCHEDULE_FINALIZE) {
		uniform_set = uniform_set_cache->get_cache(shader_rid, 0, u_ubo, u_list, u_rays, u_irradiance, u_distance, u_probe_data, RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, p_volume->dispatch_buffer));
	} else if (p_mode == MODE_SCHEDULE_SELECT || p_mode == MODE_SCHEDULE_SCAN || p_mode == MODE_SCHEDULE_APPEND) {
		uniform_set = uniform_set_cache->get_cache(shader_rid, 0, u_ubo, u_list, u_rays, u_irradiance, u_distance, u_probe_data, RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_volume->schedule_groups_buffer));
	} else {
		uniform_set = uniform_set_cache->get_cache(shader_rid, 0, u_ubo, u_list, u_rays, u_irradiance, u_distance, u_probe_data);
	}
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set, 0);
	if (p_indirect_offset >= 0) {
		RD::get_singleton()->compute_list_dispatch_indirect(compute_list, p_volume->dispatch_buffer, p_indirect_offset);
	} else {
		RD::get_singleton()->compute_list_dispatch(compute_list, p_x_groups, 1, 1);
	}
	RD::get_singleton()->compute_list_end();
}

void DDGI::_dispatch_blend_pair(const Ref<Volume> &p_volume) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	RID irr_shader = shader.version_get_shader(shader_version, MODE_BLEND_IRRADIANCE);
	RID dist_shader = shader.version_get_shader(shader_version, MODE_BLEND_DISTANCE);

	RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_volume->ubo);
	RD::Uniform u_list(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_volume->probe_list_buffer);
	RD::Uniform u_rays(RD::UNIFORM_TYPE_IMAGE, 2, p_volume->rays);
	RD::Uniform u_irradiance(RD::UNIFORM_TYPE_IMAGE, 3, p_volume->irradiance);
	RD::Uniform u_distance(RD::UNIFORM_TYPE_IMAGE, 4, p_volume->distance);
	RD::Uniform u_probe_data(RD::UNIFORM_TYPE_IMAGE, 5, p_volume->probe_data);

	RID irr_set = uniform_set_cache->get_cache(irr_shader, 0, u_ubo, u_list, u_rays, u_irradiance, u_distance, u_probe_data, RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, p_volume->mean), RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 10, p_volume->moment));
	RID dist_set = uniform_set_cache->get_cache(dist_shader, 0, u_ubo, u_list, u_rays, u_irradiance, u_distance, u_probe_data);

	RD *rd = RD::get_singleton();
	RD::ComputeListID compute_list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(compute_list, pipelines[MODE_BLEND_IRRADIANCE].get_rid());
	rd->compute_list_bind_uniform_set(compute_list, irr_set, 0);
	rd->compute_list_dispatch_indirect(compute_list, p_volume->dispatch_buffer, BLEND_ARGS_OFFSET);
	rd->compute_list_bind_compute_pipeline(compute_list, pipelines[MODE_BLEND_DISTANCE].get_rid());
	rd->compute_list_bind_uniform_set(compute_list, dist_set, 0);
	rd->compute_list_dispatch_indirect(compute_list, p_volume->dispatch_buffer, BLEND_ARGS_OFFSET);
	rd->compute_list_end();
}

static uint32_t count_touched(const DDGI::Volume &p_volume, const LocalVector<DDGILightTracker::Box> &p_boxes, uint32_t &r_total) {
	const Vector3i dims = p_volume.settings.dims;
	const uint32_t per_level = uint32_t(dims.x) * uint32_t(dims.y) * uint32_t(dims.z);
	uint32_t touched = 0;
	r_total = 0;
	LocalVector<uint8_t> marked;
	for (uint32_t l = 0; l < p_volume.settings.level_count; l++) {
		if (!p_volume.level_valid[l]) {
			continue;
		}
		r_total += per_level;
		marked.resize(per_level);
		for (uint32_t i = 0; i < per_level; i++) {
			marked[i] = 0;
		}
		const double spacing = double(p_volume.settings.spacing) * double(1 << l);
		for (const DDGILightTracker::Box &box : p_boxes) {
			Vector3i low, high;
			for (int k = 0; k < 3; k++) {
				low[k] = MAX(0, int32_t(Math::ceil((double(box.center[k]) - double(box.half)) / spacing)) - p_volume.g_min[l][k]);
				high[k] = MIN(dims[k] - 1, int32_t(Math::floor((double(box.center[k]) + double(box.half)) / spacing)) - p_volume.g_min[l][k]);
			}
			for (int32_t z = low.z; z <= high.z; z++) {
				for (int32_t y = low.y; y <= high.y; y++) {
					for (int32_t x = low.x; x <= high.x; x++) {
						marked[uint32_t(x + dims.x * (y + dims.y * z))] = 1;
					}
				}
			}
		}
		for (uint32_t i = 0; i < per_level; i++) {
			touched += marked[i];
		}
	}
	return touched;
}

void DDGI::_reset_counts(const Ref<Volume> &p_volume, const Vector3 &p_camera_position) {
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	if (light_reset_frame != frame) {
		light_reset_frame = frame;
		DDGILightTracker::take(light_reset_boxes);
	}
	if (light_reset_boxes.is_empty()) {
		return;
	}
	ResetUBO reset = {};
	reset.count = MIN(uint32_t(light_reset_boxes.size()), RESET_BOXES);
	for (uint32_t i = 0; i < reset.count; i++) {
		const Vector3 relative = light_reset_boxes[i].center - p_camera_position;
		reset.boxes[i][0] = float(relative.x);
		reset.boxes[i][1] = float(relative.y);
		reset.boxes[i][2] = float(relative.z);
		reset.boxes[i][3] = light_reset_boxes[i].half;
	}
	RD::get_singleton()->buffer_update(p_volume->reset_ubo, 0, sizeof(ResetUBO), &reset);

	DDGILightTracker::Stats &stats = DDGILightTracker::stats();
	stats.dispatches++;
	stats.dispatched += reset.count;
	if (GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ddgi/light_change_reset_log")) {
		uint32_t total = 0;
		const uint32_t touched = count_touched(*p_volume.ptr(), light_reset_boxes, total);
		stats.touched += touched;
		stats.total_probes = total;
		stats.share_sum += total > 0 ? double(touched) / double(total) : 0.0;
	}

	_dispatch_reset(p_volume, p_volume->reset_ubo);
}

void DDGI::_dispatch_reset(const Ref<Volume> &p_volume, RID p_reset_ubo) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	RID shader_rid = shader.version_get_shader(shader_version, MODE_RESET_COUNTS);
	RID uniform_set = uniform_set_cache->get_cache(shader_rid, 0,
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_volume->ubo),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_volume->probe_list_buffer),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 2, p_volume->rays),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 3, p_volume->irradiance),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 4, p_volume->distance),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 5, p_volume->probe_data),
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 8, p_reset_ubo));

	const Vector3i dims = p_volume->settings.dims;
	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, pipelines[MODE_RESET_COUNTS].get_rid());
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set, 0);
	RD::get_singleton()->compute_list_dispatch(compute_list, uint32_t(dims.x * dims.y), uint32_t(dims.z), p_volume->settings.level_count);
	RD::get_singleton()->compute_list_end();
}

void DDGI::_reset_geometry(const Ref<Volume> &p_volume, const Vector3 &p_camera_position) {
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	if (geometry_frame != frame) {
		geometry_frame = frame;
		geometry_boxes.clear();
		geometry_overflow = DDGILightTracker::take_geometry(geometry_boxes);
	}
	if (geometry_boxes.is_empty() && !geometry_overflow) {
		return;
	}
	const Settings &settings = p_volume->settings;
	ResetUBO reset = {};
	if (geometry_overflow) {
		reset.count = 1;
		reset.boxes[1][0] = 1e30f;
		reset.boxes[1][1] = 1e30f;
		reset.boxes[1][2] = 1e30f;
	} else {
		const real_t coarse = real_t(settings.spacing) * real_t(1 << (settings.level_count - 1));
		const Vector3 half = Vector3(settings.dims) * 0.5 * coarse;
		const Vector3 low = p_camera_position - half;
		const Vector3 high = p_camera_position + half;
		LocalVector<AABB> &boxes = geometry_clipped_boxes_scratch;
		boxes.clear();
		for (const AABB &box : geometry_boxes) {
			const Vector3 a = box.position.max(low);
			const Vector3 b = (box.position + box.size).min(high);
			if (a.x <= b.x && a.y <= b.y && a.z <= b.z) {
				boxes.push_back(AABB(a, b - a));
			}
		}
		if (boxes.is_empty()) {
			return;
		}
		real_t distance = real_t(settings.spacing);
		GIEpochs::merge_boxes(boxes, distance);
		for (uint32_t pass = 0; boxes.size() > GEOMETRY_BOXES && pass < 24; pass++) {
			distance *= 2.0;
			GIEpochs::merge_boxes(boxes, distance);
		}
		if (boxes.size() > GEOMETRY_BOXES) {
			for (uint32_t i = 1; i < boxes.size(); i++) {
				boxes[0] = boxes[0].merge(boxes[i]);
			}
			boxes.resize(1);
		}
		reset.count = boxes.size();
		for (uint32_t i = 0; i < reset.count; i++) {
			const Vector3 relative = boxes[i].get_center() - p_camera_position;
			const Vector3 extent = boxes[i].size * 0.5;
			for (int k = 0; k < 3; k++) {
				reset.boxes[i * 2][k] = float(relative[k]);
				reset.boxes[i * 2 + 1][k] = float(extent[k]);
			}
		}
	}
	reset.pad[0] = 1u;
	const float margin = settings.geometry_change_margin;
	memcpy(&reset.pad[1], &margin, sizeof(float));
	RD::get_singleton()->buffer_update(p_volume->geometry_reset_ubo, 0, sizeof(ResetUBO), &reset);
	_dispatch_reset(p_volume, p_volume->geometry_reset_ubo);
}

void DDGI::_trace(TraceMode p_mode, const Ref<Volume> &p_volume, RID p_output, const TracePushConstant &p_push_constant, uint32_t p_x_groups, uint32_t p_y_groups, RID p_indirect_buffer, uint32_t p_indirect_offset, const LocalVector<RD::Uniform> *p_surfel_uniforms, RID p_sky_texture) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	RayScene *ray_scene = RayScene::get_singleton();
	const bool hardware = ray_scene->uses_hardware();
	RID shader_rid = hardware ? trace_shader_hw.version_get_shader(trace_shader_hw_version, p_mode) : trace_shader.version_get_shader(trace_shader_version, p_mode);

	RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_volume->ubo);
	RD::Uniform u_list(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_volume->probe_list_buffer);
	RD::Uniform u_output(RD::UNIFORM_TYPE_IMAGE, 2, p_output);
	RD::Uniform u_probe_data(RD::UNIFORM_TYPE_TEXTURE, 3, p_volume->probe_data);
	RD::Uniform u_irradiance(RD::UNIFORM_TYPE_TEXTURE, 4, p_volume->irradiance);
	RD::Uniform u_distance(RD::UNIFORM_TYPE_TEXTURE, 5, p_volume->distance);
	RD::Uniform u_linear(RD::UNIFORM_TYPE_SAMPLER, 6, material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED));

	LocalVector<RD::Uniform> &scene_uniforms = trace_scene_uniforms_scratch;
	scene_uniforms.clear();
	ray_scene->append_uniforms(scene_uniforms);

	RID sky_texture = p_sky_texture.is_valid() ? p_sky_texture : p_volume->sky_texture;
	if (sky_texture.is_null()) {
		sky_texture = texture_storage->texture_rd_get_default(use_octmap_array ? TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE : TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	}
	RD::Uniform u_sky(RD::UNIFORM_TYPE_TEXTURE, 0, sky_texture);
	RD::Uniform u_sky_sampler(RD::UNIFORM_TYPE_SAMPLER, 1, material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED));

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, (hardware ? trace_pipelines_hw : trace_pipelines)[p_mode].get_rid());
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader_rid, 0, u_ubo, u_list, u_output, u_probe_data, u_irradiance, u_distance, u_linear), 0);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache_vec(shader_rid, 1, scene_uniforms), 1);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader_rid, 2, u_sky, u_sky_sampler), 2);
	if (p_surfel_uniforms) {
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache_vec(shader_rid, 3, *p_surfel_uniforms), 3);
	}
	RD::get_singleton()->compute_list_set_push_constant(compute_list, &p_push_constant, sizeof(TracePushConstant));
	if (p_indirect_buffer.is_valid()) {
		RD::get_singleton()->compute_list_dispatch_indirect(compute_list, p_indirect_buffer, p_indirect_offset);
	} else {
		RD::get_singleton()->compute_list_dispatch(compute_list, p_x_groups, p_y_groups, 1);
	}
	RD::get_singleton()->compute_list_end();
}

void DDGI::_fill_sky(TracePushConstant &r_push_constant, RID &r_sky_texture, RID p_environment, SkyRD::Sky *p_sky, RID p_camera_attributes, bool p_force_sky) const {
	const float exposure = p_camera_attributes.is_valid() ? RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_camera_attributes) : 1.0f;
	r_push_constant.emission_exposure = exposure;
	r_sky_texture = RID();
	GardenEnvSnapshot env;
	if (!garden_query_env_snapshot(p_environment, env)) {
		return;
	}

	const RSE::EnvironmentBG background = env.background;
	if (!p_force_sky && (background == RSE::ENV_BG_CLEAR_COLOR || background == RSE::ENV_BG_COLOR)) {
		const Color color = background == RSE::ENV_BG_CLEAR_COLOR ? RSG::texture_storage->get_default_clear_color().srgb_to_linear() : env.bg_color.srgb_to_linear();
		const bool black_bg = color.r <= 0.0f && color.g <= 0.0f && color.b <= 0.0f;
		if (background == RSE::ENV_BG_COLOR && black_bg && p_sky && p_sky->radiance.is_valid()) {
			float sky_energy = 1.0f;
			if (env.physical_light_units) {
				sky_energy = exposure * env.bg_intensity / MAX(1e-6f, env.sky_baked_exposure);
			} else if (p_camera_attributes.is_valid()) {
				sky_energy = exposure * env.bg_intensity / MAX(0.001f, env.sky_baked_exposure);
			}
			r_sky_texture = p_sky->radiance;
			r_push_constant.sky_flags = SKY_FLAGS_PORTAL_SKY;
			r_push_constant.sky_energy = sky_energy * env.bg_energy_multiplier;
			r_push_constant.sky_border_size[0] = p_sky->uv_border_size;
			r_push_constant.sky_border_size[1] = 1.0f - p_sky->uv_border_size * 2.0f;
			const Quaternion orientation = env.sky_orientation.get_quaternion().inverse();
			r_push_constant.sky_color_or_orientation[0] = orientation.x;
			r_push_constant.sky_color_or_orientation[1] = orientation.y;
			r_push_constant.sky_color_or_orientation[2] = orientation.z;
			r_push_constant.sky_flags |= orientation.w < 0.0f ? 0 : SKY_FLAGS_ORIENTATION_SIGN;
		} else {
			r_push_constant.sky_flags = SKY_FLAGS_MODE_COLOR;
			r_push_constant.sky_color_or_orientation[0] = color.r;
			r_push_constant.sky_color_or_orientation[1] = color.g;
			r_push_constant.sky_color_or_orientation[2] = color.b;
			r_push_constant.sky_energy = env.bg_energy_multiplier * env.bg_intensity * exposure;
		}
	} else if ((background == RSE::ENV_BG_SKY || p_force_sky) && p_sky && p_sky->radiance.is_valid()) {
		float sky_energy = 1.0f;
		if (env.physical_light_units) {
			sky_energy = exposure * env.bg_intensity / MAX(1e-6f, env.sky_baked_exposure);
		} else if (p_camera_attributes.is_valid()) {
			sky_energy = exposure * env.bg_intensity / MAX(0.001f, env.sky_baked_exposure);
		}
		r_sky_texture = p_sky->radiance;
		r_push_constant.sky_flags = SKY_FLAGS_MODE_SKY;
		r_push_constant.sky_energy = sky_energy * env.bg_energy_multiplier;
		r_push_constant.sky_border_size[0] = p_sky->uv_border_size;
		r_push_constant.sky_border_size[1] = 1.0f - p_sky->uv_border_size * 2.0f;
		const Quaternion orientation = env.sky_orientation.get_quaternion().inverse();
		r_push_constant.sky_color_or_orientation[0] = orientation.x;
		r_push_constant.sky_color_or_orientation[1] = orientation.y;
		r_push_constant.sky_color_or_orientation[2] = orientation.z;
		r_push_constant.sky_flags |= orientation.w < 0.0f ? 0 : SKY_FLAGS_ORIENTATION_SIGN;
	}
}

bool DDGI::trace_surfels(const Ref<Volume> &p_volume, const LocalVector<RD::Uniform> &p_surfel_uniforms, RID p_indirect_buffer, uint32_t p_indirect_offset) {
	RayScene *ray_scene = RayScene::get_singleton();
	if (!ray_scene || !ray_scene->is_ready() || !_trace_usable(ray_scene)) {
		return false;
	}
	const bool hardware = ray_scene->uses_hardware();
	PipelineDeferredRD &surfel_pipeline = hardware ? trace_pipelines_hw[TRACE_MODE_SURFELS] : trace_pipelines[TRACE_MODE_SURFELS];
	if (!surfel_pipeline.get_rid().is_valid()) {
		if (hardware) {
			ray_scene->refuse_hardware("the hardware surfel trace pipeline could not be made");
		}
		return false;
	}
	RD::get_singleton()->draw_command_begin_label("Surfel Trace");
	_trace(TRACE_MODE_SURFELS, p_volume, p_volume->rays, p_volume->trace_constant, 0, 0, p_indirect_buffer, p_indirect_offset, &p_surfel_uniforms);
	RD::get_singleton()->draw_command_end_label();
	return true;
}

bool DDGI::trace_rtgi(const Ref<Volume> &p_volume, RID p_output, const LocalVector<RD::Uniform> &p_uniforms, uint32_t p_x_groups, uint32_t p_y_groups) {
	RayScene *ray_scene = RayScene::get_singleton();
	if (p_volume.is_null() || !ray_scene || !ray_scene->is_ready() || p_output.is_null() || !_trace_usable(ray_scene)) {
		return false;
	}
	const bool hardware = ray_scene->uses_hardware();
	DdgiTraceShaderRD &rtgi_shader = hardware ? trace_shader_hw : trace_shader;
	PipelineDeferredRD &rtgi_pipeline = hardware ? trace_pipelines_hw[TRACE_MODE_RTGI] : trace_pipelines[TRACE_MODE_RTGI];
	if (!rtgi_shader.is_group_enabled(TRACE_GROUP_RTGI)) {
		rtgi_shader.enable_group(TRACE_GROUP_RTGI);
		RID rtgi_shader_rid = rtgi_shader.version_get_shader(hardware ? trace_shader_hw_version : trace_shader_version, TRACE_MODE_RTGI);
		if (rtgi_shader_rid.is_valid()) {
			rtgi_pipeline.create_compute_pipeline(rtgi_shader_rid);
		}
	}
	if (!rtgi_pipeline.get_rid().is_valid()) {
		if (hardware) {
			ray_scene->refuse_hardware("the hardware RTGI trace pipeline could not be made");
		}
		return false;
	}
	_trace(TRACE_MODE_RTGI, p_volume, p_output, p_volume->trace_constant, p_x_groups, p_y_groups, RID(), 0, &p_uniforms);
	return true;
}

void DDGI::_fill_light_query_ambient(GiLightQuery::QueryHeader &r_header, RID p_environment, RID p_camera_attributes) const {
	GardenEnvSnapshot env;
	if (!garden_query_env_snapshot(p_environment, env)) {
		return;
	}
	const RSE::EnvironmentBG background = env.background;
	const RSE::EnvironmentAmbientSource source = env.ambient_source;
	const float exposure = p_camera_attributes.is_valid() ? RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_camera_attributes) : 1.0f;
	Color color;
	if (source == RSE::ENV_AMBIENT_SOURCE_BG && (background == RSE::ENV_BG_CLEAR_COLOR || background == RSE::ENV_BG_COLOR)) {
		const Color background_color = background == RSE::ENV_BG_CLEAR_COLOR ? RSG::texture_storage->get_default_clear_color() : env.bg_color;
		color = background_color.srgb_to_linear() * (env.bg_energy_multiplier * env.bg_intensity * exposure);
	} else {
		const bool use_sky = (source == RSE::ENV_AMBIENT_SOURCE_BG && background == RSE::ENV_BG_SKY) || source == RSE::ENV_AMBIENT_SOURCE_SKY;
		if (!use_sky && source != RSE::ENV_AMBIENT_SOURCE_COLOR) {
			return;
		}
		color = env.ambient_light.srgb_to_linear() * (env.ambient_light_energy * exposure);
		r_header.ambient_sky_mix = use_sky ? env.ambient_sky_contribution : 0.0f;
	}
	r_header.ambient_color[0] = color.r;
	r_header.ambient_color[1] = color.g;
	r_header.ambient_color[2] = color.b;
}

bool DDGI::_light_query_pipeline_ready(bool p_hardware) {
	DdgiTraceShaderRD &query_shader = p_hardware ? trace_shader_hw : trace_shader;
	const RID query_version = p_hardware ? trace_shader_hw_version : trace_shader_version;
	PipelineDeferredRD &query_pipeline = p_hardware ? trace_pipelines_hw[TRACE_MODE_LIGHT_QUERY] : trace_pipelines[TRACE_MODE_LIGHT_QUERY];
	if (!query_shader.is_group_enabled(TRACE_GROUP_LIGHT_QUERY)) {
		query_shader.enable_group(TRACE_GROUP_LIGHT_QUERY);
		const RID query_shader_rid = query_shader.version_get_shader(query_version, TRACE_MODE_LIGHT_QUERY);
		if (query_shader_rid.is_valid()) {
			query_pipeline.create_compute_pipeline(query_shader_rid);
		}
	}
	if (!query_pipeline.get_rid().is_valid()) {
		WARN_PRINT_ONCE("The GI light query pipeline could not be made; light queries return nothing.");
		return false;
	}
	return true;
}

bool DDGI::trace_light_queries(const Ref<Volume> &p_volume, RID p_render_target, RID p_environment, SkyRD::Sky *p_sky, RID p_camera_attributes, uint32_t p_flags) {
	RayScene *ray_scene = RayScene::get_singleton();
	if (p_volume.is_null() || p_volume->ubo.is_null() || !ray_scene || !ray_scene->is_ready()) {
		return false;
	}
	const uint32_t frame = uint32_t(RSG::rasterizer->get_frame_number());
	RID viewport;
	uint64_t generation = 0;
	LocalVector<GiLightQuery::Query> queries;
	if (!GiLightQuery::get_singleton()->take_requests(p_render_target, frame, viewport, generation, queries) || queries.is_empty()) {
		return false;
	}
	if (!_trace_usable(ray_scene) || !_light_query_pipeline_ready(ray_scene->uses_hardware())) {
		GiLightQuery::get_singleton()->skip(viewport, frame);
		return false;
	}
	const bool hardware = ray_scene->uses_hardware();

	if (p_volume->light_query_buffer.is_null()) {
		p_volume->light_query_buffer = RD::get_singleton()->storage_buffer_create(uint32_t(sizeof(GiLightQuery::QueryHeader) + GiLightQuery::MAX_QUERIES * sizeof(GiLightQuery::Query)));
		RD::get_singleton()->set_resource_name(p_volume->light_query_buffer, "GI Light Queries");
		p_volume->light_result_buffer = RD::get_singleton()->storage_buffer_create(uint32_t(GiLightQuery::MAX_QUERIES * sizeof(GiLightQuery::Result)));
		RD::get_singleton()->set_resource_name(p_volume->light_result_buffer, "GI Light Query Results");
	}

	const uint32_t count = MIN(queries.size(), GiLightQuery::MAX_QUERIES);
	GiLightQuery::QueryHeader header = {};
	_fill_light_query_ambient(header, p_environment, p_camera_attributes);
	header.count = count;
	header.frame = frame;
	header.sun_mask = ray_scene->get_cloud_mapped_mask();
	header.flags = p_flags | (ray_scene->is_light_list_trimmed() ? uint32_t(GiLightQuery::FLAG_TRIMMED) : 0u) | (hardware ? uint32_t(GiLightQuery::FLAG_HARDWARE_RAYS) : 0u);

	const Vector3 anchor = ray_scene->get_anchor();
	LocalVector<uint8_t> data;
	data.resize(uint32_t(sizeof(GiLightQuery::QueryHeader) + count * sizeof(GiLightQuery::Query)));
	memcpy(data.ptr(), &header, sizeof(GiLightQuery::QueryHeader));
	for (uint32_t i = 0; i < count; i++) {
		GiLightQuery::Query query = queries[i];
		for (int k = 0; k < 3; k++) {
			query.position[k] = float(double(query.position[k]) - double(anchor[k]));
		}
		const uint32_t offset = uint32_t(sizeof(GiLightQuery::QueryHeader) + i * sizeof(GiLightQuery::Query));
		memcpy(&data[offset], &query, sizeof(GiLightQuery::Query));
	}
	RD::get_singleton()->buffer_update(p_volume->light_query_buffer, 0, data.size(), data.ptr());

	LocalVector<RD::Uniform> uniforms;
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_volume->light_query_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_volume->light_result_buffer));
	RD::get_singleton()->draw_command_begin_label("GI Light Query");
	TracePushConstant push_constant = p_volume->trace_constant;
	RID sky_texture;
	_fill_sky(push_constant, sky_texture, p_environment, p_sky, p_camera_attributes, true);
	_trace(TRACE_MODE_LIGHT_QUERY, p_volume, p_volume->rays, push_constant, count, 1, RID(), 0, &uniforms, sky_texture);
	RD::get_singleton()->draw_command_end_label();

	const uint64_t dispatch_usec = OS::get_singleton()->get_ticks_usec();
	RD::get_singleton()->buffer_get_data_async(p_volume->light_result_buffer, callable_mp_static(&light_query_landed).bind(viewport, generation, dispatch_usec), 0, uint32_t(count * sizeof(GiLightQuery::Result)));
	return true;
}

bool DDGI::trace_reflect(const Ref<Volume> &p_volume, const ReflectInputs &p_inputs) {
	RayScene *ray_scene = RayScene::get_singleton();
	if (p_volume.is_null() || p_volume->ubo.is_null() || !ray_scene || !ray_scene->is_ready()) {
		return false;
	}
	if (p_inputs.scene_ubo.is_null() || p_inputs.hiz.is_null() || p_inputs.normal_roughness.is_null() || p_inputs.ray_radiance.is_null() || p_inputs.ray_hit.is_null() || p_inputs.trace_size.x <= 0 || p_inputs.trace_size.y <= 0 || p_inputs.rays == 0) {
		return false;
	}
	if (!_trace_usable(ray_scene)) {
		return false;
	}
	const bool hardware = ray_scene->uses_hardware();
	DdgiTraceShaderRD &reflect_shader = hardware ? trace_shader_hw : trace_shader;
	PipelineDeferredRD &reflect_pipeline = hardware ? trace_pipelines_hw[TRACE_MODE_REFLECT] : trace_pipelines[TRACE_MODE_REFLECT];
	if (!reflect_shader.is_group_enabled(TRACE_GROUP_REFLECT)) {
		reflect_shader.enable_group(TRACE_GROUP_REFLECT);
		RID reflect_shader_rid = reflect_shader.version_get_shader(hardware ? trace_shader_hw_version : trace_shader_version, TRACE_MODE_REFLECT);
		if (reflect_shader_rid.is_valid()) {
			reflect_pipeline.create_compute_pipeline(reflect_shader_rid);
		}
	}
	if (!reflect_pipeline.get_rid().is_valid()) {
		if (hardware) {
			ray_scene->refuse_hardware("the hardware SSR fallback trace pipeline could not be made");
		}
		WARN_PRINT_ONCE("The SSR fallback trace pipeline could not be made; SSR misses are not filled.");
		return false;
	}

	ReflectUBO ubo = {};
	MaterialStorage::store_transform(p_inputs.camera_transform, ubo.cam_transform);
	ubo.trace_size[0] = p_inputs.trace_size.x;
	ubo.trace_size[1] = p_inputs.trace_size.y;
	ubo.rays = int32_t(p_inputs.rays);
	ubo.frame = p_inputs.frame;
	ubo.roughness_limit = p_inputs.roughness_limit;
	ubo.max_distance = p_inputs.max_distance;
	ubo.max_radiance = p_inputs.max_radiance;
	ubo.view_index = p_inputs.view_index;
	ubo.flags = p_inputs.force ? uint32_t(REFLECT_FLAG_FORCE) : 0u;
	if (reflect_ubo.is_null()) {
		reflect_ubo = RD::get_singleton()->uniform_buffer_create(sizeof(ReflectUBO));
		RD::get_singleton()->set_resource_name(reflect_ubo, "DDGI Reflect UBO");
	}
	RD::get_singleton()->buffer_update(reflect_ubo, 0, sizeof(ReflectUBO), &ubo);

	LocalVector<RD::Uniform> &uniforms = reflect_uniforms_scratch;
	uniforms.clear();
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, reflect_ubo));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, p_inputs.scene_ubo));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_inputs.hiz));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_inputs.normal_roughness));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 4, p_inputs.ray_hit));
	const uint32_t ray_width = uint32_t(p_inputs.trace_size.x) * p_inputs.rays;
	_trace(TRACE_MODE_REFLECT, p_volume, p_inputs.ray_radiance, p_volume->trace_constant, Math::division_round_up(ray_width, 8u), Math::division_round_up(uint32_t(p_inputs.trace_size.y), 8u), RID(), 0, &uniforms);
	return true;
}

void DDGI::process(const Ref<Volume> &p_volume, RID p_environment, SkyRD::Sky *p_sky, RID p_camera_attributes, const Projection &p_projection, const Transform3D &p_camera_transform, const Size2i &p_screen_size, uint64_t p_source) {
	p_volume->debug_produced_frame = UINT64_MAX;
	RayScene *ray_scene = RayScene::get_singleton();
	DDGILightTracker::geometry_begin(ray_scene && p_volume->settings.geometry_change_reset, p_volume->settings.geometry_change_min_size);
	if (p_volume->settings.geometry_change_reset && p_source != 0) {
		DDGILightTracker::geometry_claim(p_source, RSG::rasterizer->get_frame_number());
	}
	if (!ray_scene || !ray_scene->is_ready() || !_trace_usable(ray_scene)) {
		return;
	}

	TracePushConstant push_constant = {};
	_fill_sky(push_constant, p_volume->sky_texture, p_environment, p_sky, p_camera_attributes);
	push_constant.bounce_energy = p_volume->settings.bounce_energy;

	const Vector3i dims = p_volume->settings.dims;
	const uint32_t probe_groups = Math::division_round_up(uint32_t(dims.x * dims.y * dims.z) * p_volume->settings.level_count, 64u);
	RD::get_singleton()->draw_command_begin_label("DDGI Update");
	if (p_volume->settings.light_change_reset) {
		_reset_counts(p_volume, p_camera_transform.origin);
		if (GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ddgi/light_change_reset_log") && p_volume->frame % 100 == 0) {
			DDGILightTracker::Stats &stats = DDGILightTracker::stats();
			const double total = double(MAX(stats.total_probes, 1u));
			const double per_dispatch = stats.dispatches > 0 ? stats.share_sum / double(stats.dispatches) : 0.0;
			print_line(vformat("DDGI_RESET frame %d fired %d dispatched %d pending %d dispatches %d touched %d share_total %.5f share_per_dispatch %.5f", int64_t(p_volume->frame), int64_t(stats.fired), int64_t(stats.dispatched), int64_t(DDGILightTracker::pending_count()), int64_t(stats.dispatches), int64_t(stats.touched), double(stats.touched) / total, per_dispatch));
			stats = DDGILightTracker::Stats();
		}
	}
	if (p_volume->settings.geometry_change_reset) {
		_reset_geometry(p_volume, p_camera_transform.origin);
	}
	RENDER_TIMESTAMP("DDGI Schedule");
	_dispatch(MODE_SCHEDULE_COUNT, p_volume, probe_groups);
	_dispatch(MODE_SCHEDULE_PLAN, p_volume, 1);
	_dispatch(MODE_SCHEDULE_SELECT, p_volume, probe_groups);
	_dispatch(MODE_SCHEDULE_SCAN, p_volume, 1);
	_dispatch(MODE_SCHEDULE_APPEND, p_volume, probe_groups);
	_dispatch(MODE_SCHEDULE_FINALIZE, p_volume, 1);
	RENDER_TIMESTAMP("DDGI Trace");
	p_volume->trace_constant = push_constant;
	_trace(TRACE_MODE_PROBES, p_volume, p_volume->rays, push_constant, 0, 0, p_volume->dispatch_buffer, TRACE_ARGS_OFFSET);
	RENDER_TIMESTAMP("DDGI Blend");
	_dispatch_blend_pair(p_volume);
	_dispatch(MODE_PROBE_STATE, p_volume, 0, STATE_ARGS_OFFSET);
	RD::get_singleton()->draw_command_end_label();

	if (p_volume->settings.debug_view == DEBUG_VIEW_DISABLED) {
		if (p_volume->debug_texture.is_valid()) {
			RD::get_singleton()->free_rid(p_volume->debug_texture);
			p_volume->debug_texture = RID();
		}
		return;
	}
	if (p_volume->debug_texture.is_null() || p_volume->debug_size != p_screen_size) {
		if (p_volume->debug_texture.is_valid()) {
			RD::get_singleton()->free_rid(p_volume->debug_texture);
		}
		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		tf.width = p_screen_size.x;
		tf.height = p_screen_size.y;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
		p_volume->debug_texture = RD::get_singleton()->texture_create(tf, RD::TextureView());
		RD::get_singleton()->set_resource_name(p_volume->debug_texture, "DDGI Debug");
		p_volume->debug_size = p_screen_size;
	}
	push_constant.debug_mode = p_volume->settings.debug_view;
	push_constant.screen_size[0] = p_screen_size.x;
	push_constant.screen_size[1] = p_screen_size.y;
	const Projection view_projection = p_projection * Projection(Transform3D(p_camera_transform.basis, Vector3()).affine_inverse());
	MaterialStorage::store_camera(view_projection.inverse(), push_constant.debug_inv_view_projection);
	RD::get_singleton()->draw_command_begin_label("DDGI Debug");
	_trace(TRACE_MODE_DEBUG, p_volume, p_volume->debug_texture, push_constant, Math::division_round_up(uint32_t(p_screen_size.x), 8u), Math::division_round_up(uint32_t(p_screen_size.y), 8u));
	RD::get_singleton()->draw_command_end_label();
	p_volume->debug_produced_frame = RSG::rasterizer->get_frame_number();
}
