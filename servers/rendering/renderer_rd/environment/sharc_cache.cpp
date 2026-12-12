/**************************************************************************/
/*  sharc_cache.cpp                                                       */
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

#include "sharc_cache.h"

#include "core/config/project_settings.h"
#include "core/math/math_funcs.h"

using namespace RendererRD;

uint32_t SharcCache::sanitize_capacity(int p_capacity) {
	if (p_capacity <= int(MIN_CAPACITY)) {
		return MIN_CAPACITY;
	}
	uint32_t clamped = MIN(uint32_t(p_capacity), MAX_CAPACITY);
	uint32_t pow2 = MIN_CAPACITY;
	while (pow2 < clamped && pow2 < MAX_CAPACITY) {
		pow2 <<= 1;
	}
	return pow2;
}

float SharcCache::sanitize_voxel_size(float p_voxel_size) {
	if (!Math::is_finite(p_voxel_size)) {
		return DEFAULT_VOXEL_SIZE;
	}
	return CLAMP(p_voxel_size, MIN_VOXEL_SIZE, MAX_VOXEL_SIZE);
}

uint32_t SharcCache::sanitize_stale_frames(int p_stale_frames) {
	if (p_stale_frames <= int(MIN_STALE_FRAMES)) {
		return MIN_STALE_FRAMES;
	}
	return MIN(uint32_t(p_stale_frames), MAX_STALE_FRAMES);
}

SharcCache::~SharcCache() {
	release();
}

void SharcCache::_free_buffers() {
	RD *rd = RD::get_singleton();
	if (!rd) {
		return;
	}
	if (resolve_uniform_set.is_valid()) {
		rd->free_rid(resolve_uniform_set);
		resolve_uniform_set = RID();
	}
	if (resolved_buffer.is_valid()) {
		rd->free_rid(resolved_buffer);
		resolved_buffer = RID();
	}
	if (accum_buffer.is_valid()) {
		rd->free_rid(accum_buffer);
		accum_buffer = RID();
	}
	allocated_capacity = 0;
}

void SharcCache::release() {
	_free_buffers();
	RD *rd = RD::get_singleton();
	if (resolve_pipeline.is_valid() && rd) {
		rd->free_rid(resolve_pipeline);
		resolve_pipeline = RID();
	}
	if (dummy_resolved_buffer.is_valid() && rd) {
		rd->free_rid(dummy_resolved_buffer);
		dummy_resolved_buffer = RID();
	}
	if (dummy_accum_buffer.is_valid() && rd) {
		rd->free_rid(dummy_accum_buffer);
		dummy_accum_buffer = RID();
	}
	if (resolve_shader) {
		if (resolve_version.is_valid()) {
			resolve_shader->version_free(resolve_version);
			resolve_version = RID();
		}
		memdelete(resolve_shader);
		resolve_shader = nullptr;
	}
	shader_attempted = false;
	pending_clear = true;
}

bool SharcCache::_ensure_resources(uint32_t p_capacity) {
	RD *rd = RD::get_singleton();
	if (!rd) {
		return false;
	}
	if (!shader_attempted) {
		shader_attempted = true;
		resolve_shader = memnew(SharcResolveShaderRD);
		Vector<String> modes;
		modes.push_back("\n");
		resolve_shader->initialize(modes, "");
		resolve_version = resolve_shader->version_create();
		RID shader = resolve_shader->version_get_shader(resolve_version, 0);
		if (shader.is_valid()) {
			resolve_pipeline = rd->compute_pipeline_create(shader);
		}
	}
	if (!resolve_pipeline.is_valid()) {
		return false;
	}
	if (allocated_capacity == p_capacity && resolved_buffer.is_valid() && accum_buffer.is_valid() && resolve_uniform_set.is_valid()) {
		return true;
	}

	_free_buffers();
	resolved_buffer = rd->storage_buffer_create(p_capacity * RESOLVED_ENTRY_BYTES);
	accum_buffer = rd->storage_buffer_create(p_capacity * ACCUM_ENTRY_BYTES);
	if (!resolved_buffer.is_valid() || !accum_buffer.is_valid()) {
		_free_buffers();
		return false;
	}

	Vector<RD::Uniform> uniforms;
	{
		RD::Uniform u;
		u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
		u.binding = 0;
		u.append_id(resolved_buffer);
		uniforms.push_back(u);
	}
	{
		RD::Uniform u;
		u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
		u.binding = 1;
		u.append_id(accum_buffer);
		uniforms.push_back(u);
	}
	RID shader = resolve_shader->version_get_shader(resolve_version, 0);
	resolve_uniform_set = rd->uniform_set_create(uniforms, shader, 0);
	if (!resolve_uniform_set.is_valid()) {
		_free_buffers();
		return false;
	}
	allocated_capacity = p_capacity;
	pending_clear = true;
	return true;
}

