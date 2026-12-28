/**************************************************************************/
/*  direct_shadows_render.cpp                                             */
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

#ifdef MODULE_GARDENCORE_ENABLED
#include "GardenCore/rendering/gi_stack/ray_scene.h"
#endif

using namespace RendererRD;

bool DirectShadows::process(const FrameInput &p_input, DirectLightTable &p_table) {
#ifndef MODULE_GARDENCORE_ENABLED
	return false;
#else
	const bool prepared = lamps_prepared;
	lamps_prepared = false;
	const bool discard_history = p_input.render_buffers.is_valid() && p_input.render_buffers->get_history_discard();
	if (discard_history && p_input.render_buffers->has_custom_data(RB_SCOPE_DIRECT_SHADOWS)) {
		Ref<ViewportData> existing = p_input.render_buffers->get_custom_data(RB_SCOPE_DIRECT_SHADOWS);
		if (existing.is_valid()) {
			existing->last_frame = 0;
		}
	}
	RayScene *ray_scene = RayScene::get_singleton();
	if (!ray_scene || !ray_scene->is_ready()) {
		return false;
	}
	_ensure_shaders();
	const bool hardware = ray_scene->uses_hardware();
	if (hardware && !_ensure_hw()) {
		ray_scene->refuse_hardware("the direct shadow shader or its pipeline could not be made");
		return false;
	}
	if (!hardware) {
		_ensure_trace();
	}

	RD *rd = RD::get_singleton();
	Settings settings = get_project_settings();
	const bool external = p_input.entries.is_valid();
	const bool emitters = external && p_input.emitter_samples.is_valid();
	if (external) {
		const uint32_t entries = p_input.head_entries + p_input.tail_samples + 1 + (emitters ? 1 : 0);
		ERR_FAIL_COND_V_MSG(p_input.tail_samples == 0 || entries > 8, false, "External direct entries need at least one tail sample and at most 7 head and tail entries.");
		settings.entries = entries;
	}
	Ref<ViewportData> viewport = _viewport(p_input.render_buffers);
	const bool emitter_visibility_traced = emitters && bool(GLOBAL_GET("rendering/global_illumination/direct/resampled/emitters/visibility")) && !bool(GLOBAL_GET("rendering/global_illumination/direct/resampled/emitters/spatial"));
	const bool emitter_gate = !emitters || emitter_visibility_traced;
	if (external && settings.half_resampled && !emitter_gate && !half_gate_printed) {
		half_gate_printed = true;
		print_line("Direct shadows: trace_resolution_resampled Half runs at Full while resampled emitters are on and rendering/global_illumination/direct/resampled/emitters/visibility is off or rendering/global_illumination/direct/resampled/emitters/spatial is on.");
	}
	const bool wants_quarter = external ? (settings.wants_half_resampled() && emitter_gate && _ensure_half()) : (settings.wants_quarter() && quarter_valid);
	const bool quarter = wants_quarter && (hardware ? _ensure_quarter_hw(external) : _ensure_quarter(external));
	_ensure_textures(p_input.render_buffers, viewport, settings, quarter, quarter && external);

	const Size2i frame_size = p_input.render_buffers->get_internal_size();
	if (p_input.frame != size_frame) {
		size_frame = p_input.frame;
		largest_size_before = largest_size;
		largest_size = frame_size;
	} else if (frame_size.x * frame_size.y > largest_size.x * largest_size.y) {
		largest_size = frame_size;
	}

	if (viewport->table_generation != p_input.table_generation || discard_history) {
		viewport->table_generation = p_input.table_generation;
		viewport->last_frame = 0;
	}
	viewport->flip = !viewport->flip;

	if (!prepared) {
		prepare_lamps(p_input, p_table);
		lamps_prepared = false;
	}
	viewport->counted = !lamps_dump_request.is_empty() && lamps_dump_request != served_request;

	const Size2i size = p_input.render_buffers->get_internal_size();
	const Projection inverse = p_input.projection.inverse();
	const Projection prev_view_from_view = Projection(viewport->last_camera.affine_inverse() * p_input.camera);

	Params params = {};
	for (int c = 0; c < 4; c++) {
		for (int r = 0; r < 4; r++) {
			params.inv_projection[c * 4 + r] = float(inverse.columns[c][r]);
			params.prev_view_from_view[c * 4 + r] = float(prev_view_from_view.columns[c][r]);
			params.prev_projection[c * 4 + r] = float(viewport->last_projection.columns[c][r]);
		}
	}
	for (int r = 0; r < 3; r++) {
		params.camera_basis[r * 4 + 0] = float(p_input.camera.basis.rows[r][0]);
		params.camera_basis[r * 4 + 1] = float(p_input.camera.basis.rows[r][1]);
		params.camera_basis[r * 4 + 2] = float(p_input.camera.basis.rows[r][2]);
		params.region_half[r] = float(p_input.region_half[r]);
	}
	params.bias = float(GLOBAL_GET("rendering/global_illumination/direct/ray_bias")) + settings.emitter_shorten;
	params.size[0] = viewport->grid.x;
	params.size[1] = viewport->grid.y;
	params.full_size[0] = size.x;
	params.full_size[1] = size.y;
	const Vector2 jitter_delta = (viewport->last_jitter - p_input.jitter) * Vector2(size) * 0.5f;
	params.jitter_delta[0] = float(jitter_delta.x);
	params.jitter_delta[1] = float(jitter_delta.y);
	params.pixel_size[0] = 1.0f / size.x;
	params.pixel_size[1] = 1.0f / size.y;
	const uint32_t cluster_screen_width = Math::division_round_up(uint32_t(size.x), p_input.cluster_size);
	const uint32_t cluster_screen_height = Math::division_round_up(uint32_t(size.y), p_input.cluster_size);
	params.cluster_shift = Math::get_shift_from_power_of_2(p_input.cluster_size);
	params.max_cluster_element_count_div_32 = p_input.cluster_max_elements / 32;
	params.cluster_type_size = cluster_screen_width * cluster_screen_height * (params.max_cluster_element_count_div_32 + 32);
	params.cluster_width = cluster_screen_width;
	params.z_far = p_input.z_far;
	params.frame = uint32_t(p_input.frame);
	params.last_frame = uint32_t(viewport->last_frame);
	params.entries = settings.entries;
	params.head_entries = external ? p_input.head_entries : settings.entries - 1;
	params.tail_visibility = external ? p_input.tail_visibility : 0;
	params.pad[0] = (emitters ? 1u : 0u) | (emitter_visibility_traced ? 2u : 0u) | (settings.half_miss_unshadowed ? 4u : 0u) | (uint32_t(CLAMP(Math::round(settings.half_donor_plane * 10000.0f), 10.0f, 400.0f)) << 8);
	params.pad[1] = uint32_t(settings.emitter_skip_instance + 1);
	params.rays = quarter && external ? 2 * settings.rays : settings.rays;
	params.reference = settings.reference ? 1 : 0;
	params.debug_view = settings.debug_view;
	params.history_valid = viewport->last_frame != 0 ? 1 : 0;
	params.filter_on = settings.filtered() ? 1 : 0;
	params.force_one = settings.force_one ? 1 : 0;
	params.cold_frames = external || settings.reference ? 0 : settings.cold_frames;
	params.history_cap = float(settings.history_cap);
	params.dynamic_cap = float(settings.dynamic_history_cap);
	params.clamp_sigmas = settings.clamp_sigmas;
	params.clamp_min_rays = 4.0f;
	params.kernel_scale = settings.kernel_scale;
	params.kernel_floor = quarter ? 0.5f * settings.kernel_floor : settings.kernel_floor;
	params.range_scale = settings.range_sigmas > 0.0f ? 0.5f / (settings.range_sigmas * settings.range_sigmas) : 0.0f;
	params.world_per_pixel = (quarter ? 4.0f : 2.0f) * Math::abs(float(inverse.columns[1][1])) / float(size.y);
	constexpr uint32_t rest_arm = 15;
	constexpr uint32_t rest_print = 31;
	const bool debug_readback = bool(GLOBAL_GET("rendering/global_illumination/direct/resampled/emitters/debug_reuse_readback"));
	params.count = (viewport->counted ? 1u : 0u) | ((debug_readback && viewport->debug_rest.counting(rest_arm, rest_print)) ? 2u : 0u);
	const Vector3 ray_anchor = RayScene::get_singleton()->get_anchor();
	params.anchor[0] = ray_anchor.x;
	params.anchor[1] = ray_anchor.y;
	params.anchor[2] = ray_anchor.z;
	params.block_resolve = quarter && !external && settings.block_resolve && !viewport->counted ? 1 : 0;
	rd->buffer_update(params_buffer, 0, sizeof(Params), &params);
	if (viewport->counted) {
		rd->buffer_clear(counter_buffer, 0, COUNTER_BYTES);
	}
	{
		const bool counters_due = debug_readback && viewport->debug_rest.due(p_input.camera, rest_print);
		if (debug_readback && !viewport->counted && viewport->debug_rest.armed(rest_arm)) {
			rd->buffer_clear(counter_buffer, 0, COUNTER_BYTES);
			_reset_emitter_hit_hist();
		}
		if (counters_due) {
			const Vector<uint8_t> counters = rd->buffer_get_data(counter_buffer);
			if (counters.size() >= int(COUNTER_BYTES)) {
				const uint32_t *values = reinterpret_cast<const uint32_t *>(counters.ptr());
				print_line(vformat("DIRECT_SHADOWS counters: frames %d emitter_pixels %d emitter_rays %d emitter_blocked %d rest_frames %d eye (%.2f %.2f %.2f)", int(p_input.frame), int(values[13]), int(values[14]), int(values[15]), int(rest_print - rest_arm), p_input.camera.origin.x, p_input.camera.origin.y, p_input.camera.origin.z));
				print_line(vformat("DIRECT_EMITTERS blocked: backface %d front %d unblocked_front %d hist005 %d hist030 %d hist200 %d histfar %d emitter_end 005 %d 030 %d 200 %d far %d", int(values[16]), int(values[17]), int(values[22]), int(values[18]), int(values[19]), int(values[20]), int(values[21]), int(values[23]), int(values[24]), int(values[25]), int(values[26])));
				print_line(vformat("DIRECT_EMITTERS length: <1 u %d b %d | 1-3 u %d b %d | 3-10 u %d b %d | >10 u %d b %d", int(values[27]), int(values[28]), int(values[29]), int(values[30]), int(values[31]), int(values[32]), int(values[33]), int(values[34])));
				print_line(vformat("DIRECT_EMITTERS blockers: alpha_surface %d solid_surface %d split_unavailable %d", int(values[35]), int(values[36]), int(values[49])));
				const float sample_min_x = float(131071u - values[41]) / 16.0f - 2048.0f;
				const float sample_max_x = float(values[44]) / 16.0f - 2048.0f;
				const float sample_min_y = float(131071u - values[42]) / 16.0f - 2048.0f;
				const float sample_max_y = float(values[45]) / 16.0f - 2048.0f;
				const float sample_min_z = float(131071u - values[43]) / 16.0f - 2048.0f;
				const float sample_max_z = float(values[46]) / 16.0f - 2048.0f;
				const Vector3 ray_anchor_print = RayScene::get_singleton()->get_anchor();
				print_line(vformat("DIRECT_EMITTERS sample_points: count %d anchor (%.3f %.3f %.3f) min (%.3f %.3f %.3f) max (%.3f %.3f %.3f) center (%.3f %.3f %.3f)", int(values[47]), ray_anchor_print.x, ray_anchor_print.y, ray_anchor_print.z, sample_min_x + ray_anchor_print.x, sample_min_y + ray_anchor_print.y, sample_min_z + ray_anchor_print.z, sample_max_x + ray_anchor_print.x, sample_max_y + ray_anchor_print.y, sample_max_z + ray_anchor_print.z, (sample_min_x + sample_max_x) * 0.5f + ray_anchor_print.x, (sample_min_y + sample_max_y) * 0.5f + ray_anchor_print.y, (sample_min_z + sample_max_z) * 0.5f + ray_anchor_print.z));
				print_line(vformat("DIRECT_EMITTERS receiver_omni: <1 %d 1-3 %d 3-10 %d >10 %d min_ray %.3f", int(values[37]), int(values[38]), int(values[39]), int(values[40]), float(4095u - values[48]) / 4.0f));
				print_line(vformat("DIRECT_EMITTERS receiver_camera: <1 %d 1-3 %d 3-10 %d >10 %d", int(values[50]), int(values[51]), int(values[52]), int(values[53])));
				print_line(vformat("DIRECT_EMITTERS backface_by_distance: <1 %d 1-3 %d 3-10 %d >10 %d", int(values[54]), int(values[55]), int(values[56]), int(values[57])));
				print_line(vformat("DIRECT_EMITTERS near_normals: within3m total %d facing_cam %d back_cam %d | backface within3m facing_cam %d back_cam %d", int(values[59]) + int(values[58]), int(values[59]), int(values[58]), int(values[61]), int(values[60])));
				print_line(vformat("DIRECT_EMITTERS words35_57: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d", int(values[35]), int(values[36]), int(values[37]), int(values[38]), int(values[39]), int(values[40]), int(values[41]), int(values[42]), int(values[43]), int(values[44]), int(values[45]), int(values[46]), int(values[47]), int(values[48]), int(values[49]), int(values[50]), int(values[51]), int(values[52]), int(values[53]), int(values[54]), int(values[55]), int(values[56]), int(values[57])));
				if (emitter_hit_hist.is_valid()) {
					const Vector<uint8_t> hist = rd->buffer_get_data(emitter_hit_hist);
					const int hist_bytes = int((EMITTER_HIT_INSTANCES + 1) * 16 * uint32_t(sizeof(uint32_t)));
					if (hist.size() >= hist_bytes) {
						const uint32_t *hits = reinterpret_cast<const uint32_t *>(hist.ptr());
						int printed[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };
						for (int pass = 0; pass < 8; pass++) {
							int best = -1;
							uint32_t best_count = 0;
							for (int i = 0; i <= int(EMITTER_HIT_INSTANCES); i++) {
								bool seen = false;
								for (int p = 0; p < pass; p++) {
									if (printed[p] == i) {
										seen = true;
									}
								}
								if (!seen && hits[i * 16] > best_count) {
									best = i;
									best_count = hits[i * 16];
								}
							}
							if (best < 0 || best_count == 0u) {
								break;
							}
							printed[pass] = best;
							const uint32_t end_count = MAX(hits[best * 16 + 4], 1u);
							const float r_mean = float(hits[best * 16 + 1]) / 4.0f / float(best_count);
							const float r_min = float(hits[best * 16 + 2]) / 4.0f;
							const float r_max = float(hits[best * 16 + 3]) / 4.0f;
							const float e_mean = float(hits[best * 16 + 5]) / 4.0f / float(end_count);
							const float e_min = float(hits[best * 16 + 6]) / 4.0f;
							const float e_max = float(hits[best * 16 + 7]) / 4.0f;
							print_line(vformat("DIRECT_EMITTERS blocker: instance %d hits %d receiver %.2f..%.2f mean %.2f buckets %d/%d/%d/%d emitter %.2f..%.2f mean %.2f buckets %d/%d/%d/%d", best, int(best_count), r_min, r_max, r_mean, int(hits[best * 16 + 8]), int(hits[best * 16 + 9]), int(hits[best * 16 + 10]), int(hits[best * 16 + 11]), e_min, e_max, e_mean, int(hits[best * 16 + 12]), int(hits[best * 16 + 13]), int(hits[best * 16 + 14]), int(hits[best * 16 + 15])));
						}
					}
				}
			}
		}
	}

	RID sampler = MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const int trace_mode = external ? (viewport->precise ? TRACE_PRECISE_EXTERNAL : TRACE_CAPPED_EXTERNAL) : (viewport->precise ? TRACE_PRECISE : TRACE_CAPPED);
	RID shader_rid;
	RID pipeline_rid;
	if (quarter) {
		if (external) {
			shader_rid = hardware ? half_shader_hw.version_get_shader(half_shader_hw_version, 0) : half_shader.version_get_shader(half_shader_version, 0);
		} else {
			shader_rid = hardware ? quarter_shader_hw.version_get_shader(quarter_shader_hw_version, 0) : quarter_shader.version_get_shader(quarter_shader_version, 0);
		}
		pipeline_rid = (hardware ? quarter_pipeline_hw[external] : quarter_pipeline[external]).get_rid();
	} else {
		shader_rid = hardware ? shader_hw.version_get_shader(shader_hw_version, trace_mode) : shader.version_get_shader(shader_version, trace_mode);
		pipeline_rid = (hardware ? pipeline_hw[trace_mode] : pipeline[trace_mode]).get_rid();
	}
	const Ref<RenderSceneBuffersRD> &rb = p_input.render_buffers;
	const bool flip = viewport->flip;

	UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
	LocalVector<RD::Uniform> uniforms;
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_input.cluster_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_input.omni_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_input.spot_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, lamp_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 4, params_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>{ sampler, p_input.depth }));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>{ sampler, p_input.normal_roughness }));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 7, rb->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_SLOTS_OTHER : RB_DIRECT_SLOTS)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 8, rb->get_texture(RB_SCOPE_DIRECT_SHADOWS, quarter ? RB_DIRECT_FACTORS_BLOCK : RB_DIRECT_FACTORS)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, rb->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_ACCUM_OTHER : RB_DIRECT_ACCUM)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 10, rb->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_REST_OTHER : RB_DIRECT_REST)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 11, _debug_target(rb, settings)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 12, counter_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 27, emitter_hit_hist));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 13, rb->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_SLOTS : RB_DIRECT_SLOTS_OTHER)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 14, rb->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_ACCUM : RB_DIRECT_ACCUM_OTHER)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 15, rb->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_REST : RB_DIRECT_REST_OTHER)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 16, rb->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_GUIDE : RB_DIRECT_GUIDE_OTHER)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 17, rb->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_GUIDE_OTHER : RB_DIRECT_GUIDE)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 18, rb->get_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_RAY)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 19, exclude_buffer));
	if (external) {
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 20, p_input.entries));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 21, emitters ? p_input.emitter_samples : emitter_dummy));
	}

	LocalVector<RD::Uniform> scene_uniforms;
	scene_uniforms.reserve(8);
	ray_scene->append_uniforms(scene_uniforms);

	RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, pipeline_rid);
	rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(shader_rid, 0, uniforms), 0);
	rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(shader_rid, 1, scene_uniforms), 1);
	rd->compute_list_dispatch(list, Math::division_round_up(uint32_t(viewport->grid.x), 8u), Math::division_round_up(uint32_t(viewport->grid.y), 8u), 1);
	rd->compute_list_end();

	if (settings.filtered()) {
		_filter(rb, viewport, settings, external);
	}
	if (quarter) {
		_resolve(rb, viewport, p_input);
	}

	viewport->last_frame = p_input.frame;
	viewport->last_camera = p_input.camera;
	viewport->last_projection = p_input.projection;
	viewport->last_jitter = p_input.jitter;
	return true;
