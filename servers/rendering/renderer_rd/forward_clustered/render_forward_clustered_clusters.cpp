/**************************************************************************/
/*  render_forward_clustered_clusters.cpp                                 */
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

#include "render_forward_clustered.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_pass.h"
#include "servers/rendering/rendering_server_default.h"
#include "servers/rendering/rendering_server_globals.h"

#include "modules/modules_enabled.gen.h"

#ifdef MODULE_TEXTURE_STREAMING_ENABLED
#include "modules/texture_streaming/texture_streaming.h"
#endif

using namespace RendererSceneRenderImplementation;

uint32_t RenderForwardClustered::_get_cluster_pipeline_flags(uint32_t p_color_pass_flags) {
	return ((p_color_pass_flags & COLOR_PASS_FLAG_SEPARATE_SPECULAR) ? SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_SEPARATE_SPECULAR : 0) |
			((p_color_pass_flags & COLOR_PASS_FLAG_BOUNCE_SOURCE) ? SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_BOUNCE_SOURCE : 0) |
			((p_color_pass_flags & COLOR_PASS_FLAG_REFLECTION_SOURCE) ? SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_REFLECTION_SOURCE : 0) |
			((p_color_pass_flags & COLOR_PASS_FLAG_SSS_RADIUS) ? SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_SSS_RADIUS : 0);
}

void RenderForwardClustered::_set_cluster_context(ClusterContext &r_context, ClusterContext p_new) {
	static uint64_t next_version = 0;
	p_new.version = r_context.version;
	if (p_new.version == 0 || !(p_new == r_context)) {
		p_new.version = ++next_version;
	}
	r_context = p_new;
}

bool RenderForwardClustered::_clusters_want_motion_from_depth(const Ref<RenderSceneBuffersRD> &p_rb) {
	return RendererRD::VisbufPass::is_visbuf_hybrid_enabled() && p_rb->get_msaa_3d() == RSE::VIEWPORT_MSAA_DISABLED && p_rb->get_view_count() == 1 && !RenderSceneBuffersRD::get_temporal_metadata();
}

void RenderForwardClustered::_begin_cluster_draw(const RenderDataRD *p_render_data, RenderBufferDataForwardClustered *p_rb_data, uint32_t p_color_pass_flags) {
	static uint64_t next_list = 0;
	cluster_draw.list = ++next_list;
	_drop_unkept_bins();
	cluster_draw.context = nullptr;
	cluster_draw.mode = CLUSTERS_RESOLVE;
	cluster_draw.changes_mode = false;
	cluster_draw.lighting_known = false;
	cluster_draw.waiting_surfaces = 0;
	cluster_draw.gives_mirror = false;
	if (p_rb_data == nullptr) {
		return;
	}
	if (!RendererRD::VisbufPass::is_visbuf_hybrid_enabled()) {
		p_rb_data->cluster_change = RenderBufferDataForwardClustered::ClusterChange();
		return;
	}
	const bool own_lighting_only = GLOBAL_GET_CACHED(int, "rendering/occlusion/visbuf_debug_view") > 0 || RendererRD::VisbufPass::is_visbuf_sw_raster_enabled();
	const bool wants_normal_shader = GLOBAL_GET_CACHED(int, "rendering/occlusion/cluster_draw_mode") == 1;
	if (wants_normal_shader && RendererRD::VisbufPass::is_visbuf_sw_raster_enabled()) {
		WARN_PRINT_ONCE("rendering/occlusion/visbuf_sw_raster does not work with the Normal Shader mode of rendering/occlusion/cluster_draw_mode. Clusters keep their own lighting.");
	}
	cluster_draw.changes_mode = _change_cluster_mode(p_rb_data->cluster_change, !own_lighting_only && wants_normal_shader, own_lighting_only);
	const bool draws_now = p_rb_data->cluster_change.mode == RenderBufferDataForwardClustered::ClusterChange::MODE_NORMAL_SHADER;
	if (!draws_now && !cluster_draw.changes_mode) {
		return;
	}
	cluster_draw.context = &p_rb_data->cluster_context;
	cluster_draw.mode = draws_now ? CLUSTERS_OFF : CLUSTERS_RESOLVE;
	scene_shader.enable_cluster_shader_group();
	const uint32_t unsupported = COLOR_PASS_FLAG_MOTION_VECTORS | COLOR_PASS_FLAG_MULTIVIEW | COLOR_PASS_FLAG_TRANSPARENT;
	if (p_color_pass_flags & COLOR_PASS_FLAG_MOTION_VECTORS) {
		WARN_PRINT_ONCE("The Normal Shader mode of rendering/occlusion/cluster_draw_mode does not work with motion vectors and MSAA together. Clusters are drawn as separate objects.");
	}
	if (!cluster_draw.context->depth_fits || (p_color_pass_flags & unsupported) || get_debug_draw_mode() != RSE::VIEWPORT_DEBUG_DRAW_DISABLED || p_render_data->scene_data->cam_transform.basis.determinant() < 0) {
		return;
	}

	const SceneShaderForwardClustered::ShaderSpecialization &lighting = p_rb_data->cluster_change.lighting;
	bool has_area_light = lighting.cluster_has_area_light;
	bool has_soft_sun_shadow = lighting.use_directional_soft_shadows;
	if (p_render_data->lights && (!has_area_light || !has_soft_sun_shadow)) {
		RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();
		for (uint32_t i = 0; i < p_render_data->lights->size(); i++) {
			const RID light = light_storage->light_instance_get_base_light((*p_render_data->lights)[i]);
			const RSE::LightType type = light_storage->light_get_type(light);
			if (!has_area_light && type == RSE::LIGHT_AREA) {
				has_area_light = true;
			}
			if (!has_soft_sun_shadow && type == RSE::LIGHT_DIRECTIONAL && light_storage->light_directional_get_sky_mode(light) != RSE::LIGHT_DIRECTIONAL_SKY_MODE_SKY_ONLY && light_storage->light_has_shadow(light) && light_storage->light_get_param(light, RSE::LIGHT_PARAM_SIZE) > 0.0f && light_storage->light_get_param(light, RSE::LIGHT_PARAM_SHADOW_BLUR) > 0.0f) {
				has_soft_sun_shadow = true;
			}
			if (has_area_light && has_soft_sun_shadow) {
				break;
			}
		}
	}
	SceneShaderForwardClustered::ShaderSpecialization specialization = scene_shader.default_specialization;
	specialization.use_depth_fog = p_render_data->environment.is_valid() && environment_get_fog_mode(p_render_data->environment) == RSE::EnvironmentFogMode::ENV_FOG_MODE_DEPTH;
	specialization.use_light_projector = true;
	specialization.use_light_soft_shadows = true;
	specialization.use_directional_soft_shadows = has_soft_sun_shadow;
	specialization.cluster_has_area_light = has_area_light;
	specialization.use_far_shadow = lighting.use_far_shadow;
	specialization.use_direct_shadow = lighting.use_direct_shadow;
	specialization.use_direct_resampled = lighting.use_direct_resampled;
	specialization.use_direct_emitters = lighting.use_direct_emitters;
	specialization.debug_lighting_component = lighting.debug_lighting_component;
	cluster_draw.next_specialization = specialization;
	cluster_draw.lighting_known = true;
	ClusterContext next = *cluster_draw.context;
	const bool keeps_lighting = draws_now && p_rb_data->cluster_change.lighting_wait_msec > 0 && next.specialization_changes == scene_shader.default_specialization_changes;
	if (!keeps_lighting) {
		next.specialization = specialization;
	}
	next.specialization_changes = scene_shader.default_specialization_changes;
	_set_cluster_context(*cluster_draw.context, next);
	if (draws_now) {
		cluster_draw.mode = CLUSTERS_NORMAL_SHADER;
	}
}

