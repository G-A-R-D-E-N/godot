/**************************************************************************/
/*  direct_shadows.cpp                                                    */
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

#include "direct_shadows.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"
#include "servers/rendering/storage/utilities.h"

#include "modules/modules_enabled.gen.h"

#include <cstring>

#ifdef MODULE_GARDENCORE_ENABLED
#include "GardenCore/rendering/gi_stack/ray_scene.h"
#endif

using namespace RendererRD;

String DirectShadows::_get_dump_request() {
	static SpinLock lock;
	static uint32_t cached_version = 0;
	static bool non_empty = false;
	const uint32_t version = ProjectSettings::get_singleton()->get_version();
	lock.lock();
	if (cached_version != version) {
		const String value = GLOBAL_GET("rendering/global_illumination/direct/dump_request");
		non_empty = !value.is_empty();
		cached_version = version;
		lock.unlock();
		return value;
	}
	const bool active = non_empty;
	lock.unlock();
	return active ? String(GLOBAL_GET("rendering/global_illumination/direct/dump_request")) : String();
}

DirectShadows::Settings DirectShadows::get_project_settings() {
	static_assert(std::is_trivially_destructible<Settings>::value, "DirectShadows::Settings must stay trivially destructible.");
	static SpinLock lock;
	static uint32_t cached_version = 0;
	static Settings cached_settings;
	const uint32_t version = ProjectSettings::get_singleton()->get_version();
	lock.lock();
	if (cached_version != version) {
		Settings settings;
		settings.entries = CLAMP(int(GLOBAL_GET("rendering/global_illumination/direct/entries")), 2, 8);
		settings.rays = CLAMP(int(GLOBAL_GET("rendering/global_illumination/direct/rays_per_pixel")), 1, 2);
		settings.reference = GLOBAL_GET("rendering/global_illumination/direct/reference");
		settings.debug_view = MAX(int(GLOBAL_GET("rendering/global_illumination/direct/debug_view")), 0);
		settings.filter = GLOBAL_GET("rendering/global_illumination/direct/filter");
		settings.force_one = GLOBAL_GET("rendering/global_illumination/direct/force_factor_one");
		settings.cold_frames = CLAMP(int(GLOBAL_GET("rendering/global_illumination/direct/debug_cold_frames")), 0, 64);
		settings.history_cap = MAX(int(GLOBAL_GET("rendering/global_illumination/direct/history_cap")), 0);
		settings.dynamic_history_cap = MAX(int(GLOBAL_GET("rendering/global_illumination/direct/dynamic_history_cap")), 1);
		settings.clamp_sigmas = GLOBAL_GET("rendering/global_illumination/direct/clamp_sigmas");
		settings.kernel_scale = GLOBAL_GET("rendering/global_illumination/direct/filter_kernel_scale");
		settings.range_sigmas = GLOBAL_GET("rendering/global_illumination/direct/filter_range_sigmas");
		settings.quarter = int(GLOBAL_GET("rendering/global_illumination/direct/trace_resolution")) == 1;
		settings.block_resolve = GLOBAL_GET("rendering/global_illumination/direct/block_resolve");
		settings.half_resampled = int(GLOBAL_GET("rendering/global_illumination/direct/trace_resolution_resampled")) == 1;
		settings.half_miss_unshadowed = int(GLOBAL_GET("rendering/global_illumination/direct/half_res_miss")) == 1;
		settings.half_donor_plane = GLOBAL_GET("rendering/global_illumination/direct/half_res_donor_plane");
		settings.second_pass = GLOBAL_GET("rendering/global_illumination/direct/filter_second_pass");
		settings.emitter_shorten = GLOBAL_GET("rendering/global_illumination/direct/emitter_ray_shorten");
		settings.emitter_skip_instance = int(GLOBAL_GET("rendering/global_illumination/direct/emitter_skip_instance"));
		cached_settings = settings;
		cached_version = version;
	}
	const Settings settings = cached_settings;
	lock.unlock();
	static bool direct_settings_printed = false;
	if (!direct_settings_printed) {
		direct_settings_printed = true;
		print_line(vformat("DIRECT_SHADOWS settings: force_factor_one %s half_resampled %s entries %d quarter %s bias %.4f emitter_skip %d alpha_test %s", settings.force_one ? "true" : "false", settings.half_resampled ? "true" : "false", int(settings.entries), settings.quarter ? "true" : "false", settings.emitter_shorten + float(GLOBAL_GET("rendering/global_illumination/direct/ray_bias")), int(settings.emitter_skip_instance), GLOBAL_GET("rendering/global_illumination/ray_scene/alpha_test") ? "true" : "false"));
	}
	return settings;
}

