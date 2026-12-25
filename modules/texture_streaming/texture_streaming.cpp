/**************************************************************************/
/*  texture_streaming.cpp                                                 */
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

#include "texture_streaming.h"

#include "core/config/project_settings.h"
#include "core/math/math_funcs.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/os/os.h"
#include "core/templates/local_vector.h"
#include "core/templates/sort_array.h"
#include "core/typedefs.h"
#include "core/variant/callable.h"
#include "core/variant/variant.h"
#include "servers/display/display_server.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_server.h"

// Helper macros for code outside of the rendering server, but that is
// called by the rendering server.
#ifdef DEBUG_ENABLED
#define ERR_NOT_ON_RENDER_THREAD \
	RenderingServer *rendering_server = RenderingServer::get_singleton(); \
	ERR_FAIL_NULL(rendering_server); \
	ERR_FAIL_COND(!rendering_server->is_on_render_thread());
#define ERR_NOT_ON_RENDER_THREAD_V(m_ret) \
	RenderingServer *rendering_server = RenderingServer::get_singleton(); \
	ERR_FAIL_NULL_V(rendering_server, m_ret); \
	ERR_FAIL_COND_V(!rendering_server->is_on_render_thread(), m_ret);
#else
#define ERR_NOT_ON_RENDER_THREAD
#define ERR_NOT_ON_RENDER_THREAD_V(m_ret)
#endif

TextureStreaming *TextureStreaming::singleton = nullptr;

void TextureStreaming::MaterialFeedbackBuffer::clear() {
	ERR_NOT_ON_RENDER_THREAD;
	RD::get_singleton()->buffer_clear(buffer, 0, buffer_size);
}

void TextureStreaming::MaterialFeedbackBuffer::resize() {
	uint32_t material_info_count = MAX(TextureStreaming::get_singleton()->material_info_owner.get_count(), TextureStreaming::get_singleton()->numbered_materials.size());
	uint32_t material_info_count_bytes = material_info_count * 4;
	if (buffer_size >= material_info_count_bytes && material_info_count_bytes > 0) {
		return;
	}

	// Free the old buffer before creating a new one to avoid RID leaks.
	if (buffer.is_valid()) {
		RD::get_singleton()->free_rid(buffer);
	}

	buffer_size = Math::nearest_power_of_2_templated(MAX(4096u, material_info_count_bytes));
	buffer = RD::get_singleton()->storage_buffer_create(buffer_size, Vector<uint8_t>(), 0, RD::BufferCreationBits::BUFFER_CREATION_AS_STORAGE_BIT);
}

TextureStreaming::MaterialFeedbackBuffer::MaterialFeedbackBuffer() {}

TextureStreaming::MaterialFeedbackBuffer::~MaterialFeedbackBuffer() {
	if (buffer.is_valid()) {
		RS::get_singleton()->call_on_render_thread(callable_mp(RD::get_singleton(), &RD::free_rid).bind(buffer));
	}

	buffer = RID();
	buffer_size = 0;
}

TextureStreaming *TextureStreaming::get_singleton() {
	return singleton;
}

uint64_t TextureStreaming::get_memory_budget_bytes_used() {
	return texture_streaming_total_memory.load(std::memory_order_relaxed);
}

void TextureStreaming::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_min_lod_override"), &TextureStreaming::get_min_lod_override);
	ClassDB::bind_method(D_METHOD("set_min_lod_override", "min_lod"), &TextureStreaming::set_min_lod_override);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "min_lod_override", PROPERTY_HINT_RANGE, "-1,13,1"), "set_min_lod_override", "get_min_lod_override");

	ClassDB::bind_method(D_METHOD("get_max_lod_override"), &TextureStreaming::get_max_lod_override);
	ClassDB::bind_method(D_METHOD("set_max_lod_override", "max_lod"), &TextureStreaming::set_max_lod_override);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "max_lod_override", PROPERTY_HINT_RANGE, "-1,13,1"), "set_max_lod_override", "get_max_lod_override");

	ClassDB::bind_method(D_METHOD("get_memory_budget_mb_override"), &TextureStreaming::get_memory_budget_mb_override);
	ClassDB::bind_method(D_METHOD("set_memory_budget_mb_override", "mb"), &TextureStreaming::set_memory_budget_mb_override);
	ADD_PROPERTY(PropertyInfo(Variant::INT, "memory_budget_mb_override", PROPERTY_HINT_RANGE, "0,65535,1"), "set_memory_budget_mb_override", "get_memory_budget_mb_override");

	ClassDB::bind_method(D_METHOD("get_memory_budget_bytes_used"), &TextureStreaming::get_memory_budget_bytes_used);

	ClassDB::bind_method(D_METHOD("get_waiting_count"), &TextureStreaming::get_waiting_count);

	ClassDB::bind_method(D_METHOD("flush_texture_streaming"), &TextureStreaming::flush_texture_streaming);

	ADD_SIGNAL(MethodInfo("flush_completed"));
}

RID TextureStreaming::texture_configure_streaming(RID p_texture, Image::Format p_format, int p_width, int p_height, int p_min_lod, int p_max_lod, Callable p_reload_callable, int p_loaded_mip) {
	ERR_FAIL_COND_V(p_texture.is_null(), RID());
	ERR_FAIL_COND_V(p_width == 0, RID());
	ERR_FAIL_COND_V(p_height == 0, RID());
	ERR_FAIL_COND_V(!p_reload_callable.is_valid(), RID());

	print_verbose(vformat("TextureStreaming: Configuring streaming for texture RID(%d) size(%dx%d) format(%d) min_lod(%d) max_lod(%d)",
			p_texture.get_id(), p_width, p_height, int(p_format), p_min_lod, p_max_lod));

	StreamingState state;
	state.texture = p_texture;
	state.format = p_format;
	state.width = p_width;
	state.height = p_height;
	state.min_lod_override = uint8_t(CLAMP(p_min_lod, int(LOD_NO_OVERRIDE), int(MAX_LOD_OVERRIDE)));
	state.max_lod_override = uint8_t(CLAMP(p_max_lod, int(LOD_NO_OVERRIDE), int(MAX_LOD_OVERRIDE)));
	state.reload_callable = p_reload_callable;
	state.current_mip.store(p_loaded_mip >= 0 ? uint8_t(MIN(p_loaded_mip, int(MAX_LOD_LEVEL))) : INVALID_MIP, std::memory_order_relaxed);
	state.pending_reload_mip.store(INVALID_MIP, std::memory_order_relaxed);
	state.requested_tick_msec = 0;

	RID rid = streaming_info_owner.make_rid(state);
	ERR_FAIL_COND_V(!rid.is_valid(), RID());
	RS::get_singleton()->texture_2d_attach_streaming_state(p_texture, rid);
	return rid;
}

void TextureStreaming::texture_remove(RID p_rid) {
	StreamingState *state = streaming_info_owner.get_or_null(p_rid);
	if (state == nullptr) {
		return;
	}

	{
		MutexLock<BinaryMutex> lock(reload_mutex);
		state->removing.store(true, std::memory_order_relaxed);
		while (reloading_state == p_rid) {
			reload_done.wait(lock);
		}
	}
	RS::get_singleton()->texture_2d_attach_streaming_state(state->texture, RID());

	if (feedback_buffer_thread.is_started()) {
		command_queue.push_internal("_texture_remove_drain_feedback", this, &TextureStreaming::_texture_remove_drain_feedback, p_rid);
	} else {
		MutexLock<BinaryMutex> material_lock(material_mutex);
		streaming_info_owner.free(p_rid);
	}
}

void TextureStreaming::_texture_remove_drain_feedback(RID p_rid) {
	io_command_queue.push_internal("_texture_remove_drain_io", this, &TextureStreaming::_texture_remove_drain_io, p_rid);
}

void TextureStreaming::_texture_remove_drain_io(RID p_rid) {
	command_queue.push_internal("_texture_remove_free", this, &TextureStreaming::_texture_remove_free, p_rid);
}

void TextureStreaming::_texture_remove_free(RID p_rid) {
	MutexLock<BinaryMutex> lock(reload_mutex);
	MutexLock<BinaryMutex> material_lock(material_mutex);
	if (streaming_info_owner.owns(p_rid)) {
		streaming_info_owner.free(p_rid);
	}
}

void TextureStreaming::texture_update(RID p_rid, int p_width, int p_height, int p_min_lod, int p_max_lod) {
	if (feedback_buffer_thread.is_started()) {
		command_queue.push_internal("_texture_update_impl", this, &TextureStreaming::_texture_update_impl, p_rid, p_width, p_height, p_min_lod, p_max_lod);
	} else {
		_texture_update_impl(p_rid, p_width, p_height, p_min_lod, p_max_lod);
	}
}