bool RenderForwardClustered::_change_cluster_mode(RenderBufferDataForwardClustered::ClusterChange &r_change, bool p_normal_shader, bool p_at_once) {
	using Change = RenderBufferDataForwardClustered::ClusterChange;
	const Change::Mode wanted = p_normal_shader ? Change::MODE_NORMAL_SHADER : Change::MODE_OWN_LIGHTING;
	if (likely(r_change.mode == wanted)) {
		r_change.mode_wait_msec = 0;
		return false;
	}
	const uint64_t now = OS::get_singleton()->get_ticks_msec();
	if (r_change.mode_wait_msec == 0) {
		r_change.mode_wait_msec = now;
		r_change.materials_checked = 0;
		r_change.materials_ready = true;
		r_change.surfaces_found_waiting = 0;
		r_change.surfaces_waiting = p_normal_shader ? UINT32_MAX : 0;
		r_change.ready = false;
	}
	const uint64_t waited = now - r_change.mode_wait_msec;
	const uint64_t longest_wait = uint64_t(GLOBAL_GET_CACHED(int, "rendering/occlusion/cluster_change_wait_msec"));
	if (!p_at_once && longest_wait > 0 && r_change.mode != Change::MODE_NONE && (r_change.ready ? waited < r_change.least_wait_msec : (waited < longest_wait || r_change.surfaces_waiting > ClusterDraw::MOST_WAITING_SURFACES))) {
		return true;
	}
	if (r_change.mode != Change::MODE_NONE) {
		print_verbose(vformat("Clusters change to %s after %d ms, %s.", p_normal_shader ? "the normal shader" : "their own lighting", waited, r_change.ready ? "everything is ready" : "not everything is ready"));
	}
	r_change.mode = wanted;
	r_change.mode_wait_msec = 0;
	r_change.lighting_wait_msec = 0;
	return false;
}

void RenderForwardClustered::_leave_normal_shader_mode(RenderBufferDataForwardClustered::ClusterChange &r_change) {
	if (GLOBAL_GET_CACHED(int, "rendering/occlusion/cluster_change_wait_msec") == 0 || (cluster_draw.context->color_pass_flags & (COLOR_PASS_FLAG_BOUNCE_SOURCE | COLOR_PASS_FLAG_REFLECTION_SOURCE)) != 0) {
		return;
	}
	print_verbose(vformat("Clusters keep their own lighting until the normal shaders are ready, %d surfaces wait.", cluster_draw.waiting_surfaces));
	r_change.mode = RenderBufferDataForwardClustered::ClusterChange::MODE_OWN_LIGHTING;
	r_change.mode_wait_msec = 0;
	r_change.lighting_wait_msec = 0;
	r_change.least_wait_msec = CLAMP(r_change.least_wait_msec * 2, 1000u, 16000u);
}