static constexpr char HW_DEFINES[] = "\n#define SHADER_GLSL_VERSION_460\n#extension GL_EXT_ray_query : require\n#define RAY_SCENE_HW\n";

static Vector<String> quarter_trace_modes(bool p_external) {
	Vector<String> modes;
	modes.push_back(p_external ? "\n#define TRACE_QUARTER\n#define QUARTER\n#define EXTERNAL_ENTRIES\n" : "\n#define TRACE_QUARTER\n#define QUARTER\n");
	return modes;
}

static RID unused_storage_texture(RD::DataFormat p_format, const String &p_name) {
	RD::TextureFormat format;
	format.format = p_format;
	format.width = 1;
	format.height = 1;
	format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT;
	const RID texture = RD::get_singleton()->texture_create(format, RD::TextureView());
	RD::get_singleton()->set_resource_name(texture, p_name);
	return texture;
}

Vector<String> DirectShadows::_trace_modes() {
	Vector<String> modes;
	modes.push_back("\n");
	modes.push_back("\n#define PRECISE_HISTORY\n");
	modes.push_back("\n#define EXTERNAL_ENTRIES\n");
	modes.push_back("\n#define PRECISE_HISTORY\n#define EXTERNAL_ENTRIES\n");
	return modes;
}

DirectShadows::DirectShadows() {
#ifdef MODULE_GARDENCORE_ENABLED
	defines = vformat("\n#define RAY_SCENE_BLAS_STACK_SIZE %d\n#define RAY_SCENE_TLAS_STACK_SIZE %d\n", RayScene::BLAS_MAX_DEPTH, RayScene::TLAS_MAX_DEPTH) + RayScene::alpha_shader_defines();
#else
	defines = "\n#define RAY_SCENE_BLAS_STACK_SIZE 64\n#define RAY_SCENE_TLAS_STACK_SIZE 64\n";
#endif
	params_buffer = RD::get_singleton()->uniform_buffer_create(sizeof(Params));
	counter_buffer = RD::get_singleton()->storage_buffer_create(COUNTER_BYTES);
	emitter_hit_hist = RD::get_singleton()->storage_buffer_create((EMITTER_HIT_INSTANCES + 1) * 16 * uint32_t(sizeof(uint32_t)));
	_reset_emitter_hit_hist();
	RD::TextureFormat format;
	format.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	format.width = 1;
	format.height = 1;
	format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT;
	debug_unused = RD::get_singleton()->texture_create(format, RD::TextureView());
	RD::get_singleton()->set_resource_name(debug_unused, "Direct Shadows Unused Debug");
	RD::TextureFormat record_format;
	record_format.format = RD::DATA_FORMAT_R32G32_UINT;
	record_format.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
	record_format.width = 1;
	record_format.height = 1;
	record_format.array_layers = 1;
	record_format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;
	Vector<uint8_t> zero;
	zero.resize_initialized(8);
	resampled_dummy = RD::get_singleton()->texture_create(record_format, RD::TextureView(), Vector<Vector<uint8_t>>{ zero });
	RD::get_singleton()->set_resource_name(resampled_dummy, "Direct Resampled Dummy");
	lamp_buffer_capacity = 4096;
	lamp_buffer = RD::get_singleton()->storage_buffer_create(lamp_buffer_capacity);
	RD::get_singleton()->set_resource_name(lamp_buffer, "Direct Shadows Lamps");
	lamp_dummy = RD::get_singleton()->storage_buffer_create(sizeof(DirectLightTable::GpuSlot));
	RD::get_singleton()->set_resource_name(lamp_dummy, "Direct Shadows Lamps Dummy");
	emitter_dummy = RD::get_singleton()->storage_buffer_create(8 * sizeof(float));
	RD::get_singleton()->set_resource_name(emitter_dummy, "Direct Shadows Emitter Samples Dummy");
	tier_unused = unused_storage_texture(RD::DATA_FORMAT_R8_UINT, "Direct Shadows Unused Tier");
	depth_unused = unused_storage_texture(RD::DATA_FORMAT_R32_SFLOAT, "Direct Shadows Unused Depth");
	normal_unused = unused_storage_texture(RD::DATA_FORMAT_R32_UINT, "Direct Shadows Unused Normal");
}