void TextureStreaming::_texture_update_impl(RID p_rid, int p_width, int p_height, int p_min_lod, int p_max_lod) {
	StreamingState *state = streaming_info_owner.get_or_null(p_rid);
	if (state) {
		state->width = p_width;
		state->height = p_height;
		state->min_lod_override = uint8_t(CLAMP(p_min_lod, int(LOD_NO_OVERRIDE), int(MAX_LOD_OVERRIDE)));
		state->max_lod_override = uint8_t(CLAMP(p_max_lod, int(LOD_NO_OVERRIDE), int(MAX_LOD_OVERRIDE)));
	}
}

void TextureStreaming::texture_keep_full(RID p_rid) {
	if (feedback_buffer_thread.is_started()) {
		command_queue.push_internal("_texture_keep_full_impl", this, &TextureStreaming::_texture_keep_full_impl, p_rid);
	} else {
		_texture_keep_full_impl(p_rid);
	}
}

void TextureStreaming::_texture_keep_full_impl(RID p_rid) {
	StreamingState *state = streaming_info_owner.get_or_null(p_rid);
	if (state) {
		state->keep_full = true;
	}
}

void TextureStreaming::_count_users(const Vector<RID> &p_textures, std::atomic<uint32_t> StreamingState::*p_counter, int p_change) {
	for (int i = 0; i < p_textures.size(); i++) {
		StreamingState *state = p_textures.find(p_textures[i]) == i ? streaming_info_owner.get_or_null(p_textures[i]) : nullptr;
		if (state) {
			(state->*p_counter).fetch_add(p_change, std::memory_order_relaxed);
		}
	}
}

RID TextureStreaming::material_set_textures(RID p_feedback_rid, const Vector<RID> &p_textures, const Vector<RID> &p_cut_out_textures, RID p_owner, RID &r_renumbered_owner) {
	ERR_NOT_ON_RENDER_THREAD_V(RID());
	MutexLock lock(material_mutex);

	MaterialInfo *info = nullptr;
	if (p_feedback_rid.is_null()) {
		info = material_info_owner.allocate(p_feedback_rid);
		const uint32_t index = material_info_owner.get_index(p_feedback_rid);
		if (index >= numbered_materials.size()) {
			numbered_materials.resize(index + 1);
		}
		numbered_materials[index] = { p_feedback_rid, p_owner, MAX(feedback_turn, numbered_materials[index].from_turn) };
	} else {
		info = material_info_owner.get_or_null(p_feedback_rid);
	}

	ERR_FAIL_NULL_V(info, RID());

	if (p_textures.is_empty()) {
		_count_users(info->textures, &StreamingState::materials, -1);
		_count_users(info->cut_out_textures, &StreamingState::cut_out_materials, -1);
		const uint32_t index = material_info_owner.get_index(p_feedback_rid);
		material_info_owner.free(p_feedback_rid);
		const uint32_t last_index = material_info_owner.get_count();
		if (index != last_index) {
			r_renumbered_owner = numbered_materials[last_index].owner;
			numbered_materials[index] = { numbered_materials[last_index].material, r_renumbered_owner, feedback_turn + 1 };
		}
		numbered_materials[last_index] = { RID(), RID(), feedback_turn + 1 };
		return RID();
	}

	_count_users(p_textures, &StreamingState::materials, 1);
	_count_users(info->textures, &StreamingState::materials, -1);
	_count_users(p_cut_out_textures, &StreamingState::cut_out_materials, 1);
	_count_users(info->cut_out_textures, &StreamingState::cut_out_materials, -1);
	info->textures = p_textures;
	info->cut_out_textures = p_cut_out_textures;

	return p_feedback_rid;
}

void TextureStreaming::register_project_settings() {
	// Global settings
	GLOBAL_DEF_RST("rendering/textures/streaming/enabled", false);
	GLOBAL_DEF(PropertyInfo(Variant::BOOL, "rendering/textures/streaming/memory_budget_enabled"), false);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/memory_budget_mb"), 512);
	GLOBAL_DEF("rendering/textures/streaming/memory_budget_grows", false);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/memory_budget_least_mb", PROPERTY_HINT_RANGE, "1,65536,1,or_greater,suffix:MiB"), 256);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/memory_budget_most_mb", PROPERTY_HINT_RANGE, "0,65536,1,or_greater,suffix:MiB"), 4096);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/memory_budget_keep_free_mb", PROPERTY_HINT_RANGE, "0,65536,1,or_greater,suffix:MiB"), 1024);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/memory_budget_card_mb", PROPERTY_HINT_RANGE, "0,65536,1,or_greater,suffix:MiB"), 0);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/max_ops_per_second"), 200);

	// Mip level settings: 0 = full resolution (best quality), higher = lower resolution
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/min_lod", PROPERTY_HINT_RANGE, "0,13,1"), 0);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/max_lod", PROPERTY_HINT_RANGE, "0,13,1"), 3);

	// Inactivity decay: time per mip level of decay in milliseconds.
	// The first decay happens after one rate period. Set to 0 to disable decay.
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/inactivity_decay_rate_ms", PROPERTY_HINT_RANGE, "0,60000,100,or_greater"), 5000);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/unseen_lod", PROPERTY_HINT_RANGE, "0,13,1"), 13);
	GLOBAL_DEF_RST("rendering/textures/streaming/portable_compressed", false);
	GLOBAL_DEF_RST("rendering/textures/streaming/keep_unmeasured_full", true);
	GLOBAL_DEF("rendering/textures/streaming/sharpen_only_in_view", false);
	GLOBAL_DEF("rendering/textures/streaming/coarsen_unseen_at_once", false);
	GLOBAL_DEF("rendering/textures/streaming/free_largest_first", false);
	GLOBAL_DEF("rendering/textures/streaming/free_before_sharpening", false);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, "rendering/textures/streaming/level_hysteresis", PROPERTY_HINT_RANGE, "0,0.5,0.01"), 0.0);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/keep_level_from_materials", PROPERTY_HINT_RANGE, "0,10000,1,or_greater"), 0);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/keep_finer_level_msec", PROPERTY_HINT_RANGE, "0,60000,100,or_greater"), 0);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/level_fall_msec", PROPERTY_HINT_RANGE, "100,60000,100,or_greater"), 20000);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/textures/streaming/hold_coarsened_level_msec", PROPERTY_HINT_RANGE, "0,60000,100,or_greater"), 0);
	GLOBAL_DEF("rendering/textures/streaming/coarsen_least_visible_first", false);
	GLOBAL_DEF("rendering/textures/streaming/prefer_cut_outs", false);
	GLOBAL_DEF("rendering/textures/streaming/stream_uncached_files", false);
}

