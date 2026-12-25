/**************************************************************************/
/*  rendering_server_default.cpp                                          */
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

#include "rendering_server_default.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/profiling/profiling.h"
#include "servers/display/display_server.h"
#include "servers/rendering/gi_light_query.h"
#include "servers/rendering/renderer_canvas_cull.h"
#include "servers/rendering/renderer_scene_cull.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server_globals.h"

#ifndef XR_DISABLED
#include "servers/xr/xr_server.h"
#endif

// careful, these may run in different threads than the rendering server

int RenderingServerDefault::changes = 0;

/* FREE */

void RenderingServerDefault::_free(RID p_rid) {
	if (unlikely(p_rid.is_null())) {
		return;
	}
	if (RSG::utilities->free(p_rid)) {
		return;
	}
	if (RSG::canvas->free(p_rid)) {
		return;
	}
	if (RSG::viewport->free(p_rid)) {
		return;
	}
	if (RSG::scene->free(p_rid)) {
		return;
	}
}

void RenderingServerDefault::_queue_background_free(RID p_rid) {
	if (p_rid.is_null()) {
		return;
	}
	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	MutexLock lock(background_free_mutex);
	background_free_queue.push_back({ p_rid, now });
}

uint64_t RenderingServerDefault::_mark_background_frees() {
	MutexLock lock(background_free_mutex);
	const uint32_t waiting = background_free_queue.size() - background_free_head;
	return waiting > 0 ? background_free_popped + waiting : 0;
}

void RenderingServerDefault::_spend_background_free_budget() {
	const uint64_t budget = (background_free_stopped || Engine::get_singleton()->is_editor_hint()) ? 0 : MAX(0, GLOBAL_GET_CACHED(int, "rendering/limits/time/background_free_budget_usec"));
	background_free_enabled.store(budget > 0, std::memory_order_relaxed);
	background_free_from_main.store(budget > 0 && GLOBAL_GET_CACHED(bool, "rendering/limits/time/background_free_from_main_thread"), std::memory_order_relaxed);
	const uint64_t frees = _mark_background_frees();
	if (frees == 0) {
		return;
	}
	if (create_thread) {
		command_queue.push(this, &RenderingServerDefault::_run_background_frees, frees, budget);
	} else if (!CommandQueueMT::is_flushing_on_this_thread()) {
		command_queue.flush_if_pending();
		_run_background_frees(frees, budget);
	}
}

void RenderingServerDefault::finish_background_frees() {
	background_free_stopped = true;
	_spend_background_free_budget();
}

void RenderingServerDefault::_run_background_frees(uint64_t p_until, uint64_t p_budget_usec) {
	static const bool print_stats = OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0;
	const uint64_t start = OS::get_singleton()->get_ticks_usec();
	uint64_t budget = p_budget_usec;
	uint32_t waiting = 0;
	uint64_t oldest = 0;
	{
		MutexLock lock(background_free_mutex);
		waiting = background_free_queue.size() - background_free_head;
		if (waiting > 0) {
			oldest = start - MIN(start, background_free_queue[background_free_head].queued_usec);
		}
	}
	if (waiting > BACKGROUND_FREE_MAX_COUNT || oldest > BACKGROUND_FREE_MAX_AGE_USEC) {
		background_free_steps++;
	} else if (background_free_steps > 0) {
		background_free_steps--;
	}
	const uint32_t steps = background_free_steps;
	budget += budget * steps;

	uint32_t freed = 0;
	uint64_t now = start;
	while (p_budget_usec == 0 || now - start < budget) {
		RID rid;
		{
			MutexLock lock(background_free_mutex);
			if (background_free_head >= background_free_queue.size() || background_free_popped >= p_until) {
				break;
			}
			rid = background_free_queue[background_free_head++].rid;
			background_free_popped++;
			if (background_free_head == background_free_queue.size()) {
				background_free_queue.clear();
				background_free_head = 0;
				background_free_steps = 0;
			} else if (background_free_head >= 4096 && background_free_head * 2 >= background_free_queue.size()) {
				const uint32_t left = background_free_queue.size() - background_free_head;
				for (uint32_t i = 0; i < left; i++) {
					background_free_queue[i] = background_free_queue[background_free_head + i];
				}
				background_free_queue.resize(left);
				background_free_head = 0;
			}
		}
		if (p_budget_usec > 0 && RSG::material_storage->shader_has_unfinished_pipelines(rid)) {
			_queue_background_free(rid);
		} else {
			_free(rid);
			freed++;
		}
		now = OS::get_singleton()->get_ticks_usec();
	}

	if (likely(!print_stats)) {
		return;
	}
	BackgroundFreeStats &st = background_free_stats;
	st.used_usec += now - start;
	st.worst_usec = MAX(st.worst_usec, now - start);
	st.oldest_usec = MAX(st.oldest_usec, oldest);
	st.longest = MAX(st.longest, waiting);
	st.freed += freed;
	st.steps = MAX(st.steps, steps);
	if (now - st.last_print_usec >= 1000000) {
		if (st.freed > 0) {
			print_line(vformat("[GARDEN_FREE_QUEUE] freed=%d longest=%d oldest=%.1fms used=%.2fms worst_frame=%.2fms steps=%d",
					(int)st.freed, (int)st.longest, (double)st.oldest_usec * 0.001, (double)st.used_usec * 0.001, (double)st.worst_usec * 0.001, (int)st.steps));
		}
		st = BackgroundFreeStats();
		st.last_print_usec = now;
	}
}