void DirectShadows::_ensure_shaders() {
	if (filter_shader_version.is_valid()) {
		return;
	}
	Vector<String> filter_modes;
	filter_modes.push_back("\n#define MODE_CLAMP\n");
	filter_modes.push_back("\n#define MODE_FIRST\n");
	filter_modes.push_back("\n#define MODE_SECOND\n");
	filter_modes.push_back("\n#define MODE_SECOND\n#define EXTERNAL_ENTRIES\n");
	filter_shader.initialize(filter_modes);
	filter_shader_version = filter_shader.version_create();
	for (int i = 0; i < FILTER_MAX; i++) {
		filter_pipeline[i].create_compute_pipeline(filter_shader.version_get_shader(filter_shader_version, i));
	}
	Vector<String> quarter_filter_modes;
	quarter_filter_modes.push_back("\n#define MODE_CLAMP\n#define QUARTER\n");
	quarter_filter_modes.push_back("\n#define MODE_FIRST\n#define QUARTER\n");
	quarter_filter_modes.push_back("\n#define MODE_SECOND\n#define QUARTER\n");
	quarter_filter_modes.push_back("\n#define MODE_FIRST\n#define FIRST_FINAL\n#define QUARTER\n");
	quarter_filter_shader.initialize(quarter_filter_modes);
	quarter_filter_shader_version = quarter_filter_shader.version_create();
	quarter_valid = quarter_filter_shader.version_is_valid(quarter_filter_shader_version);
	Vector<String> resolve_modes;
	resolve_modes.push_back("\n");
	resolve_shader.initialize(resolve_modes);
	resolve_shader_version = resolve_shader.version_create();
	quarter_valid = quarter_valid && resolve_shader.version_is_valid(resolve_shader_version);
	if (quarter_valid) {
		for (int i = QUARTER_CLAMP; i <= QUARTER_FIRST_FINAL; i++) {
			quarter_filter_pipeline[i].create_compute_pipeline(quarter_filter_shader.version_get_shader(quarter_filter_shader_version, i));
		}
		resolve_pipeline[false].create_compute_pipeline(resolve_shader.version_get_shader(resolve_shader_version, 0));
		for (int i = QUARTER_CLAMP; quarter_valid && i <= QUARTER_FIRST_FINAL; i++) {
			quarter_valid = quarter_filter_pipeline[i].get_rid().is_valid();
		}
		quarter_valid = quarter_valid && resolve_pipeline[false].get_rid().is_valid();
	}
	if (!quarter_valid) {
		WARN_PRINT("Direct shadows: the quarter-resolution shaders could not be made, so trace_resolution Quarter and trace_resolution_resampled Half run at Full.");
	}
}

void DirectShadows::_ensure_trace() {
	if (shader_version.is_valid()) {
		return;
	}
	shader.initialize(_trace_modes(), defines);
	shader_version = shader.version_create();
	for (int i = 0; i < TRACE_MAX; i++) {
		pipeline[i].create_compute_pipeline(shader.version_get_shader(shader_version, i));
	}
}