TextureStreaming::TextureStreaming() {
	singleton = this;

	// Load initial settings.
	setting_streaming_is_enabled = GLOBAL_GET("rendering/textures/streaming/enabled");
	setting_portable_compressed = GLOBAL_GET("rendering/textures/streaming/portable_compressed");
	setting_keep_unmeasured_full = GLOBAL_GET("rendering/textures/streaming/keep_unmeasured_full");
	setting_max_ops_per_second = GLOBAL_GET("rendering/textures/streaming/max_ops_per_second");
	setting_min_lod = uint8_t(CLAMP(int(GLOBAL_GET("rendering/textures/streaming/min_lod")), int(MIN_LOD_LEVEL), int(MAX_LOD_LEVEL)));
	setting_max_lod = uint8_t(CLAMP(int(GLOBAL_GET("rendering/textures/streaming/max_lod")), int(MIN_LOD_LEVEL), int(MAX_LOD_LEVEL)));
	setting_budget_mb = GLOBAL_GET("rendering/textures/streaming/memory_budget_mb");
	setting_budget_enabled = GLOBAL_GET("rendering/textures/streaming/memory_budget_enabled");
	setting_inactivity_decay_rate_ms = GLOBAL_GET("rendering/textures/streaming/inactivity_decay_rate_ms");
	setting_unseen_lod = uint8_t(CLAMP(int(GLOBAL_GET("rendering/textures/streaming/unseen_lod")), int(MIN_LOD_LEVEL), int(MAX_LOD_LEVEL)));
	setting_sharpen_only_in_view = GLOBAL_GET("rendering/textures/streaming/sharpen_only_in_view");
	setting_coarsen_unseen_at_once = GLOBAL_GET("rendering/textures/streaming/coarsen_unseen_at_once");
	setting_free_largest_first = GLOBAL_GET("rendering/textures/streaming/free_largest_first");
	setting_free_before_sharpening = GLOBAL_GET("rendering/textures/streaming/free_before_sharpening");
	setting_level_hysteresis = CLAMP(float(GLOBAL_GET("rendering/textures/streaming/level_hysteresis")), 0.0f, 0.5f);
	setting_keep_level_from_materials = GLOBAL_GET("rendering/textures/streaming/keep_level_from_materials");
	setting_keep_finer_level_msec = GLOBAL_GET("rendering/textures/streaming/keep_finer_level_msec");
	setting_level_fall_msec = MAX(1u, uint32_t(GLOBAL_GET("rendering/textures/streaming/level_fall_msec")));
	setting_hold_coarsened_level_msec = GLOBAL_GET("rendering/textures/streaming/hold_coarsened_level_msec");
	setting_coarsen_least_visible_first = GLOBAL_GET("rendering/textures/streaming/coarsen_least_visible_first");
	setting_prefer_cut_outs = GLOBAL_GET("rendering/textures/streaming/prefer_cut_outs");
	setting_budget_grows = GLOBAL_GET("rendering/textures/streaming/memory_budget_grows");
	setting_budget_least_mb = MAX(1, int(GLOBAL_GET("rendering/textures/streaming/memory_budget_least_mb")));
	setting_budget_most_mb = MAX(0, int(GLOBAL_GET("rendering/textures/streaming/memory_budget_most_mb")));
	setting_budget_keep_free_mb = MAX(0, int(GLOBAL_GET("rendering/textures/streaming/memory_budget_keep_free_mb")));
	setting_budget_card_mb = MAX(0, int(GLOBAL_GET("rendering/textures/streaming/memory_budget_card_mb")));

	ProjectSettings::get_singleton()->connect("settings_changed", callable_mp(this, &TextureStreaming::_on_settings_changed));

	print_verbose(vformat("TextureStreaming settings: enabled=%d, budget_mb=%d, min_lod=%d, max_lod=%d",
			(int)setting_streaming_is_enabled,
			(int)setting_budget_mb,
			setting_min_lod,
			setting_max_lod));

	if (setting_streaming_is_enabled) {
		_start_streaming();
	}
}

TextureStreaming::~TextureStreaming() {
	_stop_streaming();
	singleton = nullptr;
	if (RenderingServer::get_singleton()) {
		RenderingServer::get_singleton()->sync();
	}
}

void TextureStreaming::_on_settings_changed() {
	setting_max_ops_per_second = GLOBAL_GET("rendering/textures/streaming/max_ops_per_second");
	setting_min_lod = uint8_t(CLAMP(int(GLOBAL_GET("rendering/textures/streaming/min_lod")), int(MIN_LOD_LEVEL), int(MAX_LOD_LEVEL)));
	setting_max_lod = uint8_t(CLAMP(int(GLOBAL_GET("rendering/textures/streaming/max_lod")), int(MIN_LOD_LEVEL), int(MAX_LOD_LEVEL)));
	setting_budget_mb = GLOBAL_GET("rendering/textures/streaming/memory_budget_mb");
	setting_budget_enabled = GLOBAL_GET("rendering/textures/streaming/memory_budget_enabled");
	setting_inactivity_decay_rate_ms = GLOBAL_GET("rendering/textures/streaming/inactivity_decay_rate_ms");
	setting_unseen_lod = uint8_t(CLAMP(int(GLOBAL_GET("rendering/textures/streaming/unseen_lod")), int(MIN_LOD_LEVEL), int(MAX_LOD_LEVEL)));
	setting_sharpen_only_in_view = GLOBAL_GET("rendering/textures/streaming/sharpen_only_in_view");
	setting_coarsen_unseen_at_once = GLOBAL_GET("rendering/textures/streaming/coarsen_unseen_at_once");
	setting_level_hysteresis = CLAMP(float(GLOBAL_GET("rendering/textures/streaming/level_hysteresis")), 0.0f, 0.5f);
	setting_keep_level_from_materials = GLOBAL_GET("rendering/textures/streaming/keep_level_from_materials");
	setting_keep_finer_level_msec = GLOBAL_GET("rendering/textures/streaming/keep_finer_level_msec");
	setting_level_fall_msec = MAX(1u, uint32_t(GLOBAL_GET("rendering/textures/streaming/level_fall_msec")));
	setting_hold_coarsened_level_msec = GLOBAL_GET("rendering/textures/streaming/hold_coarsened_level_msec");
	setting_coarsen_least_visible_first = GLOBAL_GET("rendering/textures/streaming/coarsen_least_visible_first");
	setting_prefer_cut_outs = GLOBAL_GET("rendering/textures/streaming/prefer_cut_outs");
	setting_free_largest_first = GLOBAL_GET("rendering/textures/streaming/free_largest_first");
	setting_free_before_sharpening = GLOBAL_GET("rendering/textures/streaming/free_before_sharpening");
	setting_budget_grows = GLOBAL_GET("rendering/textures/streaming/memory_budget_grows");
	setting_budget_least_mb = MAX(1, int(GLOBAL_GET("rendering/textures/streaming/memory_budget_least_mb")));
	setting_budget_most_mb = MAX(0, int(GLOBAL_GET("rendering/textures/streaming/memory_budget_most_mb")));
	setting_budget_keep_free_mb = MAX(0, int(GLOBAL_GET("rendering/textures/streaming/memory_budget_keep_free_mb")));
	setting_budget_card_mb = MAX(0, int(GLOBAL_GET("rendering/textures/streaming/memory_budget_card_mb")));
}

void TextureStreaming::_start_streaming() {
	if (feedback_buffer_thread.is_started()) {
		return; // Already running.
	}

	const String rendering_method = OS::get_singleton()->get_current_rendering_method();
	if (rendering_method == "gl_compatibility") {
		WARN_PRINT("Texture streaming is not supported with the Compatibility renderer.");
		return;
	}

	feedback_buffer_thread.start(_feedback_buffer_thread_func, this);
	texture_reload_thread.start(_texture_reload_thread_func, this);

	// Use frame_post_draw for continuous per-frame feedback submission.
	Error err = RenderingServer::get_singleton()->connect("frame_post_draw", callable_mp(this, &TextureStreaming::_feedback_frame_done_callback));
	if (err != OK) {
		ERR_PRINT("Failed to connect frame post draw signal.");
	}

	// RD initialization must happen on the render thread.
	const String display_server_name = DisplayServer::get_singleton()->get_name();
	if (display_server_name != "headless") {
		RenderingServer::get_singleton()->call_on_render_thread(callable_mp(this, &TextureStreaming::_render_thread_specific_initialization));
	}
}

void TextureStreaming::_stop_streaming() {
	if (!feedback_buffer_thread.is_started()) {
		return; // Not running.
	}

	// Prevent the render thread callback from doing further work.
	initialized.store(false, std::memory_order_relaxed);

	// Disconnect the frame signal so no new feedback is submitted.
	RenderingServer *rs = RenderingServer::get_singleton();
	if (rs && rs->is_connected("frame_post_draw", callable_mp(this, &TextureStreaming::_feedback_frame_done_callback))) {
		rs->disconnect("frame_post_draw", callable_mp(this, &TextureStreaming::_feedback_frame_done_callback));
	}

	// Stop the feedback processing thread first — no more budget fitting or mip decisions.
	stopping.store(true, std::memory_order_relaxed);
	command_queue.request_exit();
	feedback_buffer_thread.wait_to_finish();
	io_command_queue.request_exit();
	texture_reload_thread.wait_to_finish();
	command_queue.flush();

	// Clean up feedback buffer pool. The MaterialFeedbackBuffer destructor
	// schedules RD resource cleanup on the render thread via call_on_render_thread.
	{
		MutexLock lock(buffer_pool_mutex);

		if (current_feedback_buffer.is_valid()) {
			buffer_pool.push_back(current_feedback_buffer);
			current_feedback_buffer = RID();
		}

		LocalVector<RID> buffers = feedback_buffer_owner.get_owned_list();
		for (RID buffer : buffers) {
			feedback_buffer_owner.free(buffer);
		}

		buffer_pool.clear();
	}

	print_verbose("TextureStreaming: Streaming stopped.");
}