void RenderForwardClustered::_prepare_cluster_mode(RenderBufferDataForwardClustered::ClusterChange &r_change) {
	using Table = RendererRD::VisbufMaterialTable;
	const uint64_t start_usec = OS::get_singleton()->get_ticks_usec();
	if (cluster_draw.mode == CLUSTERS_RESOLVE) {
		if (cluster_draw.context->depth_fits && !cluster_draw.lighting_known) {
			return;
		}
		auto check_surface = [&](const GeometryInstanceSurfaceDataCache *p_surf) {
			const bool has_feedback = p_surf->material->material_feedback_rid.is_valid();
			if (p_surf->shader->cluster_eligible && !_prepare_cluster_pipelines(p_surf->shader, has_feedback)) {
				r_change.surfaces_found_waiting += p_surf->shader->cluster_pipelines[has_feedback].is_waiting ? 1u : 0u;
			}
		};
		const uint32_t kept = cluster_draw.context->depth_fits && RendererRD::VisbufPass::draws_kept_batches() ? cluster_list.instances.size() : 0;
		const uint32_t submitted = cluster_draw.context->depth_fits ? visbuf_submitted_surfaces.size() : 0;
		for (; r_change.materials_checked < kept + submitted; r_change.materials_checked++) {
			if (OS::get_singleton()->get_ticks_usec() - start_usec > 100u) {
				return;
			}
			if (r_change.materials_checked >= kept) {
				check_surface(visbuf_submitted_surfaces[r_change.materials_checked - kept]);
				continue;
			}
			for (const GeometryInstanceSurfaceDataCache *surf = cluster_list.instances[r_change.materials_checked]->surface_caches; surf; surf = surf->next) {
				if (surf->in_cluster_list) {
					check_surface(surf);
				}
			}
		}
		r_change.surfaces_waiting = r_change.surfaces_found_waiting;
		r_change.surfaces_found_waiting = 0;
		r_change.materials_ready = r_change.surfaces_waiting == 0;
	} else {
		for (; r_change.materials_checked < cluster_draw.order.size(); r_change.materials_checked++) {
			if (OS::get_singleton()->get_ticks_usec() - start_usec > 500u) {
				return;
			}
			const ClusterDraw::Bin &bin = cluster_draw.bins[uint32_t(cluster_draw.order.get_sorted()[r_change.materials_checked])];
			if (bin.shader->visbuf_eligible) {
				const uint32_t state = RendererRD::VisbufPass::get_live_material_state(bin.material->get_self(), bin.shader->uses_vertex, bin.shader->uses_alpha_clip || bin.shader->uses_discard);
				r_change.materials_ready = r_change.materials_ready && state != uint32_t(Table::STATE_MATERIAL_REFUSED) + uint32_t(Table::REJECT_TEXTURE_NOT_READY);
			}
		}
	}
	r_change.ready = r_change.materials_ready;
	r_change.materials_checked = 0;
	r_change.materials_ready = true;
}

void RenderForwardClustered::_change_cluster_lighting(RenderBufferDataForwardClustered::ClusterChange &r_change) {
	const SceneShaderForwardClustered::ShaderSpecialization &wanted = cluster_draw.next_specialization;
	const SceneShaderForwardClustered::ShaderSpecialization &now = cluster_draw.context->specialization;
	const uint64_t now_msec = OS::get_singleton()->get_ticks_msec();
	if (wanted.packed_0 == now.packed_0 && wanted.packed_1 == now.packed_1 && wanted.packed_2 == now.packed_2) {
		r_change.lighting_wait_msec = now_msec;
		return;
	}
	bool ready = true;
	const SceneShaderForwardClustered::ShaderData *last_shader = nullptr;
	bool last_feedback = false;
	for (const uint64_t entry : cluster_draw.order.get_sorted()) {
		const ClusterDraw::Bin &bin = cluster_draw.bins[uint32_t(entry)];
		if (bin.shader != last_shader || bin.has_feedback != last_feedback) {
			bool is_waiting = false;
			_get_cluster_color_pipeline(bin.shader, bin.has_feedback, *cluster_draw.context, wanted, is_waiting);
			ready = ready && !is_waiting;
			last_shader = bin.shader;
			last_feedback = bin.has_feedback;
		}
	}
	if (ready || GLOBAL_GET_CACHED(int, "rendering/occlusion/cluster_change_wait_msec") == 0) {
		ClusterContext next = *cluster_draw.context;
		next.specialization = wanted;
		_set_cluster_context(*cluster_draw.context, next);
	}
}

static RID _get_cluster_pipeline(SceneShaderForwardClustered::ShaderData *p_shader, bool p_material_feedback, SceneShaderForwardClustered::PipelineVersion p_version, uint32_t p_flags, RD::FramebufferFormatID p_format, const SceneShaderForwardClustered::ShaderSpecialization &p_specialization, bool &r_is_waiting) {
	if (!p_shader->poll_or_start_variant(p_version, p_flags, false)) {
		r_is_waiting = true;
		return RID();
	}
	p_shader->get_vertex_input_mask(p_version, p_flags, false);
	SceneShaderForwardClustered::ShaderData::PipelineKey key;
	key.vertex_format_id = RD::INVALID_ID;
	key.cull_mode = p_shader->cull_mode == RSE::CULL_MODE_DISABLED ? RD::POLYGON_CULL_DISABLED : RD::POLYGON_CULL_BACK;
	key.primitive_type = RSE::PRIMITIVE_TRIANGLES;
	key.version = p_version;
	key.color_pass_flags = p_flags;
	key.framebuffer_format_id = p_format;
	key.shader_specialization = p_specialization;
	key.shader_specialization.material_feedback = p_material_feedback;
	const uint32_t hash = key.hash();
	const bool was_finished = p_shader->pipeline_hash_map.was_requested(hash) && p_shader->pipeline_hash_map.is_finished(hash);
	const RID pipeline = p_shader->pipeline_hash_map.get_pipeline(key, hash, false, RSE::PIPELINE_SOURCE_SPECIALIZATION);
	if (pipeline.is_null() && !was_finished) {
		r_is_waiting = true;
		p_shader->pipeline_hash_map.move_pipeline_to_front(hash);
	}
	return pipeline;
}