bool DirectShadows::_ensure_quarter(bool p_external) {
	bool &valid = quarter_trace_valid[p_external];
	if (quarter_tried[p_external]) {
		return valid;
	}
	quarter_tried[p_external] = true;
	DirectShadowsShaderRD &trace_shader = p_external ? half_shader : quarter_shader;
	RID &version = p_external ? half_shader_version : quarter_shader_version;
	trace_shader.initialize(quarter_trace_modes(p_external), defines);
	version = trace_shader.version_create();
	valid = trace_shader.version_is_valid(version);
	if (valid) {
		quarter_pipeline[p_external].create_compute_pipeline(trace_shader.version_get_shader(version, 0));
		valid = quarter_pipeline[p_external].get_rid().is_valid();
	}
	if (!valid) {
		WARN_PRINT(p_external ? "Direct shadows: the resampled half-resolution ray shader could not be made, so trace_resolution_resampled Half runs at Full."
							  : "Direct shadows: the quarter-resolution ray shader could not be made, so trace_resolution Quarter runs at Full.");
	}
	return valid;
}

DirectShadows::~DirectShadows() {
	RD *rd = RD::get_singleton();
	for (int i = 0; i < TRACE_MAX; i++) {
		pipeline[i].free();
		pipeline_hw[i].free();
	}
	for (int i = 0; i < FILTER_MAX; i++) {
		filter_pipeline[i].free();
	}
	for (int i = 0; i < 2; i++) {
		quarter_pipeline[i].free();
		quarter_pipeline_hw[i].free();
	}
	for (int i = 0; i < QUARTER_MAX; i++) {
		quarter_filter_pipeline[i].free();
	}
	for (PipelineDeferredRD &resolve : resolve_pipeline) {
		resolve.free();
	}
	if (quarter_shader_version.is_valid()) {
		quarter_shader.version_free(quarter_shader_version);
	}
	if (quarter_shader_hw_version.is_valid()) {
		quarter_shader_hw.version_free(quarter_shader_hw_version);
	}
	if (quarter_filter_shader_version.is_valid()) {
		quarter_filter_shader.version_free(quarter_filter_shader_version);
	}
	if (resolve_shader_version.is_valid()) {
		resolve_shader.version_free(resolve_shader_version);
	}
	if (half_shader_version.is_valid()) {
		half_shader.version_free(half_shader_version);
	}
	if (half_shader_hw_version.is_valid()) {
		half_shader_hw.version_free(half_shader_hw_version);
	}
	if (half_filter_shader_version.is_valid()) {
		half_filter_shader.version_free(half_filter_shader_version);
	}
	if (half_resolve_shader_version.is_valid()) {
		half_resolve_shader.version_free(half_resolve_shader_version);
	}
	for (const RID &unused : { tier_unused, depth_unused, normal_unused }) {
		if (unused.is_valid()) {
			rd->free_rid(unused);
		}
	}
	if (filter_shader_version.is_valid()) {
		filter_shader.version_free(filter_shader_version);
	}
	if (shader_version.is_valid()) {
		shader.version_free(shader_version);
	}
	if (shader_hw_version.is_valid()) {
		shader_hw.version_free(shader_hw_version);
	}
	if (params_buffer.is_valid()) {
		rd->free_rid(params_buffer);
	}
	if (counter_buffer.is_valid()) {
		rd->free_rid(counter_buffer);
	}
	if (emitter_hit_hist.is_valid()) {
		rd->free_rid(emitter_hit_hist);
	}
	if (lamp_buffer.is_valid()) {
		rd->free_rid(lamp_buffer);
	}
	if (exclude_buffer.is_valid()) {
		rd->free_rid(exclude_buffer);
	}
	if (debug_unused.is_valid()) {
		rd->free_rid(debug_unused);
	}
	if (resampled_dummy.is_valid()) {
		rd->free_rid(resampled_dummy);
	}
	if (lamp_dummy.is_valid()) {
		rd->free_rid(lamp_dummy);
	}
	if (emitter_dummy.is_valid()) {
		rd->free_rid(emitter_dummy);
	}
}