void TextureStreaming::_render_thread_specific_initialization() {
	ERR_NOT_ON_RENDER_THREAD;

	// Initialize buffer pool
	{
		MutexLock lock(buffer_pool_mutex);
		while (buffer_pool.size() < 3) {
			RID buffer = feedback_buffer_owner.allocate_rid();
			MaterialFeedbackBuffer materialFeedbackBuffer;
			materialFeedbackBuffer.buffer_size = 0;
			materialFeedbackBuffer.self = buffer;
			feedback_buffer_owner.initialize_rid(buffer, materialFeedbackBuffer);
			buffer_pool.push_back(buffer);

			MaterialFeedbackBuffer *mb = feedback_buffer_owner.get_or_null(buffer);
			mb->resize();
			mb->clear();

			RD::get_singleton()->set_resource_name(mb->buffer, "MaterialFeedbackBuffer_" + itos(buffer.get_id()));
		}
	}

	// Get an initial buffer.
	current_feedback_buffer = _feedback_buffer_get_next();

	initialized.store(true, std::memory_order_relaxed);
}

void TextureStreaming::_feedback_frame_done_callback() {
	// _feedback_frame_done_callback_render_thread must be called on the render thread since it interacts with RD.
	RS::get_singleton()->call_on_render_thread(callable_mp(this, &TextureStreaming::_feedback_frame_done_callback_render_thread));
}

void TextureStreaming::_feedback_frame_done_callback_render_thread() {
	if (!initialized.load(std::memory_order_relaxed)) {
		return;
	}

	// Throttle feedback buffer submission to once every 30ms
	const uint64_t current_ticks = OS::get_singleton()->get_ticks_msec();
	if (current_ticks - feedback_buffer_last_submit_ticks < 30) {
		return;
	}

	if (current_feedback_buffer.is_null()) {
		WARN_PRINT("TextureStreaming _feedback_frame_done_callback called with invalid feedback buffer RID.");
		return;
	}

	// Try to get a new buffer for the next frame
	RID next_buffer = _feedback_buffer_get_next();
	if (next_buffer.is_null()) {
		print_verbose("TextureStreaming _feedback_frame_done_callback called but no feedback buffers are available.");
		feedback_buffer_last_submit_ticks = current_ticks; //
		return;
	}

	// Submit the current feedback buffer
	MaterialFeedbackBuffer *mb = feedback_buffer_owner.get_or_null(current_feedback_buffer);
	RD::get_singleton()->buffer_get_data_async(mb->buffer, callable_mp(this, &TextureStreaming::_feedback_handle_data).bind(current_feedback_buffer));
	feedback_buffer_last_submit_ticks = current_ticks;

	// Swap to the next buffer
	current_feedback_buffer = next_buffer;
}

RID TextureStreaming::feedback_buffer_get_uniform_rid() {
	ERR_NOT_ON_RENDER_THREAD_V(RID());
	MaterialFeedbackBuffer *_buffer = feedback_buffer_owner.get_or_null(current_feedback_buffer);

	if (!initialized.load(std::memory_order_relaxed)) {
		// WARN_PRINT("TextureStreaming feedback_buffer_get_uniform_rid: TextureStreaming not initialized yet.");
		return RID();
	}

	if (_buffer && _buffer->buffer.is_valid() && _buffer->buffer_size > 0) {
		return _buffer->buffer;
	}

	if (setting_streaming_is_enabled) {
		WARN_PRINT("TextureStreaming feedback_buffer_get_uniform_rid: No valid feedback buffer available, but streaming is enabled.");
	} else {
		// Streaming is disabled, so this is expected.
	}

	return RID();
}

RID TextureStreaming::_feedback_buffer_get_next() {
	ERR_NOT_ON_RENDER_THREAD_V(RID());
	MutexLock lock(buffer_pool_mutex);

	RID buffer;
	if (buffer_pool.size() > 0) {
		// Use a buffer from the pool
		buffer = buffer_pool[buffer_pool.size() - 1];
		buffer_pool.remove_at(buffer_pool.size() - 1);
	}

	if (buffer.is_valid()) {
		MaterialFeedbackBuffer *mb = feedback_buffer_owner.get_or_null(buffer);
		ERR_FAIL_NULL_V(mb, RID());
		mb->resize();
		mb->clear();
		mb->turn = ++feedback_turn;
	}

	return buffer;
}

uint32_t TextureStreaming::feedback_buffer_material_index(RID p_material) {
	ERR_NOT_ON_RENDER_THREAD_V(UINT32_MAX);
	ERR_FAIL_COND_V(p_material.is_null(), UINT32_MAX);

	return current_feedback_buffer.is_valid() ? material_info_owner.get_index(p_material) : UINT32_MAX;
}

void TextureStreaming::_feedback_handle_data(const PackedByteArray &p_array, RID p_buffer) {
	if (TextureStreaming::get_singleton() == nullptr) {
		return;
	}
	ERR_FAIL_COND(!p_buffer.is_valid());
	MaterialFeedbackBuffer *mb = feedback_buffer_owner.get_or_null(p_buffer);
	if (mb == nullptr) {
		return;
	}

	mb->data = p_array;

	uint64_t current_ticks = OS::get_singleton()->get_ticks_msec();
	command_queue.push_internal("_process_material_feedback_buffer", this, &TextureStreaming::_process_material_feedback_buffer, mb, current_ticks);
}

void TextureStreaming::_process_material_feedback_buffer(MaterialFeedbackBuffer *p_mb, uint64_t p_ticks_msec) {
	uint32_t *data_ptr = (uint32_t *)p_mb->data.ptrw();
	ERR_FAIL_NULL(data_ptr);

	// Distribute feedback to materials and their associated textures
	const uint32_t *p_data = (uint32_t *)data_ptr;
	const float hysteresis = setting_level_hysteresis;
	{
		MutexLock lock(material_mutex);
		const uint32_t measured = MIN(numbered_materials.size(), uint32_t(p_mb->data.size() / 4));
		for (uint32_t i = 0; i < measured; i++) {
			uint32_t material_feedback = p_data[i];

			if (material_feedback == 0 || numbered_materials[i].from_turn > p_mb->turn) {
				continue;
			}
			RID material_rid = numbered_materials[i].material;

			// Undo the bitwise NOT applied in the shader (reverse of ~floatBitsToUint in shader)
			uint32_t original_bits = ~material_feedback;
			float min_uv_sq;
			memcpy(&min_uv_sq, &original_bits, sizeof(float));
			min_uv_sq = Math::is_nan(min_uv_sq) ? 1.0f : min_uv_sq;
			float min_uv_len = Math::sqrt(min_uv_sq);
			MaterialInfo *info = material_info_owner.get_or_null(material_rid);
			if (!info) {
				continue;
			}

			const Vector<RID> &textures = info->textures;
			for (RID texture_rid : textures) {
				StreamingState *state = streaming_info_owner.get_or_null(texture_rid);

				// If the texture has been deleted but the material hasn't updated the list of textures yet, skip it.
				if (!state || state->removing.load(std::memory_order_relaxed)) {
					continue;
				}

				// Determine required mip level based on smoothed UV length and texture size.
				// For rectangular textures, use the smaller dimension to avoid undersampling.
				float min_dim = MIN(float(state->width), float(state->height));
				float texel_coverage = min_uv_len * min_dim;

				// Guard against invalid values that would cause undefined behavior in log2.
				// If texel_coverage is <= 0, request highest quality (mip 0).
				int required_mip = (texel_coverage > 0.0f) ? wanted_level(Math::log2(texel_coverage), state->fit_mip.load(std::memory_order_relaxed), hysteresis) : 0;

				// Clamp to valid mip range for this texture.
				uint8_t clamped_mip = uint8_t(CLAMP(required_mip, 0, int(state->get_mip_count()) - 1));

				// Update feedback if this is a better (lower) mip level than previously recorded
				// Lower mip = higher quality needed
				state->feedback_level = MIN(state->feedback_level, texel_coverage > 0.0f ? Math::log2(texel_coverage) : 0.0f);
				if (clamped_mip < state->feedback_mip) {
					state->requested_tick_msec = p_ticks_msec;
					state->feedback_mip = clamped_mip;
				}
			}
		}
	}

	{
		// Return buffer to the pool since we're done with it.
		MutexLock lock(buffer_pool_mutex);
		buffer_pool.push_back(p_mb->self);
	}

	{
		// Run fit/process algorithm
		_feedback_buffer_process(p_ticks_msec);
	}
}

void TextureStreaming::_feedback_buffer_thread_func(void *p_udata) {
	Thread::set_name("TexStreaming");

	TextureStreaming *texture_streaming = static_cast<TextureStreaming *>(p_udata);

	print_verbose("Texture Streaming process thread starting...");

	texture_streaming->_feedback_buffer_thread_main();
}