void SharcCache::sync_settings() {
	const bool enabled = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/sharc/enabled");
	const float voxel = sanitize_voxel_size(GLOBAL_GET_CACHED(float, "rendering/global_illumination/sharc/voxel_size"));
	const uint32_t capacity = sanitize_capacity(GLOBAL_GET_CACHED(int, "rendering/global_illumination/sharc/capacity"));
	const uint32_t stale = sanitize_stale_frames(GLOBAL_GET_CACHED(int, "rendering/global_illumination/sharc/stale_frames"));

	const bool voxel_changed = Math::abs(voxel - config.voxel_size) > 1e-4f;
	config.enabled = enabled;
	config.voxel_size = voxel;
	config.capacity = capacity;
	config.stale_frames = stale;

	if (!enabled) {
		if (allocated_capacity > 0) {
			_free_buffers();
		}
		return;
	}
	if (_ensure_resources(capacity) && voxel_changed) {
		pending_clear = true;
	}
}

RID SharcCache::get_bind_resolved_buffer() const {
	if (is_enabled()) {
		return resolved_buffer;
	}
	if (!dummy_resolved_buffer.is_valid()) {
		RD *rd = RD::get_singleton();
		if (rd) {
			Vector<uint8_t> zero;
			zero.resize(RESOLVED_ENTRY_BYTES);
			memset(zero.ptrw(), 0, RESOLVED_ENTRY_BYTES);
			dummy_resolved_buffer = rd->storage_buffer_create(RESOLVED_ENTRY_BYTES, zero);
		}
	}
	return dummy_resolved_buffer;
}

RID SharcCache::get_bind_accum_buffer() const {
	if (is_enabled()) {
		return accum_buffer;
	}
	if (!dummy_accum_buffer.is_valid()) {
		RD *rd = RD::get_singleton();
		if (rd) {
			Vector<uint8_t> zero;
			zero.resize(ACCUM_ENTRY_BYTES);
			memset(zero.ptrw(), 0, ACCUM_ENTRY_BYTES);
			dummy_accum_buffer = rd->storage_buffer_create(ACCUM_ENTRY_BYTES, zero);
		}
	}
	return dummy_accum_buffer;
}

void SharcCache::request_clear() {
	pending_clear = true;
}

void SharcCache::resolve(uint32_t p_frame_index) {
	if (!is_enabled() || !resolve_pipeline.is_valid() || !resolve_uniform_set.is_valid()) {
		return;
	}
	RD *rd = RD::get_singleton();
	PushConstant push = {};
	push.capacity = allocated_capacity;
	push.frame_index = p_frame_index;
	push.stale_frames = config.stale_frames;
	push.clear_all = pending_clear ? 1u : 0u;
	push.max_history = 32.0f;
	push.min_blend = 0.08f;

	rd->barrier(RD::BARRIER_MASK_COMPUTE, RD::BARRIER_MASK_COMPUTE);
	RD::ComputeListID compute_list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(compute_list, resolve_pipeline);
	rd->compute_list_bind_uniform_set(compute_list, resolve_uniform_set, 0);
	rd->compute_list_set_push_constant(compute_list, &push, sizeof(PushConstant));
	rd->compute_list_dispatch(compute_list, (allocated_capacity + 63u) / 64u, 1, 1);
	rd->compute_list_end();
	rd->barrier(RD::BARRIER_MASK_COMPUTE, RD::BARRIER_MASK_COMPUTE);

	pending_clear = false;
}