void DirectShadows::_reset_emitter_hit_hist() {
	Vector<uint32_t> init;
	init.resize_initialized((EMITTER_HIT_INSTANCES + 1) * 16);
	for (uint32_t i = 0; i <= EMITTER_HIT_INSTANCES; i++) {
		init.write[i * 16 + 2] = UINT32_MAX;
		init.write[i * 16 + 6] = UINT32_MAX;
	}
	RD::get_singleton()->buffer_update(emitter_hit_hist, 0, uint32_t(init.size() * sizeof(uint32_t)), init.ptr());
}

bool DirectShadows::_ensure_hw() {
	if (shader_hw_version.is_valid()) {
		return hw_valid;
	}
	shader_hw.initialize(_trace_modes(), defines + HW_DEFINES);
	shader_hw_version = shader_hw.version_create();
	hw_valid = shader_hw.version_is_valid(shader_hw_version);
	if (hw_valid) {
		for (int i = 0; i < TRACE_MAX; i++) {
			pipeline_hw[i].create_compute_pipeline(shader_hw.version_get_shader(shader_hw_version, i));
		}
		for (int i = 0; hw_valid && i < TRACE_MAX; i++) {
			hw_valid = pipeline_hw[i].get_rid().is_valid();
		}
	}
	if (hw_valid) {
		_ensure_quarter_hw(false);
	}
	return hw_valid;
}

bool DirectShadows::_ensure_quarter_hw(bool p_external) {
	bool &valid = quarter_hw_valid[p_external];
	if (quarter_hw_tried[p_external]) {
		return valid;
	}
	quarter_hw_tried[p_external] = true;
	if (p_external ? (!hw_valid || !_ensure_half()) : !quarter_valid) {
		return false;
	}
	DirectShadowsShaderRD &trace_shader = p_external ? half_shader_hw : quarter_shader_hw;
	RID &version = p_external ? half_shader_hw_version : quarter_shader_hw_version;
	trace_shader.initialize(quarter_trace_modes(p_external), defines + HW_DEFINES);
	version = trace_shader.version_create();
	valid = trace_shader.version_is_valid(version);
	if (valid) {
		quarter_pipeline_hw[p_external].create_compute_pipeline(trace_shader.version_get_shader(version, 0));
		valid = quarter_pipeline_hw[p_external].get_rid().is_valid();
	}
	if (!valid) {
		WARN_PRINT(p_external ? "Direct shadows: the resampled half-resolution hardware ray shader could not be made, so trace_resolution_resampled Half runs at Full on hardware rays."
							  : "Direct shadows: the quarter-resolution hardware ray shader could not be made, so trace_resolution Quarter runs at Full on hardware rays.");
	}
	return valid;
}

bool DirectShadows::_ensure_half() {
	if (half_tried) {
		return half_valid;
	}
	half_tried = true;
	if (!quarter_valid) {
		return false;
	}
	Vector<String> half_filter_modes;
	half_filter_modes.push_back("\n#define MODE_FIRST\n#define FIRST_FINAL\n#define QUARTER\n#define EXTERNAL_ENTRIES\n");
	half_filter_modes.push_back("\n#define MODE_SECOND\n#define QUARTER\n#define EXTERNAL_ENTRIES\n");
	half_filter_shader.initialize(half_filter_modes);
	half_filter_shader_version = half_filter_shader.version_create();
	half_valid = half_filter_shader.version_is_valid(half_filter_shader_version);
	Vector<String> half_resolve_modes;
	half_resolve_modes.push_back("\n#define EXTERNAL_ENTRIES\n");
	half_resolve_shader.initialize(half_resolve_modes);
	half_resolve_shader_version = half_resolve_shader.version_create();
	half_valid = half_valid && half_resolve_shader.version_is_valid(half_resolve_shader_version);
	if (half_valid) {
		for (int i = QUARTER_FIRST_FINAL_EXTERNAL; i < QUARTER_MAX; i++) {
			quarter_filter_pipeline[i].create_compute_pipeline(half_filter_shader.version_get_shader(half_filter_shader_version, i - QUARTER_FIRST_FINAL_EXTERNAL));
		}
		resolve_pipeline[true].create_compute_pipeline(half_resolve_shader.version_get_shader(half_resolve_shader_version, 0));
		for (int i = QUARTER_FIRST_FINAL_EXTERNAL; half_valid && i < QUARTER_MAX; i++) {
			half_valid = quarter_filter_pipeline[i].get_rid().is_valid();
		}
		half_valid = half_valid && resolve_pipeline[true].get_rid().is_valid();
	}
	if (!half_valid) {
		WARN_PRINT("Direct shadows: the resampled half-resolution shaders could not be made, so trace_resolution_resampled Half runs at Full.");
	}
	return half_valid;
}