RID RenderForwardClustered::_get_cluster_color_pipeline(SceneShaderForwardClustered::ShaderData *p_shader, bool p_material_feedback, const ClusterContext &p_context, const SceneShaderForwardClustered::ShaderSpecialization &p_specialization, bool &r_is_waiting) {
	return _get_cluster_pipeline(p_shader, p_material_feedback, SceneShaderForwardClustered::PIPELINE_VERSION_CLUSTER_COLOR, _get_cluster_pipeline_flags(p_context.color_pass_flags), p_context.color_format, p_specialization, r_is_waiting);
}

bool RenderForwardClustered::_prepare_cluster_pipelines(SceneShaderForwardClustered::ShaderData *p_shader, bool p_material_feedback) {
	const ClusterContext &context = *cluster_draw.context;
	SceneShaderForwardClustered::ShaderData::ClusterPipelines &pipelines = p_shader->cluster_pipelines[p_material_feedback];
	if (likely(pipelines.context == context.version && pipelines.generation == p_shader->pipeline_generation)) {
		return true;
	}
	const bool draws_normals = context.depth_format != RD::INVALID_ID;
	pipelines.context = 0;
	pipelines.is_waiting = false;
	cluster_draw.ready_context = 0;
	pipelines.depth_normal_roughness = draws_normals ? _get_cluster_pipeline(p_shader, p_material_feedback, SceneShaderForwardClustered::PIPELINE_VERSION_CLUSTER_DEPTH_NORMAL_ROUGHNESS, 0, context.depth_format, scene_shader.default_specialization, pipelines.is_waiting) : RID();
	pipelines.color = _get_cluster_color_pipeline(p_shader, p_material_feedback, context, context.specialization, pipelines.is_waiting);
	if (pipelines.color.is_null() || (draws_normals && pipelines.depth_normal_roughness.is_null())) {
		return false;
	}
	pipelines.context = context.version;
	pipelines.generation = p_shader->pipeline_generation;
	return true;
}

uint32_t RenderForwardClustered::_get_cluster_bin(const GeometryInstanceSurfaceDataCache *p_surf) {
	SceneShaderForwardClustered::MaterialData *material = p_surf->material;
	const bool has_feedback = material->material_feedback_rid.is_valid();
	if (material->cluster_list == cluster_draw.list) {
		cluster_draw.waiting_surfaces += material->cluster_bin == UINT32_MAX && p_surf->shader->cluster_pipelines[has_feedback].is_waiting ? 1u : 0u;
		return material->cluster_bin;
	}
	material->cluster_list = cluster_draw.list;
	material->cluster_bin = UINT32_MAX;
	if (!_prepare_cluster_pipelines(p_surf->shader, has_feedback)) {
		cluster_draw.waiting_surfaces += p_surf->shader->cluster_pipelines[has_feedback].is_waiting ? 1u : 0u;
		return UINT32_MAX;
	}
	LocalVector<uint32_t> &free_bins = cluster_draw.free_bins;
	const uint32_t bin = free_bins.is_empty() ? cluster_draw.bins.size() : free_bins[free_bins.size() - 1];
	if (!RendererRD::VisbufPass::set_bin(bin)) {
		return UINT32_MAX;
	}
	if (free_bins.is_empty()) {
		cluster_draw.bins.push_back(ClusterDraw::Bin());
	} else {
		free_bins.resize(free_bins.size() - 1);
	}
	cluster_draw.bins[bin] = { p_surf->shader, p_surf->material_uniform_set, UINT32_MAX, has_feedback, material, 0 };
	_use_cluster_bin(bin);
	return bin;
}

void RenderForwardClustered::_use_cluster_bin(uint32_t p_bin) {
	ClusterDraw::Bin &bin = cluster_draw.bins[p_bin];
#ifdef MODULE_TEXTURE_STREAMING_ENABLED
	if (bin.has_feedback) {
		bin.feedback_index = TextureStreaming::get_singleton()->feedback_buffer_material_index(bin.material->material_feedback_rid);
	}
#endif
	cluster_draw.order.add(bin.shader->index, p_bin);
	bin.material->set_as_used();
	bin.material->cluster_list = cluster_draw.list;
	bin.material->cluster_bin = p_bin;
}

void RenderForwardClustered::_drop_unkept_bins() {
	LocalVector<ClusterDraw::Bin> &bins = cluster_draw.bins;
	cluster_draw.order.clear();
	cluster_draw.free_bins.clear();
	while (!bins.is_empty() && bins[bins.size() - 1].kept_surfaces == 0) {
		bins.resize(bins.size() - 1);
	}
	for (uint32_t i = bins.size(); i > 0; i--) {
		if (bins[i - 1].kept_surfaces == 0) {
			bins[i - 1] = ClusterDraw::Bin();
			cluster_draw.free_bins.push_back(i - 1);
		}
	}
}

void RenderForwardClustered::_use_kept_bins() {
	uint32_t to_leave = 0;
	for (uint32_t i = 0; i < cluster_draw.bins.size(); i++) {
		ClusterDraw::Bin &bin = cluster_draw.bins[i];
		if (bin.kept_surfaces > 0) {
			bin.is_submitted = false;
			RendererRD::VisbufPass::set_bin(i);
			_use_cluster_bin(i);
			bin.is_renumbered = bin.feedback_index != UINT32_MAX && bin.feedback_index != bin.kept_feedback_index;
			to_leave += bin.is_renumbered ? bin.kept_surfaces : 0u;
		}
	}
	for (uint32_t i = cluster_list.instances.size(); i > 0 && to_leave > 0; i--) {
		GeometryInstanceForwardClustered *inst = cluster_list.instances[i - 1];
		uint32_t leaving = 0;
		for (const GeometryInstanceSurfaceDataCache *surf = inst->surface_caches; surf; surf = surf->next) {
			leaving += surf->kept_bin != UINT32_MAX && cluster_draw.bins[surf->kept_bin].is_renumbered ? 1u : 0u;
		}
		if (leaving > 0) {
			to_leave -= MIN(to_leave, leaving);
			_leave_cluster_list(inst);
		}
	}
}