#endif
}

void DirectShadows::_resolve(const Ref<RenderSceneBuffersRD> &p_render_buffers, Ref<ViewportData> p_viewport, const FrameInput &p_input) {
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
	const bool flip = p_viewport->flip;
	RID sampler = MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	LocalVector<RD::Uniform> uniforms;
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 4, params_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>{ sampler, p_input.depth }));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>{ sampler, p_input.normal_roughness }));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 7, p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_SLOTS_OTHER : RB_DIRECT_SLOTS)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 8, p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_FACTORS)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 12, counter_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 13, p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_SLOTS_RESOLVED)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 17, p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_GUIDE_OTHER : RB_DIRECT_GUIDE)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 19, p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_FACTORS_BLOCK)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 20, _dump_target(p_render_buffers, p_viewport, RB_DIRECT_TIER, RD::DATA_FORMAT_R8_UINT, tier_unused)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 21, _dump_target(p_render_buffers, p_viewport, RB_DIRECT_DEPTH_FULL, RD::DATA_FORMAT_R32_SFLOAT, depth_unused)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 22, _dump_target(p_render_buffers, p_viewport, RB_DIRECT_NORMAL_FULL, RD::DATA_FORMAT_R32_UINT, normal_unused)));
	const bool external = p_input.entries.is_valid();
	if (external) {
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, lamp_buffer));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 23, p_input.entries));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 24, p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_GUIDE_FULL)));
	} else {
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 23, p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_GUIDE_RESOLVED)));
	}
	const RID shader_rid = external ? half_resolve_shader.version_get_shader(half_resolve_shader_version, 0) : resolve_shader.version_get_shader(resolve_shader_version, 0);
	RENDER_TIMESTAMP("Direct Shadows Resolve");
	RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, resolve_pipeline[external].get_rid());
	rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(shader_rid, 0, uniforms), 0);
	rd->compute_list_dispatch(list, Math::division_round_up(uint32_t(p_viewport->grid.x), 8u), Math::division_round_up(uint32_t(p_viewport->grid.y), 8u), 1);
	rd->compute_list_end();
}