Ref<DirectShadows::ViewportData> DirectShadows::_viewport(const Ref<RenderSceneBuffersRD> &p_render_buffers) {
	if (p_render_buffers->has_custom_data(RB_SCOPE_DIRECT_SHADOWS)) {
		return p_render_buffers->get_custom_data(RB_SCOPE_DIRECT_SHADOWS);
	}
	Ref<ViewportData> viewport;
	viewport.instantiate();
	p_render_buffers->set_custom_data(RB_SCOPE_DIRECT_SHADOWS, viewport);
	return viewport;
}

void DirectShadows::_ensure_textures(const Ref<RenderSceneBuffersRD> &p_render_buffers, Ref<ViewportData> p_viewport, const Settings &p_settings, bool p_quarter, bool p_guide_full) {
	const Size2i size = p_render_buffers->get_internal_size();
	if (p_viewport->entries == p_settings.entries && p_viewport->size == size && p_viewport->precise == p_settings.precise() && p_viewport->quarter == p_quarter && p_viewport->guide_full == p_guide_full && p_render_buffers->has_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_SLOTS) && (!p_quarter || (p_render_buffers->has_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_FACTORS_BLOCK) && p_render_buffers->has_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_SLOTS_RESOLVED))) && (!p_quarter || p_guide_full || p_render_buffers->has_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_GUIDE_RESOLVED)) && (!p_guide_full || p_render_buffers->has_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_GUIDE_FULL))) {
		return;
	}
	p_render_buffers->clear_context(RB_SCOPE_DIRECT_SHADOWS);
	p_viewport->entries = p_settings.entries;
	p_viewport->size = size;
	p_viewport->precise = p_settings.precise();
	p_viewport->quarter = p_quarter;
	p_viewport->guide_full = p_guide_full;
	p_viewport->grid = p_quarter ? block_grid(size) : size;
	p_viewport->flip = false;
	p_viewport->last_frame = 0;
	const Size2i grid = p_viewport->grid;

	RD *rd = RD::get_singleton();
	const uint32_t usage = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;
	const uint32_t layers = factor_layers(p_settings.entries);
	const uint32_t accum_layers = DirectShadows::accum_layers(p_settings.entries, p_viewport->precise);
	const RD::DataFormat accum_format = p_viewport->precise ? RD::DATA_FORMAT_R32G32_SFLOAT : RD::DATA_FORMAT_R16G16_SFLOAT;
	const RD::DataFormat rest_format = p_viewport->precise ? RD::DATA_FORMAT_R32G32B32A32_SFLOAT : RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	const StringName slots[2] = { RB_DIRECT_SLOTS, RB_DIRECT_SLOTS_OTHER };
	const StringName accums[2] = { RB_DIRECT_ACCUM, RB_DIRECT_ACCUM_OTHER };
	const StringName rests[2] = { RB_DIRECT_REST, RB_DIRECT_REST_OTHER };
	const StringName guides[2] = { RB_DIRECT_GUIDE, RB_DIRECT_GUIDE_OTHER };
	for (int i = 0; i < 2; i++) {
		rd->texture_clear(p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, slots[i], RD::DATA_FORMAT_R16_UNORM, usage, RD::TEXTURE_SAMPLES_1, grid, p_settings.entries, 1, true), Color(0, 0, 0, 0), 0, 1, 0, p_settings.entries);
		rd->texture_clear(p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, accums[i], accum_format, usage, RD::TEXTURE_SAMPLES_1, grid, accum_layers, 1, true), Color(0, 0, 0, 0), 0, 1, 0, accum_layers);
		rd->texture_clear(p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, rests[i], rest_format, usage, RD::TEXTURE_SAMPLES_1, grid, 1, 1, true), Color(0, 0, 0, 0), 0, 1, 0, 1);
		rd->texture_clear(p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, guides[i], RD::DATA_FORMAT_R32G32_UINT, usage, RD::TEXTURE_SAMPLES_1, grid, 1, 1, true), Color(0, 0, 0, 0), 0, 1, 0, 1);
	}
	const RID factors = p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_FACTORS, RD::DATA_FORMAT_R16_UNORM, usage, RD::TEXTURE_SAMPLES_1, size, layers, 1, true);
	rd->texture_clear(factors, Color(1, 1, 1, 1), 0, 1, 0, layers);
	p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_SCRATCH, RD::DATA_FORMAT_R16_UNORM, usage, RD::TEXTURE_SAMPLES_1, grid, layers, 1, true);
	p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_RAY, RD::DATA_FORMAT_R32_UINT, usage, RD::TEXTURE_SAMPLES_1, grid, 1, 1, true);
	if (p_quarter) {
		rd->texture_clear(p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_FACTORS_BLOCK, RD::DATA_FORMAT_R16_UNORM, usage, RD::TEXTURE_SAMPLES_1, grid, layers, 1, true), Color(1, 1, 1, 1), 0, 1, 0, layers);
		rd->texture_clear(p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_SLOTS_RESOLVED, RD::DATA_FORMAT_R16_UNORM, usage, RD::TEXTURE_SAMPLES_1, size, p_settings.entries, 1, true), Color(0, 0, 0, 0), 0, 1, 0, p_settings.entries);
	}
	if (p_quarter && !p_guide_full) {
		rd->texture_clear(p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_GUIDE_RESOLVED, RD::DATA_FORMAT_R32G32_UINT, usage, RD::TEXTURE_SAMPLES_1, size, 1, 1, true), Color(0, 0, 0, 0), 0, 1, 0, 1);
	}
	if (p_guide_full) {
		rd->texture_clear(p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_GUIDE_FULL, RD::DATA_FORMAT_R32G32_UINT, usage, RD::TEXTURE_SAMPLES_1, size, 1, 1, true), Color(0, 0, 0, 0), 0, 1, 0, 1);
	}
}