void RenderForwardClustered::_skip_bins_out_of_view(const RenderSceneDataRD *p_scene_data) {
	cluster_draw.skipped_bins = 0;
	LocalVector<uint64_t> &drawn = cluster_draw.drawn;
	drawn = cluster_draw.order.get_sorted();
	if (!GLOBAL_GET_CACHED(bool, "rendering/occlusion/cluster_skip_materials_out_of_view")) {
		return;
	}
	static constexpr Projection::Planes ACTIVE_PLANES[5] = {
		Projection::PLANE_NEAR,
		Projection::PLANE_LEFT,
		Projection::PLANE_TOP,
		Projection::PLANE_RIGHT,
		Projection::PLANE_BOTTOM,
	};
	Plane planes[5];
	Vector3 neg_normals[5];
	for (int i = 0; i < 5; i++) {
		planes[i] = p_scene_data->cam_transform.xform(p_scene_data->cam_projection.get_projection_plane(ACTIVE_PLANES[i]));
		neg_normals[i] = -planes[i].normal;
	}
	const Vector3 cam_origin = p_scene_data->cam_transform.origin;
	auto is_in_view = [&](const AABB &p_box) {
		for (int i = 0; i < 5; i++) {
			const Vector3 nearest = p_box.get_support(neg_normals[i]);
			const real_t d = planes[i].distance_to(nearest);
			if (d > 0.1) {
				const real_t excess = d - 0.1;
				if (excess * excess > 0.000004 * nearest.distance_squared_to(cam_origin)) {
					return false;
				}
			}
		}
		return true;
	};
	uint32_t count = 0;
	for (const uint64_t entry : drawn) {
		ClusterDraw::Bin &bin = cluster_draw.bins[uint32_t(entry)];
		if (bin.is_submitted || bin.kept_boxes.has_any(is_in_view)) {
			drawn[count++] = entry;
		}
	}
	cluster_draw.skipped_bins = drawn.size() - count;
	drawn.resize(MAX(count, 1u));
}

uint32_t RenderForwardClustered::_update_cluster_row(GeometryInstanceSurfaceDataCache *p_surf, uint32_t p_feedback_index) {
	const GeometryInstanceForwardClustered *inst = p_surf->owner;
	const ClusterRow now = { p_surf->cluster_row.row, inst->transform_version, inst->flags_cache, inst->gi_offset_cache, inst->layer_mask, uint32_t(inst->shader_uniforms_offset), p_feedback_index };
	if (likely(now.row != UINT32_MAX && memcmp(&now, &p_surf->cluster_row, sizeof(ClusterRow)) == 0)) {
		return now.row;
	}
	p_surf->cluster_row = now;
	if (now.row == UINT32_MAX) {
		p_surf->cluster_row.row = cluster_draw.rows.take(1, UINT32_MAX / sizeof(SceneState::InstanceData));
		ERR_FAIL_COND_V(p_surf->cluster_row.row == UINT32_MAX, UINT32_MAX);
	}
	const uint32_t row = p_surf->cluster_row.row;
	LocalVector<ClusterDraw::Upload> &uploads = cluster_draw.uploads;
	if (!uploads.is_empty() && uploads[uploads.size() - 1].from + uploads[uploads.size() - 1].count == row) {
		uploads[uploads.size() - 1].count++;
	} else {
		uploads.push_back({ row, 1 });
	}
	InstanceSurfaceBounds bounds;
	SceneState::InstanceData data = {};
	_store_instance_data(p_surf, p_feedback_index, bounds, data);
	cluster_draw.upload_data.push_back(data);
	return row;
}

void RenderForwardClustered::_release_cluster_row(GeometryInstanceSurfaceDataCache *p_surf) {
	if (p_surf->cluster_row.row != UINT32_MAX) {
		cluster_draw.rows.give_back(p_surf->cluster_row.row, 1);
		p_surf->cluster_row = ClusterRow();
	}
}

bool RenderForwardClustered::_flush_cluster_rows() {
	if (cluster_draw.uploads.is_empty()) {
		return cluster_draw.rows_buffer.is_valid();
	}
	constexpr uint32_t row_size = sizeof(SceneState::InstanceData);
	if (!RendererRD::VisbufGeometryPool::ensure_gpu_buffer(cluster_draw.rows_buffer, cluster_draw.rows_capacity, cluster_draw.rows.get_end(), row_size, 16384u)) {
		return false;
	}
	RD *rd = RD::get_singleton();
	uint32_t first = 0;
	for (const ClusterDraw::Upload &upload : cluster_draw.uploads) {
		if (upload.from < cluster_draw.rows_capacity) {
			rd->buffer_update(cluster_draw.rows_buffer, upload.from * row_size, MIN(upload.count, cluster_draw.rows_capacity - upload.from) * row_size, cluster_draw.upload_data.ptr() + first);
		}
		first += upload.count;
	}
	cluster_draw.uploads.clear();
	cluster_draw.upload_data.clear();
	return true;
}

bool RenderForwardClustered::_mesh_fits_cluster_draw(const SceneShaderForwardClustered::ShaderData *p_shader, uint64_t p_format, RID p_multimesh) {
	uint64_t missing = p_shader->reads_uv2 ? uint64_t(RSE::ARRAY_FORMAT_TEX_UV2) : 0;
	for (int i = 0; i < RSE::ARRAY_CUSTOM_COUNT; i++) {
		missing |= p_shader->reads_custom[i] ? uint64_t(RSE::ARRAY_FORMAT_CUSTOM0) << i : 0;
	}
	return (p_format & missing) == 0 && !(p_shader->reads_color && p_multimesh.is_valid() && RendererRD::MeshStorage::get_singleton()->multimesh_uses_colors(p_multimesh));
}