void DirectShadows::_filter(const Ref<RenderSceneBuffersRD> &p_render_buffers, Ref<ViewportData> p_viewport, const Settings &p_settings, bool p_external) {
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
	const bool flip = p_viewport->flip;
	const RID slots = p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_SLOTS_OTHER : RB_DIRECT_SLOTS);
	const RID accum = p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_ACCUM_OTHER : RB_DIRECT_ACCUM);
	const RID rest = p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_REST_OTHER : RB_DIRECT_REST);
	const RID guide = p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, flip ? RB_DIRECT_GUIDE_OTHER : RB_DIRECT_GUIDE);
	const RID ray = p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_RAY);
	const RID scratch = p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_SCRATCH);
	const bool quarter = p_viewport->quarter;
	const RID factors = p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, quarter ? RB_DIRECT_FACTORS_BLOCK : RB_DIRECT_FACTORS);
	const uint32_t groups_x = Math::division_round_up(uint32_t(p_viewport->grid.x), 8u);
	const uint32_t groups_y = Math::division_round_up(uint32_t(p_viewport->grid.y), 8u);

	const auto run = [&](int p_mode, LocalVector<RD::Uniform> &p_uniforms) {
		p_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, lamp_buffer));
		p_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 4, params_buffer));
		p_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 7, slots));
		p_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 17, guide));
		const RID shader_rid = !quarter ? filter_shader.version_get_shader(filter_shader_version, p_mode)
										: (p_mode >= QUARTER_FIRST_FINAL_EXTERNAL ? half_filter_shader.version_get_shader(half_filter_shader_version, p_mode - QUARTER_FIRST_FINAL_EXTERNAL)
																				  : quarter_filter_shader.version_get_shader(quarter_filter_shader_version, p_mode));
		RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, quarter ? quarter_filter_pipeline[p_mode].get_rid() : filter_pipeline[p_mode].get_rid());
		rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(shader_rid, 0, p_uniforms), 0);
		rd->compute_list_dispatch(list, groups_x, groups_y, 1);
		rd->compute_list_end();
	};

	bool any_dynamic = false;
	for (const DirectLightTable::GpuSlot &lamp : lamp_data) {
		if (lamp.dynamic != 0) {
			any_dynamic = true;
			break;
		}
	}
	if (p_settings.clamp_sigmas > 0.0f && any_dynamic) {
		LocalVector<RD::Uniform> uniforms;
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, accum));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 18, ray));
		RENDER_TIMESTAMP("Direct Shadows Clamp");
		run(quarter ? int(QUARTER_CLAMP) : int(FILTER_CLAMP), uniforms);
	}
	if (quarter && !p_settings.second_pass) {
		LocalVector<RD::Uniform> uniforms;
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 8, factors));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, accum));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 10, rest));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 11, _debug_target(p_render_buffers, p_settings)));
		RENDER_TIMESTAMP("Direct Shadows Filter First");
		run(p_external ? QUARTER_FIRST_FINAL_EXTERNAL : QUARTER_FIRST_FINAL, uniforms);
		return;
	}
	{
		LocalVector<RD::Uniform> uniforms;
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 8, scratch));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, accum));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 10, rest));
		RENDER_TIMESTAMP("Direct Shadows Filter First");
		run(quarter ? int(QUARTER_FIRST) : int(FILTER_FIRST), uniforms);
	}
	{
		LocalVector<RD::Uniform> uniforms;
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 8, factors));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, accum));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 11, _debug_target(p_render_buffers, p_settings)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 19, scratch));
		RENDER_TIMESTAMP("Direct Shadows Filter Second");
		const int mode = quarter ? int(p_external ? QUARTER_SECOND_EXTERNAL : QUARTER_SECOND) : int(p_external ? FILTER_SECOND_EXTERNAL : FILTER_SECOND);
		run(mode, uniforms);
	}
}