RID DirectShadows::_dump_target(const Ref<RenderSceneBuffersRD> &p_render_buffers, Ref<ViewportData> p_viewport, const StringName &p_name, RD::DataFormat p_format, RID p_unused) {
	if (!p_viewport->counted) {
		return p_unused;
	}
	if (p_render_buffers->has_texture(RB_SCOPE_DIRECT_SHADOWS, p_name)) {
		return p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, p_name);
	}
	const uint32_t usage = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;
	return p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, p_name, p_format, usage, RD::TEXTURE_SAMPLES_1, p_viewport->size, 1, 1, true);
}

RID DirectShadows::_debug_target(const Ref<RenderSceneBuffersRD> &p_render_buffers, const Settings &p_settings) {
	if (p_settings.debug_view == 0) {
		return debug_unused;
	}
	if (p_render_buffers->has_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_DEBUG)) {
		return p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_DEBUG);
	}
	const uint32_t usage = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
	Ref<ViewportData> viewport = p_render_buffers->get_custom_data(RB_SCOPE_DIRECT_SHADOWS);
	return p_render_buffers->create_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_DEBUG, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, usage, RD::TEXTURE_SAMPLES_1, viewport->grid, 1, 1, true);
}

void DirectShadows::release(const Ref<RenderSceneBuffersRD> &p_render_buffers) {
	if (!p_render_buffers->has_custom_data(RB_SCOPE_DIRECT_SHADOWS)) {
		return;
	}
	Ref<ViewportData> viewport = p_render_buffers->get_custom_data(RB_SCOPE_DIRECT_SHADOWS);
	if (viewport->entries == 0) {
		return;
	}
	p_render_buffers->clear_context(RB_SCOPE_DIRECT_SHADOWS);
	viewport->entries = 0;
	viewport->size = Size2i();
	viewport->quarter = false;
	viewport->grid = Size2i();
	viewport->last_frame = 0;
}