/* EVENT QUEUING */

void RenderingServerDefault::request_frame_drawn_callback(const Callable &p_callable) {
	frame_drawn_callbacks.push_back(p_callable);
}

void RenderingServerDefault::_draw(bool p_swap_buffers, double frame_step, double p_unscaled_step) {
	static const uint64_t garden_draw_stall_usec = []() -> uint64_t {
		String env = OS::get_singleton() ? OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS") : String();
		return env.to_float() > 0.0 ? 5000 : 0;
	}();
	RenderFrameTimes &times = RSG::frame_times;
	static const bool split_enabled = OS::get_singleton()->get_environment("OPENCW_RCPU_SPLIT") == "1";
	times.enabled = split_enabled;
	const bool timing = garden_draw_stall_usec > 0 || split_enabled;
	const uint64_t gd_t0 = unlikely(timing) ? OS::get_singleton()->get_ticks_usec() : 0;
#ifdef RD_ENABLED
	if (unlikely(draw_input_usec != 0) && RD::get_singleton()) {
		RD::get_singleton()->set_frame_input_usec(draw_input_usec);
	}
#endif
	GodotProfileZoneGroupedFirst(_profile_zone, "rasterizer->begin_frame");
	RSG::rasterizer->advance_unscaled_time(p_unscaled_step);
	RSG::rasterizer->begin_frame(frame_step);
	const uint64_t gd_t1 = unlikely(timing) ? OS::get_singleton()->get_ticks_usec() : 0;

	TIMESTAMP_BEGIN()

	uint64_t time_usec = OS::get_singleton()->get_ticks_usec();

	RENDER_TIMESTAMP("Prepare Render Frame");

#ifndef XR_DISABLED
	GodotProfileZoneGrouped(_profile_zone, "xr_server->pre_render");
	XRServer *xr_server = XRServer::get_singleton();
	if (xr_server != nullptr) {
		// Let XR server know we're about to render a frame.
		xr_server->pre_render();
	}
#endif // XR_DISABLED

	GodotProfileZoneGrouped(_profile_zone, "viewport->prepare_occlusion");
	RSG::viewport->prepare_occlusion();

	GodotProfileZoneGrouped(_profile_zone, "scene->update");
	RSG::scene->update();
	const uint64_t gd_t2 = unlikely(timing) ? OS::get_singleton()->get_ticks_usec() : 0;
	GodotProfileZoneGrouped(_profile_zone, "canvas->update");
	RSG::canvas->update();

	frame_setup_time.store(double(OS::get_singleton()->get_ticks_usec() - time_usec) / 1000.0, std::memory_order_relaxed);

	GodotProfileZoneGrouped(_profile_zone, "particles_storage->update_particles");
	RSG::particles_storage->update_particles();

	GodotProfileZoneGrouped(_profile_zone, "scene->render_probes");
	RSG::scene->render_probes();
	const uint64_t gd_t3 = unlikely(timing) ? OS::get_singleton()->get_ticks_usec() : 0;

	GodotProfileZoneGrouped(_profile_zone, "viewport->draw_viewports");
	RSG::viewport->draw_viewports(p_swap_buffers);
	const uint64_t gd_t4 = unlikely(timing) ? OS::get_singleton()->get_ticks_usec() : 0;

	GodotProfileZoneGrouped(_profile_zone, "canvas_render->update");
	RSG::canvas_render->update();
	const uint64_t gd_t4b = unlikely(timing) ? OS::get_singleton()->get_ticks_usec() : 0;

	GodotProfileZoneGrouped(_profile_zone, "rasterizer->end_frame");
	RSG::rasterizer->end_frame(p_swap_buffers);
	RENDER_TIMESTAMP("Update Between Pictures");
	const uint64_t gd_t5 = unlikely(timing) ? OS::get_singleton()->get_ticks_usec() : 0;

#ifndef XR_DISABLED
	if (xr_server != nullptr) {
		GodotProfileZone("xr_server->end_frame");
		// let our XR server know we're done so we can get our frame timing
		xr_server->end_frame();
	}
#endif // XR_DISABLED

	GodotProfileZoneGrouped(_profile_zone, "update_visibility_notifiers");
	RSG::canvas->update_visibility_notifiers();
	RSG::scene->update_visibility_notifiers();

	GodotProfileZoneGrouped(_profile_zone, "post_draw_steps");
	if (create_thread) {
		callable_mp(this, &RenderingServerDefault::_run_post_draw_steps).call_deferred();
	} else {
		_run_post_draw_steps();
	}
	if (unlikely(timing)) {
		const uint64_t gd_t6 = OS::get_singleton()->get_ticks_usec();
		if (split_enabled) {
			if (times.last_draw_end != 0) {
				times.usec[RenderFrameTimes::PART_BETWEEN_DRAWS] += gd_t0 - times.last_draw_end;
			}
			times.usec[RenderFrameTimes::PART_BEGIN] += gd_t1 - gd_t0;
			times.usec[RenderFrameTimes::PART_SCENE_UPDATE] += gd_t2 - gd_t1;
			times.usec[RenderFrameTimes::PART_CANVAS_AND_PROBES] += gd_t3 - gd_t2;
			times.usec[RenderFrameTimes::PART_VIEWPORTS] += gd_t4 - gd_t3;
			times.usec[RenderFrameTimes::PART_CANVAS_END] += gd_t4b - gd_t4;
			times.usec[RenderFrameTimes::PART_END_FRAME] += gd_t5 - gd_t4b;
			times.usec[RenderFrameTimes::PART_POST] += gd_t6 - gd_t5;
			times.last_draw_end = gd_t6;
			times.frames++;
			if (gd_t6 - times.last_print >= 1000000) {
				static const char *names[RenderFrameTimes::PART_MAX] = { "between", "begin", "scene_update", "canvas_probes", "visibility", "cull_setup", "cull", "meshes", "shadow_lists", "render_scene", "canvas", "to_screen", "viewports", "canvas_end", "end_frame", "post" };
				String line = vformat("[GARDEN_FRAME_TIMES] frames=%d", (int64_t)times.frames);
				for (int i = 0; i < RenderFrameTimes::PART_MAX; i++) {
					line += vformat(" %s=%.3f", names[i], (double)times.usec[i] * 0.001 / (double)times.frames);
					times.usec[i] = 0;
				}
				line += vformat(" cull_instances=%d cull_chunks=%d", times.cull_instances, times.cull_chunks);
				times.cull_instances = times.cull_chunks = 0;
				print_line(line);
				times.frames = 0;
				times.last_print = gd_t6;
			}
		}
		if (garden_draw_stall_usec > 0 && (gd_t6 - gd_t0) >= garden_draw_stall_usec) {
			print_line(vformat("[GARDEN_DRAW_STALL] total=%.2fms begin=%.2fms scene_upd=%.2fms probes=%.2fms vp=%.2fms end=%.2fms post=%.2fms of_end_canvas=%.2fms",
					(double)(gd_t6 - gd_t0) * 0.001,
					(double)(gd_t1 - gd_t0) * 0.001,
					(double)(gd_t2 - gd_t1) * 0.001,
					(double)(gd_t3 - gd_t2) * 0.001,
					(double)(gd_t4 - gd_t3) * 0.001,
					(double)(gd_t5 - gd_t4) * 0.001,
					(double)(gd_t6 - gd_t5) * 0.001,
					(double)(gd_t4b - gd_t4) * 0.001));
		}
	}

	if (RSG::utilities->get_captured_timestamps_count()) {
		GodotProfileZoneGrouped(_profile_zone, "frame_profile");
		Vector<RenderingServerTypes::FrameProfileArea> new_profile;
		if (RSG::utilities->capturing_timestamps) {
			new_profile.resize(RSG::utilities->get_captured_timestamps_count());
		}

		uint64_t base_cpu = RSG::utilities->get_captured_timestamp_cpu_time(0);
		uint64_t base_gpu = RSG::utilities->get_captured_timestamp_gpu_time(0);
		for (uint32_t i = 0; i < RSG::utilities->get_captured_timestamps_count(); i++) {
			uint64_t time_cpu = RSG::utilities->get_captured_timestamp_cpu_time(i);
			uint64_t time_gpu = RSG::utilities->get_captured_timestamp_gpu_time(i);

			String name = RSG::utilities->get_captured_timestamp_name(i);

			if (name.begins_with("vp_")) {
				RSG::viewport->handle_timestamp(name, time_cpu, time_gpu);
			}

			if (RSG::utilities->capturing_timestamps) {
				new_profile.write[i].gpu_msec = double((time_gpu - base_gpu) / 1000) / 1000.0;
				new_profile.write[i].cpu_msec = double(time_cpu - base_cpu) / 1000.0;
				new_profile.write[i].name = RSG::utilities->get_captured_timestamp_name(i);
			}
		}

		frame_profile = new_profile;
	}

	frame_profile_frame = RSG::utilities->get_captured_timestamps_frame();

	if (print_gpu_profile) {
		GodotProfileZoneGrouped(_profile_zone, "gpu_profile");
		if (print_frame_profile_ticks_from == 0) {
			print_frame_profile_ticks_from = OS::get_singleton()->get_ticks_usec();
		}
		double total_time = 0.0;
		static const bool print_groups = !OS::get_singleton()->get_environment("GARDEN_GPU_PROFILE_GROUPS").is_empty();

		for (int i = 0; i < frame_profile.size() - 1; i++) {
			String name = frame_profile[i].name;
			if (!print_groups && (name[0] == '<' || name[0] == '>')) {
				continue;
			}

			double time = frame_profile[i + 1].gpu_msec - frame_profile[i].gpu_msec;

			if (print_gpu_profile_task_time.has(name)) {
				print_gpu_profile_task_time[name] += time;
			} else {
				print_gpu_profile_task_time[name] = time;
			}
		}

		if (frame_profile.size()) {
			total_time = frame_profile[frame_profile.size() - 1].gpu_msec;
		}

		uint64_t ticks_elapsed = OS::get_singleton()->get_ticks_usec() - print_frame_profile_ticks_from;
		print_frame_profile_frame_count++;
		if (ticks_elapsed > 1000000) {
			print_line("GPU PROFILE (total " + rtos(total_time) + "ms): ");

			const float print_threshold = print_groups ? 0.001 : 0.01;
			for (const KeyValue<String, float> &E : print_gpu_profile_task_time) {
				double time = E.value / double(print_frame_profile_frame_count);
				if (time > print_threshold) {
					print_line("\t-" + E.key + ": " + rtos(time) + "ms");
				}
			}
			print_gpu_profile_task_time.clear();
			print_frame_profile_ticks_from = OS::get_singleton()->get_ticks_usec();
			print_frame_profile_frame_count = 0;
		}
	}

	GodotProfileZoneGrouped(_profile_zone, "memory_info");
	const uint64_t memory_begin = unlikely(timing) ? OS::get_singleton()->get_ticks_usec() : 0;
	RSG::utilities->update_memory_info();
	if (unlikely(timing) && OS::get_singleton()->get_ticks_usec() - memory_begin >= 2000) {
		print_line(vformat("[GARDEN_DRAW_GAP] memory_info=%.2fms", (double)(OS::get_singleton()->get_ticks_usec() - memory_begin) * 0.001));
	}
}