uint32_t RenderForwardClustered::_get_cluster_material_id(const SceneShaderForwardClustered::ShaderData *p_shader, const SceneShaderForwardClustered::MaterialData *p_material) {
	if (p_material->next_pass.is_valid()) {
		return UINT32_MAX;
	}
	const bool alpha_clip = p_shader->uses_alpha_clip || p_shader->uses_discard;
	if (!p_shader->uses_vertex && !alpha_clip) {
		return RendererRD::VisbufPass::get_blank_material_id();
	}
	return RendererRD::VisbufPass::resolve_live_material_id(p_material->get_self(), p_shader->uses_vertex, alpha_clip, true);
}

bool RenderForwardClustered::_can_draw_clusters(RenderBufferDataForwardClustered *p_rb_data, RID p_depth_framebuffer, PassMode p_depth_pass_mode, uint32_t p_color_pass_flags) {
	RenderBufferDataForwardClustered::ClusterChange &change = p_rb_data->cluster_change;
	ClusterContext next = *cluster_draw.context;
	next.depth_fits = (p_depth_pass_mode == PASS_MODE_DEPTH || p_depth_pass_mode == PASS_MODE_DEPTH_NORMAL_ROUGHNESS) && p_depth_framebuffer.is_valid();
	next.depth_format = next.depth_fits && p_depth_pass_mode == PASS_MODE_DEPTH_NORMAL_ROUGHNESS ? RD::get_singleton()->framebuffer_get_format(p_depth_framebuffer) : RD::FramebufferFormatID(RD::INVALID_ID);
	next.color_pass_flags = p_color_pass_flags;
	next.color_format = RD::get_singleton()->framebuffer_get_format(p_rb_data->get_color_pass_fb(p_color_pass_flags));
	_set_cluster_context(*cluster_draw.context, next);
	if (cluster_draw.mode == CLUSTERS_RESOLVE) {
		_prepare_cluster_mode(change);
		return true;
	}
	change.lighting_wait_msec = cluster_draw.mode == CLUSTERS_OFF ? 0 : change.lighting_wait_msec;
	if (cluster_draw.mode == CLUSTERS_OFF || !next.depth_fits || cluster_draw.order.size() == 0 || !_flush_cluster_rows()) {
		change.ready = change.ready || cluster_draw.changes_mode;
		if (cluster_draw.mode == CLUSTERS_NORMAL_SHADER && next.depth_fits && cluster_draw.waiting_surfaces > ClusterDraw::MOST_WAITING_SURFACES) {
			_leave_normal_shader_mode(change);
		}
		return false;
	}
	if (cluster_draw.order.update()) {
		RendererRD::VisbufPass::note_bin_order_rebuilt();
	}
	_change_cluster_lighting(change);
	if (cluster_draw.changes_mode) {
		_prepare_cluster_mode(change);
	}
	const uint64_t context = cluster_draw.context->version;
	if (likely(cluster_draw.ready_context == context)) {
		return true;
	}
	bool all_ready = true;
	bool is_waiting = false;
	for (const uint64_t entry : cluster_draw.order.get_sorted()) {
		const ClusterDraw::Bin &bin = cluster_draw.bins[uint32_t(entry)];
		if (!_prepare_cluster_pipelines(bin.shader, bin.has_feedback)) {
			all_ready = false;
			is_waiting = is_waiting || bin.shader->cluster_pipelines[bin.has_feedback].is_waiting;
		}
	}
	const bool draws_list = RendererRD::VisbufPass::draws_kept_batches();
	cluster_list.lacks_shaders = cluster_list.lacks_shaders || (draws_list && !all_ready);
	cluster_draw.waiting_surfaces += is_waiting ? visbuf_submitted_surfaces.size() + (draws_list ? cluster_list.surfaces : 0u) : 0u;
	if (cluster_draw.waiting_surfaces > ClusterDraw::MOST_WAITING_SURFACES) {
		_leave_normal_shader_mode(change);
	}
	cluster_draw.ready_context = all_ready ? context : 0;
	return all_ready;
}