void TextureStreaming::_feedback_buffer_thread_main() {
	// Main loop: wait for commands and process them
	// wait_and_flush() returns false when exit is requested
	while (command_queue.wait_and_flush()) {
		// Commands are already flushed by wait_and_flush()
		// Add any per-iteration work here if needed
	}
}

// Fits requested mip levels to the streaming budget.
//
// Phase 1 builds candidates from shader feedback and cached state.
// Phase 2 raises the least important candidates by one mip at a time until the budget fits.
// Phase 3 stores fit_mip and queues reloads toward it.
void TextureStreaming::_feedback_buffer_process(uint64_t p_ticks_msec) {
	const LocalVector<RID> buffers = streaming_info_owner.get_owned_list();

	// Reuse vector to reduce allocations.
	fit_candidates.clear();
	fit_candidates.reserve(buffers.size());

	// Phase 1: Build candidate list with initial target mip levels.
	uint64_t total_requested_bytes = 0;
	uint32_t full_count = 0;
	const bool coarsens_unseen = setting_coarsen_unseen_at_once;
	const bool holds_unseen = setting_budget_enabled && (setting_sharpen_only_in_view || coarsens_unseen);
	for (uint32_t i = 0; i < buffers.size(); i++) {
		StreamingState *state = streaming_info_owner.get_or_null(buffers[i]);
		if (!state || state->removing.load(std::memory_order_relaxed)) {
			continue;
		}

		// Compute effective best/worst mip (0 = highest quality).
		// Per-texture overrides are hard bounds. System overrides/project settings
		// are intersected with those bounds rather than replacing them.
		uint8_t system_min_lod = _get_system_min_lod();
		uint8_t system_max_lod = _get_system_max_lod();
		uint8_t texture_min_lod = state->min_lod_override != LOD_NO_OVERRIDE ? state->min_lod_override - 1 : MIN_LOD_LEVEL;
		uint8_t texture_max_lod = state->max_lod_override != LOD_NO_OVERRIDE ? state->max_lod_override - 1 : MAX_LOD_LEVEL;

		// Ensure weird settings where max is larger than min do something more sane.
		system_min_lod = MIN(system_min_lod, system_max_lod);
		system_max_lod = MAX(system_min_lod, system_max_lod);
		texture_min_lod = MIN(texture_min_lod, texture_max_lod);
		texture_max_lod = MAX(texture_min_lod, texture_max_lod);

		uint8_t selected_min_lod = MAX(system_min_lod, texture_min_lod);
		uint8_t selected_max_lod = MIN(system_max_lod, texture_max_lod);
		if (selected_min_lod > selected_max_lod) {
			if (system_min_lod >= texture_max_lod) { // Fixes the boundary leak
				selected_min_lod = texture_max_lod;
				selected_max_lod = texture_max_lod;
			} else {
				selected_min_lod = texture_min_lod;
				selected_max_lod = texture_min_lod;
			}
		}
		const uint8_t loaded_lod = selected_max_lod;
		if (state->keep_full) {
			selected_max_lod = selected_min_lod;
			full_count++;
		}

		uint8_t raw_request_mip = state->feedback_mip;
		state->request_mip = state->update(raw_request_mip, p_ticks_msec, 1.0f / (setting_budget_enabled ? setting_level_fall_msec : 20000));
		uint8_t desired_mip = CLAMP(state->request_mip, selected_min_lod, selected_max_lod);
		if (state->requested_tick_msec == 0) {
			desired_mip = MIN(desired_mip, MAX(selected_min_lod, setting_unseen_lod));
		}

		const uint64_t msecs_since_request = (state->requested_tick_msec > 0) ? (p_ticks_msec - state->requested_tick_msec) : 0;

		// Only allow improvements freely; reductions happen via budget fitting or decay.
		uint8_t initial_target;
		uint8_t cached_fit_mip = state->fit_mip.load(std::memory_order_relaxed);
		uint8_t cached_current_mip = state->current_mip.load(std::memory_order_relaxed);
		if (cached_fit_mip < INVALID_MIP && cached_fit_mip >= selected_min_lod && cached_fit_mip <= selected_max_lod) {
			initial_target = start_level(desired_mip, cached_fit_mip, msecs_since_request, holds_unseen);
			const bool can_wait = !setting_coarsen_least_visible_first || visible_loss(state->seen_level, cached_fit_mip) < MOST_HELD_LOSS;
			initial_target = held_level(initial_target, cached_fit_mip, can_wait && setting_hold_coarsened_level_msec > 0 && p_ticks_msec < state->held_until_msec);
		} else if (cached_current_mip < INVALID_MIP) {
			initial_target = MIN(desired_mip, cached_current_mip);
		} else {
			initial_target = desired_mip;
		}

		// Apply inactivity decay.
		if (setting_inactivity_decay_rate_ms > 0 && !setting_budget_enabled && !keeps_level(state->materials.load(std::memory_order_relaxed), setting_keep_level_from_materials)) {
			const uint32_t decay_mips = uint32_t(msecs_since_request / setting_inactivity_decay_rate_ms);
			if (decay_mips > 0) {
				// Increase target mip (reduce quality) by decay amount, clamped to max_lod
				initial_target = uint8_t(MIN(uint32_t(initial_target) + decay_mips, uint32_t(selected_max_lod)));
			}
		}

		initial_target = CLAMP(initial_target, selected_min_lod, selected_max_lod);

		FitCandidate candidate;
		candidate.state_rid = buffers[i];
		candidate.state = state;
		candidate.min_lod = selected_min_lod;
		candidate.max_lod = selected_max_lod;
		candidate.loaded_lod = loaded_lod;
		candidate.target_mip = initial_target;
		candidate.inactivity_msec = msecs_since_request;

		candidate.loss = _rank_next_loss(candidate);
		candidate.bytes = state->get_bytes_at_mip(initial_target);
		total_requested_bytes += candidate.bytes;
		fit_candidates.push_back(candidate);

		state->feedback_mip = INVALID_MIP;
		state->feedback_level = float(INVALID_MIP);
	}

	_update_grown_budget(p_ticks_msec);

	// Phase 2: Budget fitting - iteratively reduce textures until within memory budget.
	uint64_t assigned_bytes = total_requested_bytes;
	const uint64_t budget_bytes = setting_budget_enabled ? uint64_t(_get_memory_budget_mb()) * 1024ull * 1024ull : 0;
	if (budget_bytes > 0) {
		// Symmetric hysteresis with a 10% total deadband.
		const uint64_t budget_high = budget_bytes + (budget_bytes / 20); // +5% = trigger reduction
		const uint64_t budget_low = budget_bytes - (budget_bytes / 20); // -5% = stop reduction

		if (budget_bytes > 0 && assigned_bytes > budget_high) {
			if (coarsens_unseen) {
				assigned_bytes = _coarsen_unseen(assigned_bytes, budget_low, p_ticks_msec);
			}

			for (bool keeps_cut_outs : { true, false }) {
				if (assigned_bytes <= budget_low || (keeps_cut_outs && !setting_prefer_cut_outs)) {
					continue;
				}
				// Build heap of reducible candidates.
				reduction_heap.clear();
				reduction_heap.reserve(fit_candidates.size());
				for (uint32_t i = 0; i < fit_candidates.size(); i++) {
					if (fit_candidates[i].state && fit_candidates[i].target_mip < fit_candidates[i].max_lod && !keeps_level(fit_candidates[i].state->materials.load(std::memory_order_relaxed), setting_keep_level_from_materials)) {
						reduction_heap.push_back(&fit_candidates[i]);
					}
				}

				// Create max-heap (least important texture at top).
				SortArray<FitCandidate *, FitCandidateComparator> heap_sorter{};
				heap_sorter.make_heap(0, reduction_heap.size(), reduction_heap.ptr());

				int64_t heap_size = reduction_heap.size();
				while (assigned_bytes > budget_low && heap_size > 0) {
					heap_sorter.pop_heap(0, heap_size, reduction_heap.ptr());
					heap_size--;
					FitCandidate *best = reduction_heap[heap_size];

					if (!best->state || best->target_mip >= best->max_lod) {
						continue;
					}
					if (keeps_cut_outs && coarsens_later(best->state->cut_out_materials.load(std::memory_order_relaxed), best->target_mip, CLAMP(best->state->request_mip, best->min_lod, best->max_lod), best->inactivity_msec)) {
						continue;
					}

					// Reduce texture by one mip level.
					uint8_t previous_mip = best->target_mip;
					uint8_t increased_mip = MIN(best->max_lod, uint8_t(previous_mip + 1));
					if (increased_mip == previous_mip) {
						// Already at minimum quality - mark exhausted and continue
						best->state = nullptr;
						continue;
					}

					uint64_t previous_bytes = best->bytes;
					uint64_t new_bytes = best->state->get_bytes_at_mip(increased_mip);
					best->target_mip = increased_mip;
					best->bytes = new_bytes;
					best->loss = _rank_next_loss(*best);

					ERR_FAIL_COND(new_bytes > previous_bytes);
					assigned_bytes -= (previous_bytes - new_bytes);

					// Re-insert candidate if still reducible.
					if (best->target_mip < best->max_lod) {
						reduction_heap[heap_size] = best;
						heap_size++;
						heap_sorter.push_heap(0, heap_size - 1, 0, best, reduction_heap.ptr());
					}
				}
			}

			if (assigned_bytes > budget_low) {
				WARN_PRINT_ONCE(vformat(
						"Texture streaming budget cannot be satisfied even at minimum quality. Used %s, budget %s bytes.", String::humanize_size(assigned_bytes), String::humanize_size(budget_bytes)));
			}
		}
	}

	// Phase 3: Apply fitted mip levels and queue reloads on the I/O thread.
	static const bool report = OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0;
	uint64_t memory = 0;
	const bool free_memory_first = budget_bytes > 0 && texture_streaming_total_memory.load(std::memory_order_relaxed) > budget_bytes + budget_bytes / 10;
	uint32_t waiting_count = 0;
	uint32_t sharp_count = 0;
	for (uint32_t i = 0; i < fit_candidates.size(); i++) {
		FitCandidate &candidate = fit_candidates[i];
		StreamingState *state = candidate.state;
		if (!state) {
			continue;
		}

		if (setting_hold_coarsened_level_msec > 0) {
			const uint8_t wanted = CLAMP(state->request_mip, candidate.min_lod, candidate.max_lod);
			if (starts_hold(state->fit_mip.load(std::memory_order_relaxed), candidate.target_mip, wanted, candidate.inactivity_msec)) {
				state->held_until_msec = p_ticks_msec + setting_hold_coarsened_level_msec;
			}
		}
		state->fit_mip.store(candidate.target_mip, std::memory_order_relaxed);

		uint8_t cur = state->current_mip.load(std::memory_order_relaxed);
		if (cur == INVALID_MIP) {
			state->current_mip.store(candidate.loaded_lod, std::memory_order_relaxed);
			cur = candidate.loaded_lod;
		}
		_count_swap(candidate, cur, p_ticks_msec);

		memory += state->get_bytes_at_mip(cur);
		waiting_count += cur > candidate.target_mip && state->failed_reloads.load(std::memory_order_relaxed) < MAX_FAILED_RELOADS;
		sharp_count += cur == candidate.min_lod;

		// Queue a reload if the current mip still differs from fit_mip.
		// Use candidate.target_mip directly — this thread is the sole writer of fit_mip.
		if (cur != candidate.target_mip && state->failed_reloads.load(std::memory_order_relaxed) < MAX_FAILED_RELOADS) {
			state->pending_reload_mip.store(candidate.target_mip, std::memory_order_relaxed);
			ReloadRequest request;
			request.state = candidate.state_rid;
			const uint64_t unseen_msec = state->keep_full ? 0 : (state->requested_tick_msec == 0 ? UINT64_MAX : candidate.inactivity_msec);
			const uint64_t freed_bytes = setting_free_largest_first && candidate.target_mip > cur ? state->get_bytes_at_mip(cur) - state->get_bytes_at_mip(candidate.target_mip) : 0;
			const bool is_preferred = setting_prefer_cut_outs && state->cut_out_materials.load(std::memory_order_relaxed) > 0;
			request.bytes = int64_t(state->get_bytes_at_mip(candidate.target_mip)) - int64_t(state->get_bytes_at_mip(cur));
			request.rank = rank_reload(cur, candidate.target_mip, unseen_msec, free_memory_first, freed_bytes, is_preferred);
			new_reloads.push_back(request);
		}
	}
	const uint32_t queued_count = new_reloads.size();
	_order_reloads(memory, setting_free_before_sharpening && budget_bytes > 0 ? budget_bytes + budget_bytes / 20 : 0);

	texture_streaming_total_memory.store(memory, std::memory_order_relaxed);
	textures_waiting.store(waiting_count, std::memory_order_relaxed);

	if (report && p_ticks_msec - last_report_msec >= 1000) {
		last_report_msec = p_ticks_msec;
		const uint32_t reloads = reloads_done.exchange(0);
		const uint64_t usec = reload_usec.exchange(0);
		print_line(vformat("[GARDEN_TEX_STREAM] textures=%d kept_full=%d sharp=%d waiting=%d memory_mb=%d reloads=%d reload_ms=%.1f",
				(int64_t)fit_candidates.size(), (int64_t)full_count, (int64_t)sharp_count, (int64_t)waiting_count, (int64_t)(memory >> 20), (int64_t)reloads, (double)usec / 1000.0));
		_report_swaps(p_ticks_msec, queued_count, total_requested_bytes, assigned_bytes);
		_report_coarse_textures(p_ticks_msec);
	}
}