void RenderingServerDefault::_run_post_draw_steps() {
	while (frame_drawn_callbacks.front()) {
		Callable c = frame_drawn_callbacks.front()->get();
		Variant result;
		Callable::CallError ce;
		c.callp(nullptr, 0, result, ce);
		if (ce.error != Callable::CallError::CALL_OK) {
			String err = Variant::get_callable_error_text(c, nullptr, 0, ce);
			ERR_PRINT("Error calling frame drawn function: " + err);
		}

		frame_drawn_callbacks.pop_front();
	}

	emit_signal(SNAME("frame_post_draw"));
}

double RenderingServerDefault::get_frame_setup_time_cpu() const {
	return frame_setup_time.load(std::memory_order_relaxed);
}

bool RenderingServerDefault::has_changed() const {
	return changes > 0;
}

void RenderingServerDefault::_init() {
	RSG::threaded = create_thread;

	RSG::canvas = memnew(RendererCanvasCull);
	RSG::viewport = memnew(RendererViewport);
	RendererSceneCull *sr = memnew(RendererSceneCull);
	RSG::camera_attributes = memnew(RendererCameraAttributes);
	RSG::scene = sr;
	RSG::rasterizer = RendererCompositor::create();
	RSG::utilities = RSG::rasterizer->get_utilities();
	RSG::rasterizer->initialize();
	RSG::light_storage = RSG::rasterizer->get_light_storage();
	RSG::material_storage = RSG::rasterizer->get_material_storage();
	RSG::mesh_storage = RSG::rasterizer->get_mesh_storage();
	RSG::particles_storage = RSG::rasterizer->get_particles_storage();
	RSG::texture_storage = RSG::rasterizer->get_texture_storage();
	RSG::gi = RSG::rasterizer->get_gi();
	RSG::fog = RSG::rasterizer->get_fog();
	RSG::canvas_render = RSG::rasterizer->get_canvas();
	sr->set_scene_render(RSG::rasterizer->get_scene());
}