RID DirectShadows::get_slots(const Ref<RenderSceneBuffersRD> &p_render_buffers) const {
	Ref<ViewportData> viewport = p_render_buffers->get_custom_data(RB_SCOPE_DIRECT_SHADOWS);
	if (viewport->quarter) {
		return p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_SLOTS_RESOLVED);
	}
	return p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, viewport->flip ? RB_DIRECT_SLOTS_OTHER : RB_DIRECT_SLOTS);
}

RID DirectShadows::get_factors(const Ref<RenderSceneBuffersRD> &p_render_buffers) const {
	return p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_FACTORS);
}

bool DirectShadows::get_history(const Ref<RenderSceneBuffersRD> &p_render_buffers, uint64_t p_table_generation, RID &r_slots, RID &r_factors, Transform3D &r_camera, Projection &r_projection, Vector2 &r_jitter, RID &r_guide) const {
	if (!p_render_buffers->has_custom_data(RB_SCOPE_DIRECT_SHADOWS) || !p_render_buffers->has_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_FACTORS) || p_render_buffers->get_history_discard()) {
		return false;
	}
	Ref<ViewportData> viewport = p_render_buffers->get_custom_data(RB_SCOPE_DIRECT_SHADOWS);
	if (viewport->last_frame == 0 || viewport->table_generation != p_table_generation || viewport->size != p_render_buffers->get_internal_size()) {
		return false;
	}
	r_slots = get_slots(p_render_buffers);
	if (r_slots.is_null()) {
		return false;
	}
	r_factors = get_factors(p_render_buffers);
	r_camera = viewport->last_camera;
	r_projection = viewport->last_projection;
	r_jitter = viewport->last_jitter;
	StringName guide = viewport->flip ? RB_DIRECT_GUIDE_OTHER : RB_DIRECT_GUIDE;
	if (viewport->guide_full) {
		guide = RB_DIRECT_GUIDE_FULL;
	} else if (viewport->quarter) {
		guide = RB_DIRECT_GUIDE_RESOLVED;
	}
	if (!p_render_buffers->has_texture(RB_SCOPE_DIRECT_SHADOWS, guide)) {
		return false;
	}
	r_guide = p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, guide);
	return r_guide.is_valid();
}