void TextureStreaming::_update_grown_budget(uint64_t p_ticks_msec) {
	static constexpr uint64_t EVERY_MSEC = 1000;
	if (!setting_budget_enabled || !setting_budget_grows || (last_budget_msec > 0 && p_ticks_msec - last_budget_msec < EVERY_MSEC)) {
		return;
	}
	last_budget_msec = p_ticks_msec;
	const RenderingDevice *device = RD::get_singleton();
	if (device == nullptr) {
		return;
	}
	BudgetRoom room;
	room.least_mb = setting_budget_least_mb;
	room.usual_mb = setting_budget_mb;
	room.most_mb = setting_budget_most_mb;
	room.keep_free_mb = setting_budget_keep_free_mb;
	room.card_mb = device->get_memory_usage(RenderingDevice::MEMORY_DEVICE_BUDGET) >> 20;
	if (setting_budget_card_mb > 0) {
		room.card_mb = MIN(room.card_mb, uint64_t(setting_budget_card_mb));
	}
	room.used_mb = device->get_memory_usage(RenderingDevice::MEMORY_DEVICE_USAGE) >> 20;
	room.textures_mb = texture_streaming_total_memory.load(std::memory_order_relaxed) >> 20;
	grown_budget_mb = uint32_t(budget_for_room(room, grown_budget_mb));
}

uint32_t TextureStreaming::_rank_next_loss(const FitCandidate &p_candidate) const {
	if (!setting_coarsen_least_visible_first) {
		return 0;
	}
	const uint8_t next_level = p_candidate.target_mip + 1;
	const uint8_t level_before = p_candidate.state->fit_mip.load(std::memory_order_relaxed);
	return rank_loss(p_candidate.state->seen_level, next_level, level_before != INVALID_MIP && level_before >= next_level);
}

uint64_t TextureStreaming::_coarsen_unseen(uint64_t p_assigned_bytes, uint64_t p_limit_bytes, uint64_t p_ticks_msec) {
	unseen_textures.clear();
	for (uint32_t i = 0; i < fit_candidates.size(); i++) {
		const FitCandidate &candidate = fit_candidates[i];
		if (candidate.inactivity_msec < IN_VIEW_MSEC || candidate.target_mip >= candidate.max_lod || keeps_level(candidate.state->materials.load(std::memory_order_relaxed), setting_keep_level_from_materials)) {
			continue;
		}
		const uint64_t coarsest_bytes = candidate.state->get_bytes_at_mip(candidate.max_lod);
		if (coarsest_bytes < candidate.bytes) {
			UnseenTexture unseen;
			const bool goes_last = setting_prefer_cut_outs && candidate.state->cut_out_materials.load(std::memory_order_relaxed) > 0;
			unseen.rank = goes_last || candidate.state->swap_history.got_finer_within(setting_keep_finer_level_msec, p_ticks_msec) ? 0 : rank_unseen(candidate.inactivity_msec);
			unseen.index = i;
			unseen.saved_bytes = candidate.bytes - coarsest_bytes;
			unseen_textures.push_back(unseen);
		}
	}
	unseen_textures.sort();

	for (const UnseenTexture &unseen : unseen_textures) {
		if (p_assigned_bytes <= p_limit_bytes) {
			break;
		}
		FitCandidate &candidate = fit_candidates[unseen.index];
		candidate.target_mip = candidate.max_lod;
		candidate.bytes -= unseen.saved_bytes;
		p_assigned_bytes -= unseen.saved_bytes;
	}
	return p_assigned_bytes;
}