void RenderingServerDefault::_finish() {
	if (test_cube.is_valid()) {
		free_rid(test_cube);
	}

	RSG::canvas->finalize();
	memdelete(RSG::canvas);
	RSG::rasterizer->finalize();
	memdelete(RSG::viewport);
	memdelete(RSG::rasterizer);
	memdelete(RSG::scene);
	memdelete(RSG::camera_attributes);
}

void RenderingServerDefault::init() {
	if (create_thread) {
		print_verbose("RenderingServerWrapMT: Starting render thread");
		DisplayServer::get_singleton()->release_rendering_thread();
		WorkerThreadPool::TaskID tid = WorkerThreadPool::get_singleton()->add_task(callable_mp(this, &RenderingServerDefault::_thread_loop), true, "Rendering Server pump task", true);
		command_queue.set_pump_task_id(tid);
		command_queue.push(this, &RenderingServerDefault::_assign_mt_ids, tid);
		command_queue.push_and_sync(this, &RenderingServerDefault::_init);
		DEV_ASSERT(server_task_id == tid);
	} else {
		server_thread = Thread::MAIN_ID;
		_init();
	}
}

void RenderingServerDefault::finish() {
	background_free_enabled.store(false);
	background_free_from_main.store(false);
	const uint64_t background_frees = _mark_background_frees();
	if (create_thread) {
		command_queue.push(this, &RenderingServerDefault::_run_background_frees, background_frees, (uint64_t)0);
		command_queue.push(this, &RenderingServerDefault::_finish);
		command_queue.push(this, &RenderingServerDefault::_thread_exit);
		command_queue.wake_pump();
		if (server_task_id != WorkerThreadPool::INVALID_TASK_ID) {
			WorkerThreadPool::get_singleton()->wait_for_task_completion(server_task_id);
			server_task_id = WorkerThreadPool::INVALID_TASK_ID;
		}
		server_thread = Thread::MAIN_ID;

#ifdef RD_ENABLED
		RenderingDevice *rd = RenderingDevice::get_singleton();
		if (rd) {
			// The render thread has exited(see the wait above) so the main thread needs to take
			// over ownership of the render device. See _assign_mt_ids for the init side.
			rd->make_current();
		}
#endif // RD_ENABLED
	} else {
		if (background_frees > 0) {
			command_queue.flush_if_pending();
			_run_background_frees(background_frees, 0);
		}
		_finish();
	}
}