bool RenderForwardClustered::_draw_clusters(RID p_framebuffer, BitField<RD::DrawFlags> p_draw_flags, const Vector<Color> &p_clear, RID p_render_pass_uniform_set, const Rect2 &p_region, bool p_color) {
	RD *rd = RD::get_singleton();
	const ClusterContext &context = *cluster_draw.context;
	const SceneShaderForwardClustered::PipelineVersion version = p_color ? SceneShaderForwardClustered::PIPELINE_VERSION_CLUSTER_COLOR : SceneShaderForwardClustered::PIPELINE_VERSION_CLUSTER_DEPTH_NORMAL_ROUGHNESS;
	const RID draw_set = RendererRD::VisbufPass::get_bin_draw_set(cluster_draw.bins[uint32_t(cluster_draw.drawn[0])].shader->get_shader_variant(version, p_color ? _get_cluster_pipeline_flags(context.color_pass_flags) : 0, false), TRANSFORMS_UNIFORM_SET, cluster_draw.rows_buffer);
	ERR_FAIL_COND_V(draw_set.is_null(), false);
	const SceneState::PushConstant push_constant = {};
	bool uses_time = false;
	RID last_pipeline;

	const RD::DrawListID draw_list = rd->draw_list_begin(p_framebuffer, p_draw_flags, p_clear, 0.0f, 0u, p_region);
	rd->draw_list_bind_uniform_set(draw_list, render_base_uniform_set, SCENE_UNIFORM_SET);
	rd->draw_list_bind_uniform_set(draw_list, p_render_pass_uniform_set, RENDER_PASS_UNIFORM_SET);
	rd->draw_list_bind_uniform_set(draw_list, draw_set, TRANSFORMS_UNIFORM_SET);
	for (const uint64_t entry : cluster_draw.drawn) {
		const uint32_t index = uint32_t(entry);
		const ClusterDraw::Bin &bin = cluster_draw.bins[index];
		const SceneShaderForwardClustered::ShaderData::ClusterPipelines &pipelines = bin.shader->cluster_pipelines[bin.has_feedback];
		const RID pipeline = p_color ? pipelines.color : pipelines.depth_normal_roughness;
		if (pipeline.is_null()) {
			ERR_PRINT_ONCE("A shader for drawing clusters is missing, its surfaces stay black.");
			continue;
		}
		if (pipeline != last_pipeline) {
			rd->draw_list_bind_render_pipeline(draw_list, pipeline);
			rd->draw_list_set_push_constant(draw_list, &push_constant, sizeof(SceneState::PushConstant) - sizeof(SceneState::PushConstantUbershader));
			last_pipeline = pipeline;
		}
		if (bin.uniform_set.is_valid()) {
			rd->draw_list_try_bind_uniform_set(draw_list, bin.uniform_set, MATERIAL_UNIFORM_SET);
		}
		RendererRD::VisbufPass::draw_bin(draw_list, index);
		uses_time = uses_time || bin.shader->uses_time;
	}
	rd->draw_list_end();
	if (uses_time) {
		RenderingServerDefault::redraw_request();
	}
	return true;
}

void RenderForwardClustered::_draw_clusters_in_color(RenderBufferDataForwardClustered *p_rb_data, RID p_framebuffer, BitField<RD::DrawFlags> &r_draw_flags, const Vector<Color> &p_clear, RID p_render_pass_uniform_set, const Rect2 &p_region, const SceneShaderForwardClustered::ShaderSpecialization &p_specialization) {
	RENDER_TIMESTAMP("Render Clusters");
	p_rb_data->cluster_change.lighting = p_specialization;
	if (_draw_clusters(p_framebuffer, r_draw_flags, p_clear, p_render_pass_uniform_set, p_region, true)) {
		r_draw_flags = RD::DRAW_DEFAULT_ALL;
	}
}

bool RenderForwardClustered::begin_cluster_list(const Ref<RenderSceneBuffers> &p_render_buffers, RID p_scenario, uint32_t p_visible_layers, RID p_reflection_probe) {
	ClusterList &list = cluster_list;
	list.missed_in_cull.clear();
	list.in_view = false;
	list.culled_without = false;
	if (p_render_buffers.is_null() || p_reflection_probe.is_valid()) {
		return false;
	}
	const ObjectID render_buffers = p_render_buffers->get_instance_id();
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	const Size2i size = Ref<RenderSceneBuffersRD>(p_render_buffers)->get_internal_size();
	const uint64_t pixels = uint64_t(size.x) * uint64_t(size.y);
	if (list.render_buffers != render_buffers && !list.instances.is_empty() && frame <= list.last_frame + 2 && pixels <= list.pixels) {
		return false;
	}
	const bool lacks_room = RendererRD::VisbufPass::take_kept_lacks_room() && frame > list.emptied_frame + 60;
	if (lacks_room) {
		list.emptied_frame = frame;
	}
	if (lacks_room || list.render_buffers != render_buffers || list.scenario != p_scenario || list.visible_layers != p_visible_layers) {
		_empty_cluster_list();
		list.render_buffers = render_buffers;
		list.scenario = p_scenario;
		list.visible_layers = p_visible_layers;
	}
	list.last_frame = frame;
	list.pixels = pixels;
	list.in_view = true;
	list.culled_without = !list.instances.is_empty();
	return list.culled_without;
}

bool RenderForwardClustered::_use_cluster_list(bool p_can_keep, uint32_t p_features) {
	ClusterList &list = cluster_list;
	if (!list.in_view) {
		return false;
	}
	list.in_view = false;
	const bool keeps = p_can_keep && cluster_draw.mode != CLUSTERS_OFF && GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_keep_surfaces");
	const bool normal_shader = cluster_draw.mode == CLUSTERS_NORMAL_SHADER;
	const uint32_t features = p_features | (RendererRD::VisbufPass::get_lod_error_px() > 0.0f ? 1u : 0u) | (normal_shader ? 1u << 31 : 0u);
	if (!keeps || list.features != features || list.lacks_shaders || RendererRD::VisbufPass::has_too_many_kept()) {
		list.lacks_shaders = false;
		_empty_cluster_list();
		list.features = features;
	}
	if (!keeps) {
		return false;
	}
	RendererRD::VisbufPass::draw_kept_batches(true);
	RendererRD::VisbufPass::find_changed_kept_materials(list.changed_materials);
	if (!list.changed_materials.is_empty()) {
		for (uint32_t i = list.instances.size(); i > 0; i--) {
			if (RendererRD::VisbufPass::uses_material(list.instances[i - 1]->kept_batches, list.changed_materials)) {
				_leave_cluster_list(list.instances[i - 1]);
			}
		}
	}
	if (normal_shader) {
		_use_kept_bins();
	}
	return true;
}

