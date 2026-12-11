/**************************************************************************/
/*  sharc_cache.h                                                         */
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

#include "core/math/vector3.h"
#include "servers/rendering/renderer_rd/shaders/environment/sharc_resolve.glsl.gen.h"
#include "servers/rendering/rendering_device.h"

namespace RendererRD {

class SharcCache {
public:
	static constexpr uint32_t MIN_CAPACITY = 65536;
	static constexpr uint32_t MAX_CAPACITY = 524288;
	static constexpr uint32_t DEFAULT_CAPACITY = 262144;
	static constexpr float MIN_VOXEL_SIZE = 0.1f;
	static constexpr float MAX_VOXEL_SIZE = 8.0f;
	static constexpr float DEFAULT_VOXEL_SIZE = 0.5f;
	static constexpr uint32_t MIN_STALE_FRAMES = 4;
	static constexpr uint32_t MAX_STALE_FRAMES = 120;
	static constexpr uint32_t DEFAULT_STALE_FRAMES = 32;
	static constexpr uint32_t RESOLVED_ENTRY_BYTES = 32;
	static constexpr uint32_t ACCUM_ENTRY_BYTES = 16;

	struct PushConstant {
		uint32_t capacity;
		uint32_t frame_index;
		uint32_t stale_frames;
		uint32_t clear_all;
		float max_history;
		float min_blend;
		uint32_t pad0;
		uint32_t pad1;
	};

	struct Config {
		bool enabled = false;
		uint32_t capacity = DEFAULT_CAPACITY;
		float voxel_size = DEFAULT_VOXEL_SIZE;
		uint32_t stale_frames = DEFAULT_STALE_FRAMES;
	};

	static uint32_t sanitize_capacity(int p_capacity);
	static float sanitize_voxel_size(float p_voxel_size);
	static uint32_t sanitize_stale_frames(int p_stale_frames);

	SharcCache() = default;
	~SharcCache();

	void sync_settings();
	void request_clear();
	void resolve(uint32_t p_frame_index);
	void release();

	bool is_enabled() const { return config.enabled && resolved_buffer.is_valid() && accum_buffer.is_valid(); }
	uint32_t get_active_capacity() const { return is_enabled() ? allocated_capacity : 0; }
	const Config &get_config() const { return config; }
	RID get_resolved_buffer() const { return resolved_buffer; }
	RID get_accum_buffer() const { return accum_buffer; }
	RID get_bind_resolved_buffer() const;
	RID get_bind_accum_buffer() const;

private:
	Config config;
	uint32_t allocated_capacity = 0;
	bool pending_clear = true;
	bool shader_attempted = false;

	SharcResolveShaderRD *resolve_shader = nullptr;
	RID resolve_version;
	RID resolve_pipeline;
	RID resolved_buffer;
	RID accum_buffer;
	RID resolve_uniform_set;
	mutable RID dummy_resolved_buffer;
	mutable RID dummy_accum_buffer;

	bool _ensure_resources(uint32_t p_capacity);
	void _free_buffers();
};

} // namespace RendererRD