/* STATUS INFORMATION */

uint64_t RenderingServerDefault::get_rendering_info(RSE::RenderingInfo p_info) {
	if (p_info == RSE::RENDERING_INFO_TOTAL_OBJECTS_IN_FRAME) {
		return RSG::viewport->get_total_objects_drawn();
	} else if (p_info == RSE::RENDERING_INFO_TOTAL_PRIMITIVES_IN_FRAME) {
		return RSG::viewport->get_total_primitives_drawn();
	} else if (p_info == RSE::RENDERING_INFO_TOTAL_DRAW_CALLS_IN_FRAME) {
		return RSG::viewport->get_total_draw_calls_used();
	} else if (p_info == RSE::RENDERING_INFO_PIPELINE_COMPILATIONS_CANVAS) {
		return RSG::canvas_render->get_pipeline_compilations(RSE::PIPELINE_SOURCE_CANVAS);
	} else if (p_info == RSE::RENDERING_INFO_PIPELINE_COMPILATIONS_MESH) {
		return RSG::canvas_render->get_pipeline_compilations(RSE::PIPELINE_SOURCE_MESH) + RSG::scene->get_pipeline_compilations(RSE::PIPELINE_SOURCE_MESH);
	} else if (p_info == RSE::RENDERING_INFO_PIPELINE_COMPILATIONS_SURFACE) {
		return RSG::scene->get_pipeline_compilations(RSE::PIPELINE_SOURCE_SURFACE);
	} else if (p_info == RSE::RENDERING_INFO_PIPELINE_COMPILATIONS_DRAW) {
		return RSG::canvas_render->get_pipeline_compilations(RSE::PIPELINE_SOURCE_DRAW) + RSG::scene->get_pipeline_compilations(RSE::PIPELINE_SOURCE_DRAW);
	} else if (p_info == RSE::RENDERING_INFO_PIPELINE_COMPILATIONS_SPECIALIZATION) {
		return RSG::canvas_render->get_pipeline_compilations(RSE::PIPELINE_SOURCE_SPECIALIZATION) + RSG::scene->get_pipeline_compilations(RSE::PIPELINE_SOURCE_SPECIALIZATION);
	}
	return RSG::utilities->get_rendering_info(p_info);
}

