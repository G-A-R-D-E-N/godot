/**************************************************************************/
/*  visbuf_shadow_view.cpp                                                */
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

#include "visbuf_shadow_view.h"

#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

VisbufShadowView *VisbufShadowView::singleton = nullptr;

VisbufShadowView::VisbufShadowView() {
	RD *rd = RD::get_singleton();
	Vector<String> steps;
	steps.push_back("\n#define STEP_OBJECTS\n");
	steps.push_back("\n#define STEP_PIECES\n");
	classify_shader.initialize(steps, VisbufPass::get_geometry_defines());
	classify_version = classify_shader.version_create();
	for (int step = 0; step < STEP_MAX; step++) {
		classify_pipelines[step] = rd->compute_pipeline_create(classify_shader.version_get_shader(classify_version, step));
	}

	Vector<String> surfaces;
	surfaces.push_back("\n");
	surfaces.push_back("\n#define USE_CUT_OUT\n");
	draw_shader.initialize(surfaces, VisbufPass::get_geometry_defines());
	draw_version = draw_shader.version_create();
	RD::PipelineRasterizationState raster_state;
	raster_state.cull_mode = RD::POLYGON_CULL_BACK;
	raster_state.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;
	RD::PipelineDepthStencilState depth_state;
	depth_state.enable_depth_test = true;
	depth_state.enable_depth_write = true;
	depth_state.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;
	for (int i = 0; i < SURFACES_MAX; i++) {
		draw_pipelines[i].setup(draw_shader.version_get_shader(draw_version, i), RD::RENDER_PRIMITIVE_TRIANGLES, raster_state, RD::PipelineMultisampleState(), depth_state, RD::PipelineColorBlendState::create_disabled(0), 0);
	}

	rounds_buffer = rd->storage_buffer_create(MAX_ROUNDS * sizeof(RoundGpu));
	counters_buffer = rd->storage_buffer_create(MAX_ROUNDS * sizeof(RoundCounters), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	pieces_dispatch_buffer = rd->storage_buffer_create(MAX_ROUNDS * 4u * sizeof(uint32_t), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	stats_buffer = rd->storage_buffer_create(4u * sizeof(uint32_t));
}

VisbufShadowView::~VisbufShadowView() {
	RD *rd = RD::get_singleton();
	for (PipelineCacheRD &pipelines : draw_pipelines) {
		pipelines.clear();
	}
	classify_shader.version_free(classify_version);
	draw_shader.version_free(draw_version);
	for (const RID &buffer : { rounds_buffer, counters_buffer, pieces_dispatch_buffer, stats_buffer, batches_buffer, clusters_buffer, draws_buffer, pieces_buffer }) {
		if (buffer.is_valid()) {
			rd->free_rid(buffer);
		}
	}
}

void VisbufShadowView::shutdown_singleton() {
	if (singleton) {
		memdelete(singleton);
		singleton = nullptr;
	}
}

bool VisbufShadowView::_grow_buffers(RID **p_buffers, const uint32_t *p_strides, int p_count, uint32_t p_elements) {
	RD *rd = RD::get_singleton();
	RID grown[2];
	ERR_FAIL_COND_V(p_count > 2, false);
	for (int i = 0; i < p_count; i++) {
		grown[i] = rd->storage_buffer_create(p_elements * p_strides[i], {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		if (grown[i].is_null()) {
			for (int j = 0; j < i; j++) {
				rd->free_rid(grown[j]);
			}
			return false;
		}
	}
	for (int i = 0; i < p_count; i++) {
		if (p_buffers[i]->is_valid()) {
			rd->free_rid(*p_buffers[i]);
		}
		*p_buffers[i] = grown[i];
	}
	return true;
}

bool VisbufShadowView::_make_room(const Room &p_room) {
	if (!VisbufGeometryPool::ensure_gpu_buffer(batches_buffer, batches_capacity, p_room.batches, sizeof(VisbufPass::SurfaceBatchGpu), 16384u)) {
		return false;
	}
	const uint32_t cluster_count = p_room.get_clusters();
	if (cluster_count > clusters_capacity) {
		const uint32_t capacity = MIN(MAX(cluster_count + cluster_count / 2u, 131072u), MAX_CLUSTERS);
		RID *buffers[2] = { &clusters_buffer, &draws_buffer };
		const uint32_t strides[2] = { sizeof(VisbufPass::ClusterRefGpu), VisbufPass::HW_DRAW_STRIDE };
		if (!_grow_buffers(buffers, strides, 2, capacity)) {
			return false;
		}
		clusters_capacity = capacity;
	}
	if (p_room.pieces > pieces_capacity || pieces_buffer.is_null()) {
		const uint32_t capacity = MAX(p_room.pieces + p_room.pieces / 2u, 16384u);
		RID *buffers[1] = { &pieces_buffer };
		const uint32_t strides[1] = { sizeof(VisbufPass::ClusterRefGpu) };
		if (!_grow_buffers(buffers, strides, 1, capacity)) {
			return false;
		}
		pieces_capacity = capacity;
	}
	return true;
}

void VisbufShadowView::begin_shadows() {
	if (singleton) {
		singleton->batches.clear();
		singleton->rounds.clear();
		singleton->rounds_gpu.clear();
		singleton->taken = Room();
		singleton->open = Room();
		singleton->refused_surfaces = 0;
	}
}

bool VisbufShadowView::begin_round() {
	const VisbufPass *pass = VisbufPass::singleton;
	if (!GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_shadows") || !pass || !pass->initialized || !pass->live_depth_ready || !RD::get_singleton()->has_feature(RD::SUPPORTS_DRAW_INDIRECT_COUNT)) {
		return false;
	}
	if (!singleton) {
		singleton = memnew(VisbufShadowView);
	}
	singleton->open = Room();
	return singleton->rounds.size() < MAX_ROUNDS;
}

bool VisbufShadowView::try_submit_surface(VisbufPass::Placements &r_placements, const Transform3D &p_xform, RID p_multimesh, uint32_t p_meshlet_offset, uint32_t p_meshlet_count, float p_tree_error, uint32_t p_material_id, bool p_double_sided, bool p_cut_out) {
	VisbufPass *pass = VisbufPass::singleton;
	if (p_meshlet_count == 0 || (p_cut_out && !pass->material_table.is_material_on_card(p_material_id)) || !pass->_update_placements(r_placements, p_xform, p_multimesh)) {
		singleton->refused_surfaces++;
		return false;
	}
	Room &open = singleton->open;
	const uint64_t cluster_count = uint64_t(r_placements.count) * uint64_t(p_meshlet_count);
	if (uint64_t(singleton->taken.get_clusters()) + open.get_clusters() + cluster_count > MAX_CLUSTERS) {
		singleton->refused_surfaces++;
		return false;
	}
	open.clusters[p_cut_out ? SURFACES_CUT_OUT : SURFACES_OPAQUE] += uint32_t(cluster_count);
	if (p_meshlet_count > INLINE_CLUSTERS) {
		open.pieces += r_placements.count * ((p_meshlet_count + PIECE_CLUSTERS - 1u) / PIECE_CLUSTERS);
	}

	VisbufPass::SurfaceBatchGpu batch = {};
	batch.meshlet_offset = p_meshlet_offset;
	batch.meshlet_count = p_meshlet_count;
	batch.material_id = p_material_id;
	batch.draw_flags = (p_double_sided ? 1u : 0u) | (p_cut_out ? 2u : 0u);
	batch.tree_error = p_tree_error;
	for (uint32_t first = 0; first < r_placements.count; first += VisbufPass::BATCH_PLACEMENTS) {
		batch.placement_offset = r_placements.from + first;
		batch.placement_count = MIN(r_placements.count - first, VisbufPass::BATCH_PLACEMENTS);
		singleton->batches.push_back(batch);
		open.batches++;
	}
	return true;
}

int32_t VisbufShadowView::end_round(const Light &p_light) {
	const Room open = singleton->open;
	Room &taken = singleton->taken;
	if (open.batches == 0 || open.batches < p_light.least_batches) {
		singleton->batches.resize(taken.batches);
		return NO_ROUND;
	}
	Room wanted = taken;
	wanted.batches += open.batches;
	wanted.pieces += open.pieces;
	for (int i = 0; i < SURFACES_MAX; i++) {
		wanted.clusters[i] += open.clusters[i];
	}
	VisbufPass *pass = VisbufPass::singleton;
	const bool has_placements = pass->_flush_placements();
	pass->live_frame_inputs.placements_buffer = pass->placements_buffer;
	if (!has_placements || !singleton->_make_room(wanted)) {
		singleton->batches.resize(taken.batches);
		return NO_ROUND;
	}

	RoundGpu round = {};
	round.view = VisbufPass::make_view(p_light.projection, p_light.transform);
	const Projection view_proj = p_light.projection * Projection(p_light.transform.affine_inverse());
	auto row = [&](int p_row) { return Vector4(view_proj.columns[0][p_row], view_proj.columns[1][p_row], view_proj.columns[2][p_row], view_proj.columns[3][p_row]); };
	const Vector2 from = p_light.drawn_part.position * 2.0 - Vector2(1, 1);
	const Vector2 to = p_light.drawn_part.get_end() * 2.0 - Vector2(1, 1);
	const Vector4 planes[6] = { row(0) - row(3) * from.x, row(3) * to.x - row(0), row(1) - row(3) * from.y, row(3) * to.y - row(1), row(2), row(3) - row(2) };
	const int plane_count = p_light.flattens_near_casters ? 5 : 6;
	for (int i = 0; i < 6; i++) {
		const real_t length = Vector3(planes[i].x, planes[i].y, planes[i].z).length();
		const Vector4 plane = i < plane_count && length > 1e-9 ? planes[i] / length : Vector4(0, 0, 0, 1);
		for (int k = 0; k < 4; k++) {
			round.frustum[i][k] = plane[k];
		}
	}
	const VisbufPass::FrameParams &picture = pass->live_frame_params;
	for (int axis = 0; axis < 3; axis++) {
		round.main_camera[axis] = float(picture.camera_position[axis]);
	}
	round.pixel_scale = picture.proj_scale_y;
	const float picture_error_px = VisbufPass::get_lod_error_px();
	const real_t texels = Math::abs(p_light.projection.columns[0][0]) * real_t(p_light.size.width);
	const float error_texels = CLAMP(GLOBAL_GET_CACHED(float, "rendering/occlusion/visbuf_shadow_error_texels"), 0.0f, 4.0f);
	round.shadow_error = texels > 0.0 && picture_error_px > 0.0f ? float(2.0 / texels) * error_texels : 0.0f;
	round.picture_error_px = p_light.is_kept && round.shadow_error > 0.0f ? 0.0f : picture_error_px;
	round.flags = (p_light.flips_winding ? uint32_t(ROUND_FLIP_WINDING) : 0u) | (p_light.flattens_near_casters ? uint32_t(ROUND_PANCAKE) : 0u);
	round.first_batch = taken.batches;
	round.batch_count = open.batches;
	round.first_cluster = taken.get_clusters();
	round.first_piece = taken.pieces;
	round.first_cut_out = round.first_cluster + open.clusters[SURFACES_OPAQUE];
	singleton->rounds_gpu.push_back(round);
	singleton->rounds.push_back({ open, round.first_cluster });
	taken = wanted;
	return int32_t(singleton->rounds.size()) - 1;
}

void VisbufShadowView::classify_rounds() {
	if (!singleton || singleton->rounds.is_empty()) {
		return;
	}
	RD *rd = RD::get_singleton();
	const uint32_t round_count = singleton->rounds.size();
	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	const bool collects_stats = unlikely(VisbufPass::is_stats_enabled()) && now - singleton->last_stats_usec >= 1000000u;
	if (collects_stats) {
		singleton->last_stats_usec = now;
		for (RoundGpu &round : singleton->rounds_gpu) {
			round.flags |= ROUND_COLLECT_STATS;
		}
		rd->buffer_clear(singleton->stats_buffer, 0, 4u * sizeof(uint32_t));
	}
	uint32_t dispatches[MAX_ROUNDS][4];
	for (uint32_t i = 0; i < round_count; i++) {
		dispatches[i][0] = 64u;
		dispatches[i][1] = 0u;
		dispatches[i][2] = 1u;
		dispatches[i][3] = 0u;
	}
	rd->buffer_update(singleton->batches_buffer, 0, singleton->batches.size() * sizeof(VisbufPass::SurfaceBatchGpu), singleton->batches.ptr());
	rd->buffer_update(singleton->rounds_buffer, 0, round_count * sizeof(RoundGpu), singleton->rounds_gpu.ptr());
	rd->buffer_update(singleton->pieces_dispatch_buffer, 0, round_count * sizeof(dispatches[0]), dispatches);
	rd->buffer_clear(singleton->counters_buffer, 0, round_count * sizeof(RoundCounters));

	const RD::Uniform u_clusters(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, singleton->clusters_buffer);
	const RD::Uniform u_meshlets(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, VisbufGeometryPool::get_singleton()->get_meshlet_buffer());
	const RD::Uniform u_placements(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, VisbufPass::singleton->placements_buffer);
	const RD::Uniform u_batches(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, singleton->batches_buffer);
	const RD::Uniform u_draws(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, singleton->draws_buffer);
	const RD::Uniform u_counters(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, singleton->counters_buffer);
	const RD::Uniform u_pieces_dispatch(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, singleton->pieces_dispatch_buffer);
	const RD::Uniform u_pieces(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, singleton->pieces_buffer);
	const RD::Uniform u_rounds(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, singleton->rounds_buffer);
	const RD::Uniform u_stats(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, singleton->stats_buffer);

	rd->draw_command_begin_label("VGeo Shadow Classify");
	for (int step = 0; step < STEP_MAX; step++) {
		if (step == STEP_PIECES && singleton->taken.pieces == 0) {
			break;
		}
		const RID uniform_set = UniformSetCacheRD::get_singleton()->get_cache(singleton->classify_shader.version_get_shader(singleton->classify_version, step), 0, u_clusters, u_meshlets, u_placements, u_batches, u_draws, u_counters, u_pieces_dispatch, u_pieces, u_rounds, u_stats);
		const RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, singleton->classify_pipelines[step]);
		rd->compute_list_bind_uniform_set(list, uniform_set, 0);
		for (uint32_t i = 0; i < round_count; i++) {
			const Room &room = singleton->rounds[i].room;
			if (step == STEP_PIECES && room.pieces == 0) {
				continue;
			}
			PushConstant push_constant = {};
			push_constant.round_index = i;
			rd->compute_list_set_push_constant(list, &push_constant, sizeof(push_constant));
			if (step == STEP_PIECES) {
				rd->compute_list_dispatch_indirect(list, singleton->pieces_dispatch_buffer, i * 4u * sizeof(uint32_t));
			} else {
				rd->compute_list_dispatch(list, 64u, (room.batches + 63u) / 64u, 1u);
			}
		}
		rd->compute_list_end();
	}
	rd->draw_command_end_label();

	if (collects_stats) {
		print_line(vformat("[GARDEN_VGEO_SHADOWS] rounds=%d batches=%d clusters_listed=%d cut_out_listed=%d pieces_listed=%d refused_surfaces=%d room_mb=%.1f",
				round_count, singleton->taken.batches, singleton->taken.get_clusters(), singleton->taken.clusters[SURFACES_CUT_OUT], singleton->taken.pieces, singleton->refused_surfaces,
				(uint64_t(singleton->clusters_capacity) * (sizeof(VisbufPass::ClusterRefGpu) + VisbufPass::HW_DRAW_STRIDE) + uint64_t(singleton->pieces_capacity) * sizeof(VisbufPass::ClusterRefGpu)) / 1048576.0));
		rd->buffer_get_data_async(singleton->stats_buffer, callable_mp_static(&VisbufShadowView::_print_stats), 0, 4u * sizeof(uint32_t));
	}
}

void VisbufShadowView::_print_stats(const Vector<uint8_t> &p_data) {
	if (p_data.size() >= int(4 * sizeof(uint32_t))) {
		const uint32_t *stats = reinterpret_cast<const uint32_t *>(p_data.ptr());
		print_line(vformat("[GARDEN_VGEO_SHADOWS_DRAWN] objects=%d tested=%d drawn=%d tris=%d", stats[0], stats[1], stats[2], stats[3]));
	}
}

void VisbufShadowView::draw_round(int32_t p_round, RID p_framebuffer, const Rect2i &p_rect, const Rect2i &p_viewport) {
	if (!singleton || p_round < 0 || uint32_t(p_round) >= singleton->rounds.size()) {
		return;
	}
	RD *rd = RD::get_singleton();
	const VisbufPass *pass = VisbufPass::singleton;
	const VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton();
	const Round &round = singleton->rounds[p_round];
	const RD::FramebufferFormatID format = rd->framebuffer_get_format(p_framebuffer);
	const RID bindless_set = pass->material_table.get_hw_bindless_uniform_set();
	PushConstant push_constant = {};
	push_constant.round_index = uint32_t(p_round);
	push_constant.texture_bias = -pass->material_table.get_sampler_bias();

	const RD::Uniform u_clusters(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, singleton->clusters_buffer);
	const RD::Uniform u_meshlets(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, pool->get_meshlet_buffer());
	const RD::Uniform u_placements(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, pass->placements_buffer);
	const RD::Uniform u_vertices(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, pool->get_vertex_buffer());
	const RD::Uniform u_triangles(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, pool->get_triangle_buffer());
	const RD::Uniform u_rounds(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, singleton->rounds_buffer);
	RID pipelines[SURFACES_MAX];
	RID uniform_sets[SURFACES_MAX];
	for (int i = 0; i < SURFACES_MAX; i++) {
		if (round.room.clusters[i] == 0) {
			continue;
		}
		const RID draw_shader_rid = singleton->draw_shader.version_get_shader(singleton->draw_version, i);
		if (i == SURFACES_CUT_OUT) {
			uniform_sets[i] = UniformSetCacheRD::get_singleton()->get_cache(draw_shader_rid, 0, u_clusters, u_meshlets, u_placements, u_vertices, u_triangles, u_rounds, RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, pass->material_table.get_material_buffer()));
		} else {
			uniform_sets[i] = UniformSetCacheRD::get_singleton()->get_cache(draw_shader_rid, 0, u_clusters, u_meshlets, u_placements, u_vertices, u_triangles, u_rounds);
		}
		pipelines[i] = singleton->draw_pipelines[i].get_render_pipeline(RD::INVALID_ID, format);
	}

	const RD::DrawListID list = rd->draw_list_begin(p_framebuffer, RD::DRAW_DEFAULT_ALL, Vector<Color>(), 0.0f, 0, p_rect);
	rd->draw_list_set_viewport(list, p_viewport);
	uint32_t first_draw = round.first_cluster;
	for (int i = 0; i < SURFACES_MAX; i++) {
		if (pipelines[i].is_valid()) {
			rd->draw_list_bind_render_pipeline(list, pipelines[i]);
			rd->draw_list_bind_uniform_set(list, uniform_sets[i], 0);
			if (i == SURFACES_CUT_OUT) {
				rd->draw_list_bind_uniform_set(list, bindless_set, 1);
			}
			rd->draw_list_set_push_constant(list, &push_constant, sizeof(push_constant));
			rd->draw_list_draw_indirect_count(list, false, singleton->draws_buffer, first_draw * VisbufPass::HW_DRAW_STRIDE, singleton->counters_buffer, uint32_t(p_round) * uint32_t(sizeof(RoundCounters)) + uint32_t(i) * uint32_t(sizeof(uint32_t)), round.room.clusters[i], VisbufPass::HW_DRAW_STRIDE);
		}
		first_draw += round.room.clusters[i];
	}
	rd->draw_list_end();
}