void TextureStreaming::_count_swap(const FitCandidate &p_candidate, uint8_t p_current, uint64_t p_ticks_msec) {
	static constexpr uint64_t UNSEEN_MSEC = 1000;
	static constexpr uint64_t SMALL_BYTES = 64 * 1024;

	StreamingState *state = p_candidate.state;
	const bool is_coarse = state->requested_tick_msec > 0 && p_candidate.inactivity_msec <= IN_VIEW_MSEC && p_current > state->request_mip;
	state->coarse_since_msec = !is_coarse ? 0 : (state->coarse_since_msec > 0 ? state->coarse_since_msec : p_ticks_msec);
	const uint8_t previous = state->swap_history.level;
	const int levels = state->swap_history.record(p_current, p_ticks_msec);
	if (levels == 0) {
		return;
	}
	const bool finer = levels < 0;
	const bool unseen = !state->keep_full && (state->requested_tick_msec == 0 || p_candidate.inactivity_msec > UNSEEN_MSEC);
	swap_counts.finer += finer;
	swap_counts.coarser += !finer;
	swap_counts.levels += Math::abs(levels);
	swap_counts.back_finer += finer && state->swap_history.was_coarsened(p_ticks_msec);
	swap_counts.unseen_finer += unseen && finer;
	swap_counts.unseen_coarser += unseen && !finer;
	swap_counts.small += state->get_bytes_at_mip(MIN(previous, p_current)) - state->get_bytes_at_mip(MAX(previous, p_current)) < SMALL_BYTES;
}

void TextureStreaming::_report_swaps(uint64_t p_ticks_msec, uint32_t p_queued, uint64_t p_requested_bytes, uint64_t p_fitted_bytes) {
	uint32_t swapped_again = 0;
	for (const FitCandidate &candidate : fit_candidates) {
		swapped_again += candidate.state && candidate.state->swap_history.swapped_again(p_ticks_msec);
	}
	const uint32_t swaps = swap_counts.finer + swap_counts.coarser;
	print_line(vformat("[GARDEN_TEX_CHURN] finer=%d coarser=%d levels_per_swap=%.2f swapped_again_20s=%d back_finer_20s=%d unseen_finer=%d unseen_coarser=%d under_64kb=%d queued=%d requested_mb=%d fitted_mb=%d budget_mb=%d",
			(int64_t)swap_counts.finer, (int64_t)swap_counts.coarser, swaps > 0 ? double(swap_counts.levels) / swaps : 0.0, (int64_t)swapped_again, (int64_t)swap_counts.back_finer,
			(int64_t)swap_counts.unseen_finer, (int64_t)swap_counts.unseen_coarser, (int64_t)swap_counts.small, (int64_t)p_queued,
			(int64_t)(p_requested_bytes >> 20), (int64_t)(p_fitted_bytes >> 20), setting_budget_enabled ? (int64_t)_get_memory_budget_mb() : (int64_t)-1));
	swap_counts = SwapCounts();
}

void TextureStreaming::_report_coarse_textures(uint64_t p_ticks_msec) {
	static constexpr uint64_t LONG_MSEC = 2000;
	static const uint32_t names_wanted = (uint32_t)MAX((int64_t)0, OS::get_singleton()->get_environment("GARDEN_TEX_COARSE_NAMES").to_int());

	struct Coarse {
		const FitCandidate *candidate = nullptr;
		const char *reason = nullptr;
		uint8_t wanted = 0;
		uint8_t loaded = 0;

		bool operator<(const Coarse &p_other) const {
			const int gap = loaded - wanted;
			const int other_gap = p_other.loaded - p_other.wanted;
			return gap != other_gap ? gap > other_gap : candidate->state_rid < p_other.candidate->state_rid;
		}
	};
	LocalVector<Coarse> coarse;
	uint32_t seen = 0;
	uint32_t held_by_level = 0;
	uint32_t held_by_budget = 0;
	uint32_t failed = 0;
	uint32_t on_the_way = 0;
	uint32_t far_off = 0;
	uint32_t for_long = 0;
	uint32_t far_off_for_long = 0;
	uint64_t missing_bytes = 0;
	uint32_t cut_outs = 0;
	uint32_t coarse_cut_outs = 0;
	uint64_t cut_out_bytes = 0;
	for (const FitCandidate &candidate : fit_candidates) {
		const StreamingState *state = candidate.state;
		if (!state || state->requested_tick_msec == 0 || candidate.inactivity_msec > IN_VIEW_MSEC) {
			continue;
		}
		seen++;
		Coarse entry;
		entry.candidate = &candidate;
		entry.wanted = state->request_mip;
		entry.loaded = state->current_mip.load(std::memory_order_relaxed);
		if (state->cut_out_materials.load(std::memory_order_relaxed) > 0) {
			cut_outs++;
			coarse_cut_outs += entry.loaded > entry.wanted;
			cut_out_bytes += state->get_bytes_at_mip(entry.wanted);
		}
		if (entry.loaded <= entry.wanted) {
			continue;
		}
		if (state->failed_reloads.load(std::memory_order_relaxed) >= MAX_FAILED_RELOADS) {
			entry.reason = "reading failed";
			failed++;
		} else if (entry.loaded > candidate.target_mip) {
			entry.reason = "on the way";
			on_the_way++;
		} else if (candidate.target_mip > candidate.min_lod) {
			entry.reason = "budget";
			held_by_budget++;
		} else {
			entry.reason = "sharpest level allowed";
			held_by_level++;
		}
		const bool is_far_off = entry.loaded >= entry.wanted + 2;
		const bool is_for_long = state->coarse_since_msec > 0 && p_ticks_msec - state->coarse_since_msec >= LONG_MSEC;
		far_off += is_far_off;
		for_long += is_for_long;
		far_off_for_long += is_far_off && is_for_long;
		missing_bytes += state->get_bytes_at_mip(entry.wanted) - state->get_bytes_at_mip(entry.loaded);
		coarse.push_back(entry);
	}
	print_line(vformat("[GARDEN_TEX_COARSE] seen=%d too_coarse=%d sharpest_level_allowed=%d budget=%d failed=%d on_the_way=%d missing_mb=%d level=%d to %d budget_mb=%d two_levels=%d over_2s=%d two_levels_over_2s=%d cut_outs=%d cut_outs_too_coarse=%d cut_outs_wanted_mb=%d",
			(int64_t)seen, (int64_t)coarse.size(), (int64_t)held_by_level, (int64_t)held_by_budget, (int64_t)failed, (int64_t)on_the_way, (int64_t)(missing_bytes >> 20),
			(int64_t)_get_system_min_lod(), (int64_t)_get_system_max_lod(), setting_budget_enabled ? (int64_t)_get_memory_budget_mb() : (int64_t)-1,
			(int64_t)far_off, (int64_t)for_long, (int64_t)far_off_for_long, (int64_t)cut_outs, (int64_t)coarse_cut_outs, (int64_t)(cut_out_bytes >> 20)));
	if (names_wanted == 0 || coarse.is_empty()) {
		return;
	}

	coarse.sort();
	Array textures;
	for (uint32_t i = 0; i < MIN(names_wanted, coarse.size()); i++) {
		const StreamingState *state = coarse[i].candidate->state;
		textures.push_back(state->texture);
		textures.push_back(vformat("%dx%d loaded=%d wanted=%d (%s)", state->width, state->height, coarse[i].loaded, coarse[i].wanted, coarse[i].reason));
	}
	RS::get_singleton()->call_on_render_thread(callable_mp(this, &TextureStreaming::_print_coarse_textures).bind(textures));
}

void TextureStreaming::_print_coarse_textures(const Array &p_textures) {
	const RendererRD::TextureStorage *storage = RendererRD::TextureStorage::get_singleton();
	for (int i = 0; i + 1 < p_textures.size(); i += 2) {
		const RID texture = p_textures[i];
		if (storage->owns_texture(texture)) {
			print_line(vformat("[GARDEN_TEX_COARSE] %s %s", String(p_textures[i + 1]), storage->texture_get_path(texture)));
		}
	}
}