RenderingDeviceEnums::DeviceType RenderingServerDefault::get_video_adapter_type() const {
	return RSG::utilities->get_video_adapter_type();
}

void RenderingServerDefault::set_frame_profiling_enabled(bool p_enable) {
	RSG::utilities->capturing_timestamps = p_enable;
}

uint64_t RenderingServerDefault::get_frame_profile_frame() {
	return frame_profile_frame;
}

Array RenderingServerDefault::viewport_gi_light_query_results(RID p_viewport) const {
	GiLightQuery *light_query = GiLightQuery::get_singleton();
	return light_query->get_results(p_viewport, OS::get_singleton()->get_ticks_usec(), light_query->get_frame());
}

Vector<RenderingServerTypes::FrameProfileArea> RenderingServerDefault::get_frame_profile() {
	return frame_profile;
}

/* TESTING */

Color RenderingServerDefault::get_default_clear_color() {
	return RSG::texture_storage->get_default_clear_color();
}

void RenderingServerDefault::set_default_clear_color(const Color &p_color) {
	RSG::texture_storage->set_default_clear_color(p_color);
}

#ifndef DISABLE_DEPRECATED
bool RenderingServerDefault::has_feature(RSE::Features p_feature) const {
	return false;
}
#endif

void RenderingServerDefault::sdfgi_set_debug_probe_select(const Vector3 &p_position, const Vector3 &p_dir) {
	RSG::scene->sdfgi_set_debug_probe_select(p_position, p_dir);
}

void RenderingServerDefault::set_print_gpu_profile(bool p_enable) {
	RSG::utilities->capturing_timestamps = p_enable;
	print_gpu_profile = p_enable;
}

RID RenderingServerDefault::get_test_cube() {
	if (!test_cube.is_valid()) {
		test_cube = _make_test_cube();
	}
	return test_cube;
}

bool RenderingServerDefault::has_os_feature(const String &p_feature) const {
	if (RSG::utilities) {
		return RSG::utilities->has_os_feature(p_feature);
	} else {
		return false;
	}
}

void RenderingServerDefault::set_debug_generate_wireframes(bool p_generate) {
	RSG::utilities->set_debug_generate_wireframes(p_generate);
}

bool RenderingServerDefault::is_low_end() const {
	return RendererCompositor::is_low_end();
}

Size2i RenderingServerDefault::get_maximum_viewport_size() const {
	if (RSG::utilities) {
		return RSG::utilities->get_maximum_viewport_size();
	} else {
		return Size2i();
	}
}