RID DirectShadows::get_debug_texture(const Ref<RenderSceneBuffersRD> &p_render_buffers) const {
	if (!p_render_buffers->has_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_DEBUG)) {
		return RID();
	}
	return p_render_buffers->get_texture_slice(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_DEBUG, 0, 0);
}

void DirectShadows::serve_dump_request(const Ref<RenderSceneBuffersRD> &p_render_buffers) {
	if (!p_render_buffers->has_custom_data(RB_SCOPE_DIRECT_SHADOWS)) {
		return;
	}
	const String request = GLOBAL_GET("rendering/global_illumination/direct/dump_request");
	if (request.is_empty()) {
		return;
	}
	Ref<ViewportData> viewport = p_render_buffers->get_custom_data(RB_SCOPE_DIRECT_SHADOWS);
	if (served_request == request || viewport->size != largest_size_before || !p_render_buffers->has_texture(RB_SCOPE_DIRECT_SHADOWS, RB_DIRECT_SLOTS) || viewport->last_frame == 0 || !viewport->counted) {
		return;
	}
	served_request = request;

	RD *rd = RD::get_singleton();
	const String dir = request.get_base_dir();
	if (!dir.is_empty()) {
		DirAccess::make_dir_recursive_absolute(dir);
	}
	struct Layered {
		StringName name;
		const char *file;
		uint32_t layers;
	};
	LocalVector<Layered> textures;
	if (viewport->quarter) {
		textures.push_back({ RB_DIRECT_SLOTS_RESOLVED, "slots", viewport->entries });
		textures.push_back({ RB_DIRECT_FACTORS, "factors", factor_layers(viewport->entries) });
		textures.push_back({ viewport->flip ? RB_DIRECT_SLOTS_OTHER : RB_DIRECT_SLOTS, "slots_block", viewport->entries });
		textures.push_back({ RB_DIRECT_FACTORS_BLOCK, "factors_block", factor_layers(viewport->entries) });
		textures.push_back({ viewport->flip ? RB_DIRECT_ACCUM_OTHER : RB_DIRECT_ACCUM, "accum_block", viewport->entries - 1 });
		textures.push_back({ viewport->flip ? RB_DIRECT_REST_OTHER : RB_DIRECT_REST, "rest_block", 1 });
		textures.push_back({ viewport->flip ? RB_DIRECT_GUIDE_OTHER : RB_DIRECT_GUIDE, "guide_block", 1 });
		for (const StringName &name : { RB_DIRECT_DEPTH_FULL, RB_DIRECT_NORMAL_FULL, RB_DIRECT_TIER }) {
			if (p_render_buffers->has_texture(RB_SCOPE_DIRECT_SHADOWS, name)) {
				textures.push_back({ name, name == RB_DIRECT_DEPTH_FULL ? "depth_full" : (name == RB_DIRECT_NORMAL_FULL ? "normal_full" : "tier"), 1 });
			}
		}
	} else {
		textures.push_back({ viewport->flip ? RB_DIRECT_SLOTS_OTHER : RB_DIRECT_SLOTS, "slots", viewport->entries });
		textures.push_back({ RB_DIRECT_FACTORS, "factors", factor_layers(viewport->entries) });
		textures.push_back({ viewport->flip ? RB_DIRECT_ACCUM_OTHER : RB_DIRECT_ACCUM, "accum", viewport->precise ? viewport->entries : viewport->entries - 1 });
		textures.push_back({ viewport->flip ? RB_DIRECT_REST_OTHER : RB_DIRECT_REST, "rest", 1 });
	}
	Dictionary files;
	bool ok = true;
	for (const Layered &texture : textures) {
		const String path = request + "." + texture.file + ".bin";
		Ref<FileAccess> file = FileAccess::open(path, FileAccess::WRITE);
		ok = ok && file.is_valid();
		if (file.is_valid()) {
			const RID rid = p_render_buffers->get_texture(RB_SCOPE_DIRECT_SHADOWS, texture.name);
			for (uint32_t layer = 0; layer < texture.layers; layer++) {
				const Vector<uint8_t> data = rd->texture_get_data(rid, layer);
				ok = ok && file->store_buffer(data.ptr(), data.size());
			}
		}
		files[texture.file] = path.get_file();
	}
	const String lamps_path = request + ".lamps.bin";
	Ref<FileAccess> lamps_file = FileAccess::open(lamps_path, FileAccess::WRITE);
	ok = ok && lamps_file.is_valid();
	if (lamps_file.is_valid() && !lamp_dump.is_empty()) {
		ok = lamps_file->store_buffer(reinterpret_cast<const uint8_t *>(lamp_dump.ptr()), lamp_dump.size() * sizeof(float)) && ok;
	}
	lamps_file.unref();
	files["lamps"] = lamps_path.get_file();
	const String lamps2_path = request + ".lamps2.bin";
	Ref<FileAccess> lamps2_file = FileAccess::open(lamps2_path, FileAccess::WRITE);
	ok = ok && lamps2_file.is_valid();
	if (lamps2_file.is_valid() && !dump_lamp_data.is_empty()) {
		ok = lamps2_file->store_buffer(reinterpret_cast<const uint8_t *>(dump_lamp_data.ptr()), dump_lamp_data.size() * sizeof(float)) && ok;
	}
	lamps2_file.unref();
	files["lamps2"] = lamps2_path.get_file();
	const Vector<uint8_t> counters = rd->buffer_get_data(counter_buffer);
	ok = ok && counters.size() >= int(COUNTER_BYTES);

	Dictionary report;
	report["ok"] = ok;
	report["width"] = viewport->size.x;
	report["height"] = viewport->size.y;
	report["entries"] = viewport->entries;
	report["mode"] = viewport->quarter ? "quarter" : "full";
	if (viewport->quarter) {
		report["block_width"] = viewport->grid.x;
		report["block_height"] = viewport->grid.y;
	}
	const Projection inverse = viewport->last_projection.inverse();
	Array inverse_values;
	for (int c = 0; c < 4; c++) {
		for (int r = 0; r < 4; r++) {
			inverse_values.push_back(float(inverse.columns[c][r]));
		}
	}
	report["inv_projection"] = inverse_values;
	Array camera_origin;
	Array camera_basis;
	for (int r = 0; r < 3; r++) {
		camera_origin.push_back(double(viewport->last_camera.origin[r]));
		for (int c = 0; c < 3; c++) {
			camera_basis.push_back(double(viewport->last_camera.basis.rows[r][c]));
		}
	}
	report["camera_origin"] = camera_origin;
	report["camera_basis"] = camera_basis;
	Array jitter;
	jitter.push_back(double(viewport->last_jitter.x));
	jitter.push_back(double(viewport->last_jitter.y));
	report["jitter"] = jitter;
	report["frame"] = viewport->last_frame;
	report["precise"] = viewport->precise;
	report["files"] = files;
	report["lamp_slots"] = lamp_dump.size() / DirectLightTable::LAMP_VALUES;
	report["lamp2_values"] = DirectLightTable::DUMP_LAMP_VALUES;
	report["hard_resets"] = dump_hard_resets;
	report["dynamic_lamp_frames"] = dump_dynamic_lamp_frames;
#ifdef MODULE_GARDENCORE_ENABLED
	RayScene *ray_scene = RayScene::get_singleton();
	report["hardware"] = ray_scene && ray_scene->uses_hardware();
#else
	report["hardware"] = false;
#endif
	if (ok) {
		const uint32_t *values = reinterpret_cast<const uint32_t *>(counters.ptr());
		report["lit_pixels"] = values[0];
		report["rest_pixels"] = values[1];
		report["rays"] = values[2];
		report["past_region_pixels"] = values[3];
		report["most_lamps"] = values[4];
		report["walked_lights"] = values[5];
		report["most_walked"] = values[6];
		report["passed_lights"] = values[7];
		report["history_accepted"] = values[8];
		report["resolve_tier1"] = values[9];
		report["resolve_tier2"] = values[10];
		report["resolve_tier3"] = values[11];
		report["resolve_cut"] = values[12];
		report["resolve_weak"] = values[62];
		report["resolve_pulled"] = values[63];
	}

	Ref<FileAccess> json = FileAccess::open(request, FileAccess::WRITE);
	if (json.is_valid()) {
		json->store_string(JSON::stringify(report, "\t"));
		json.unref();
		Ref<FileAccess> done = FileAccess::open(request + ".done", FileAccess::WRITE);
		if (done.is_valid()) {
			done->store_string(ok ? "ok\n" : "failed\n");
		}
	}
}