uint32_t TextureStreaming::rank_reload(uint8_t p_current, uint8_t p_target, uint64_t p_inactivity_msec, bool p_free_memory_first, uint64_t p_freed_bytes, bool p_is_preferred) {
	const bool sharpens = p_target < p_current;
	uint32_t gain = sharpens ? p_current - p_target : p_target - p_current;
	if (!sharpens && p_freed_bytes > 0) {
		gain = 0;
		for (uint64_t bytes = p_freed_bytes; bytes > 0; bytes >>= 1) {
			gain++;
		}
	}
	const uint32_t seen = p_inactivity_msec < IN_VIEW_MSEC ? 1 : 0;
	const uint32_t first = p_is_preferred && sharpens && seen ? 1u << 17 : 0u;
	return first | (sharpens != p_free_memory_first ? 1u << 16 : 0u) | ((sharpens ? seen : 1 - seen) << 8) | gain;
}

void TextureStreaming::keep_within_budget(LocalVector<ReloadRequest> &r_requests, uint64_t p_memory, uint64_t p_most) {
	struct FreesMore {
		bool operator()(const ReloadRequest &p_a, const ReloadRequest &p_b) const { return p_a.bytes != p_b.bytes ? p_a.bytes < p_b.bytes : p_a.state < p_b.state; }
	};
	LocalVector<ReloadRequest> sharpens;
	LocalVector<ReloadRequest> frees;
	for (const ReloadRequest &request : r_requests) {
		(request.bytes < 0 ? frees : sharpens).push_back(request);
	}
	frees.sort_custom<FreesMore>();
	r_requests.clear();
	int64_t memory = int64_t(p_memory);
	uint32_t next_free = 0;
	for (const ReloadRequest &request : sharpens) {
		while (next_free < frees.size() && memory + request.bytes > int64_t(p_most)) {
			memory += frees[next_free].bytes;
			r_requests.push_back(frees[next_free++]);
		}
		memory += request.bytes;
		r_requests.push_back(request);
	}
	while (next_free < frees.size()) {
		r_requests.push_back(frees[next_free++]);
	}
}

void TextureStreaming::_order_reloads(uint64_t p_memory, uint64_t p_most) {
	new_reloads.sort();
	if (p_most > 0) {
		keep_within_budget(new_reloads, p_memory, p_most);
	}
	bool wakes = false;
	{
		MutexLock lock(reload_order_mutex);
		SWAP(reload_order, new_reloads);
		reload_order_at = 0;
		wakes = !reload_order.is_empty() && !reload_step_queued;
		reload_step_queued = reload_step_queued || wakes;
	}
	new_reloads.clear();
	if (wakes) {
		io_command_queue.push_internal("_reload_step", this, &TextureStreaming::_reload_step);
	}
}

bool TextureStreaming::_reload_next() {
	RID state;
	{
		MutexLock lock(reload_order_mutex);
		if (reload_order_at >= reload_order.size()) {
			return false;
		}
		state = reload_order[reload_order_at++].state;
	}
	_do_texture_reload(state);
	return true;
}

void TextureStreaming::_reload_step() {
	if (!stopping.load(std::memory_order_relaxed)) {
		_reload_next();
	}
	{
		MutexLock lock(reload_order_mutex);
		reload_step_queued = !stopping.load(std::memory_order_relaxed) && reload_order_at < reload_order.size();
		if (!reload_step_queued) {
			return;
		}
	}
	io_command_queue.push_internal("_reload_step", this, &TextureStreaming::_reload_step);
}

void TextureStreaming::_texture_reload_thread_func(void *p_udata) {
	Thread::set_name("TexStreaming IO");

	TextureStreaming *tss = static_cast<TextureStreaming *>(p_udata);

	print_verbose("Texture Streaming i/o thread starting...");

	tss->_texture_reload_thread_main();
}

void TextureStreaming::_texture_reload_thread_main() {
	// Main loop: wait for commands and process them
	// wait_and_flush() returns false when exit is requested
	while (io_command_queue.wait_and_flush()) {
		// Commands are already flushed by wait_and_flush()
		// Add any per-iteration work here if needed
	}
}

void TextureStreaming::_do_texture_reload(RID p_state_rid) {
	if (stopping.load(std::memory_order_relaxed)) {
		return;
	}
	uint8_t target_mip = INVALID_MIP;
	{
		MutexLock<BinaryMutex> lock(reload_mutex);
		StreamingState *waiting = streaming_info_owner.get_or_null(p_state_rid);
		if (waiting == nullptr || waiting->removing.load(std::memory_order_relaxed)) {
			return;
		}
		target_mip = waiting->pending_reload_mip.exchange(INVALID_MIP, std::memory_order_relaxed);
		if (target_mip == INVALID_MIP || target_mip == waiting->current_mip.load(std::memory_order_relaxed)) {
			return;
		}
	}

	bool is_flushing = flushing_count.load(std::memory_order_relaxed) > 0;

	// Throttle I/O operations to limit disk/memory bandwidth usage.
	// Skip throttling during flush for immediate loading.
	if (!is_flushing && setting_max_ops_per_second > 0) {
		const uint64_t min_interval_usec = 1000000 / setting_max_ops_per_second;
		if (min_interval_usec > 0) {
			const uint64_t sleep_threshold_usec = 2000;
			next_io_op_ticks += min_interval_usec;
			const uint64_t current_ticks = OS::get_singleton()->get_ticks_usec();
			if (next_io_op_ticks > current_ticks) {
				const uint64_t ahead = next_io_op_ticks - current_ticks;
				if (ahead >= sleep_threshold_usec) {
					OS::get_singleton()->delay_usec(ahead);
				}
			} else {
				// reset so credit can't accumulate across I/O stalls.
				next_io_op_ticks = current_ticks;
			}
		}
	}

	const uint8_t next_mip = target_mip;
	StreamingState *state = nullptr;
	{
		MutexLock<BinaryMutex> lock(reload_mutex);
		state = streaming_info_owner.get_or_null(p_state_rid);
		if (state == nullptr || state->removing.load(std::memory_order_relaxed)) {
			return;
		}
		reloading_state = p_state_rid;
	}
	const uint64_t reload_begin = OS::get_singleton()->get_ticks_usec();
	const Variant result = state->reload_callable.call(next_mip);
	const bool failed = result.get_type() == Variant::BOOL && !bool(result);
	reload_usec += OS::get_singleton()->get_ticks_usec() - reload_begin;
	reloads_done++;

	MutexLock<BinaryMutex> lock(reload_mutex);
	reloading_state = RID();
	reload_done.notify_all();
	if (failed) {
		state->failed_reloads.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	state->failed_reloads.store(0, std::memory_order_relaxed);
	state->current_mip.store(next_mip, std::memory_order_relaxed);

	// If we haven't reached the target yet, requeue to keep stepping.
	// Re-read fit_mip in case the processing thread updated it since we started.
	uint8_t current_target = state->fit_mip.load(std::memory_order_relaxed);
	if (!state->removing.load(std::memory_order_relaxed) && next_mip != current_target) {
		uint8_t expected = INVALID_MIP;
		if (state->pending_reload_mip.compare_exchange_strong(expected, current_target, std::memory_order_relaxed)) {
			io_command_queue.push_internal("_do_texture_reload", this, &TextureStreaming::_do_texture_reload, p_state_rid);
		}
	}
}

void TextureStreaming::flush_texture_streaming() {
	print_verbose("Texture Streaming flush requested.");
	if (!feedback_buffer_thread.is_started()) {
		// Not running — nothing to flush, signal immediately.
		callable_mp(this, &TextureStreaming::_emit_flush_completed).call_deferred();
		return;
	}
	command_queue.push_internal("_flush_texture_streaming_impl", this, &TextureStreaming::_flush_texture_streaming_impl);
}

void TextureStreaming::_flush_texture_streaming_impl() {
	flushing_count.fetch_add(1, std::memory_order_relaxed);

	// Run a full feedback processing cycle to set fit_mip targets and queue reloads.
	uint64_t ticks_msec = OS::get_singleton()->get_ticks_msec();
	_feedback_buffer_process(ticks_msec);

	// Push a fence to the I/O thread. Since flushing_count > 0, all reloads queued above
	// will jump directly to their target mip. The fence fires after they all complete.
	io_command_queue.push_internal("_flush_fence", this, &TextureStreaming::_flush_fence);
}

void TextureStreaming::_flush_fence() {
	uint32_t left = 0;
	{
		MutexLock lock(reload_order_mutex);
		left = reload_order.size() - reload_order_at;
	}
	while (left > 0 && !stopping.load(std::memory_order_relaxed) && _reload_next()) {
		left--;
	}
	flushing_count.fetch_sub(1, std::memory_order_relaxed);
	callable_mp(this, &TextureStreaming::_emit_flush_completed).call_deferred();
}

void TextureStreaming::_emit_flush_completed() {
	print_verbose("Texture Streaming flush completed.");
	emit_signal(SNAME("flush_completed"));
}