void RenderingServerDefault::_assign_mt_ids(WorkerThreadPool::TaskID p_pump_task_id) {
	server_thread = Thread::get_caller_id();
	server_task_id = p_pump_task_id;

#ifdef RD_ENABLED
	RenderingDevice *rd = RenderingDevice::get_singleton();
	if (rd) {
		// This is needed because the main RD is created on the main thread.
		rd->make_current();
	}
#endif // RD_ENABLED
}

void RenderingServerDefault::_thread_exit() {
	exit = true;
}

void RenderingServerDefault::_thread_loop() {
	DisplayServer::get_singleton()->gl_window_make_current(DisplayServerEnums::MAIN_WINDOW_ID); // Move GL to this thread.
	OS::get_singleton()->set_thread_off_frame_cores(false);

	while (!exit) {
		const uint64_t sync_log_t0 = unlikely(CommandQueueSyncLog::is_enabled()) ? CommandQueueSyncLog::now_ns() : 0;
		WorkerThreadPool::get_singleton()->yield();
		if (unlikely(sync_log_t0 != 0)) {
			CommandQueueSyncLog::record_pump_idle(CommandQueueSyncLog::now_ns() - sync_log_t0);
		}
		command_queue.flush_all();
	}

	DisplayServer::get_singleton()->release_rendering_thread();
}

/* INTERPOLATION */

void RenderingServerDefault::set_physics_interpolation_enabled(bool p_enabled) {
	RSG::canvas->set_physics_interpolation_enabled(p_enabled);
	RSG::scene->set_physics_interpolation_enabled(p_enabled);
}

/* EVENT QUEUING */

void RenderingServerDefault::sync() {
	if (Thread::is_main_thread()) {
		const uint64_t frame = Engine::get_singleton()->get_process_frames();
		if (!drawn_since_sync && frame != last_sync_free_frame) {
			last_sync_free_frame = frame;
			_spend_background_free_budget();
		}
		drawn_since_sync = false;
	}
	if (create_thread) {
		CommandQueueSyncLog::call_name = "frame_end_sync";
		command_queue.sync();
	} else {
		command_queue.flush_all(); // Flush all pending from other threads.
	}
	if (unlikely(CommandQueueSyncLog::is_enabled()) && Thread::is_main_thread()) {
		CommandQueueSyncLog::frame_mark();
	}
}

void RenderingServerDefault::draw(bool p_present, double frame_step) {
	ERR_FAIL_COND_MSG(!Thread::is_main_thread(), "Manually triggering the draw function from the RenderingServer can only be done on the main thread. Call this function from the main thread or use call_deferred().");
	// Needs to be done before changes is reset to 0, to not force the editor to redraw.
	static const bool log_gaps = OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0;
	const uint64_t signal_begin = log_gaps ? OS::get_singleton()->get_ticks_usec() : 0;
	RS::get_singleton()->emit_signal(SNAME("frame_pre_draw"));
	if (log_gaps && OS::get_singleton()->get_ticks_usec() - signal_begin >= 5000) {
		print_line(vformat("[GARDEN_DRAW_GAP] frame_pre_draw=%.2fms", (double)(OS::get_singleton()->get_ticks_usec() - signal_begin) * 0.001));
	}
	changes = 0;
	drawn_since_sync = true;
	draw_input_usec = log_gaps ? Engine::get_singleton()->get_frame_ticks() : 0;
	_spend_background_free_budget();
	const double unscaled_step = Engine::get_singleton()->get_process_step();
	if (create_thread) {
		command_queue.push(this, &RenderingServerDefault::_draw, p_present, frame_step, unscaled_step);
		command_queue.wake_pump();
	} else {
		_draw(p_present, frame_step, unscaled_step);
	}
}

void RenderingServerDefault::tick() {
	RSG::canvas->tick();
	RSG::scene->tick();
}

void RenderingServerDefault::pre_draw(bool p_will_draw) {
	RSG::scene->pre_draw(p_will_draw);
}

void RenderingServerDefault::_call_on_render_thread(const Callable &p_callable) {
	p_callable.call();
}

RenderingServerDefault::RenderingServerDefault(bool p_create_thread) {
	RenderingServer::init();

	create_thread = p_create_thread;
	command_queue.set_debug_name("rendering");
	command_queue.set_wake_batch_bytes(MAX(0, (int)GLOBAL_GET("rendering/driver/threads/command_wake_batch_kb")) * 1024);
}

RenderingServerDefault::~RenderingServerDefault() {
}