bool DirectShadows::prepare_lamps(const FrameInput &p_input, DirectLightTable &p_table) {
#ifdef MODULE_GARDENCORE_ENABLED
	RayScene *ray_scene = RayScene::get_singleton();
	if (!ray_scene || !ray_scene->is_ready()) {
		return false;
	}
	RD *rd = RD::get_singleton();
	lamps_dump_request = _get_dump_request();
	if (p_input.frame != moved_frame) {
		moved_frame = p_input.frame;
		ray_scene->collect_moved_instances(moved_signature, moved_anchor, moved_known, moved);
		p_table.mark_moved(moved);
	}
	struct Shells : public DirectLightTable::ShellResolver {
		const RayScene *scene = nullptr;
		virtual bool shell_material_range(RID p_instance, uint32_t &r_offset, uint32_t &r_count) const override {
			return scene->shell_material_range(p_instance, r_offset, r_count);
		}
	};
	Shells shells;
	shells.scene = ray_scene;
	p_table.write_slots(lamp_data, exclude_data, &shells);
	if (!lamps_dump_request.is_empty() && lamps_dump_request != served_request) {
		p_table.write_lamps(lamp_dump);
		garden_light_storage_write_direct_dump_lamps(dump_lamp_data, lamp_dump.size() / DirectLightTable::LAMP_VALUES);
		dump_hard_resets = p_table.get_hard_resets();
		dump_dynamic_lamp_frames = p_table.get_dynamic_lamp_frames();
	}
	auto upload_if_changed = [rd](RID p_buffer, const auto &p_data, auto &r_last, bool &r_uploaded) {
		const uint32_t bytes = p_data.size() * uint32_t(sizeof(p_data[0]));
		if (bytes == 0) {
			return;
		}
		if (r_uploaded && p_data.size() == r_last.size() && memcmp(p_data.ptr(), r_last.ptr(), bytes) == 0) {
			return;
		}
		r_uploaded = false;
		if (rd->buffer_update(p_buffer, 0, bytes, p_data.ptr()) == OK) {
			r_last = p_data;
			r_uploaded = true;
		}
	};
	const uint32_t lamp_bytes = lamp_data.size() * sizeof(DirectLightTable::GpuSlot);
	if (lamp_bytes > lamp_buffer_capacity) {
		if (lamp_buffer.is_valid()) {
			rd->free_rid(lamp_buffer);
		}
		lamp_buffer_capacity = MAX(lamp_bytes * 2, uint32_t(4096));
		lamp_buffer = rd->storage_buffer_create(lamp_buffer_capacity);
		rd->set_resource_name(lamp_buffer, "Direct Shadows Lamps");
		lamp_uploaded = false;
	}
	upload_if_changed(lamp_buffer, lamp_data, last_lamp_data, lamp_uploaded);
	const uint32_t exclude_bytes = exclude_data.size() * sizeof(DirectLightTable::GpuExclude);
	if (exclude_buffer.is_null() || exclude_bytes > exclude_buffer_capacity) {
		if (exclude_buffer.is_valid()) {
			rd->free_rid(exclude_buffer);
		}
		exclude_buffer_capacity = MAX(exclude_bytes * 2, uint32_t(16));
		exclude_buffer = rd->storage_buffer_create(exclude_buffer_capacity);
		rd->set_resource_name(exclude_buffer, "Direct Shadows Excludes");
		exclude_uploaded = false;
	}
	upload_if_changed(exclude_buffer, exclude_data, last_exclude_data, exclude_uploaded);
	lamps_prepared = true;
	return true;
#else
	return false;
#endif
}