void RenderForwardClustered::_keep_in_cluster_list(GeometryInstanceForwardClustered *p_inst, uint32_t p_first_surface, uint32_t p_first_batch, uint64_t p_primitives) {
	ClusterList &list = cluster_list;
	if (p_inst->cluster_list_refused || p_inst->fade_near || p_inst->fade_far || p_inst->fade_group != 0) {
		return;
	}
	if (!RSG::scene->instance_can_stay_in_cluster_list(p_inst->instance)) {
		p_inst->cluster_list_refused = true;
		return;
	}
	if (cluster_draw.mode == CLUSTERS_NORMAL_SHADER) {
		for (uint32_t i = p_first_surface; i < visbuf_submitted_surfaces.size(); i++) {
			const ClusterDraw::Bin &bin = cluster_draw.bins[visbuf_submitted_surfaces[i]->material->cluster_bin];
			if (bin.has_feedback && bin.feedback_index == UINT32_MAX) {
				return;
			}
		}
	}
	if (!RendererRD::VisbufPass::keep_batches(p_inst->kept_batches, p_first_batch)) {
		return;
	}
	const uint32_t surfaces = visbuf_submitted_surfaces.size() - p_first_surface;
	for (uint32_t i = p_first_surface; i < visbuf_submitted_surfaces.size(); i++) {
		GeometryInstanceSurfaceDataCache *surf = visbuf_submitted_surfaces[i];
		surf->in_cluster_list = true;
		if (cluster_draw.mode == CLUSTERS_NORMAL_SHADER) {
			surf->kept_bin = surf->material->cluster_bin;
			ClusterDraw::Bin &bin = cluster_draw.bins[surf->kept_bin];
			bin.kept_surfaces++;
			bin.kept_feedback_index = bin.feedback_index;
			bin.kept_boxes.add(p_inst->transformed_aabb);
		}
	}
	visbuf_submitted_surfaces.resize(p_first_surface);
	if (p_inst->kept_index == UINT32_MAX) {
		p_inst->kept_index = list.instances.size();
		list.instances.push_back(p_inst);
	}
	p_inst->kept_surfaces += surfaces;
	p_inst->kept_primitives += p_primitives;
	list.surfaces += surfaces;
	list.primitives += p_primitives;

	bool whole = true;
	for (const GeometryInstanceSurfaceDataCache *surf = p_inst->surface_caches; surf && whole; surf = surf->next) {
		whole = surf->in_cluster_list;
	}
	if (whole) {
		p_inst->skipped_in_cull = true;
		RSG::scene->instance_set_in_cluster_list(p_inst->instance, true);
	}
}

void RenderForwardClustered::_leave_cluster_list(GeometryInstanceForwardClustered *p_inst) {
	ClusterList &list = cluster_list;
	RendererRD::VisbufPass::release_batches(p_inst->kept_batches);
	for (GeometryInstanceSurfaceDataCache *surf = p_inst->surface_caches; surf; surf = surf->next) {
		surf->in_cluster_list = false;
		if (surf->kept_bin != UINT32_MAX) {
			ClusterDraw::Bin &bin = cluster_draw.bins[surf->kept_bin];
			bin.kept_surfaces--;
			bin.kept_boxes.remove(p_inst->transformed_aabb);
			surf->kept_bin = UINT32_MAX;
		}
	}
	list.instances[p_inst->kept_index] = list.instances[list.instances.size() - 1];
	list.instances[p_inst->kept_index]->kept_index = p_inst->kept_index;
	list.instances.resize(list.instances.size() - 1);
	list.surfaces -= p_inst->kept_surfaces;
	list.primitives -= p_inst->kept_primitives;
	p_inst->kept_index = UINT32_MAX;
	p_inst->kept_surfaces = 0;
	p_inst->kept_primitives = 0;
	if (p_inst->skipped_in_cull) {
		p_inst->skipped_in_cull = false;
		RSG::scene->instance_set_in_cluster_list(p_inst->instance, false);
		if (list.culled_without) {
			list.missed_in_cull.push_back(p_inst);
		}
	}
}

void RenderForwardClustered::GeometryInstanceForwardClustered::leave_cluster_list() {
	cluster_list_refused = false;
	if (kept_index != UINT32_MAX && RenderForwardClustered::get_singleton()) {
		RenderForwardClustered::get_singleton()->_leave_cluster_list(this);
	}
}

void RenderForwardClustered::_empty_cluster_list() {
	while (!cluster_list.instances.is_empty()) {
		_leave_cluster_list(cluster_list.instances[cluster_list.instances.size() - 1]);
	}
}

void RenderForwardClustered::_draw_cluster_list_as_nodes() {
	if (!RendererRD::VisbufPass::draws_kept_batches()) {
		return;
	}
	RenderList &rl = render_list[RENDER_LIST_OPAQUE];
	for (GeometryInstanceForwardClustered *inst : cluster_list.instances) {
		uint32_t flags = (inst->base_flags & ~INSTANCE_DATA_FLAGS_FADE_MASK) | INSTANCE_DATA_FLAGS_FADE_MASK | (cluster_list.features & INSTANCE_DATA_FLAG_USE_GI_BUFFERS);
		if (inst->non_uniform_scale) {
			flags |= INSTANCE_DATA_FLAGS_NON_UNIFORM_SCALE;
		}
		if (inst->can_sdfgi) {
			flags |= cluster_list.features & INSTANCE_DATA_FLAG_USE_SDFGI;
		}
		inst->flags_cache = flags;
		inst->gi_offset_cache = 0xFFFFFFFF;
		inst->dithered_fade_cache = false;
		for (GeometryInstanceSurfaceDataCache *surf = inst->surface_caches; surf; surf = surf->next) {
			if (surf->in_cluster_list) {
				surf->sort.uses_forward_gi = 0;
				surf->sort.uses_lightmap = 0;
				surf->sort.lod_index = 0;
				surf->uses_lightmap_specular = false;
				surf->color_pass_inclusion_mask = 0;
				rl.add_element(surf);
			}
		}
	}
	_empty_cluster_list();
	RendererRD::VisbufPass::draw_kept_batches(false);
}
