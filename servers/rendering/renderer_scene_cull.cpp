/**************************************************************************/
/*  renderer_scene_cull.cpp                                               */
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

#include "omni_shadow_face_mask.h"
#include "renderer_scene_cull.h"

#include "GardenCore/rendering/gi_stack/positional_shadow_static_cache.h"
#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/math/geometry_3d.h"
#include "core/object/callable_mp.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_scene_seen_depth.h"
#include "servers/rendering/rendering_light_culler.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_default.h"

#ifndef XR_DISABLED
#include "servers/xr/xr_interface.h"
#endif

//#define DEBUG_CULL_TIME
#ifdef DEBUG_CULL_TIME
#include "core/os/os.h"
#endif

/* HALTON SEQUENCE */

#ifndef _3D_DISABLED
static float get_halton_value(int p_index, int p_base) {
	float f = 1;
	float r = 0;
	while (p_index > 0) {
		f = f / static_cast<float>(p_base);
		r = r + f * (p_index % p_base);
		p_index = p_index / p_base;
	}
	return r * 2.0f - 1.0f;
}
#endif // _3D_DISABLED

/* EVENT QUEUING */

void RendererSceneCull::tick() {
	if (_interpolation_data.interpolation_enabled) {
		update_interpolation_tick(true);
	}
}

void RendererSceneCull::pre_draw(bool p_will_draw) {
	if (_interpolation_data.interpolation_enabled) {
		update_interpolation_frame(p_will_draw);
	}
}

/* CAMERA API */

RID RendererSceneCull::camera_allocate() {
	return camera_owner.allocate_rid();
}
void RendererSceneCull::camera_initialize(RID p_rid) {
	camera_owner.initialize_rid(p_rid);
}

void RendererSceneCull::camera_set_perspective(RID p_camera, float p_fovy_degrees, float p_z_near, float p_z_far) {
	Camera *camera = camera_owner.get_or_null(p_camera);
	ERR_FAIL_NULL(camera);
	camera->type = Camera::PERSPECTIVE;
	camera->fov = p_fovy_degrees;
	camera->znear = p_z_near;
	camera->zfar = p_z_far;
	camera->offsets.clear();
	camera->projections.clear();
}

void RendererSceneCull::camera_set_orthogonal(RID p_camera, float p_size, float p_z_near, float p_z_far) {
	Camera *camera = camera_owner.get_or_null(p_camera);
	ERR_FAIL_NULL(camera);
	camera->type = Camera::ORTHOGONAL;
	camera->size = p_size;
	camera->znear = p_z_near;
	camera->zfar = p_z_far;
	camera->offsets.clear();
	camera->projections.clear();
}

void RendererSceneCull::camera_set_frustum(RID p_camera, float p_size, Vector2 p_offset, float p_z_near, float p_z_far) {
	Camera *camera = camera_owner.get_or_null(p_camera);
	ERR_FAIL_NULL(camera);
	camera->type = Camera::FRUSTUM;
	camera->size = p_size;
	camera->offset = p_offset;
	camera->znear = p_z_near;
	camera->zfar = p_z_far;
	camera->offsets.clear();
	camera->projections.clear();
}

void RendererSceneCull::camera_set_xr_projections(RID p_camera, TypedArray<Projection> p_projections, TypedArray<Transform3D> p_offsets) {
	ERR_FAIL_COND(p_projections.is_empty());
	bool has_offsets = !p_offsets.is_empty();
	ERR_FAIL_COND(has_offsets && p_offsets.size() != p_projections.size());

	Camera *camera = camera_owner.get_or_null(p_camera);
	ERR_FAIL_NULL(camera);
	camera->type = Camera::XR;
	camera->offsets.resize(p_projections.size());
	camera->projections.resize(p_projections.size());
	for (int i = 0; i < p_projections.size(); i++) {
		if (has_offsets) {
			camera->offsets[i] = p_offsets[i];
		} else {
			camera->offsets[i] = Transform3D();
		}
		camera->projections[i] = p_projections[i];
	}
}

void RendererSceneCull::camera_set_transform(RID p_camera, const Transform3D &p_transform) {
	Camera *camera = camera_owner.get_or_null(p_camera);
	ERR_FAIL_NULL(camera);

	camera->transform = p_transform.orthonormalized();
}

void RendererSceneCull::camera_set_cull_mask(RID p_camera, uint32_t p_layers) {
	Camera *camera = camera_owner.get_or_null(p_camera);
	ERR_FAIL_NULL(camera);

	camera->visible_layers = p_layers;
}

void RendererSceneCull::camera_set_environment(RID p_camera, RID p_env) {
	Camera *camera = camera_owner.get_or_null(p_camera);
	ERR_FAIL_NULL(camera);
	camera->env = p_env;
}

void RendererSceneCull::camera_set_camera_attributes(RID p_camera, RID p_attributes) {
	Camera *camera = camera_owner.get_or_null(p_camera);
	ERR_FAIL_NULL(camera);
	camera->attributes = p_attributes;
}

void RendererSceneCull::camera_set_compositor(RID p_camera, RID p_compositor) {
	Camera *camera = camera_owner.get_or_null(p_camera);
	ERR_FAIL_NULL(camera);
	camera->compositor = p_compositor;
}

void RendererSceneCull::camera_set_use_vertical_aspect(RID p_camera, bool p_enable) {
	Camera *camera = camera_owner.get_or_null(p_camera);
	ERR_FAIL_NULL(camera);
	camera->vaspect = p_enable;
}

bool RendererSceneCull::is_camera(RID p_camera) const {
	return camera_owner.owns(p_camera);
}

#ifndef XR_DISABLED
bool RendererSceneCull::is_xr_camera(RID p_camera) const {
	Camera *camera = camera_owner.get_or_null(p_camera);
	ERR_FAIL_NULL_V(camera, false);
	return camera->type == Camera::XR;
}
#endif

/* OCCLUDER API */

RID RendererSceneCull::occluder_allocate() {
	return RendererSceneOcclusionCull::get_singleton()->occluder_allocate();
}

void RendererSceneCull::occluder_initialize(RID p_rid) {
	RendererSceneOcclusionCull::get_singleton()->occluder_initialize(p_rid);
}

void RendererSceneCull::occluder_set_mesh(RID p_occluder, const PackedVector3Array &p_vertices, const PackedInt32Array &p_indices) {
	RendererSceneOcclusionCull::get_singleton()->occluder_set_mesh(p_occluder, p_vertices, p_indices);
}

/* SCENARIO API */

void RendererSceneCull::_instance_pair(Instance *p_A, Instance *p_B) {
	RendererSceneCull *self = (RendererSceneCull *)singleton;
	Instance *A = p_A;
	Instance *B = p_B;

	//instance indices are designed so greater always contains lesser
	if (A->base_type > B->base_type) {
		SWAP(A, B); //lesser always first
	}

	if (B->base_type == RSE::INSTANCE_LIGHT && ((1 << A->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		InstanceLightData *light = static_cast<InstanceLightData *>(B->base_data);
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(A->base_data);

		if (!(light->cull_mask & A->layer_mask)) {
			// Early return if the object's layer mask doesn't match the light's cull mask.
			return;
		}

		geom->lights.insert(B);
		light->geometries.insert(A);

		if (InstanceData::casts_raster_shadow(geom->can_cast_shadows, A->no_raster_shadow)) {
			mark_positional_light_shadow_dirty_for_geom<Instance, InstanceData, InstanceGeometryData>(A, light);
		}

		if (A->scenario && A->array_index >= 0) {
			InstanceData &idata = A->scenario->instance_data[A->array_index];
			idata.flags |= InstanceData::FLAG_GEOM_LIGHTING_DIRTY;
		}

		if (light->uses_projector) {
			geom->projector_count++;
			if (geom->projector_count == 1) {
				InstanceData &idata = A->scenario->instance_data[A->array_index];
				idata.flags |= InstanceData::FLAG_GEOM_PROJECTOR_SOFTSHADOW_DIRTY;
				_take_out_of_cluster_list(A);
			}
		}

		if (light->uses_softshadow) {
			geom->softshadow_count++;
			if (geom->softshadow_count == 1) {
				InstanceData &idata = A->scenario->instance_data[A->array_index];
				idata.flags |= InstanceData::FLAG_GEOM_PROJECTOR_SOFTSHADOW_DIRTY;
				_take_out_of_cluster_list(A);
			}
		}

	} else if (self->geometry_instance_pair_mask & (1 << RSE::INSTANCE_REFLECTION_PROBE) && B->base_type == RSE::INSTANCE_REFLECTION_PROBE && ((1 << A->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		if (!(A->layer_mask & RSG::light_storage->reflection_probe_get_reflection_mask(B->base))) {
			// Early return if the object's layer mask doesn't match the reflection mask.
			return;
		}

		InstanceReflectionProbeData *reflection_probe = static_cast<InstanceReflectionProbeData *>(B->base_data);
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(A->base_data);

		geom->reflection_probes.insert(B);
		reflection_probe->geometries.insert(A);

		if (A->scenario && A->array_index >= 0) {
			InstanceData &idata = A->scenario->instance_data[A->array_index];
			idata.flags |= InstanceData::FLAG_GEOM_REFLECTION_DIRTY;
		}

	} else if (self->geometry_instance_pair_mask & (1 << RSE::INSTANCE_DECAL) && B->base_type == RSE::INSTANCE_DECAL && ((1 << A->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		InstanceDecalData *decal = static_cast<InstanceDecalData *>(B->base_data);
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(A->base_data);

		if (!(decal->cull_mask & A->layer_mask)) {
			// Early return if the object's layer mask doesn't match the decal's cull mask.
			return;
		}

		geom->decals.insert(B);
		decal->geometries.insert(A);

		if (A->scenario && A->array_index >= 0) {
			InstanceData &idata = A->scenario->instance_data[A->array_index];
			idata.flags |= InstanceData::FLAG_GEOM_DECAL_DIRTY;
		}

	} else if (B->base_type == RSE::INSTANCE_LIGHTMAP && ((1 << A->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		InstanceLightmapData *lightmap_data = static_cast<InstanceLightmapData *>(B->base_data);
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(A->base_data);

		if (A->dynamic_gi) {
			geom->lightmap_captures.insert(B);
			lightmap_data->geometries.insert(A);

			if (A->scenario && A->array_index >= 0) {
				InstanceData &idata = A->scenario->instance_data[A->array_index];
				idata.flags |= InstanceData::FLAG_LIGHTMAP_CAPTURE;
			}
			((RendererSceneCull *)self)->_instance_queue_update(A, false, false); //need to update capture
		}

	} else if (self->geometry_instance_pair_mask & (1 << RSE::INSTANCE_VOXEL_GI) && B->base_type == RSE::INSTANCE_VOXEL_GI && ((1 << A->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		InstanceVoxelGIData *voxel_gi = static_cast<InstanceVoxelGIData *>(B->base_data);
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(A->base_data);

		geom->voxel_gi_instances.insert(B);

		if (A->dynamic_gi) {
			voxel_gi->dynamic_geometries.insert(A);
		} else {
			voxel_gi->geometries.insert(A);
		}

		if (A->scenario && A->array_index >= 0) {
			InstanceData &idata = A->scenario->instance_data[A->array_index];
			idata.flags |= InstanceData::FLAG_GEOM_VOXEL_GI_DIRTY;
			_take_out_of_cluster_list(A);
		}

	} else if (B->base_type == RSE::INSTANCE_VOXEL_GI && A->base_type == RSE::INSTANCE_LIGHT) {
		InstanceVoxelGIData *voxel_gi = static_cast<InstanceVoxelGIData *>(B->base_data);
		voxel_gi->lights.insert(A);
	} else if (B->base_type == RSE::INSTANCE_PARTICLES_COLLISION && A->base_type == RSE::INSTANCE_PARTICLES) {
		InstanceParticlesCollisionData *collision = static_cast<InstanceParticlesCollisionData *>(B->base_data);

		if ((collision->cull_mask & A->layer_mask)) {
			RSG::particles_storage->particles_add_collision(A->base, collision->instance);
		}
	}
}

void RendererSceneCull::_instance_unpair(Instance *p_A, Instance *p_B) {
	RendererSceneCull *self = singleton;
	Instance *A = p_A;
	Instance *B = p_B;

	//instance indices are designed so greater always contains lesser
	if (A->base_type > B->base_type) {
		SWAP(A, B); //lesser always first
	}

	if (B->base_type == RSE::INSTANCE_LIGHT && ((1 << A->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		InstanceLightData *light = static_cast<InstanceLightData *>(B->base_data);
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(A->base_data);

		if (!(light->cull_mask & A->layer_mask)) {
			// Early return if the object's layer mask doesn't match the light's cull mask.
			return;
		}

		geom->lights.erase(B);
		light->geometries.erase(A);

		if (InstanceData::casts_raster_shadow(geom->can_cast_shadows, A->no_raster_shadow)) {
			mark_positional_light_shadow_dirty_for_geom<Instance, InstanceData, InstanceGeometryData>(A, light);
		}

		if (A->scenario && A->array_index >= 0) {
			InstanceData &idata = A->scenario->instance_data[A->array_index];
			idata.flags |= InstanceData::FLAG_GEOM_LIGHTING_DIRTY;
		}

		if (light->uses_projector) {
#ifdef DEBUG_ENABLED
			if (geom->projector_count == 0) {
				ERR_PRINT("geom->projector_count==0 - BUG!");
			}
#endif
			geom->projector_count--;
			if (geom->projector_count == 0) {
				InstanceData &idata = A->scenario->instance_data[A->array_index];
				idata.flags |= InstanceData::FLAG_GEOM_PROJECTOR_SOFTSHADOW_DIRTY;
				_take_out_of_cluster_list(A);
			}
		}

		if (light->uses_softshadow) {
#ifdef DEBUG_ENABLED
			if (geom->softshadow_count == 0) {
				ERR_PRINT("geom->softshadow_count==0 - BUG!");
			}
#endif
			geom->softshadow_count--;
			if (geom->softshadow_count == 0) {
				InstanceData &idata = A->scenario->instance_data[A->array_index];
				idata.flags |= InstanceData::FLAG_GEOM_PROJECTOR_SOFTSHADOW_DIRTY;
				_take_out_of_cluster_list(A);
			}
		}

	} else if (self->geometry_instance_pair_mask & (1 << RSE::INSTANCE_REFLECTION_PROBE) && B->base_type == RSE::INSTANCE_REFLECTION_PROBE && ((1 << A->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		InstanceReflectionProbeData *reflection_probe = static_cast<InstanceReflectionProbeData *>(B->base_data);
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(A->base_data);

		geom->reflection_probes.erase(B);
		reflection_probe->geometries.erase(A);

		if (A->scenario && A->array_index >= 0) {
			InstanceData &idata = A->scenario->instance_data[A->array_index];
			idata.flags |= InstanceData::FLAG_GEOM_REFLECTION_DIRTY;
		}

	} else if (self->geometry_instance_pair_mask & (1 << RSE::INSTANCE_DECAL) && B->base_type == RSE::INSTANCE_DECAL && ((1 << A->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		InstanceDecalData *decal = static_cast<InstanceDecalData *>(B->base_data);
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(A->base_data);

		if (!(decal->cull_mask & A->layer_mask)) {
			// Early return if the object's layer mask doesn't match the decal's cull mask.
			return;
		}

		geom->decals.erase(B);
		decal->geometries.erase(A);

		if (A->scenario && A->array_index >= 0) {
			InstanceData &idata = A->scenario->instance_data[A->array_index];
			idata.flags |= InstanceData::FLAG_GEOM_DECAL_DIRTY;
		}

	} else if (B->base_type == RSE::INSTANCE_LIGHTMAP && ((1 << A->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		InstanceLightmapData *lightmap_data = static_cast<InstanceLightmapData *>(B->base_data);
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(A->base_data);
		if (A->dynamic_gi) {
			geom->lightmap_captures.erase(B);

			if (geom->lightmap_captures.is_empty() && A->scenario && A->array_index >= 0) {
				InstanceData &idata = A->scenario->instance_data[A->array_index];
				idata.flags &= ~InstanceData::FLAG_LIGHTMAP_CAPTURE;
			}

			lightmap_data->geometries.erase(A);
			self->_instance_queue_update(A, false, false); //need to update capture
		}

	} else if (self->geometry_instance_pair_mask & (1 << RSE::INSTANCE_VOXEL_GI) && B->base_type == RSE::INSTANCE_VOXEL_GI && ((1 << A->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		InstanceVoxelGIData *voxel_gi = static_cast<InstanceVoxelGIData *>(B->base_data);
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(A->base_data);

		geom->voxel_gi_instances.erase(B);
		if (A->dynamic_gi) {
			voxel_gi->dynamic_geometries.erase(A);
		} else {
			voxel_gi->geometries.erase(A);
		}

		if (A->scenario && A->array_index >= 0) {
			InstanceData &idata = A->scenario->instance_data[A->array_index];
			idata.flags |= InstanceData::FLAG_GEOM_VOXEL_GI_DIRTY;
			_take_out_of_cluster_list(A);
		}

	} else if (B->base_type == RSE::INSTANCE_VOXEL_GI && A->base_type == RSE::INSTANCE_LIGHT) {
		InstanceVoxelGIData *voxel_gi = static_cast<InstanceVoxelGIData *>(B->base_data);
		voxel_gi->lights.erase(A);
	} else if (B->base_type == RSE::INSTANCE_PARTICLES_COLLISION && A->base_type == RSE::INSTANCE_PARTICLES) {
		InstanceParticlesCollisionData *collision = static_cast<InstanceParticlesCollisionData *>(B->base_data);

		if ((collision->cull_mask & A->layer_mask)) {
			RSG::particles_storage->particles_remove_collision(A->base, collision->instance);
		}
	}
}

RID RendererSceneCull::scenario_allocate() {
	return scenario_owner.allocate_rid();
}
void RendererSceneCull::scenario_initialize(RID p_rid) {
	scenario_owner.initialize_rid(p_rid);

	Scenario *scenario = scenario_owner.get_or_null(p_rid);
	scenario->self = p_rid;

	scenario->reflection_probe_shadow_atlas = RSG::light_storage->shadow_atlas_create();
	RSG::light_storage->shadow_atlas_set_size(scenario->reflection_probe_shadow_atlas, 1024); //make enough shadows for close distance, don't bother with rest
	RSG::light_storage->shadow_atlas_set_quadrant_subdivision(scenario->reflection_probe_shadow_atlas, 0, 4);
	RSG::light_storage->shadow_atlas_set_quadrant_subdivision(scenario->reflection_probe_shadow_atlas, 1, 4);
	RSG::light_storage->shadow_atlas_set_quadrant_subdivision(scenario->reflection_probe_shadow_atlas, 2, 4);
	RSG::light_storage->shadow_atlas_set_quadrant_subdivision(scenario->reflection_probe_shadow_atlas, 3, 8);

	scenario->reflection_atlas = RSG::light_storage->reflection_atlas_create();

	scenario->instance_aabbs.set_page_pool(&instance_aabb_page_pool);
	scenario->instance_data.set_page_pool(&instance_data_page_pool);
	scenario->instance_visibility.set_page_pool(&instance_visibility_data_page_pool);

	RendererSceneOcclusionCull::get_singleton()->add_scenario(p_rid);
}

void RendererSceneCull::scenario_set_environment(RID p_scenario, RID p_environment) {
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL(scenario);
	scenario->environment = p_environment;
}

void RendererSceneCull::scenario_set_camera_attributes(RID p_scenario, RID p_camera_attributes) {
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL(scenario);
	scenario->camera_attributes = p_camera_attributes;
}

void RendererSceneCull::scenario_set_compositor(RID p_scenario, RID p_compositor) {
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL(scenario);
	scenario->compositor = p_compositor;
}

void RendererSceneCull::scenario_set_fallback_environment(RID p_scenario, RID p_environment) {
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL(scenario);
	scenario->fallback_environment = p_environment;
}

void RendererSceneCull::scenario_set_reflection_atlas_size(RID p_scenario, int p_reflection_size, int p_reflection_count) {
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL(scenario);
	RSG::light_storage->reflection_atlas_set_size(scenario->reflection_atlas, p_reflection_size, p_reflection_count);
}

bool RendererSceneCull::is_scenario(RID p_scenario) const {
	return scenario_owner.owns(p_scenario);
}

RID RendererSceneCull::scenario_get_environment(RID p_scenario) {
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL_V(scenario, RID());
	return scenario->environment;
}

void RendererSceneCull::scenario_remove_viewport_visibility_mask(RID p_scenario, RID p_viewport) {
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL(scenario);
	if (!scenario->viewport_visibility_masks.has(p_viewport)) {
		return;
	}

	uint64_t mask = scenario->viewport_visibility_masks[p_viewport];
	scenario->used_viewport_visibility_bits &= ~mask;
	scenario->viewport_visibility_masks.erase(p_viewport);
}

void RendererSceneCull::scenario_add_viewport_visibility_mask(RID p_scenario, RID p_viewport) {
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL(scenario);
	ERR_FAIL_COND(scenario->viewport_visibility_masks.has(p_viewport));

	uint64_t new_mask = 1;
	while (new_mask & scenario->used_viewport_visibility_bits) {
		new_mask <<= 1;
	}

	if (new_mask == 0) {
		ERR_PRINT("Only 64 viewports per scenario allowed when using visibility ranges.");
		new_mask = ((uint64_t)1) << 63;
	}

	scenario->viewport_visibility_masks[p_viewport] = new_mask;
	scenario->used_viewport_visibility_bits |= new_mask;
}

/* INSTANCING API */

void RendererSceneCull::_instance_queue_update(Instance *p_instance, bool p_update_aabb, bool p_update_dependencies) const {
	if (p_update_aabb) {
		p_instance->update_aabb = true;
	}
	if (p_update_dependencies) {
		p_instance->update_dependencies = true;
	}

	if (p_instance->update_item.in_list()) {
		return;
	}

	_instance_update_list.add(&p_instance->update_item);
}

RID RendererSceneCull::instance_allocate() {
	return instance_owner.allocate_rid();
}
void RendererSceneCull::instance_initialize(RID p_rid) {
	instance_owner.initialize_rid(p_rid);
	Instance *instance = instance_owner.get_or_null(p_rid);
	instance->self = p_rid;
}

void RendererSceneCull::_instance_update_mesh_instance(Instance *p_instance) const {
	bool needs_instance = RSG::mesh_storage->mesh_needs_instance(p_instance->base, p_instance->skeleton.is_valid());
	if (needs_instance != p_instance->mesh_instance.is_valid()) {
		if (needs_instance) {
			p_instance->mesh_instance = RSG::mesh_storage->mesh_instance_create(p_instance->base);

		} else {
			RSG::mesh_storage->mesh_instance_free(p_instance->mesh_instance);
			p_instance->mesh_instance = RID();
		}

		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(p_instance->base_data);
		geom->geometry_instance->set_mesh_instance(p_instance->mesh_instance);

		if (p_instance->scenario && p_instance->array_index >= 0) {
			InstanceData &idata = p_instance->scenario->instance_data[p_instance->array_index];
			if (p_instance->mesh_instance.is_valid()) {
				idata.flags |= InstanceData::FLAG_USES_MESH_INSTANCE;
			} else {
				idata.flags &= ~InstanceData::FLAG_USES_MESH_INSTANCE;
			}
		}
	}

	if (p_instance->mesh_instance.is_valid()) {
		RSG::mesh_storage->mesh_instance_set_skeleton(p_instance->mesh_instance, p_instance->skeleton);
	}
}

void RendererSceneCull::instance_set_base(RID p_instance, RID p_base) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	Scenario *scenario = instance->scenario;

	if (instance->base_type != RSE::INSTANCE_NONE) {
		invalidate_static_shadow_for_instance<InstanceData>(scenario, instance);
		//free anything related to that base

		if (scenario && instance->indexer_id.is_valid()) {
			_unpair_instance(instance);
		}

		if (instance->mesh_instance.is_valid()) {
			RSG::mesh_storage->mesh_instance_free(instance->mesh_instance);
			instance->mesh_instance = RID();
			// no need to set instance data flag here, as it was freed above
		}

		switch (instance->base_type) {
			case RSE::INSTANCE_MESH:
			case RSE::INSTANCE_MULTIMESH:
			case RSE::INSTANCE_PARTICLES: {
				InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
				scene_render->geometry_instance_free(geom->geometry_instance);
			} break;
			case RSE::INSTANCE_LIGHT: {
				InstanceLightData *light = static_cast<InstanceLightData *>(instance->base_data);

				if (scenario && instance->visible && RSG::light_storage->light_get_type(instance->base) != RSE::LIGHT_DIRECTIONAL && light->bake_mode == RSE::LIGHT_BAKE_DYNAMIC) {
					scenario->dynamic_lights.erase(light->instance);
				}

#ifdef DEBUG_ENABLED
				if (light->geometries.size()) {
					ERR_PRINT("BUG, indexing did not unpair geometries from light.");
				}
#endif
				if (scenario && light->D) {
					scenario->directional_lights.erase(light->D);
					light->D = nullptr;
				}
				RSG::light_storage->light_instance_free(light->instance);
			} break;
			case RSE::INSTANCE_PARTICLES_COLLISION: {
				InstanceParticlesCollisionData *collision = static_cast<InstanceParticlesCollisionData *>(instance->base_data);
				RSG::utilities->free(collision->instance);
			} break;
			case RSE::INSTANCE_FOG_VOLUME: {
				InstanceFogVolumeData *volume = static_cast<InstanceFogVolumeData *>(instance->base_data);
				scene_render->free(volume->instance);
			} break;
			case RSE::INSTANCE_VISIBLITY_NOTIFIER: {
				//none
			} break;
			case RSE::INSTANCE_REFLECTION_PROBE: {
				InstanceReflectionProbeData *reflection_probe = static_cast<InstanceReflectionProbeData *>(instance->base_data);
				RSG::light_storage->reflection_probe_instance_free(reflection_probe->instance);
				if (reflection_probe->update_list.in_list()) {
					reflection_probe_render_list.remove(&reflection_probe->update_list);
				}
			} break;
			case RSE::INSTANCE_DECAL: {
				InstanceDecalData *decal = static_cast<InstanceDecalData *>(instance->base_data);
				RSG::texture_storage->decal_instance_free(decal->instance);

			} break;
			case RSE::INSTANCE_LIGHTMAP: {
				InstanceLightmapData *lightmap_data = static_cast<InstanceLightmapData *>(instance->base_data);
				//erase dependencies, since no longer a lightmap
				while (lightmap_data->users.begin()) {
					instance_geometry_set_lightmap((*lightmap_data->users.begin())->self, RID(), Rect2(), 0);
				}
				RSG::light_storage->lightmap_instance_free(lightmap_data->instance);
			} break;
			case RSE::INSTANCE_VOXEL_GI: {
				InstanceVoxelGIData *voxel_gi = static_cast<InstanceVoxelGIData *>(instance->base_data);
#ifdef DEBUG_ENABLED
				if (voxel_gi->geometries.size()) {
					ERR_PRINT("BUG, indexing did not unpair geometries from VoxelGI.");
				}
#endif
#ifdef DEBUG_ENABLED
				if (voxel_gi->lights.size()) {
					ERR_PRINT("BUG, indexing did not unpair lights from VoxelGI.");
				}
#endif
				if (voxel_gi->update_element.in_list()) {
					voxel_gi_update_list.remove(&voxel_gi->update_element);
				}

				scene_render->free(voxel_gi->probe_instance);

			} break;
			case RSE::INSTANCE_OCCLUDER: {
				if (scenario && instance->visible) {
					RendererSceneOcclusionCull::get_singleton()->scenario_remove_instance(instance->scenario->self, p_instance);
				}
			} break;
			default: {
			}
		}

		if (instance->base_data) {
			memdelete(instance->base_data);
			instance->base_data = nullptr;
		}

		instance->materials.clear();
	}

	instance->base_type = RSE::INSTANCE_NONE;
	instance->base = RID();

	if (p_base.is_valid()) {
		instance->base_type = RSG::utilities->get_base_type(p_base);

		// fix up a specific malfunctioning case before the switch, so it can be handled
		if (instance->base_type == RSE::INSTANCE_NONE && RendererSceneOcclusionCull::get_singleton()->is_occluder(p_base)) {
			instance->base_type = RSE::INSTANCE_OCCLUDER;
		}

		switch (instance->base_type) {
			case RSE::INSTANCE_NONE: {
				ERR_PRINT_ONCE("unimplemented base type encountered in renderer scene cull");
				return;
			}
			case RSE::INSTANCE_LIGHT: {
				InstanceLightData *light = memnew(InstanceLightData);

				if (scenario && RSG::light_storage->light_get_type(p_base) == RSE::LIGHT_DIRECTIONAL) {
					light->D = scenario->directional_lights.push_back(instance);
				}

				light->instance = RSG::light_storage->light_instance_create(p_base);

				instance->base_data = light;
			} break;
			case RSE::INSTANCE_MESH:
			case RSE::INSTANCE_MULTIMESH:
			case RSE::INSTANCE_PARTICLES: {
				InstanceGeometryData *geom = memnew(InstanceGeometryData);
				instance->base_data = geom;
				geom->geometry_instance = scene_render->geometry_instance_create(p_base);

				ERR_FAIL_NULL(geom->geometry_instance);

				geom->geometry_instance->set_instance(instance->self);
				geom->geometry_instance->set_skeleton(instance->skeleton);
				geom->geometry_instance->set_material_override(instance->material_override);
				geom->geometry_instance->set_material_overlay(instance->material_overlay);
				geom->geometry_instance->set_surface_materials(instance->materials);
				geom->geometry_instance->set_transform(instance->transform, instance->aabb, instance->transformed_aabb);
				geom->geometry_instance->set_layer_mask(instance->layer_mask);
				geom->geometry_instance->set_pivot_data(instance->sorting_offset, instance->use_aabb_center);
				geom->geometry_instance->set_lod_bias(instance->lod_bias);
				geom->geometry_instance->set_transparency(instance->transparency);
				geom->geometry_instance->set_fade_group(instance->fade_group);
				geom->geometry_instance->set_use_baked_light(instance->baked_light);
				geom->geometry_instance->set_use_dynamic_gi(instance->dynamic_gi);
				geom->geometry_instance->set_use_lightmap(RID(), instance->lightmap_uv_scale, instance->lightmap_slice_index);
				geom->geometry_instance->set_instance_shader_uniforms_offset(instance->instance_uniforms.location());
				geom->geometry_instance->set_cast_double_sided_shadows(instance->cast_shadows == RSE::SHADOW_CASTING_SETTING_DOUBLE_SIDED);
				geom->geometry_instance->set_cast_shadows_setting(instance->cast_shadows);
				geom->geometry_instance->set_ray_scene_occluder(instance->ray_scene_occluder);
				if (instance->lightmap_sh.size() == 9) {
					geom->geometry_instance->set_lightmap_capture(instance->lightmap_sh.ptr());
				}

				for (Instance *E : instance->visibility_dependencies) {
					Instance *dep_instance = E;
					ERR_CONTINUE(dep_instance->array_index == -1);
					ERR_CONTINUE(dep_instance->scenario->instance_data[dep_instance->array_index].parent_array_index != -1);
					dep_instance->scenario->instance_data[dep_instance->array_index].parent_array_index = instance->array_index;
					_visit_kept_again(dep_instance);
				}
			} break;
			case RSE::INSTANCE_PARTICLES_COLLISION: {
				InstanceParticlesCollisionData *collision = memnew(InstanceParticlesCollisionData);
				collision->instance = RSG::particles_storage->particles_collision_instance_create(p_base);
				RSG::particles_storage->particles_collision_instance_set_active(collision->instance, instance->visible);
				instance->base_data = collision;
			} break;
			case RSE::INSTANCE_FOG_VOLUME: {
				InstanceFogVolumeData *volume = memnew(InstanceFogVolumeData);
				volume->instance = scene_render->fog_volume_instance_create(p_base);
				scene_render->fog_volume_instance_set_active(volume->instance, instance->visible);
				instance->base_data = volume;
			} break;
			case RSE::INSTANCE_VISIBLITY_NOTIFIER: {
				InstanceVisibilityNotifierData *vnd = memnew(InstanceVisibilityNotifierData);
				vnd->base = p_base;
				instance->base_data = vnd;
			} break;
			case RSE::INSTANCE_REFLECTION_PROBE: {
				InstanceReflectionProbeData *reflection_probe = memnew(InstanceReflectionProbeData);
				reflection_probe->owner = instance;
				instance->base_data = reflection_probe;

				reflection_probe->instance = RSG::light_storage->reflection_probe_instance_create(p_base);
			} break;
			case RSE::INSTANCE_DECAL: {
				InstanceDecalData *decal = memnew(InstanceDecalData);
				decal->owner = instance;
				instance->base_data = decal;

				decal->instance = RSG::texture_storage->decal_instance_create(p_base);
				RSG::texture_storage->decal_instance_set_sorting_offset(decal->instance, instance->sorting_offset);
			} break;
			case RSE::INSTANCE_LIGHTMAP: {
				InstanceLightmapData *lightmap_data = memnew(InstanceLightmapData);
				instance->base_data = lightmap_data;
				lightmap_data->instance = RSG::light_storage->lightmap_instance_create(p_base);
			} break;
			case RSE::INSTANCE_VOXEL_GI: {
				InstanceVoxelGIData *voxel_gi = memnew(InstanceVoxelGIData);
				instance->base_data = voxel_gi;
				voxel_gi->owner = instance;

				if (scenario && !voxel_gi->update_element.in_list()) {
					voxel_gi_update_list.add(&voxel_gi->update_element);
				}

				voxel_gi->probe_instance = scene_render->voxel_gi_instance_create(p_base);

			} break;
			case RSE::INSTANCE_OCCLUDER: {
				if (scenario) {
					RendererSceneOcclusionCull::get_singleton()->scenario_set_instance(scenario->self, p_instance, p_base, instance->transform, instance->visible);
				}
			} break;
			default: {
			}
		}

		instance->base = p_base;

		if (instance->base_type == RSE::INSTANCE_MESH) {
			_instance_update_mesh_instance(instance);
		}

		//forcefully update the dependency now, so if for some reason it gets removed, we can immediately clear it
		RSG::utilities->base_update_dependency(p_base, &instance->dependency_tracker);
	}

	invalidate_static_shadow_for_instance<InstanceData>(scenario, instance);
	_instance_queue_update(instance, true, true);
}

template <typename InstanceT>
static void forget_static_shadow_left_long_ago(InstanceT *p_instance) {
	constexpr uint64_t LONG_AGO_MSEC = 2000;
	if (!p_instance->indexer_id.is_valid() && GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/hidden_casters_leave_once") && OS::get_singleton()->get_ticks_msec() > p_instance->left_static_shadow_msec + LONG_AGO_MSEC) {
		p_instance->parked_static_shadow = StaticShadowState();
	}
}

void RendererSceneCull::instance_set_scenario(RID p_instance, RID p_scenario) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	instance->was_in_scene = false;

	if (instance->scenario) {
		const bool leaves_once = GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/hidden_casters_leave_once");
		if (instance->visible || !leaves_once) {
			invalidate_static_shadow_for_instance<InstanceData>(instance->scenario, instance);
		}
		instance->scenario->instances.remove(&instance->scenario_item);

		if (instance->indexer_id.is_valid()) {
			instance->known_until_frame = RSG::rasterizer->get_frame_number() + 2;
			_unpair_instance(instance);
		}
		if (leaves_once && instance->visible) {
			instance->left_static_shadow_msec = OS::get_singleton()->get_ticks_msec();
		}

		switch (instance->base_type) {
			case RSE::INSTANCE_LIGHT: {
				InstanceLightData *light = static_cast<InstanceLightData *>(instance->base_data);
				if (instance->visible && RSG::light_storage->light_get_type(instance->base) != RSE::LIGHT_DIRECTIONAL && light->bake_mode == RSE::LIGHT_BAKE_DYNAMIC) {
					instance->scenario->dynamic_lights.erase(light->instance);
				}

#ifdef DEBUG_ENABLED
				if (light->geometries.size()) {
					ERR_PRINT("BUG, indexing did not unpair geometries from light.");
				}
#endif
				if (light->D) {
					instance->scenario->directional_lights.erase(light->D);
					light->D = nullptr;
					for (DirectionalCascadeCache &cache : light->cascade_cache) {
						cache.valid = false;
					}
					if (light->spread_redraw.cascade >= 0) {
						light->spread_redraw.cancel(&instance->scenario->static_shadow_invalidation);
					}
				}
			} break;
			case RSE::INSTANCE_REFLECTION_PROBE: {
				InstanceReflectionProbeData *reflection_probe = static_cast<InstanceReflectionProbeData *>(instance->base_data);
				RSG::light_storage->reflection_probe_release_atlas_index(reflection_probe->instance);

			} break;
			case RSE::INSTANCE_PARTICLES_COLLISION: {
				heightfield_particle_colliders_update_list.erase(instance);
			} break;
			case RSE::INSTANCE_VOXEL_GI: {
				InstanceVoxelGIData *voxel_gi = static_cast<InstanceVoxelGIData *>(instance->base_data);

#ifdef DEBUG_ENABLED
				if (voxel_gi->geometries.size()) {
					ERR_PRINT("BUG, indexing did not unpair geometries from VoxelGI.");
				}
#endif
#ifdef DEBUG_ENABLED
				if (voxel_gi->lights.size()) {
					ERR_PRINT("BUG, indexing did not unpair lights from VoxelGI.");
				}
#endif

				if (voxel_gi->update_element.in_list()) {
					voxel_gi_update_list.remove(&voxel_gi->update_element);
				}
			} break;
			case RSE::INSTANCE_OCCLUDER: {
				if (instance->visible) {
					RendererSceneOcclusionCull::get_singleton()->scenario_remove_instance(instance->scenario->self, p_instance);
				}
			} break;
			default: {
			}
		}

		instance->scenario = nullptr;
		instance->moved_in_scenario = false;
	}

	if (p_scenario.is_valid()) {
		Scenario *scenario = scenario_owner.get_or_null(p_scenario);
		ERR_FAIL_NULL(scenario);

		instance->scenario = scenario;
		if (instance->visible) {
			forget_static_shadow_left_long_ago(instance);
		}

		scenario->instances.add(&instance->scenario_item);

		switch (instance->base_type) {
			case RSE::INSTANCE_LIGHT: {
				InstanceLightData *light = static_cast<InstanceLightData *>(instance->base_data);

				if (RSG::light_storage->light_get_type(instance->base) == RSE::LIGHT_DIRECTIONAL) {
					light->D = scenario->directional_lights.push_back(instance);
				}
			} break;
			case RSE::INSTANCE_VOXEL_GI: {
				InstanceVoxelGIData *voxel_gi = static_cast<InstanceVoxelGIData *>(instance->base_data);
				if (!voxel_gi->update_element.in_list()) {
					voxel_gi_update_list.add(&voxel_gi->update_element);
				}
			} break;
			case RSE::INSTANCE_OCCLUDER: {
				RendererSceneOcclusionCull::get_singleton()->scenario_set_instance(scenario->self, p_instance, instance->base, instance->transform, instance->visible);
			} break;
			default: {
			}
		}

		if (instance->array_index >= 0) {
			invalidate_static_shadow_for_instance<InstanceData>(scenario, instance);
		}
		_instance_queue_update(instance, true, true);
	}
}

void RendererSceneCull::_change_layers_in_place(Instance *p_instance, uint32_t p_mask) {
	const uint32_t before = p_instance->layer_mask;
	InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(p_instance->base_data);
	ERR_FAIL_NULL(geom->geometry_instance);
	const bool casts = InstanceData::casts_raster_shadow(geom->can_cast_shadows, p_instance->no_raster_shadow);

	pairs_with_new_answer.clear();
	for (const SelfList<InstancePair> *E = p_instance->pairs.first(); E; E = E->next()) {
		const InstancePair *pair = E->self();
		Instance *other = pair->a == p_instance ? pair->b : pair->a;
		uint32_t mask = 0;
		switch (other->base_type) {
			case RSE::INSTANCE_LIGHT: {
				InstanceLightData *light = static_cast<InstanceLightData *>(other->base_data);
				mask = light->cull_mask;
				if (casts && (before & mask) && (p_mask & mask) && !shadow_camera_layers.same_shadow(before, p_mask, RSG::light_storage->light_get_shadow_caster_mask(other->base))) {
					mark_positional_light_shadow_dirty_for_geom<Instance, InstanceData, InstanceGeometryData>(p_instance, light, true);
				}
			} break;
			case RSE::INSTANCE_REFLECTION_PROBE: {
				mask = RSG::light_storage->reflection_probe_get_reflection_mask(other->base);
			} break;
			case RSE::INSTANCE_DECAL: {
				mask = static_cast<InstanceDecalData *>(other->base_data)->cull_mask;
			} break;
			case RSE::INSTANCE_PARTICLES_COLLISION: {
				mask = static_cast<InstanceParticlesCollisionData *>(other->base_data)->cull_mask;
			} break;
			default: {
			}
		}
		if (((before & mask) != 0) != ((p_mask & mask) != 0)) {
			pairs_with_new_answer.push_back(other);
		}
	}

	for (Instance *other : pairs_with_new_answer) {
		_instance_unpair(p_instance, other);
	}
	p_instance->layer_mask = p_mask;
	p_instance->scenario->instance_data[p_instance->array_index].layer_mask = p_mask;
	geom->geometry_instance->set_layer_mask(p_mask);
	for (Instance *other : pairs_with_new_answer) {
		_instance_pair(p_instance, other);
	}
	_visit_kept_again(p_instance);

	for (const Instance *sun : p_instance->scenario->directional_lights) {
		if (!shadow_camera_layers.same_shadow(before, p_mask, RSG::light_storage->light_get_shadow_caster_mask(sun->base))) {
			bump_static_shadow_on_visibility<Instance, InstanceData>(p_instance);
			break;
		}
	}
}

void RendererSceneCull::instance_set_layer_mask(RID p_instance, uint32_t p_mask) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	if (instance->layer_mask == p_mask) {
		return;
	}

	if (instance->indexer_id.is_valid() && ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) && instance->base_data && GLOBAL_GET_CACHED(bool, "rendering/limits/spatial_indexer/change_layers_in_place")) {
		_change_layers_in_place(instance, p_mask);
		return;
	}

	// Particles and geometries need to be unpaired.
	// Needs to happen before layer mask changes so we can avoid attempting to unpair something that was never paired.
	if (instance->base_type == RSE::INSTANCE_PARTICLES || ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		_unpair_instance(instance);
		singleton->_instance_queue_update(instance, false, false);
	}

	instance->layer_mask = p_mask;
	if (instance->scenario && instance->array_index >= 0) {
		instance->scenario->instance_data[instance->array_index].layer_mask = p_mask;
	}
	bump_static_shadow_on_visibility<Instance, InstanceData>(instance);

	if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
		ERR_FAIL_NULL(geom->geometry_instance);
		geom->geometry_instance->set_layer_mask(p_mask);

		if (InstanceData::casts_raster_shadow(geom->can_cast_shadows, instance->no_raster_shadow)) {
			mark_paired_lights_shadow_dirty_for_geom<Instance, InstanceData, InstanceGeometryData, HashSet<Instance *>, InstanceLightData>(instance, geom->lights, true);
		}
	}
}

void RendererSceneCull::instance_set_pivot_data(RID p_instance, float p_sorting_offset, bool p_use_aabb_center) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	instance->sorting_offset = p_sorting_offset;
	instance->use_aabb_center = p_use_aabb_center;

	if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
		ERR_FAIL_NULL(geom->geometry_instance);
		geom->geometry_instance->set_pivot_data(p_sorting_offset, p_use_aabb_center);
	} else if (instance->base_type == RSE::INSTANCE_DECAL && instance->base_data) {
		InstanceDecalData *decal = static_cast<InstanceDecalData *>(instance->base_data);
		RSG::texture_storage->decal_instance_set_sorting_offset(decal->instance, instance->sorting_offset);
	}
}

void RendererSceneCull::instance_geometry_set_transparency(RID p_instance, float p_transparency) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	_leave_fade_group(instance);
	const bool changed = uint32_t(CLAMP(1.0f - instance->transparency, 0.0f, 1.0f) * 255.0) != uint32_t(CLAMP(1.0f - p_transparency, 0.0f, 1.0f) * 255.0);
	instance->transparency = p_transparency;

	if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
		ERR_FAIL_NULL(geom->geometry_instance);
		geom->geometry_instance->set_transparency(p_transparency);

		if (changed && dithered_instance_fade && InstanceData::casts_raster_shadow(geom->can_cast_shadows, instance->no_raster_shadow)) {
			mark_paired_lights_shadow_dirty_for_geom<Instance, InstanceData, InstanceGeometryData, HashSet<Instance *>, InstanceLightData>(instance, geom->lights, true);
		}
	}
}

int RendererSceneCull::_fade_shadow_step(float p_transparency) {
	if (p_transparency <= 0.0f) {
		return 0;
	}
	return p_transparency > 1.0f - 1.0f / 255.0f ? 9 : 1 + int(p_transparency * 8.0f);
}

void RendererSceneCull::_mark_fade_shadow_dirty(Instance *p_instance) {
	if (!dithered_instance_fade || !((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) || !p_instance->base_data) {
		return;
	}
	InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(p_instance->base_data);
	if (!geom->lights.is_empty() && InstanceData::casts_raster_shadow(geom->can_cast_shadows, p_instance->no_raster_shadow)) {
		mark_paired_lights_shadow_dirty_for_geom<Instance, InstanceData, InstanceGeometryData, HashSet<Instance *>, InstanceLightData>(p_instance, geom->lights, true);
	}
}

void RendererSceneCull::_leave_fade_group(Instance *p_instance) {
	if (p_instance->fade_group == 0) {
		return;
	}
	const FadeGroup &group = fade_groups[p_instance->fade_group];
	p_instance->transparency = group.transparency;
	p_instance->fade_group = 0;
	if ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && p_instance->base_data) {
		RenderGeometryInstance *geometry_instance = static_cast<InstanceGeometryData *>(p_instance->base_data)->geometry_instance;
		ERR_FAIL_NULL(geometry_instance);
		geometry_instance->set_transparency(p_instance->transparency);
		geometry_instance->set_fade_group(0);
	}
	if (group.transparency > 0.0f && group.transparency < 1.0f) {
		_mark_fade_shadow_dirty(p_instance);
	}
}

void RendererSceneCull::instances_set_fade_group(const PackedInt64Array &p_instances, int p_group) {
	ERR_FAIL_INDEX(p_group, RenderGeometryInstanceBase::FADE_GROUP_MAX);
	FadeGroup &group = fade_groups[p_group];
	if (p_group != 0) {
		group.members.reserve(group.members.size() + p_instances.size());
	}
	for (const int64_t id : p_instances) {
		Instance *instance = instance_owner.get_or_null(RID::from_uint64(id));
		if (!instance || instance->fade_group == p_group) {
			continue;
		}
		_leave_fade_group(instance);
		if (p_group == 0) {
			continue;
		}
		const bool changed = _fade_shadow_step(instance->transparency) != _fade_shadow_step(group.transparency);
		instance->fade_group = p_group;
		group.members.push_back(instance->self);
		if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
			RenderGeometryInstance *geometry_instance = static_cast<InstanceGeometryData *>(instance->base_data)->geometry_instance;
			ERR_CONTINUE(!geometry_instance);
			geometry_instance->set_fade_group(p_group);
		}
		if (changed) {
			_mark_fade_shadow_dirty(instance);
		}
	}
}

void RendererSceneCull::fade_group_set_transparency(int p_group, float p_transparency) {
	ERR_FAIL_COND_MSG(p_group < 1 || p_group >= RenderGeometryInstanceBase::FADE_GROUP_MAX, "Fade groups go from 1 to 255.");
	FadeGroup &group = fade_groups[p_group];
	group.transparency = CLAMP(p_transparency, 0.0f, 1.0f);
	RenderGeometryInstanceBase::fade_group_alpha[p_group] = 1.0f - group.transparency;

	const int shadow_step = _fade_shadow_step(group.transparency);
	if (group.shadow_step == shadow_step) {
		return;
	}
	group.shadow_step = shadow_step;
	if (!dithered_instance_fade) {
		return;
	}
	for (const RID &member : group.members) {
		Instance *instance = instance_owner.get_or_null(member);
		if (instance && instance->fade_group == p_group) {
			_mark_fade_shadow_dirty(instance);
		}
	}
}

void RendererSceneCull::fade_group_release(int p_group) {
	ERR_FAIL_COND_MSG(p_group < 1 || p_group >= RenderGeometryInstanceBase::FADE_GROUP_MAX, "Fade groups go from 1 to 255.");
	FadeGroup &group = fade_groups[p_group];
	for (const RID &member : group.members) {
		Instance *instance = instance_owner.get_or_null(member);
		if (instance && instance->fade_group == p_group) {
			_leave_fade_group(instance);
		}
	}
	group.members.clear();
	group.transparency = 0.0f;
	group.shadow_step = 0;
	RenderGeometryInstanceBase::fade_group_alpha[p_group] = 1.0f;
}

void RendererSceneCull::instance_set_transform(RID p_instance, const Transform3D &p_transform) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	if (instance->transform == p_transform) {
		return; // Must be checked to avoid worst evil.
	}

#ifdef DEBUG_ENABLED

	for (int i = 0; i < 4; i++) {
		const Vector3 &v = i < 3 ? p_transform.basis.rows[i] : p_transform.origin;
		ERR_FAIL_COND(!v.is_finite());
	}

#endif
	instance->transform = p_transform;
	note_positional_shadow_caster_moves<Instance, InstanceData, InstanceGeometryData, InstanceLightData>(instance);
	mark_dynamic_shadow_caster_on_transform<Instance, InstanceData>(instance, RSG::rasterizer ? RSG::rasterizer->get_frame_number() : 0);
	_visit_kept_again(instance);
	_instance_queue_update(instance, true);
}

void RendererSceneCull::instance_attach_object_instance_id(RID p_instance, ObjectID p_id) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	instance->object_id = p_id;
}

void RendererSceneCull::instance_set_blend_shape_weight(RID p_instance, int p_shape, float p_weight) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	if (instance->update_item.in_list()) {
		_update_dirty_instance(instance);
	}

	if (instance->mesh_instance.is_valid()) {
		RSG::mesh_storage->mesh_instance_set_blend_shape_weight(instance->mesh_instance, p_shape, p_weight);
	}
	note_positional_shadow_caster_moves<Instance, InstanceData, InstanceGeometryData, InstanceLightData>(instance);
	mark_dynamic_shadow_caster_on_transform<Instance, InstanceData>(instance, RSG::rasterizer ? RSG::rasterizer->get_frame_number() : 0);
	_visit_kept_again(instance);

	_instance_queue_update(instance, false, false);
}

void RendererSceneCull::instance_set_surface_override_material(RID p_instance, int p_surface, RID p_material) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	const int64_t old_material_count = instance->materials.size();
	if (instance->base_type == RSE::INSTANCE_MESH) {
		instance->materials.resize(MAX(p_surface + 1, RSG::mesh_storage->mesh_get_surface_count(instance->base)));
	} else if (instance->base_type == RSE::INSTANCE_MULTIMESH) {
		RID mesh = RSG::mesh_storage->multimesh_get_mesh(instance->base);
		int sc = mesh.is_valid() ? RSG::mesh_storage->mesh_get_surface_count(mesh) : 0;
		instance->materials.resize(MAX(p_surface + 1, sc));
	}

	ERR_FAIL_INDEX(p_surface, instance->materials.size());

	if (instance->materials.size() == old_material_count && instance->materials[p_surface] == p_material) {
		return;
	}
	instance->materials.write[p_surface] = p_material;

	_instance_queue_update(instance, false, true);
}

void RendererSceneCull::instance_set_visible(RID p_instance, bool p_visible) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	if (instance->visible == p_visible) {
		return;
	}

	instance->visible = p_visible;
	if (p_visible) {
		forget_static_shadow_left_long_ago(instance);
	}
	bump_static_shadow_on_visibility<Instance, InstanceData>(instance);

	if (p_visible) {
		if (instance->scenario != nullptr) {
			_instance_queue_update(instance, true, false);
		}
	} else if (instance->indexer_id.is_valid()) {
		_unpair_instance(instance);
		if (GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/hidden_casters_leave_once")) {
			instance->left_static_shadow_msec = OS::get_singleton()->get_ticks_msec();
		}
	}

	if (instance->base_type == RSE::INSTANCE_LIGHT) {
		InstanceLightData *light = static_cast<InstanceLightData *>(instance->base_data);
		if (instance->scenario && RSG::light_storage->light_get_type(instance->base) != RSE::LIGHT_DIRECTIONAL && light->bake_mode == RSE::LIGHT_BAKE_DYNAMIC) {
			if (p_visible) {
				instance->scenario->dynamic_lights.push_back(light->instance);
			} else {
				instance->scenario->dynamic_lights.erase(light->instance);
			}
		}
	}

	if (instance->base_type == RSE::INSTANCE_PARTICLES_COLLISION) {
		InstanceParticlesCollisionData *collision = static_cast<InstanceParticlesCollisionData *>(instance->base_data);
		RSG::particles_storage->particles_collision_instance_set_active(collision->instance, p_visible);
	}

	if (instance->base_type == RSE::INSTANCE_FOG_VOLUME) {
		InstanceFogVolumeData *volume = static_cast<InstanceFogVolumeData *>(instance->base_data);
		scene_render->fog_volume_instance_set_active(volume->instance, p_visible);
	}

	if (instance->base_type == RSE::INSTANCE_OCCLUDER) {
		if (instance->scenario) {
			RendererSceneOcclusionCull::get_singleton()->scenario_set_instance(instance->scenario->self, p_instance, instance->base, instance->transform, p_visible);
		}
	}
}

void RendererSceneCull::instance_teleport(RID p_instance) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	instance->teleported = true;
}

void RendererSceneCull::instance_set_custom_aabb(RID p_instance, AABB p_aabb) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	if (p_aabb != AABB()) {
		// Set custom AABB
		if (instance->custom_aabb == nullptr) {
			instance->custom_aabb = memnew(AABB);
		}
		*instance->custom_aabb = p_aabb;

	} else {
		// Clear custom AABB
		if (instance->custom_aabb != nullptr) {
			memdelete(instance->custom_aabb);
			instance->custom_aabb = nullptr;
		}
	}

	if (instance->scenario) {
		_instance_queue_update(instance, true, false);
	}
}

void RendererSceneCull::instance_attach_skeleton(RID p_instance, RID p_skeleton) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	if (instance->skeleton == p_skeleton) {
		return;
	}

	instance->skeleton = p_skeleton;

	if (p_skeleton.is_valid()) {
		//update the dependency now, so if cleared, we remove it
		RSG::mesh_storage->skeleton_update_dependency(p_skeleton, &instance->dependency_tracker);
	}

	_instance_queue_update(instance, true, true);

	if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
		_instance_update_mesh_instance(instance);

		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
		ERR_FAIL_NULL(geom->geometry_instance);
		geom->geometry_instance->set_skeleton(p_skeleton);
	}
}

void RendererSceneCull::instance_set_extra_visibility_margin(RID p_instance, real_t p_margin) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	instance->extra_margin = p_margin;
	_instance_queue_update(instance, true, false);
}

void RendererSceneCull::instance_set_ignore_culling(RID p_instance, bool p_enabled) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	_take_out_of_cluster_list(instance);
	instance->ignore_all_culling = p_enabled;

	if (instance->scenario && instance->array_index >= 0) {
		InstanceData &idata = instance->scenario->instance_data[instance->array_index];
		if (instance->ignore_all_culling) {
			idata.flags |= InstanceData::FLAG_IGNORE_ALL_CULLING;
		} else {
			idata.flags &= ~InstanceData::FLAG_IGNORE_ALL_CULLING;
		}
		_visit_kept_again(instance);
	}
}

Vector<ObjectID> RendererSceneCull::instances_cull_aabb(const AABB &p_aabb, RID p_scenario) const {
	Vector<ObjectID> instances;
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL_V(scenario, instances);

	update_dirty_instances(); // check dirty instances before culling

	struct CullAABB {
		Vector<ObjectID> instances;
		_FORCE_INLINE_ bool operator()(void *p_data) {
			Instance *p_instance = (Instance *)p_data;
			if (!p_instance->object_id.is_null()) {
				instances.push_back(p_instance->object_id);
			}
			return false;
		}
	};

	CullAABB cull_aabb;
	scenario->indexers[Scenario::INDEXER_GEOMETRY].aabb_query(p_aabb, cull_aabb);
	scenario->indexers[Scenario::INDEXER_VOLUMES].aabb_query(p_aabb, cull_aabb);
	return cull_aabb.instances;
}

Vector<ObjectID> RendererSceneCull::instances_cull_ray(const Vector3 &p_from, const Vector3 &p_to, RID p_scenario) const {
	Vector<ObjectID> instances;
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL_V(scenario, instances);
	update_dirty_instances(); // check dirty instances before culling

	struct CullRay {
		Vector<ObjectID> instances;
		_FORCE_INLINE_ bool operator()(void *p_data) {
			Instance *p_instance = (Instance *)p_data;
			if (!p_instance->object_id.is_null()) {
				instances.push_back(p_instance->object_id);
			}
			return false;
		}
	};

	CullRay cull_ray;
	scenario->indexers[Scenario::INDEXER_GEOMETRY].ray_query(p_from, p_to, cull_ray);
	scenario->indexers[Scenario::INDEXER_VOLUMES].ray_query(p_from, p_to, cull_ray);
	return cull_ray.instances;
}

Vector<ObjectID> RendererSceneCull::instances_cull_convex(const Vector<Plane> &p_convex, RID p_scenario) const {
	Vector<ObjectID> instances;
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL_V(scenario, instances);
	update_dirty_instances(); // check dirty instances before culling

	Vector<Vector3> points = Geometry3D::compute_convex_mesh_points(&p_convex[0], p_convex.size());

	struct CullConvex {
		Vector<ObjectID> instances;
		_FORCE_INLINE_ bool operator()(void *p_data) {
			Instance *p_instance = (Instance *)p_data;
			if (!p_instance->object_id.is_null()) {
				instances.push_back(p_instance->object_id);
			}
			return false;
		}
	};

	CullConvex cull_convex;
	scenario->indexers[Scenario::INDEXER_GEOMETRY].convex_query(p_convex.ptr(), p_convex.size(), points.ptr(), points.size(), cull_convex);
	scenario->indexers[Scenario::INDEXER_VOLUMES].convex_query(p_convex.ptr(), p_convex.size(), points.ptr(), points.size(), cull_convex);
	return cull_convex.instances;
}

void RendererSceneCull::instance_geometry_set_flag(RID p_instance, RSE::InstanceFlags p_flags, bool p_enabled) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	//ERR_FAIL_COND(((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK));

	_take_out_of_cluster_list(instance);

	switch (p_flags) {
		case RSE::INSTANCE_FLAG_USE_BAKED_LIGHT: {
			instance->baked_light = p_enabled;

			if (instance->scenario && instance->array_index >= 0) {
				InstanceData &idata = instance->scenario->instance_data[instance->array_index];
				if (instance->baked_light) {
					idata.flags |= InstanceData::FLAG_USES_BAKED_LIGHT;
				} else {
					idata.flags &= ~InstanceData::FLAG_USES_BAKED_LIGHT;
				}
			}

			if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
				InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
				ERR_FAIL_NULL(geom->geometry_instance);
				geom->geometry_instance->set_use_baked_light(p_enabled);
			}

		} break;
		case RSE::INSTANCE_FLAG_USE_DYNAMIC_GI: {
			if (p_enabled == instance->dynamic_gi) {
				//bye, redundant
				return;
			}

			if (instance->indexer_id.is_valid()) {
				_unpair_instance(instance);
				invalidate_static_shadow_for_instance<InstanceData>(instance->scenario, instance);
				_instance_queue_update(instance, true, true);
			}

			//once out of octree, can be changed
			instance->dynamic_gi = p_enabled;

			if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
				InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
				ERR_FAIL_NULL(geom->geometry_instance);
				geom->geometry_instance->set_use_dynamic_gi(p_enabled);
			}

		} break;
		case RSE::INSTANCE_FLAG_DRAW_NEXT_FRAME_IF_VISIBLE: {
			instance->redraw_if_visible = p_enabled;

			if (instance->scenario && instance->array_index >= 0) {
				InstanceData &idata = instance->scenario->instance_data[instance->array_index];
				if (instance->redraw_if_visible) {
					idata.flags |= InstanceData::FLAG_REDRAW_IF_VISIBLE;
				} else {
					idata.flags &= ~InstanceData::FLAG_REDRAW_IF_VISIBLE;
				}
			}

		} break;
		case RSE::INSTANCE_FLAG_IGNORE_OCCLUSION_CULLING: {
			instance->ignore_occlusion_culling = p_enabled;

			if (instance->scenario && instance->array_index >= 0) {
				InstanceData &idata = instance->scenario->instance_data[instance->array_index];
				if (instance->ignore_occlusion_culling) {
					idata.flags |= InstanceData::FLAG_IGNORE_OCCLUSION_CULLING;
				} else {
					idata.flags &= ~InstanceData::FLAG_IGNORE_OCCLUSION_CULLING;
				}
			}
		} break;
		case RSE::INSTANCE_FLAG_RAY_SCENE_ONLY: {
			ERR_FAIL_COND_MSG(p_enabled && instance->base_type != RSE::INSTANCE_MESH, "INSTANCE_FLAG_RAY_SCENE_ONLY works on mesh instances only.");
			instance->ray_scene_only = p_enabled;

			if (instance->scenario && instance->array_index >= 0) {
				InstanceData &idata = instance->scenario->instance_data[instance->array_index];
				if (instance->ray_scene_only) {
					idata.flags |= InstanceData::FLAG_RAY_SCENE_ONLY;
				} else {
					idata.flags &= ~InstanceData::FLAG_RAY_SCENE_ONLY;
				}
			}
		} break;
		case RSE::INSTANCE_FLAG_RAY_SCENE_OCCLUDER: {
			ERR_FAIL_COND_MSG(p_enabled && instance->base_type != RSE::INSTANCE_MESH, "INSTANCE_FLAG_RAY_SCENE_OCCLUDER works on mesh instances only.");
			instance->ray_scene_occluder = p_enabled;

			if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
				InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
				ERR_FAIL_NULL(geom->geometry_instance);
				geom->geometry_instance->set_ray_scene_occluder(p_enabled);
			}
		} break;
		case RSE::INSTANCE_FLAG_RAY_SCENE_EXCLUDE: {
			ERR_FAIL_COND_MSG(p_enabled && instance->base_type != RSE::INSTANCE_MESH, "INSTANCE_FLAG_RAY_SCENE_EXCLUDE works on mesh instances only.");
			instance->ray_scene_exclude = p_enabled;

			if (instance->scenario && instance->array_index >= 0) {
				InstanceData &idata = instance->scenario->instance_data[instance->array_index];
				if (instance->ray_scene_exclude) {
					idata.flags |= InstanceData::FLAG_RAY_SCENE_EXCLUDE;
				} else {
					idata.flags &= ~InstanceData::FLAG_RAY_SCENE_EXCLUDE;
				}
			}
		} break;
		case RSE::INSTANCE_FLAG_NO_RASTER_SHADOW: {
			if (p_enabled == instance->no_raster_shadow) {
				return;
			}

			if (((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) && instance->base_data && static_cast<InstanceGeometryData *>(instance->base_data)->can_cast_shadows) {
				mark_paired_lights_shadow_dirty_for_geom<Instance, InstanceData, InstanceGeometryData, HashSet<Instance *>, InstanceLightData>(instance, static_cast<InstanceGeometryData *>(instance->base_data)->lights, true);
			}

			instance->no_raster_shadow = p_enabled;

			if (instance->scenario && instance->array_index >= 0) {
				InstanceData &idata = instance->scenario->instance_data[instance->array_index];
				if (instance->no_raster_shadow) {
					idata.flags |= InstanceData::FLAG_NO_RASTER_SHADOW;
				} else {
					idata.flags &= ~InstanceData::FLAG_NO_RASTER_SHADOW;
				}
				_visit_kept_again(instance);
			}
			bump_static_shadow_on_visibility<Instance, InstanceData>(instance, true);
		} break;
		default: {
		}
	}
}

void RendererSceneCull::instance_geometry_set_cast_shadows_setting(RID p_instance, RSE::ShadowCastingSetting p_shadow_casting_setting) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	if (instance->cast_shadows == p_shadow_casting_setting) {
		return;
	}
	instance->cast_shadows = p_shadow_casting_setting;

	if (instance->scenario && instance->array_index >= 0) {
		InstanceData &idata = instance->scenario->instance_data[instance->array_index];

		if (instance->cast_shadows != RSE::SHADOW_CASTING_SETTING_OFF) {
			idata.flags |= InstanceData::FLAG_CAST_SHADOWS;
		} else {
			idata.flags &= ~InstanceData::FLAG_CAST_SHADOWS;
		}

		if (instance->cast_shadows == RSE::SHADOW_CASTING_SETTING_SHADOWS_ONLY) {
			idata.flags |= InstanceData::FLAG_CAST_SHADOWS_ONLY;
		} else {
			idata.flags &= ~InstanceData::FLAG_CAST_SHADOWS_ONLY;
		}
		_visit_kept_again(instance);

		bump_static_shadow_on_visibility<Instance, InstanceData>(instance, true);
	}

	if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
		ERR_FAIL_NULL(geom->geometry_instance);

		geom->geometry_instance->set_cast_double_sided_shadows(instance->cast_shadows == RSE::SHADOW_CASTING_SETTING_DOUBLE_SIDED);
		geom->geometry_instance->set_cast_shadows_setting(instance->cast_shadows);
	}

	_instance_queue_update(instance, false, true);
}

void RendererSceneCull::instance_geometry_set_material_override(RID p_instance, RID p_material) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	if (instance->material_override == p_material) {
		return;
	}
	instance->material_override = p_material;
	_instance_queue_update(instance, false, true);

	if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
		ERR_FAIL_NULL(geom->geometry_instance);
		geom->geometry_instance->set_material_override(p_material);
	}
}

void RendererSceneCull::instance_geometry_set_material_overlay(RID p_instance, RID p_material) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	if (instance->material_overlay == p_material) {
		return;
	}
	instance->material_overlay = p_material;
	_instance_queue_update(instance, false, true);

	if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
		ERR_FAIL_NULL(geom->geometry_instance);
		geom->geometry_instance->set_material_overlay(p_material);
	}
}

void RendererSceneCull::instance_geometry_set_visibility_range(RID p_instance, float p_min, float p_max, float p_min_margin, float p_max_margin, RSE::VisibilityRangeFadeMode p_fade_mode) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	if (instance->visibility_range_begin == p_min && instance->visibility_range_end == p_max && instance->visibility_range_begin_margin == p_min_margin && instance->visibility_range_end_margin == p_max_margin && instance->visibility_range_fade_mode == p_fade_mode) {
		return;
	}
	const bool was_range_end_only = is_range_end_only_visibility(instance);
	instance->visibility_range_begin = p_min;
	instance->visibility_range_end = p_max;
	instance->visibility_range_begin_margin = p_min_margin;
	instance->visibility_range_end_margin = p_max_margin;
	instance->visibility_range_fade_mode = p_fade_mode;
	invalidate_static_shadow_on_visibility_range_flip<InstanceData>(instance, was_range_end_only, GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/directional_shadow/range_end_redraw_interval_ms") >= 0);
	_update_instance_visibility_dependencies(instance);
	if (instance->scenario && instance->visibility_index != -1) {
		InstanceVisibilityData &vd = instance->scenario->instance_visibility[instance->visibility_index];
		vd.range_begin = instance->visibility_range_begin;
		vd.range_end = instance->visibility_range_end;
		vd.range_begin_margin = instance->visibility_range_begin_margin;
		vd.range_end_margin = instance->visibility_range_end_margin;
		if (vd.fade_mode != p_fade_mode) {
			vd.change_alpha = 1.0f;
			vd.change_frame = 0;
		}
		vd.fade_mode = p_fade_mode;
	}
}

void RendererSceneCull::instance_set_visibility_parent(RID p_instance, RID p_parent_instance) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	const bool was_range_end_only = is_range_end_only_visibility(instance);
	Instance *old_parent = instance->visibility_parent;
	if (old_parent) {
		old_parent->visibility_dependencies.erase(instance);
		instance->visibility_parent = nullptr;
		_update_instance_visibility_depth(old_parent);
	}
	Instance *parent = instance_owner.get_or_null(p_parent_instance);
	ERR_FAIL_COND(p_parent_instance.is_valid() && !parent);
	if (parent) {
		parent->visibility_dependencies.insert(instance);
		instance->visibility_parent = parent;
		bool cycle_detected = _update_instance_visibility_depth(parent);
		if (cycle_detected) {
			ERR_PRINT("Cycle detected in the visibility dependencies tree. The latest change to visibility_parent will have no effect.");
			parent->visibility_dependencies.erase(instance);
			instance->visibility_parent = nullptr;
		}
	}
	invalidate_static_shadow_on_visibility_range_flip<InstanceData>(instance, was_range_end_only, GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/directional_shadow/range_end_redraw_interval_ms") >= 0);
	_update_instance_visibility_dependencies(instance);
}

bool RendererSceneCull::_update_instance_visibility_depth(Instance *p_instance) {
	bool cycle_detected = false;
	HashSet<Instance *> traversed_nodes;

	{
		Instance *instance = p_instance;
		while (instance) {
			if (!instance->visibility_dependencies.is_empty()) {
				uint32_t depth = 0;
				for (const Instance *E : instance->visibility_dependencies) {
					depth = MAX(depth, E->visibility_dependencies_depth);
				}
				instance->visibility_dependencies_depth = depth + 1;
			} else {
				instance->visibility_dependencies_depth = 0;
			}

			if (instance->scenario && instance->visibility_index != -1) {
				instance->scenario->instance_visibility.move(instance->visibility_index, instance->visibility_dependencies_depth);
			}

			traversed_nodes.insert(instance);

			instance = instance->visibility_parent;
			if (traversed_nodes.has(instance)) {
				cycle_detected = true;
				break;
			}
		}
	}

	return cycle_detected;
}

void RendererSceneCull::_take_out_of_cluster_list(Instance *p_instance) {
	if (((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) && p_instance->base_data) {
		static_cast<InstanceGeometryData *>(p_instance->base_data)->geometry_instance->leave_cluster_list();
	}
}

void RendererSceneCull::_visit_kept_again(const Instance *p_instance) {
	if (p_instance->scenario && p_instance->array_index >= 0) {
		p_instance->scenario->kept_cull.forget(p_instance->array_index);
	}
}

bool RendererSceneCull::instance_can_stay_in_cluster_list(RID p_instance) const {
	const Instance *instance = instance_owner.get_or_null(p_instance);
	if (instance == nullptr || instance->scenario == nullptr || instance->array_index < 0 || instance->visibility_parent) {
		return false;
	}
	const InstanceData &idata = instance->scenario->instance_data[instance->array_index];
	return idata.visibility_index == -1 && idata.parent_array_index == -1 && InstanceData::can_stay_in_cluster_list(idata.flags);
}

void RendererSceneCull::instance_set_in_cluster_list(RID p_instance, bool p_listed) {
	const Instance *instance = instance_owner.get_or_null(p_instance);
	if (instance == nullptr || instance->scenario == nullptr || instance->array_index < 0) {
		return;
	}
	uint32_t &flags = instance->scenario->instance_data[instance->array_index].flags;
	flags = p_listed ? flags | InstanceData::FLAG_IN_CLUSTER_LIST : flags & ~uint32_t(InstanceData::FLAG_IN_CLUSTER_LIST);
	_visit_kept_again(instance);
}

void RendererSceneCull::_update_instance_visibility_dependencies(Instance *p_instance) const {
	_take_out_of_cluster_list(p_instance);
	bool is_geometry_instance = ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) && p_instance->base_data;
	bool has_visibility_range = p_instance->visibility_range_begin > 0.0 || p_instance->visibility_range_end > 0.0;
	bool needs_visibility_cull = has_visibility_range && is_geometry_instance && p_instance->array_index != -1;

	if (!needs_visibility_cull && p_instance->visibility_index != -1) {
		p_instance->scenario->instance_visibility.remove_at(p_instance->visibility_index);
		p_instance->visibility_index = -1;
	} else if (needs_visibility_cull && p_instance->visibility_index == -1) {
		InstanceVisibilityData vd;
		vd.instance = p_instance;
		vd.range_begin = p_instance->visibility_range_begin;
		vd.range_end = p_instance->visibility_range_end;
		vd.range_begin_margin = p_instance->visibility_range_begin_margin;
		vd.range_end_margin = p_instance->visibility_range_end_margin;
		vd.bounds = p_instance->transformed_aabb;
		vd.array_index = p_instance->array_index;
		vd.fade_mode = p_instance->visibility_range_fade_mode;

		p_instance->scenario->instance_visibility.insert(vd, p_instance->visibility_dependencies_depth);
	}

	if (p_instance->scenario && p_instance->array_index != -1) {
		InstanceData &idata = p_instance->scenario->instance_data[p_instance->array_index];
		idata.visibility_index = p_instance->visibility_index;

		if (is_geometry_instance) {
			if (has_visibility_range && p_instance->visibility_range_fade_mode == RSE::VISIBILITY_RANGE_FADE_SELF) {
				bool begin_enabled = p_instance->visibility_range_begin > 0.0f;
				float begin_min = p_instance->visibility_range_begin - p_instance->visibility_range_begin_margin;
				float begin_max = p_instance->visibility_range_begin + p_instance->visibility_range_begin_margin;
				bool end_enabled = p_instance->visibility_range_end > 0.0f;
				float end_min = p_instance->visibility_range_end - p_instance->visibility_range_end_margin;
				float end_max = p_instance->visibility_range_end + p_instance->visibility_range_end_margin;
				idata.instance_geometry->set_fade_range(begin_enabled, begin_min, begin_max, end_enabled, end_min, end_max);
			} else {
				idata.instance_geometry->set_fade_range(false, 0.0f, 0.0f, false, 0.0f, 0.0f);
			}
		}

		if ((has_visibility_range || p_instance->visibility_parent) && (p_instance->visibility_index == -1 || p_instance->visibility_dependencies_depth == 0)) {
			idata.flags |= InstanceData::FLAG_VISIBILITY_DEPENDENCY_NEEDS_CHECK;
		} else {
			idata.flags &= ~InstanceData::FLAG_VISIBILITY_DEPENDENCY_NEEDS_CHECK;
		}

		if (p_instance->visibility_parent) {
			idata.parent_array_index = p_instance->visibility_parent->array_index;
		} else {
			idata.parent_array_index = -1;
			if (is_geometry_instance) {
				idata.instance_geometry->set_parent_fade_alpha(1.0f);
			}
		}
		_visit_kept_again(p_instance);
	}
}

void RendererSceneCull::instance_geometry_set_lightmap(RID p_instance, RID p_lightmap, const Rect2 &p_lightmap_uv_scale, int p_slice_index) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	if (instance->lightmap) {
		InstanceLightmapData *lightmap_data = static_cast<InstanceLightmapData *>(((Instance *)instance->lightmap)->base_data);
		lightmap_data->users.erase(instance);
		instance->lightmap = nullptr;
	}

	Instance *lightmap_instance = instance_owner.get_or_null(p_lightmap);

	instance->lightmap = lightmap_instance;
	instance->lightmap_uv_scale = p_lightmap_uv_scale;
	instance->lightmap_slice_index = p_slice_index;

	RID lightmap_instance_rid;

	if (lightmap_instance) {
		InstanceLightmapData *lightmap_data = static_cast<InstanceLightmapData *>(lightmap_instance->base_data);
		lightmap_data->users.insert(instance);
		lightmap_instance_rid = lightmap_data->instance;
	}

	if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
		ERR_FAIL_NULL(geom->geometry_instance);
		geom->geometry_instance->set_use_lightmap(lightmap_instance_rid, p_lightmap_uv_scale, p_slice_index);
	}
}

void RendererSceneCull::instance_geometry_set_lod_bias(RID p_instance, float p_lod_bias) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	instance->lod_bias = p_lod_bias;

	if ((1 << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK && instance->base_data) {
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
		ERR_FAIL_NULL(geom->geometry_instance);
		geom->geometry_instance->set_lod_bias(p_lod_bias);
	}
}

void RendererSceneCull::instance_geometry_set_shader_parameter(RID p_instance, const StringName &p_parameter, const Variant &p_value) {
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	instance->instance_uniforms.set(instance->self, p_parameter, p_value);
}

Variant RendererSceneCull::instance_geometry_get_shader_parameter(RID p_instance, const StringName &p_parameter) const {
	const Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL_V(instance, Variant());

	return instance->instance_uniforms.get(p_parameter);
}

Variant RendererSceneCull::instance_geometry_get_shader_parameter_default_value(RID p_instance, const StringName &p_parameter) const {
	const Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL_V(instance, Variant());

	return instance->instance_uniforms.get_default(p_parameter);
}

RenderGeometryInstance *RendererSceneCull::instance_get_geometry_instance(RID p_instance) const {
	const Instance *instance = instance_owner.get_or_null(p_instance);
	if (!instance || instance->base_type != RSE::INSTANCE_MESH || !instance->base_data) {
		return nullptr;
	}
	return static_cast<const InstanceGeometryData *>(instance->base_data)->geometry_instance;
}

void RendererSceneCull::mesh_generate_pipelines(RID p_mesh, bool p_background_compilation) {
	scene_render->mesh_generate_pipelines(p_mesh, p_background_compilation);
}

uint32_t RendererSceneCull::get_pipeline_compilations(RSE::PipelineSource p_source) {
	return scene_render->get_pipeline_compilations(p_source);
}

void RendererSceneCull::instance_geometry_get_shader_parameter_list(RID p_instance, List<PropertyInfo> *p_parameters) const {
	ERR_FAIL_NULL(p_parameters);
	const Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);

	update_dirty_instances();

	instance->instance_uniforms.get_property_list(*p_parameters);
}

void RendererSceneCull::_check_light_pairs(const Instance *p_light) const {
	if (!static_cast<const InstanceLightData *>(p_light->base_data)->pair_needs_geometry) {
		return;
	}
	struct CountTouched {
		const Instance *light = nullptr;
		uint64_t pass = 0;
		uint32_t touched = 0;
		uint32_t linked = 0;
		_FORCE_INLINE_ bool operator()(void *p_data) {
			const Instance *geometry = static_cast<const Instance *>(p_data);
			if (geometry->transformed_aabb.intersects(light->transformed_aabb)) {
				touched++;
				linked += geometry->pair_check == pass;
			}
			return false;
		}
	};
	CountTouched count;
	count.light = p_light;
	count.pass = ++pair_pass;
	for (const SelfList<InstancePair> *E = p_light->pairs.first(); E; E = E->next()) {
		Instance *other = E->self()->a == p_light ? E->self()->b : E->self()->a;
		other->pair_check = pair_pass;
	}
	p_light->scenario->indexers[Scenario::INDEXER_GEOMETRY].aabb_query(p_light->transformed_aabb, count);
	update_times->found = count.touched;
	update_times->pairs = count.linked;
}

void RendererSceneCull::_update_instance(Instance *p_instance) const {
	p_instance->version++;

	// When not using interpolation the transform is used straight.
	const Transform3D *instance_xform = &p_instance->transform;

	// Can possibly use the most up to date current transform here when using physics interpolation ...
	// uncomment the next line for this..
	//if (_interpolation_data.interpolation_enabled && p_instance->interpolated) {
	//    instance_xform = &p_instance->transform_curr;
	//}
	// However it does seem that using the interpolated transform (transform) works for keeping AABBs
	// up to date to avoid culling errors.

	bool light_bake_mode_changed = false;
	if (p_instance->base_type == RSE::INSTANCE_LIGHT) {
		InstanceLightData *light = static_cast<InstanceLightData *>(p_instance->base_data);

		const AABB light_world_aabb = instance_xform->xform(p_instance->aabb);
		RSG::light_storage->light_instance_set_transform(light->instance, *instance_xform);
		RSG::light_storage->light_instance_set_aabb(light->instance, light_world_aabb);
		const uint64_t light_version = RSG::light_storage->light_get_version(p_instance->base);
		if (!light->static_shadow_bounds_valid || light->static_shadow_light_version != light_version || light->static_shadow_xform != *instance_xform || light->static_shadow_aabb != light_world_aabb) {
			light->static_shadow_light_version = light_version;
			light->static_shadow_xform = *instance_xform;
			light->static_shadow_aabb = light_world_aabb;
			light->static_shadow_bounds_valid = true;
			light->make_static_shadow_dirty();
		}

		RSE::LightBakeMode bake_mode = RSG::light_storage->light_get_bake_mode(p_instance->base);
		if (RSG::light_storage->light_get_type(p_instance->base) != RSE::LIGHT_DIRECTIONAL && bake_mode != light->bake_mode) {
			light_bake_mode_changed = true;
			if (p_instance->visible && p_instance->scenario && light->bake_mode == RSE::LIGHT_BAKE_DYNAMIC) {
				p_instance->scenario->dynamic_lights.erase(light->instance);
			}

			light->bake_mode = bake_mode;

			if (p_instance->visible && p_instance->scenario && light->bake_mode == RSE::LIGHT_BAKE_DYNAMIC) {
				p_instance->scenario->dynamic_lights.push_back(light->instance);
			}
		}

		uint32_t max_sdfgi_cascade = RSG::light_storage->light_get_max_sdfgi_cascade(p_instance->base);
		if (light->max_sdfgi_cascade != max_sdfgi_cascade) {
			light->max_sdfgi_cascade = max_sdfgi_cascade; //should most likely make sdfgi dirty in scenario
		}
		light->cull_mask = RSG::light_storage->light_get_cull_mask(p_instance->base);
		const bool wants_geom_pair = (geometry_instance_pair_mask & (1 << RSE::INSTANCE_LIGHT)) != 0 ||
				RSG::light_storage->light_has_shadow(p_instance->base) ||
				RSG::light_storage->light_has_projector(p_instance->base) ||
				RSG::light_storage->light_get_type(p_instance->base) == RSE::LIGHT_AREA ||
				RSG::light_storage->light_get_param(p_instance->base, RSE::LIGHT_PARAM_SIZE) > CMP_EPSILON;
		if (light->pair_needs_geometry != wants_geom_pair) {
			light->pair_needs_geometry = wants_geom_pair;
			light_bake_mode_changed = true;
		}
	} else if (p_instance->base_type == RSE::INSTANCE_REFLECTION_PROBE) {
		InstanceReflectionProbeData *reflection_probe = static_cast<InstanceReflectionProbeData *>(p_instance->base_data);

		RSG::light_storage->reflection_probe_instance_set_transform(reflection_probe->instance, *instance_xform);

		if (p_instance->scenario && p_instance->array_index >= 0) {
			InstanceData &idata = p_instance->scenario->instance_data[p_instance->array_index];
			idata.flags |= InstanceData::FLAG_REFLECTION_PROBE_DIRTY;
		}
	} else if (p_instance->base_type == RSE::INSTANCE_DECAL) {
		InstanceDecalData *decal = static_cast<InstanceDecalData *>(p_instance->base_data);

		RSG::texture_storage->decal_instance_set_transform(decal->instance, *instance_xform);
		decal->cull_mask = RSG::texture_storage->decal_get_cull_mask(p_instance->base);
	} else if (p_instance->base_type == RSE::INSTANCE_LIGHTMAP) {
		InstanceLightmapData *lightmap = static_cast<InstanceLightmapData *>(p_instance->base_data);

		RSG::light_storage->lightmap_instance_set_transform(lightmap->instance, *instance_xform);
	} else if (p_instance->base_type == RSE::INSTANCE_VOXEL_GI) {
		InstanceVoxelGIData *voxel_gi = static_cast<InstanceVoxelGIData *>(p_instance->base_data);

		scene_render->voxel_gi_instance_set_transform_to_data(voxel_gi->probe_instance, *instance_xform);
	} else if (p_instance->base_type == RSE::INSTANCE_PARTICLES) {
		RSG::particles_storage->particles_set_emission_transform(p_instance->base, *instance_xform);
	} else if (p_instance->base_type == RSE::INSTANCE_PARTICLES_COLLISION) {
		InstanceParticlesCollisionData *collision = static_cast<InstanceParticlesCollisionData *>(p_instance->base_data);

		//remove materials no longer used and un-own them
		if (RSG::particles_storage->particles_collision_is_heightfield(p_instance->base)) {
			heightfield_particle_colliders_update_list.insert(p_instance);
		}
		RSG::particles_storage->particles_collision_instance_set_transform(collision->instance, *instance_xform);
		collision->cull_mask = RSG::particles_storage->particles_collision_get_cull_mask(p_instance->base);
	} else if (p_instance->base_type == RSE::INSTANCE_FOG_VOLUME) {
		InstanceFogVolumeData *volume = static_cast<InstanceFogVolumeData *>(p_instance->base_data);
		scene_render->fog_volume_instance_set_transform(volume->instance, *instance_xform);
	} else if (p_instance->base_type == RSE::INSTANCE_OCCLUDER) {
		if (p_instance->scenario) {
			RendererSceneOcclusionCull::get_singleton()->scenario_set_instance(p_instance->scenario->self, p_instance->self, p_instance->base, *instance_xform, p_instance->visible);
		}
	} else if (p_instance->base_type == RSE::INSTANCE_NONE) {
		return;
	}

	if (!p_instance->aabb.has_surface()) {
		return;
	}

	if (p_instance->base_type == RSE::INSTANCE_LIGHTMAP) {
		//if this moved, update the captured objects
		InstanceLightmapData *lightmap_data = static_cast<InstanceLightmapData *>(p_instance->base_data);
		//erase dependencies, since no longer a lightmap

		for (Instance *E : lightmap_data->geometries) {
			Instance *geom = E;
			_instance_queue_update(geom, true, false);
		}
	}

	AABB new_aabb;
	new_aabb = instance_xform->xform(p_instance->aabb);
	p_instance->transformed_aabb = new_aabb;

	if ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) {
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(p_instance->base_data);
		//make sure lights are updated if it casts shadow

		if (InstanceData::casts_raster_shadow(geom->can_cast_shadows, p_instance->no_raster_shadow)) {
			mark_paired_lights_shadow_dirty_for_geom<Instance, InstanceData, InstanceGeometryData, HashSet<Instance *>, InstanceLightData>(p_instance, geom->lights);
		}

		if (!p_instance->lightmap && geom->lightmap_captures.size()) {
			//affected by lightmap captures, must update capture info!
			_update_instance_lightmap_captures(p_instance);
		} else {
			if (!p_instance->lightmap_sh.is_empty()) {
				p_instance->lightmap_sh.clear(); //don't need SH
				p_instance->lightmap_target_sh.clear(); //don't need SH
				ERR_FAIL_NULL(geom->geometry_instance);
				geom->geometry_instance->set_lightmap_capture(nullptr);
			}
		}

		ERR_FAIL_NULL(geom->geometry_instance);

		geom->geometry_instance->set_transform(*instance_xform, p_instance->aabb, p_instance->transformed_aabb);
		if (p_instance->teleported) {
			geom->geometry_instance->reset_motion_vectors();
		}
	}

	// note: we had to remove is equal approx check here, it meant that det == 0.000004 won't work, which is the case for some of our scenes.
	if (p_instance->scenario == nullptr || !p_instance->visible || instance_xform->basis.determinant() == 0) {
		p_instance->prev_transformed_aabb = p_instance->transformed_aabb;
		return;
	}

	if (p_instance->indexer_id.is_valid() && p_instance->transformed_aabb == p_instance->prev_transformed_aabb && !light_bake_mode_changed) {
		return;
	}

	AABB bvh_aabb = p_instance->transformed_aabb;

	if (p_instance->indexer_id.is_valid() && bvh_aabb != p_instance->prev_transformed_aabb) {
		invalidate_static_shadow_on_aabb_change<Instance, InstanceData, InstanceGeometryData>(p_instance, RSG::rasterizer ? RSG::rasterizer->get_frame_number() : 0);
		//assume motion, see if bounds need to be quantized
		AABB motion_aabb = bvh_aabb.merge(p_instance->prev_transformed_aabb);
		float motion_longest_axis = motion_aabb.get_longest_axis_size();
		float longest_axis = p_instance->transformed_aabb.get_longest_axis_size();

		if (motion_longest_axis < longest_axis * 2) {
			//moved but not a lot, use motion aabb quantizing
			float quantize_size = Math::pow(2.0, Math::ceil(Math::log(motion_longest_axis) / Math::log(2.0))) * 0.5; //one fifth
			bvh_aabb.quantize(quantize_size);
		}
	}

	const float light_margin = p_instance->base_type == RSE::INSTANCE_LIGHT && (geometry_instance_pair_mask & (1 << RSE::INSTANCE_LIGHT)) == 0 ? GLOBAL_GET_CACHED(float, "rendering/limits/spatial_indexer/light_pair_margin") : 0.0f;
	if (light_margin > 0.0f) {
		const bool size_kept = p_instance->pair_aabb.get_longest_axis_size() <= p_instance->transformed_aabb.get_longest_axis_size() + light_margin * 4.0f;
		if (p_instance->indexer_id.is_valid() && p_instance->pair_aabb_valid && size_kept && !light_bake_mode_changed && p_instance->pair_aabb.encloses(p_instance->transformed_aabb)) {
			p_instance->scenario->set_bounds(p_instance->array_index, InstanceBounds(p_instance->transformed_aabb));
			if (p_instance->visibility_index != -1) {
				p_instance->scenario->instance_visibility[p_instance->visibility_index].bounds = p_instance->transformed_aabb;
			}
			p_instance->prev_transformed_aabb = p_instance->transformed_aabb;
			if (unlikely(update_times) && (p_instance->version & 15) == 0) {
				_check_light_pairs(p_instance);
			}
			return;
		}
		p_instance->pair_aabb = p_instance->transformed_aabb.grow(light_margin);
		bvh_aabb = p_instance->pair_aabb;
	}
	p_instance->pair_aabb_valid = light_margin > 0.0f;

	if (unlikely(update_times)) {
		update_times->tree_begin = OS::get_singleton()->get_ticks_usec();
	}
	if (!p_instance->indexer_id.is_valid()) {
		if (!_adding_ready_instances && !p_instance->was_in_scene && p_instance->base_type != RSE::INSTANCE_PARTICLES && ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) && GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/add_objects_when_pipelines_ready") && !_add_at_once(p_instance)) {
			if (!p_instance->pipeline_wait_item.in_list()) {
				p_instance->pipeline_wait_start_msec = OS::get_singleton()->get_ticks_msec();
				p_instance->pipeline_wait_reported = false;
				_instance_pipeline_wait_list.add_last(&p_instance->pipeline_wait_item);
			}
			p_instance->prev_transformed_aabb = p_instance->transformed_aabb;
			return;
		}
		p_instance->was_in_scene = true;
		if ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) {
			p_instance->indexer_id = p_instance->scenario->indexers[Scenario::INDEXER_GEOMETRY].insert(bvh_aabb, p_instance);
			invalidate_static_shadow_on_bvh_insert<Instance, InstanceData, InstanceGeometryData>(p_instance);
		} else {
			p_instance->indexer_id = p_instance->scenario->indexers[Scenario::INDEXER_VOLUMES].insert(bvh_aabb, p_instance);
		}

		p_instance->array_index = p_instance->scenario->instance_data.size();
		InstanceData idata;
		idata.instance = p_instance;
		idata.layer_mask = p_instance->layer_mask;
		idata.flags = p_instance->base_type; //changing it means de-indexing, so this never needs to be changed later
		idata.base_rid = p_instance->base;
		idata.parent_array_index = p_instance->visibility_parent ? p_instance->visibility_parent->array_index : -1;
		idata.visibility_index = p_instance->visibility_index;
		idata.occlusion_timeout = 0;
		idata.static_shadow = p_instance->parked_static_shadow;

		for (Instance *E : p_instance->visibility_dependencies) {
			Instance *dep_instance = E;
			if (dep_instance->array_index != -1) {
				dep_instance->scenario->instance_data[dep_instance->array_index].parent_array_index = p_instance->array_index;
				_visit_kept_again(dep_instance);
			}
		}

		switch (p_instance->base_type) {
			case RSE::INSTANCE_MESH:
			case RSE::INSTANCE_MULTIMESH:
			case RSE::INSTANCE_PARTICLES: {
				InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(p_instance->base_data);
				idata.instance_geometry = geom->geometry_instance;
			} break;
			case RSE::INSTANCE_LIGHT: {
				InstanceLightData *light_data = static_cast<InstanceLightData *>(p_instance->base_data);
				idata.instance_data_rid = light_data->instance.get_id();
				light_data->uses_projector = RSG::light_storage->light_has_projector(p_instance->base);
				light_data->uses_softshadow = RSG::light_storage->light_get_type(p_instance->base) == RSE::LIGHT_AREA || RSG::light_storage->light_get_param(p_instance->base, RSE::LIGHT_PARAM_SIZE) > CMP_EPSILON;
			} break;
			case RSE::INSTANCE_REFLECTION_PROBE: {
				idata.instance_data_rid = static_cast<InstanceReflectionProbeData *>(p_instance->base_data)->instance.get_id();
			} break;
			case RSE::INSTANCE_DECAL: {
				idata.instance_data_rid = static_cast<InstanceDecalData *>(p_instance->base_data)->instance.get_id();
			} break;
			case RSE::INSTANCE_LIGHTMAP: {
				idata.instance_data_rid = static_cast<InstanceLightmapData *>(p_instance->base_data)->instance.get_id();
			} break;
			case RSE::INSTANCE_VOXEL_GI: {
				idata.instance_data_rid = static_cast<InstanceVoxelGIData *>(p_instance->base_data)->probe_instance.get_id();
			} break;
			case RSE::INSTANCE_FOG_VOLUME: {
				idata.instance_data_rid = static_cast<InstanceFogVolumeData *>(p_instance->base_data)->instance.get_id();
			} break;
			case RSE::INSTANCE_VISIBLITY_NOTIFIER: {
				idata.visibility_notifier = static_cast<InstanceVisibilityNotifierData *>(p_instance->base_data);
			} break;
			default: {
			}
		}

		if (p_instance->base_type == RSE::INSTANCE_REFLECTION_PROBE) {
			//always dirty when added
			idata.flags |= InstanceData::FLAG_REFLECTION_PROBE_DIRTY;
		}
		if (p_instance->cast_shadows != RSE::SHADOW_CASTING_SETTING_OFF) {
			idata.flags |= InstanceData::FLAG_CAST_SHADOWS;
		}
		if (p_instance->cast_shadows == RSE::SHADOW_CASTING_SETTING_SHADOWS_ONLY) {
			idata.flags |= InstanceData::FLAG_CAST_SHADOWS_ONLY;
		}
		if (p_instance->redraw_if_visible) {
			idata.flags |= InstanceData::FLAG_REDRAW_IF_VISIBLE;
		}
		// dirty flags should not be set here, since no pairing has happened
		if (p_instance->baked_light) {
			idata.flags |= InstanceData::FLAG_USES_BAKED_LIGHT;
		}
		if (p_instance->mesh_instance.is_valid()) {
			idata.flags |= InstanceData::FLAG_USES_MESH_INSTANCE;
		}
		if (p_instance->ignore_occlusion_culling) {
			idata.flags |= InstanceData::FLAG_IGNORE_OCCLUSION_CULLING;
		}
		if (p_instance->ignore_all_culling) {
			idata.flags |= InstanceData::FLAG_IGNORE_ALL_CULLING;
		}
		if (p_instance->ray_scene_only && p_instance->base_type == RSE::INSTANCE_MESH) {
			idata.flags |= InstanceData::FLAG_RAY_SCENE_ONLY;
		}
		if (p_instance->ray_scene_exclude && p_instance->base_type == RSE::INSTANCE_MESH) {
			idata.flags |= InstanceData::FLAG_RAY_SCENE_EXCLUDE;
		}
		if (p_instance->no_raster_shadow) {
			idata.flags |= InstanceData::FLAG_NO_RASTER_SHADOW;
		}
		if (p_instance->base_type == RSE::INSTANCE_PARTICLES || p_instance->skeleton.is_valid() || (((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) && p_instance->base_data && static_cast<const InstanceGeometryData *>(p_instance->base_data)->material_is_animated)) {
			idata.flags |= InstanceData::FLAG_ALWAYS_DYNAMIC_SHADOW;
		}

		p_instance->scenario->instance_data.push_back(idata);
		p_instance->scenario->instance_aabbs.push_back(InstanceBounds(p_instance->transformed_aabb));
		p_instance->scenario->kept_cull.make_room(p_instance->scenario->instance_data.size());
		p_instance->scenario->set_bounds(p_instance->array_index, InstanceBounds(p_instance->transformed_aabb));
		_update_instance_visibility_dependencies(p_instance);
	} else {
		if ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) {
			p_instance->scenario->indexers[Scenario::INDEXER_GEOMETRY].update(p_instance->indexer_id, bvh_aabb);
		} else {
			p_instance->scenario->indexers[Scenario::INDEXER_VOLUMES].update(p_instance->indexer_id, bvh_aabb);
		}
		p_instance->scenario->set_bounds(p_instance->array_index, InstanceBounds(p_instance->transformed_aabb));
	}

	if (p_instance->visibility_index != -1) {
		p_instance->scenario->instance_visibility[p_instance->visibility_index].bounds = p_instance->transformed_aabb;
	}

	//move instance and repair
	pair_pass++;

	PairInstances pair;

	pair.instance = p_instance;
	pair.pair_allocator = &pair_allocator;
	pair.pair_pass = pair_pass;
	pair.pair_mask = 0;
	if (GLOBAL_GET_CACHED(bool, "rendering/limits/spatial_indexer/keep_unchanged_pairs")) {
		pair.candidates = &pair_candidates;
	}
	if (unlikely(update_times)) {
		update_times->pair_begin = OS::get_singleton()->get_ticks_usec();
	}

	if ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) {
		pair.pair_mask |= 1 << RSE::INSTANCE_LIGHT;
		pair.pair_mask |= 1 << RSE::INSTANCE_VOXEL_GI;
		pair.pair_mask |= 1 << RSE::INSTANCE_LIGHTMAP;
		if (p_instance->base_type == RSE::INSTANCE_PARTICLES) {
			pair.pair_mask |= 1 << RSE::INSTANCE_PARTICLES_COLLISION;
		}

		pair.pair_mask |= geometry_instance_pair_mask;
		pair.skip_non_shadow_lights = (geometry_instance_pair_mask & (1 << RSE::INSTANCE_LIGHT)) == 0;

		pair.bvh2 = &p_instance->scenario->indexers[Scenario::INDEXER_VOLUMES];
	} else if (p_instance->base_type == RSE::INSTANCE_LIGHT) {
		InstanceLightData *light_data = static_cast<InstanceLightData *>(p_instance->base_data);
		if (light_data->pair_needs_geometry) {
			pair.pair_mask |= RSE::INSTANCE_GEOMETRY_MASK;
			pair.bvh = &p_instance->scenario->indexers[Scenario::INDEXER_GEOMETRY];
		}

		RSE::LightBakeMode bake_mode = RSG::light_storage->light_get_bake_mode(p_instance->base);
		if (bake_mode == RSE::LIGHT_BAKE_STATIC || bake_mode == RSE::LIGHT_BAKE_DYNAMIC) {
			pair.pair_mask |= (1 << RSE::INSTANCE_VOXEL_GI);
			pair.bvh2 = &p_instance->scenario->indexers[Scenario::INDEXER_VOLUMES];
		}
	} else if (p_instance->base_type == RSE::INSTANCE_LIGHTMAP) {
		pair.pair_mask = RSE::INSTANCE_GEOMETRY_MASK;
		pair.bvh = &p_instance->scenario->indexers[Scenario::INDEXER_GEOMETRY];
	} else if (geometry_instance_pair_mask & (1 << RSE::INSTANCE_REFLECTION_PROBE) && (p_instance->base_type == RSE::INSTANCE_REFLECTION_PROBE)) {
		pair.pair_mask = RSE::INSTANCE_GEOMETRY_MASK;
		pair.bvh = &p_instance->scenario->indexers[Scenario::INDEXER_GEOMETRY];
	} else if (geometry_instance_pair_mask & (1 << RSE::INSTANCE_DECAL) && (p_instance->base_type == RSE::INSTANCE_DECAL)) {
		pair.pair_mask = RSE::INSTANCE_GEOMETRY_MASK;
		pair.bvh = &p_instance->scenario->indexers[Scenario::INDEXER_GEOMETRY];
	} else if (p_instance->base_type == RSE::INSTANCE_PARTICLES_COLLISION) {
		pair.pair_mask = (1 << RSE::INSTANCE_PARTICLES);
		pair.bvh = &p_instance->scenario->indexers[Scenario::INDEXER_GEOMETRY];
	} else if (p_instance->base_type == RSE::INSTANCE_VOXEL_GI) {
		//lights and geometries
		pair.pair_mask = RSE::INSTANCE_GEOMETRY_MASK | (1 << RSE::INSTANCE_LIGHT);
		pair.bvh = &p_instance->scenario->indexers[Scenario::INDEXER_GEOMETRY];
		pair.bvh2 = &p_instance->scenario->indexers[Scenario::INDEXER_VOLUMES];
	}

	pair.pair();
	if (unlikely(update_times)) {
		update_times->pair_end = OS::get_singleton()->get_ticks_usec();
		for (const SelfList<InstancePair> *E = p_instance->pairs.first(); E; E = E->next()) {
			update_times->pairs++;
		}
		update_times->found = pair.found;
	}

	p_instance->prev_transformed_aabb = p_instance->transformed_aabb;
}

void RendererSceneCull::_unpair_instance(Instance *p_instance) {
	if (!p_instance->indexer_id.is_valid()) {
		return; //nothing to do
	}
	_take_out_of_cluster_list(p_instance);

	while (p_instance->pairs.first()) {
		InstancePair *pair = p_instance->pairs.first()->self();
		Instance *other_instance = p_instance == pair->a ? pair->b : pair->a;
		_instance_unpair(p_instance, other_instance);
		pair_allocator.free(pair);
	}

	if ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) {
		p_instance->scenario->indexers[Scenario::INDEXER_GEOMETRY].remove(p_instance->indexer_id);
	} else {
		p_instance->scenario->indexers[Scenario::INDEXER_VOLUMES].remove(p_instance->indexer_id);
	}

	p_instance->indexer_id = DynamicBVH::ID();
	p_instance->pair_aabb_valid = false;

	//replace this by last
	int32_t swap_with_index = p_instance->scenario->instance_data.size() - 1;
	p_instance->parked_static_shadow = p_instance->scenario->instance_data[p_instance->array_index].static_shadow;
	p_instance->scenario->kept_cull.forget(p_instance->array_index);
	p_instance->scenario->kept_cull.forget(swap_with_index);
	p_instance->scenario->kept_cull.loosen(p_instance->array_index);
	p_instance->scenario->kept_cull.loosen(swap_with_index);
	if (swap_with_index != p_instance->array_index) {
		Instance *swapped_instance = p_instance->scenario->instance_data[swap_with_index].instance;
		swapped_instance->array_index = p_instance->array_index; //swap
		p_instance->scenario->instance_data[p_instance->array_index] = p_instance->scenario->instance_data[swap_with_index];
		p_instance->scenario->set_bounds(p_instance->array_index, p_instance->scenario->instance_aabbs[swap_with_index]);

		if (swapped_instance->visibility_index != -1) {
			swapped_instance->scenario->instance_visibility[swapped_instance->visibility_index].array_index = swapped_instance->array_index;
		}

		for (Instance *E : swapped_instance->visibility_dependencies) {
			Instance *dep_instance = E;
			if (dep_instance != p_instance && dep_instance->array_index != -1) {
				dep_instance->scenario->instance_data[dep_instance->array_index].parent_array_index = swapped_instance->array_index;
			}
		}
	}

	// pop last
	p_instance->scenario->instance_data.pop_back();
	p_instance->scenario->instance_aabbs.pop_back();

	//uninitialize
	p_instance->array_index = -1;
	if ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) {
		// Clear these now because the InstanceData containing the dirty flags is gone
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(p_instance->base_data);
		ERR_FAIL_NULL(geom->geometry_instance);

		geom->geometry_instance->clear_light_instances();
		geom->geometry_instance->pair_reflection_probe_instances(nullptr, 0);
		geom->geometry_instance->pair_decal_instances(nullptr, 0);
		geom->geometry_instance->pair_voxel_gi_instances(nullptr, 0);
	}

	for (Instance *E : p_instance->visibility_dependencies) {
		Instance *dep_instance = E;
		if (dep_instance->array_index != -1) {
			dep_instance->scenario->instance_data[dep_instance->array_index].parent_array_index = -1;
			if ((1 << dep_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) {
				dep_instance->scenario->instance_data[dep_instance->array_index].instance_geometry->set_parent_fade_alpha(1.0f);
			}
		}
	}

	_update_instance_visibility_dependencies(p_instance);
}

void RendererSceneCull::_update_instance_aabb(Instance *p_instance) const {
	AABB new_aabb;

	ERR_FAIL_COND(p_instance->base_type != RSE::INSTANCE_NONE && !p_instance->base.is_valid());

	switch (p_instance->base_type) {
		case RSE::INSTANCE_NONE: {
			// do nothing
		} break;
		case RSE::INSTANCE_MESH: {
			if (p_instance->custom_aabb) {
				new_aabb = *p_instance->custom_aabb;
			} else {
				new_aabb = RSG::mesh_storage->mesh_get_aabb(p_instance->base, p_instance->skeleton);
			}

		} break;

		case RSE::INSTANCE_MULTIMESH: {
			if (p_instance->custom_aabb) {
				new_aabb = *p_instance->custom_aabb;
			} else {
				new_aabb = RSG::mesh_storage->multimesh_get_aabb(p_instance->base);
			}

		} break;
		case RSE::INSTANCE_PARTICLES: {
			if (p_instance->custom_aabb) {
				new_aabb = *p_instance->custom_aabb;
			} else {
				new_aabb = RSG::particles_storage->particles_get_aabb(p_instance->base);
			}

		} break;
		case RSE::INSTANCE_PARTICLES_COLLISION: {
			new_aabb = RSG::particles_storage->particles_collision_get_aabb(p_instance->base);

		} break;
		case RSE::INSTANCE_FOG_VOLUME: {
			new_aabb = RSG::fog->fog_volume_get_aabb(p_instance->base);
		} break;
		case RSE::INSTANCE_VISIBLITY_NOTIFIER: {
			new_aabb = RSG::utilities->visibility_notifier_get_aabb(p_instance->base);
		} break;
		case RSE::INSTANCE_LIGHT: {
			new_aabb = RSG::light_storage->light_get_aabb(p_instance->base);

		} break;
		case RSE::INSTANCE_REFLECTION_PROBE: {
			new_aabb = RSG::light_storage->reflection_probe_get_aabb(p_instance->base);

		} break;
		case RSE::INSTANCE_DECAL: {
			new_aabb = RSG::texture_storage->decal_get_aabb(p_instance->base);

		} break;
		case RSE::INSTANCE_VOXEL_GI: {
			new_aabb = RSG::gi->voxel_gi_get_bounds(p_instance->base);

		} break;
		case RSE::INSTANCE_LIGHTMAP: {
			new_aabb = RSG::light_storage->lightmap_get_aabb(p_instance->base);

		} break;
		default: {
		}
	}

	if (p_instance->extra_margin) {
		new_aabb.grow_by(p_instance->extra_margin);
	}

	p_instance->aabb = new_aabb;
}

void RendererSceneCull::_update_instance_lightmap_captures(Instance *p_instance) const {
	bool first_set = p_instance->lightmap_sh.is_empty();
	p_instance->lightmap_sh.resize(9); //using SH
	p_instance->lightmap_target_sh.resize(9); //using SH
	Color *instance_sh = p_instance->lightmap_target_sh.ptrw();
	bool inside = false;
	Color accum_sh[9];
	float accum_blend = 0.0;

	InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(p_instance->base_data);
	// Don't blend if only one lightmap affects the dynamic object.
	// This prevents ambient light from being pure black until the object has fully entered the LightmapGI's AABB.
	const bool use_blending = geom->lightmap_captures.size() >= 2;

	for (Instance *E : geom->lightmap_captures) {
		Instance *lightmap = E;

		bool interior = RSG::light_storage->lightmap_is_interior(lightmap->base);

		if (inside && !interior) {
			continue; //we are inside, ignore exteriors
		}

		Transform3D to_bounds = lightmap->transform.affine_inverse();
		Vector3 center = p_instance->transform.xform(p_instance->aabb.get_center()); //use aabb center

		Vector3 lm_pos = to_bounds.xform(center);

		AABB bounds = RSG::light_storage->lightmap_get_aabb(lightmap->base);

		Color sh[9];
		RSG::light_storage->lightmap_tap_sh_light(lightmap->base, lm_pos, sh);

		//rotate it
		Basis rot = lightmap->transform.basis.orthonormalized();
		for (int i = 0; i < 3; i++) {
			real_t csh[9];
			for (int j = 0; j < 9; j++) {
				csh[j] = sh[j][i];
			}
			rot.rotate_sh(csh);
			for (int j = 0; j < 9; j++) {
				sh[j][i] = csh[j];
			}
		}

		Vector3 inner_pos = ((lm_pos - bounds.position) / bounds.size) * 2.0 - Vector3(1.0, 1.0, 1.0);

		real_t blend = 1.0;
		if (use_blending) {
			blend = MAX(Math::abs(inner_pos.x), MAX(Math::abs(inner_pos.y), Math::abs(inner_pos.z)));
			// Make blend more rounded.
			blend = Math::lerp(inner_pos.length(), blend, blend);
			blend *= blend;
			blend = MAX(0.0, 1.0 - blend);
		}

		if (interior && !inside) {
			//do not blend, just replace
			for (int j = 0; j < 9; j++) {
				accum_sh[j] = sh[j] * blend;
			}
			accum_blend = blend;
			inside = true;
		} else {
			for (int j = 0; j < 9; j++) {
				accum_sh[j] += sh[j] * blend;
			}
			accum_blend += blend;
		}
	}

	if (accum_blend > 0.0) {
		for (int j = 0; j < 9; j++) {
			instance_sh[j] = accum_sh[j] / accum_blend;
			if (first_set) {
				p_instance->lightmap_sh.write[j] = instance_sh[j];
			}
		}
	}

	ERR_FAIL_NULL(geom->geometry_instance);
	geom->geometry_instance->set_lightmap_capture(p_instance->lightmap_sh.ptr());
}

void RendererSceneCull::_light_instance_setup_directional_shadow(int p_shadow_index, Instance *p_instance, const Transform3D p_cam_transform, const Projection &p_cam_projection, bool p_cam_orthogonal, bool p_cam_vaspect, const DirectionalShadowCacheContext &p_cache_ctx) {
	// For later tight culling, the light culler needs to know the details of the directional light.
	light_culler->prepare_directional_light_begin(p_instance, p_shadow_index);

	InstanceLightData *light = static_cast<InstanceLightData *>(p_instance->base_data);

	Transform3D light_transform = p_instance->transform;
	light_transform.orthonormalize(); //scale does not count on lights

	real_t max_distance = p_cam_projection.get_z_far();
	real_t shadow_max = RSG::light_storage->light_get_param(p_instance->base, RSE::LIGHT_PARAM_SHADOW_MAX_DISTANCE);
	if (shadow_max > 0 && !p_cam_orthogonal) { //its impractical (and leads to unwanted behaviors) to set max distance in orthogonal camera
		max_distance = MIN(shadow_max, max_distance);
	}
	max_distance = MAX(max_distance, p_cam_projection.get_z_near() + 0.001);
	real_t min_distance = MIN(p_cam_projection.get_z_near(), max_distance);

	real_t pancake_size = RSG::light_storage->light_get_param(p_instance->base, RSE::LIGHT_PARAM_SHADOW_PANCAKE_SIZE);

	real_t range = max_distance - min_distance;

	int splits = 0;
	switch (RSG::light_storage->light_directional_get_shadow_mode(p_instance->base)) {
		case RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL:
			splits = 1;
			break;
		case RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_2_SPLITS:
			splits = 2;
			break;
		case RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_4_SPLITS:
			splits = 4;
			break;
	}

	real_t distances[5];

	distances[0] = min_distance;
	for (int i = 0; i < splits; i++) {
		distances[i + 1] = min_distance + RSG::light_storage->light_get_param(p_instance->base, RSE::LightParam(RSE::LIGHT_PARAM_SHADOW_SPLIT_1_OFFSET + i)) * range;
	};

	distances[splits] = max_distance;

	real_t texture_size = RSG::light_storage->get_directional_light_shadow_size(light->instance);

	bool overlap = RSG::light_storage->light_directional_get_blend_splits(p_instance->base);

	cull.shadow_count = p_shadow_index + 1;
	cull.shadows[p_shadow_index].cascade_count = splits;
	cull.shadows[p_shadow_index].light_instance = light->instance;
	cull.shadows[p_shadow_index].caster_mask = RSG::light_storage->light_get_shadow_caster_mask(p_instance->base);

	if (texture_size <= 2.0) {
		cull.shadows[p_shadow_index].cascade_count = 0;
		return;
	}
	DirectionalShadowLightCacheSession cache_session(p_cache_ctx, { p_shadow_index, cull.shadows[p_shadow_index].caster_mask, RSG::light_storage->light_directional_get_shadow_mode(p_instance->base) }, light, RSG::light_storage);
	if (p_shadow_index == 0) {
		cache_session.begin_frame(cull.spread);
	}
	const bool round_zones = p_cache_ctx.round_zones;
	real_t farthest_part = 1.0;
	if (round_zones) {
		farthest_part = Math::sqrt(1.0 + p_cam_projection.get_viewport_half_extents().length_squared() / (p_cam_projection.get_z_near() * p_cam_projection.get_z_near()));
	}
	for (int i = 0; i < splits; i++) {
		RENDER_TIMESTAMP("Cull DirectionalLight3D, Split " + itos(i));

		// setup a camera matrix for that range!
		Projection camera_matrix;

		real_t aspect = p_cam_projection.get_aspect();

		if (p_cam_orthogonal) {
			Vector2 vp_he = p_cam_projection.get_viewport_half_extents();

			camera_matrix.set_orthogonal(vp_he.y * 2.0, aspect, distances[(i == 0 || !overlap) ? i : i - 1], distances[i + 1], false);
		} else {
			real_t fov = MAX(p_cam_projection.get_fov(), real_t(GLOBAL_GET_CACHED(double, "rendering/lights_and_shadows/directional_shadow/least_view_angle")));
			camera_matrix.set_perspective(fov, aspect, MAX(distances[0], distances[(i == 0 || !(overlap || round_zones)) ? i : i - 1] / farthest_part), distances[i + 1], true);
		}

		Vector<Plane> receiver_frustum_planes = camera_matrix.get_projection_planes(p_cam_transform);

		//obtain the frustum endpoints
		Vector3 endpoints[8]; // frustum plane endpoints
		bool res = camera_matrix.get_endpoints(p_cam_transform, endpoints);
		ERR_CONTINUE(!res);

		light_culler->prepare_directional_light_cascade(p_shadow_index, i, receiver_frustum_planes, endpoints);

		// obtain the light frustum ranges (given endpoints)

		Transform3D transform = light_transform; //discard scale and stabilize light

		Vector3 x_vec = transform.basis.get_column(Vector3::AXIS_X).normalized();
		Vector3 y_vec = transform.basis.get_column(Vector3::AXIS_Y).normalized();
		Vector3 z_vec = transform.basis.get_column(Vector3::AXIS_Z).normalized();
		//z_vec points against the camera, like in default opengl

		real_t x_min = 0.f, x_max = 0.f;
		real_t y_min = 0.f, y_max = 0.f;
		real_t z_min = 0.f, z_max = 0.f;

		// FIXME: z_max_cam is defined, computed, but not used below when setting up
		// ortho_camera. Commented out for now to fix warnings but should be investigated.
		real_t x_min_cam = 0.f, x_max_cam = 0.f;
		real_t y_min_cam = 0.f, y_max_cam = 0.f;
		real_t z_min_cam = 0.f;
		//real_t z_max_cam = 0.f;

		//real_t bias_scale = 1.0;
		//real_t aspect_bias_scale = 1.0;

		//used for culling

		for (int j = 0; j < 8; j++) {
			real_t d_x = x_vec.dot(endpoints[j]);
			real_t d_y = y_vec.dot(endpoints[j]);
			real_t d_z = z_vec.dot(endpoints[j]);

			if (j == 0 || d_x < x_min) {
				x_min = d_x;
			}
			if (j == 0 || d_x > x_max) {
				x_max = d_x;
			}

			if (j == 0 || d_y < y_min) {
				y_min = d_y;
			}
			if (j == 0 || d_y > y_max) {
				y_max = d_y;
			}

			if (j == 0 || d_z < z_min) {
				z_min = d_z;
			}
			if (j == 0 || d_z > z_max) {
				z_max = d_z;
			}
		}

		if (round_zones) {
			const real_t reach = distances[i + 1];
			x_min = x_vec.dot(p_cam_transform.origin) - reach;
			x_max = x_min + reach * 2.0;
			y_min = y_vec.dot(p_cam_transform.origin) - reach;
			y_max = y_min + reach * 2.0;
			z_min = z_vec.dot(p_cam_transform.origin) - reach;
			z_max = z_min + reach * 2.0;
		}

		const bool cache_hit = cache_session.try_hit({ i, transform.basis, x_min, x_max, y_min, y_max, z_min, z_max, x_vec, y_vec, z_vec, p_cam_transform.origin, distances[i + 1], round_zones ? distances[i + 1] : real_t(0.0) }, cull.shadows[p_shadow_index].cascades[i]);
		if (cache_hit && !cache_session.wants_spread) {
			continue;
		}

		real_t radius = 0;
		real_t soft_shadow_expand = 0;
		Vector3 center;

		{
			//camera viewport stuff

			for (int j = 0; j < 8; j++) {
				center += endpoints[j];
			}
			center /= 8.0;

			//center=x_vec*(x_max-x_min)*0.5 + y_vec*(y_max-y_min)*0.5 + z_vec*(z_max-z_min)*0.5;

			for (int j = 0; j < 8; j++) {
				real_t d = center.distance_to(endpoints[j]);
				if (d > radius) {
					radius = d;
				}
			}

			if (round_zones) {
				center = p_cam_transform.origin;
				radius = distances[i + 1] + (cache_session.active ? DirectionalCascadeCache::get_round_slack(distances[i + 1]) : real_t(0.0));
			}

			radius *= (texture_size / (texture_size - 2.0)) * (cache_session.active && !round_zones ? 1.15 : 1.0);

			z_min_cam = z_vec.dot(center) - radius;

			{
				float soft_shadow_angle = RSG::light_storage->light_get_param(p_instance->base, RSE::LIGHT_PARAM_SIZE);

				if (soft_shadow_angle > 0.0) {
					float z_range = (z_vec.dot(center) + radius + pancake_size) - z_min_cam;
					soft_shadow_expand = Math::tan(Math::deg_to_rad(soft_shadow_angle)) * z_range;

					x_max += soft_shadow_expand;
					y_max += soft_shadow_expand;

					x_min -= soft_shadow_expand;
					y_min -= soft_shadow_expand;
				}
			}

			// This trick here is what stabilizes the shadow (make potential jaggies to not move)
			// at the cost of some wasted resolution. Still, the quality increase is very well worth it.
			const real_t unit = (radius + soft_shadow_expand) * 4.0 / texture_size;
			x_max_cam = Math::snapped(x_vec.dot(center) + radius + soft_shadow_expand, unit);
			x_min_cam = Math::snapped(x_vec.dot(center) - radius - soft_shadow_expand, unit);
			y_max_cam = Math::snapped(y_vec.dot(center) + radius + soft_shadow_expand, unit);
			y_min_cam = Math::snapped(y_vec.dot(center) - radius - soft_shadow_expand, unit);
		}

		//now that we know all ranges, we can proceed to make the light frustum planes, for culling octree

		Vector<Plane> light_frustum_planes;
		light_frustum_planes.resize(6);

		//right/left
		light_frustum_planes.write[0] = Plane(x_vec, cache_session.active ? x_max_cam : x_max);
		light_frustum_planes.write[1] = Plane(-x_vec, -(cache_session.active ? x_min_cam : x_min));
		//top/bottom
		light_frustum_planes.write[2] = Plane(y_vec, cache_session.active ? y_max_cam : y_max);
		light_frustum_planes.write[3] = Plane(-y_vec, -(cache_session.active ? y_min_cam : y_min));
		//near/far
		light_frustum_planes.write[4] = Plane(z_vec, z_max + 1e6);
		light_frustum_planes.write[5] = Plane(-z_vec, -(cache_session.active ? z_min_cam : z_min));

		// a pre pass will need to be needed to determine the actual z-near to be used

		z_max = z_vec.dot(center) + radius + pancake_size;

		{
			Projection ortho_camera;
			real_t half_x = (x_max_cam - x_min_cam) * 0.5;
			real_t half_y = (y_max_cam - y_min_cam) * 0.5;

			ortho_camera.set_orthogonal(-half_x, half_x, -half_y, half_y, 0, (z_max - z_min_cam));

			real_t dx = x_max_cam - x_min_cam;
			real_t dy = y_max_cam - y_min_cam;
			Vector2 uv_scale(dx > CMP_EPSILON ? 1.0 / dx : 0.0, dy > CMP_EPSILON ? 1.0 / dy : 0.0);

			Transform3D ortho_transform;
			ortho_transform.basis = transform.basis;
			ortho_transform.origin = x_vec * (x_min_cam + half_x) + y_vec * (y_min_cam + half_y) + z_vec * z_max;

			Cull::Shadow::Cascade fresh;
			fresh.frustum = Frustum(light_frustum_planes);
			fresh.projection = ortho_camera;
			fresh.transform = ortho_transform;
			fresh.zfar = z_max - z_min_cam;
			fresh.split = distances[i + 1];
			fresh.shadow_texel_size = radius * 2.0 / texture_size;
			fresh.bias_scale = (z_max - z_min_cam);
			fresh.range_begin = z_max - z_vec.dot(p_cam_transform.origin);
			fresh.uv_scale = uv_scale;
			const DirectionalCascadeMissRecord fresh_record = { i, transform.basis, x_min_cam, x_max_cam, y_min_cam, y_max_cam, z_min_cam, z_max };
			if (cache_hit) {
				cache_session.begin_spread(fresh_record, fresh);
			} else {
				cull.shadows[p_shadow_index].cascades[i] = fresh;
				cache_session.record_miss(fresh_record, cull.shadows[p_shadow_index].cascades[i]);
			}
		}
	}
	if (p_shadow_index == 0) {
		cache_session.end_frame(cull.spread);
	}
}

bool RendererSceneCull::_light_instance_update_shadow(Instance *p_instance, const Transform3D p_cam_transform, const Projection &p_cam_projection, bool p_cam_orthogonal, bool p_cam_vaspect, RID p_shadow_atlas, Scenario *p_scenario, float p_screen_mesh_lod_threshold, uint32_t p_visible_layers) {
	shadow_camera_layers.note(p_visible_layers);
	InstanceLightData *light = static_cast<InstanceLightData *>(p_instance->base_data);

	Transform3D light_transform = p_instance->transform;
	light_transform.orthonormalize(); //scale does not count on lights

	bool animated_material_found = false;

	switch (RSG::light_storage->light_get_type(p_instance->base)) {
		case RSE::LIGHT_DIRECTIONAL: {
		} break;
		case RSE::LIGHT_OMNI: {
			RSE::LightOmniShadowMode shadow_mode = RSG::light_storage->light_omni_get_shadow_mode(p_instance->base);
			const real_t radius = RSG::light_storage->light_get_param(p_instance->base, RSE::LIGHT_PARAM_RANGE);
			const uint32_t caster_mask = p_visible_layers & RSG::light_storage->light_get_shadow_caster_mask(p_instance->base);
			bool any_mesh_checked = false;
			bool static_hit = false;
			bool static_rebuild = false;
			if (scene_render->directional_shadow_static_cache_supported()) {
				query_positional_static_shadow_state(RSG::light_storage, p_shadow_atlas, light->instance, light->static_shadow_version, static_hit, static_rebuild);
			}
			const bool want_cube = shadow_mode != RSE::LIGHT_OMNI_SHADOW_DUAL_PARABOLOID && RSG::light_storage->light_instances_can_render_shadow_cube();
			static const bool omni_reb_dbg = getenv("GARDEN_SHADOW_DEBUG") != nullptr;
			if (unlikely(omni_reb_dbg && static_rebuild)) {
				static uint32_t reb_cnt = 0;
				if (reb_cnt++ < 40u || (reb_cnt % 30u) == 0u) {
					print_line(vformat("[GARDEN_OMNI_REB] #%d rid=%d ver=%d want_cube=%d dirty=%d pos=(%.1f,%.1f,%.1f) r=%.1f",
							(int64_t)reb_cnt, (int64_t)light->instance.get_id(), (int64_t)light->static_shadow_version, want_cube ? 1 : 0, light->is_shadow_dirty() ? 1 : 0,
							(double)light_transform.origin.x, (double)light_transform.origin.y, (double)light_transform.origin.z, (double)radius));
				}
			}
			auto is_particle_inactive = [](RID p_base) { return RSG::particles_storage->particles_is_inactive(p_base); };
			auto check_mesh_update = [&](const Instance *p_inst) {
				if (p_inst->mesh_instance.is_valid()) {
					RSG::mesh_storage->mesh_instance_check_for_update(p_inst->mesh_instance);
					any_mesh_checked = true;
				}
			};
			struct CullConvex {
				PagedArray<Instance *> *result;
				_FORCE_INLINE_ bool operator()(void *p_data) {
					result->push_back((Instance *)p_data);
					return false;
				}
			};
			CullConvex cull_convex{ &instance_shadow_cull_result };

			if (want_cube && !static_hit) {
				if (max_shadows_used + (static_rebuild ? 8 : 6) > MAX_UPDATE_SHADOWS) {
					return true;
				}
				real_t z_near = MIN(0.025f, radius);
				Projection cm;
				cm.set_perspective(90, 1, z_near, radius);
				const int base_shadow = max_shadows_used;
				max_shadows_used += 6;
				for (int i = 0; i < 6; i++) {
					RSG::light_storage->light_instance_set_shadow_transform(light->instance, cm, OmniShadowFaceClassifier::face_transform(light_transform, i), radius, 0, i, 0);
					render_shadow_data[base_shadow + i].light = light->instance;
					render_shadow_data[base_shadow + i].pass = i;
					render_shadow_data[base_shadow + i].static_cache_rebuild = static_rebuild;
				}
				RENDER_TIMESTAMP("Cull OmniLight3D Shadow Cube");
				instance_shadow_cull_result.clear();
				const AABB light_aabb = OmniShadowFaceClassifier::world_bounds(light_transform, radius);
				struct CullAABB {
					PagedArray<Instance *> *result;
					_FORCE_INLINE_ bool operator()(void *p_data) {
						result->push_back((Instance *)p_data);
						return false;
					}
				};
				CullAABB cull_aabb{ &instance_shadow_cull_result };
				p_scenario->indexers[Scenario::INDEXER_GEOMETRY].aabb_query(light_aabb, cull_aabb);
				if (!static_rebuild && !light->is_shadow_update_full()) {
					light_culler->cull_regular_light(instance_shadow_cull_result);
				}
				const OmniShadowFaceClassifier face_classifier(light_transform, z_near, radius);
				for (uint32_t j = 0; j < instance_shadow_cull_result.size(); j++) {
					const Instance *instance = instance_shadow_cull_result[j];
					if (!instance->visible || !((1u << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
						continue;
					}
					const InstanceGeometryData *geom = static_cast<const InstanceGeometryData *>(instance->base_data);
					if (!InstanceData::casts_raster_shadow(geom->can_cast_shadows, instance->no_raster_shadow) || !(caster_mask & instance->layer_mask) || (instance->base_type == RSE::INSTANCE_PARTICLES && is_particle_inactive(instance->base))) {
						continue;
					}
					const uint32_t face_mask = face_classifier.classify(instance->transformed_aabb);
					if (face_mask == 0) {
						continue;
					}
					const bool is_dyn = is_positional_dynamic_shadow_caster<Instance, InstanceData, InstanceGeometryData>(instance);
					animated_material_found |= geom->material_is_animated;
					if (static_rebuild && is_dyn) {
						continue;
					}
					check_mesh_update(instance);
					for (int face = 0; face < 6; face++) {
						if (face_mask & (1u << face)) {
							if (static_rebuild) {
								render_shadow_data[base_shadow + face].static_instances.push_back(geom->geometry_instance);
							} else {
								render_shadow_data[base_shadow + face].instances.push_back(geom->geometry_instance);
							}
						}
					}
				}
				if (static_rebuild) {
					RSG::light_storage->shadow_atlas_set_light_static_version(p_shadow_atlas, light->instance, light->static_shadow_version);
				}
			}

			if (!want_cube || static_hit || static_rebuild) {
				if (max_shadows_used + 2 > MAX_UPDATE_SHADOWS) {
					return true;
				}
				const bool dp_static_rebuild = !want_cube && static_rebuild;
				const bool dp_static_hit = want_cube || static_hit;
				for (int i = 0; i < 2; i++) {
					RENDER_TIMESTAMP("Cull OmniLight3D Shadow Paraboloid, Half " + itos(i));
					real_t z = i == 0 ? -1 : 1;
					Vector<Plane> planes;
					planes.resize(6);
					planes.write[0] = light_transform.xform(Plane(Vector3(0, 0, z), radius));
					planes.write[1] = light_transform.xform(Plane(Vector3(1, 0, z).normalized(), radius));
					planes.write[2] = light_transform.xform(Plane(Vector3(-1, 0, z).normalized(), radius));
					planes.write[3] = light_transform.xform(Plane(Vector3(0, 1, z).normalized(), radius));
					planes.write[4] = light_transform.xform(Plane(Vector3(0, -1, z).normalized(), radius));
					planes.write[5] = light_transform.xform(Plane(Vector3(0, 0, -z), 0));
					instance_shadow_cull_result.clear();
					Vector<Vector3> points = Geometry3D::compute_convex_mesh_points(&planes[0], planes.size());
					p_scenario->indexers[Scenario::INDEXER_GEOMETRY].convex_query(planes.ptr(), planes.size(), points.ptr(), points.size(), cull_convex);
					RendererSceneRender::RenderShadowData &shadow_data = render_shadow_data[max_shadows_used++];
					if (dp_static_rebuild) {
						animated_material_found |= collect_positional_shadow_casters<Instance, InstanceData, InstanceGeometryData>(instance_shadow_cull_result, caster_mask, PositionalShadowCollectPolicy{ false, false, true, false }, shadow_data, is_particle_inactive, check_mesh_update);
					}
					if (!light->is_shadow_update_full()) {
						light_culler->cull_regular_light(instance_shadow_cull_result);
					}
					animated_material_found |= collect_positional_shadow_casters<Instance, InstanceData, InstanceGeometryData>(instance_shadow_cull_result, caster_mask, PositionalShadowCollectPolicy{ dp_static_hit, false, false, want_cube || dp_static_rebuild }, shadow_data, is_particle_inactive, check_mesh_update);
					RSG::light_storage->light_instance_set_shadow_transform(light->instance, Projection(), light_transform, radius, 0, i, 0);
					shadow_data.light = light->instance;
					shadow_data.pass = i;
					shadow_data.static_cache_hit = dp_static_hit;
					shadow_data.static_cache_rebuild = dp_static_rebuild;
					shadow_data.force_dual_paraboloid = want_cube;
				}
				if (dp_static_rebuild) {
					RSG::light_storage->shadow_atlas_set_light_static_version(p_shadow_atlas, light->instance, light->static_shadow_version);
				}
			}
			if (any_mesh_checked) {
				RSG::mesh_storage->update_mesh_instances();
			}

		} break;
		case RSE::LIGHT_SPOT: {
			RENDER_TIMESTAMP("Cull SpotLight3D Shadow");

			if (max_shadows_used + 1 > MAX_UPDATE_SHADOWS) {
				return true;
			}

			real_t radius = RSG::light_storage->light_get_param(p_instance->base, RSE::LIGHT_PARAM_RANGE);
			real_t angle = RSG::light_storage->light_get_param(p_instance->base, RSE::LIGHT_PARAM_SPOT_ANGLE);
			real_t z_near = MIN(0.025f, radius);

			Projection cm;
			cm.set_perspective(angle * 2.0, 1.0, z_near, radius);

			Vector<Plane> planes = cm.get_projection_planes(light_transform);

			instance_shadow_cull_result.clear();

			Vector<Vector3> points = Geometry3D::compute_convex_mesh_points(&planes[0], planes.size());

			struct CullConvex {
				PagedArray<Instance *> *result;
				_FORCE_INLINE_ bool operator()(void *p_data) {
					result->push_back((Instance *)p_data);
					return false;
				}
			};
			CullConvex cull_convex{ &instance_shadow_cull_result };

			p_scenario->indexers[Scenario::INDEXER_GEOMETRY].convex_query(planes.ptr(), planes.size(), points.ptr(), points.size(), cull_convex);

			RendererSceneRender::RenderShadowData &shadow_data = render_shadow_data[max_shadows_used++];
			const uint32_t caster_mask = p_visible_layers & RSG::light_storage->light_get_shadow_caster_mask(p_instance->base);
			bool any_mesh_checked = false;
			bool static_hit = false;
			bool static_rebuild = false;
			if (scene_render->directional_shadow_static_cache_supported()) {
				query_positional_static_shadow_state(RSG::light_storage, p_shadow_atlas, light->instance, light->static_shadow_version, static_hit, static_rebuild);
			}
			auto is_particle_inactive = [](RID p_base) { return RSG::particles_storage->particles_is_inactive(p_base); };
			auto check_mesh_update = [&](const Instance *p_inst) {
				if (p_inst->mesh_instance.is_valid()) {
					RSG::mesh_storage->mesh_instance_check_for_update(p_inst->mesh_instance);
					any_mesh_checked = true;
				}
			};
			if (static_rebuild) {
				animated_material_found |= collect_positional_shadow_casters<Instance, InstanceData, InstanceGeometryData>(instance_shadow_cull_result, caster_mask, PositionalShadowCollectPolicy{ false, false, true, false }, shadow_data, is_particle_inactive, check_mesh_update);
			}
			if (!light->is_shadow_update_full()) {
				light_culler->cull_regular_light(instance_shadow_cull_result);
			}
			animated_material_found |= collect_positional_shadow_casters<Instance, InstanceData, InstanceGeometryData>(instance_shadow_cull_result, caster_mask, PositionalShadowCollectPolicy{ static_hit, false, false, static_rebuild }, shadow_data, is_particle_inactive, check_mesh_update);
			if (any_mesh_checked) {
				RSG::mesh_storage->update_mesh_instances();
			}

			RSG::light_storage->light_instance_set_shadow_transform(light->instance, cm, light_transform, radius, 0, 0, 0);
			shadow_data.light = light->instance;
			shadow_data.pass = 0;
			shadow_data.static_cache_hit = static_hit;
			shadow_data.static_cache_rebuild = static_rebuild;
			if (static_rebuild) {
				RSG::light_storage->shadow_atlas_set_light_static_version(p_shadow_atlas, light->instance, light->static_shadow_version);
			}

		} break;
		case RSE::LIGHT_AREA: {
			if (max_shadows_used + 1 > MAX_UPDATE_SHADOWS) {
				return true;
			}
			RENDER_TIMESTAMP("Cull AreaLight3D Shadow Paraboloid");

			real_t radius = RSG::light_storage->light_get_param(p_instance->base, RSE::LIGHT_PARAM_RANGE);
			Vector2 half_size = RSG::light_storage->light_area_get_size(p_instance->base) / 2.0;

			real_t z = -1;
			Vector<Plane> planes;
			planes.resize(6);
			planes.write[0] = light_transform.xform(Plane(Vector3(0, 0, z), radius));
			planes.write[1] = light_transform.xform(Plane(Vector3(1, 0, 0).normalized(), radius + half_size.x));
			planes.write[2] = light_transform.xform(Plane(Vector3(-1, 0, 0).normalized(), radius + half_size.x));
			planes.write[3] = light_transform.xform(Plane(Vector3(0, 1, 0).normalized(), radius + half_size.y));
			planes.write[4] = light_transform.xform(Plane(Vector3(0, -1, 0).normalized(), radius + half_size.y));
			planes.write[5] = light_transform.xform(Plane(Vector3(0, 0, -z), 0));

			instance_shadow_cull_result.clear();

			Vector<Vector3> points = Geometry3D::compute_convex_mesh_points(&planes[0], planes.size());

			struct CullConvex {
				PagedArray<Instance *> *result;
				_FORCE_INLINE_ bool operator()(void *p_data) {
					Instance *p_instance = (Instance *)p_data;
					result->push_back(p_instance);
					return false;
				}
			};

			CullConvex cull_convex;
			cull_convex.result = &instance_shadow_cull_result;

			p_scenario->indexers[Scenario::INDEXER_GEOMETRY].convex_query(planes.ptr(), planes.size(), points.ptr(), points.size(), cull_convex);

			RendererSceneRender::RenderShadowData &shadow_data = render_shadow_data[max_shadows_used++];
			const uint32_t caster_mask = p_visible_layers & RSG::light_storage->light_get_shadow_caster_mask(p_instance->base);
			bool any_mesh_checked = false;
			bool static_hit = false;
			bool static_rebuild = false;
			if (scene_render->directional_shadow_static_cache_supported() && GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/positional_shadow/keep_still_area_light_shadows")) {
				query_positional_static_shadow_state(RSG::light_storage, p_shadow_atlas, light->instance, light->static_shadow_version, static_hit, static_rebuild);
			}
			auto is_particle_inactive = [](RID p_base) { return RSG::particles_storage->particles_is_inactive(p_base); };
			auto check_mesh_update = [&](const Instance *p_inst) {
				if (p_inst->mesh_instance.is_valid()) {
					RSG::mesh_storage->mesh_instance_check_for_update(p_inst->mesh_instance);
					any_mesh_checked = true;
				}
			};
			if (static_rebuild) {
				animated_material_found |= collect_positional_shadow_casters<Instance, InstanceData, InstanceGeometryData>(instance_shadow_cull_result, caster_mask, PositionalShadowCollectPolicy{ false, false, true, false, light->cull_mask }, shadow_data, is_particle_inactive, check_mesh_update);
			}
			if (!light->is_shadow_update_full()) {
				light_culler->cull_regular_light(instance_shadow_cull_result);
			}
			animated_material_found |= collect_positional_shadow_casters<Instance, InstanceData, InstanceGeometryData>(instance_shadow_cull_result, caster_mask, PositionalShadowCollectPolicy{ static_hit, false, false, static_rebuild, light->cull_mask }, shadow_data, is_particle_inactive, check_mesh_update);
			if (any_mesh_checked) {
				RSG::mesh_storage->update_mesh_instances();
			}

			RSG::light_storage->light_instance_set_shadow_transform(light->instance, Projection(), light_transform, radius, 0, 0, 0);
			shadow_data.light = light->instance;
			shadow_data.pass = 0;
			shadow_data.static_cache_hit = static_hit;
			shadow_data.static_cache_rebuild = static_rebuild;
			if (static_rebuild) {
				RSG::light_storage->shadow_atlas_set_light_static_version(p_shadow_atlas, light->instance, light->static_shadow_version);
			}
		}
	}

	return animated_material_found;
}

void RendererSceneCull::render_camera(const Ref<RenderSceneBuffers> &p_render_buffers, RID p_camera, RID p_scenario, RID p_viewport, Size2 p_viewport_size, uint32_t p_jitter_phase_count, float p_screen_mesh_lod_threshold, RID p_shadow_atlas, float p_window_output_max_value, RenderingServerTypes::RenderInfo *r_render_info) {
#ifndef _3D_DISABLED

	Camera *camera = camera_owner.get_or_null(p_camera);
	ERR_FAIL_NULL(camera);

	Vector2 jitter;
	float taa_frame_count = 0.0f;
	if (p_jitter_phase_count > 0) {
		uint32_t current_jitter_count = camera_jitter_array.size();
		if (p_jitter_phase_count != current_jitter_count) {
			// Resize the jitter array and fill it with the pre-computed Halton sequence.
			camera_jitter_array.resize(p_jitter_phase_count);

			for (uint32_t i = current_jitter_count; i < p_jitter_phase_count; i++) {
				camera_jitter_array[i].x = get_halton_value(i, 2);
				camera_jitter_array[i].y = get_halton_value(i, 3);
			}
		}

		jitter = camera_jitter_array[RSG::rasterizer->get_frame_number() % p_jitter_phase_count] / p_viewport_size;
		taa_frame_count = float(RSG::rasterizer->get_frame_number() % (GLOBAL_GET_CACHED(bool, "rendering/anti_aliasing/quality/taa_long_noise") ? 1024 : p_jitter_phase_count));
	}

	RendererSceneRender::CameraData camera_data;

	// Setup Camera(s)
	// Normal camera
	Transform3D transform = camera->transform;
	bool vaspect = camera->vaspect;
	const bool is_orthogonal = _camera_update_projections(camera, p_viewport_size);
	view_pixels = uint32_t(p_viewport_size.width * p_viewport_size.height);

	if (camera->projections.size() == 1) {
		camera_data.set_camera(transform * camera->offsets[0], camera->projections[0], is_orthogonal, vaspect, jitter, taa_frame_count, camera->visible_layers);
	} else if (camera->projections.size() == 2) {
		camera_data.set_multiview_camera(transform, camera->offsets, camera->projections, is_orthogonal, vaspect, camera->visible_layers);
	} else {
		ERR_FAIL_MSG("Unsupported camera setup.");
	}

	if (GLOBAL_GET_CACHED(bool, "rendering/visibility/zoom_aware_ranges")) {
		camera_data.visibility_range_scale = zoom_visibility_range_scale(camera_data.main_projection, camera_data.is_orthogonal, GLOBAL_GET_CACHED(float, "rendering/visibility/zoom_reference_fov"), GLOBAL_GET_CACHED(float, "rendering/visibility/zoom_max_scale"));
	}

	RID environment = _render_get_environment(p_camera, p_scenario);
	RID compositor = _render_get_compositor(p_camera, p_scenario);

	static const uint64_t garden_vp_stall_usec = []() -> uint64_t {
		String env = OS::get_singleton() ? OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS") : String();
		return env.to_float() > 0.0 ? MIN(4000, uint64_t(env.to_float() * 1000.0)) : 0;
	}();
	const uint64_t gvp_t0 = unlikely(garden_vp_stall_usec > 0) ? OS::get_singleton()->get_ticks_usec() : 0;
	RENDER_TIMESTAMP("Update Occlusion Buffer")

	RendererSceneOcclusionCull::get_singleton()->buffer_update(p_viewport, camera_data.main_transform, camera_data.main_projection, camera_data.is_orthogonal);
	const uint64_t gvp_t1 = unlikely(garden_vp_stall_usec > 0) ? OS::get_singleton()->get_ticks_usec() : 0;

	_render_scene(&camera_data, p_render_buffers, environment, camera->attributes, compositor, camera->visible_layers, p_scenario, p_viewport, p_shadow_atlas, RID(), -1, p_screen_mesh_lod_threshold, p_window_output_max_value, debug_draw_mode != RSE::VIEWPORT_DEBUG_DRAW_UNSHADED, r_render_info);
	if (unlikely(garden_vp_stall_usec > 0)) {
		const uint64_t gvp_t2 = OS::get_singleton()->get_ticks_usec();
		if ((gvp_t2 - gvp_t0) >= garden_vp_stall_usec) {
			print_line(vformat("[GARDEN_VP_STALL] total=%.2fms occ=%.2fms render_scene=%.2fms",
					(double)(gvp_t2 - gvp_t0) * 0.001,
					(double)(gvp_t1 - gvp_t0) * 0.001,
					(double)(gvp_t2 - gvp_t1) * 0.001));
		}
	}
#endif
}

bool RendererSceneCull::_camera_update_projections(Camera *camera, Size2 p_viewport_size) {
	bool is_orthogonal = false;

	switch (camera->type) {
		case Camera::ORTHOGONAL: {
			Projection projection;
			projection.set_orthogonal(
					camera->size,
					p_viewport_size.width / (float)p_viewport_size.height,
					camera->znear,
					camera->zfar,
					camera->vaspect);
			is_orthogonal = true;

			camera->offsets.resize(1);
			camera->offsets[0] = Transform3D();
			camera->projections.resize(1);
			camera->projections[0] = projection;
		} break;
		case Camera::PERSPECTIVE: {
			Projection projection;
			projection.set_perspective(
					camera->fov,
					p_viewport_size.width / (float)p_viewport_size.height,
					camera->znear,
					camera->zfar,
					camera->vaspect);

			camera->offsets.resize(1);
			camera->offsets[0] = Transform3D();
			camera->projections.resize(1);
			camera->projections[0] = projection;
		} break;
		case Camera::FRUSTUM: {
			Projection projection;
			projection.set_frustum(
					camera->size,
					p_viewport_size.width / (float)p_viewport_size.height,
					camera->offset,
					camera->znear,
					camera->zfar,
					camera->vaspect);

			camera->offsets.resize(1);
			camera->offsets[0] = Transform3D();
			camera->projections.resize(1);
			camera->projections[0] = projection;
		} break;
		case Camera::XR:
			break;
	}

	for (const Projection &projection : camera->projections) {
		is_orthogonal |= projection.is_orthogonal();
	}

	return is_orthogonal;
}

void RendererSceneCull::prepare_occlusion(RID p_camera, RID p_viewport, Size2 p_viewport_size) {
	Camera *camera = camera_owner.get_or_null(p_camera);
	if (camera == nullptr || camera->type == Camera::XR) {
		return;
	}
	const bool is_orthogonal = _camera_update_projections(camera, p_viewport_size);
	RendererSceneOcclusionCull::get_singleton()->buffer_prepare(p_viewport, camera->transform * camera->offsets[0], camera->projections[0], is_orthogonal);
}

float RendererSceneCull::zoom_visibility_range_scale(const Projection &p_projection, bool p_orthogonal, float p_reference_fov, float p_max_scale) {
	const real_t cot_half_fov = p_projection.columns[1][1];
	if (p_orthogonal || cot_half_fov <= 0.0) {
		return 1.0f;
	}
	const float reference_tan = Math::tan(Math::deg_to_rad(CLAMP(p_reference_fov, 1.0f, 179.0f)) * 0.5f);
	return CLAMP(1.0f / (float(cot_half_fov) * reference_tan), 1.0f / MAX(p_max_scale, 1.0f), 1.0f);
}

void RendererSceneCull::_visibility_cull_threaded(uint32_t p_thread, VisibilityCullData *cull_data) {
	uint32_t total_threads = WorkerThreadPool::get_singleton()->get_thread_count();
	uint32_t bin_from = p_thread * cull_data->cull_count / total_threads;
	uint32_t bin_to = (p_thread + 1 == total_threads) ? cull_data->cull_count : ((p_thread + 1) * cull_data->cull_count / total_threads);

	_visibility_cull(*cull_data, cull_data->cull_offset + bin_from, cull_data->cull_offset + bin_to);
}

void RendererSceneCull::_visibility_cull(const VisibilityCullData &cull_data, uint64_t p_from, uint64_t p_to) {
	Scenario *scenario = cull_data.scenario;
	for (unsigned int i = p_from; i < p_to; i++) {
		InstanceVisibilityData &vd = scenario->instance_visibility[i];
		InstanceData &idata = scenario->instance_data[vd.array_index];

		if (idata.parent_array_index >= 0) {
			uint32_t parent_flags = scenario->instance_data[idata.parent_array_index].flags;

			if ((parent_flags & InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN) || !(parent_flags & (InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN_CLOSE_RANGE | InstanceData::FLAG_VISIBILITY_DEPENDENCY_FADE_CHILDREN))) {
				idata.flags |= InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN;
				idata.flags &= ~InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN_CLOSE_RANGE;
				idata.flags &= ~InstanceData::FLAG_VISIBILITY_DEPENDENCY_FADE_CHILDREN;
				continue;
			}
		}

		int range_check = _visibility_range_check<true>(vd, cull_data.camera_position, cull_data.viewport_mask, cull_data.visibility_range_scale);

		if (range_check == -1) {
			idata.flags |= InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN;
			idata.flags &= ~InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN_CLOSE_RANGE;
			idata.flags &= ~InstanceData::FLAG_VISIBILITY_DEPENDENCY_FADE_CHILDREN;
		} else if (range_check == 1) {
			idata.flags &= ~InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN;
			idata.flags |= InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN_CLOSE_RANGE;
			idata.flags &= ~InstanceData::FLAG_VISIBILITY_DEPENDENCY_FADE_CHILDREN;
		} else {
			idata.flags &= ~InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN;
			idata.flags &= ~InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN_CLOSE_RANGE;
			if (range_check == 2) {
				idata.flags |= InstanceData::FLAG_VISIBILITY_DEPENDENCY_FADE_CHILDREN;
			} else {
				idata.flags &= ~InstanceData::FLAG_VISIBILITY_DEPENDENCY_FADE_CHILDREN;
			}
		}
	}
}

template <bool p_fade_check>
int RendererSceneCull::_visibility_range_check(InstanceVisibilityData &r_vis_data, const Vector3 &p_camera_pos, uint64_t p_viewport_mask, float p_distance_scale) {
	float dist = r_vis_data.bounds.distance_to(p_camera_pos) * p_distance_scale;
	const RSE::VisibilityRangeFadeMode &fade_mode = r_vis_data.fade_mode;

	float begin_offset = -r_vis_data.range_begin_margin;
	float end_offset = r_vis_data.range_end_margin;

	if (fade_mode == RSE::VISIBILITY_RANGE_FADE_DISABLED && !(p_viewport_mask & r_vis_data.viewport_state)) {
		begin_offset = -begin_offset;
		end_offset = -end_offset;
	}

	if (r_vis_data.range_end > 0.0f && dist > r_vis_data.range_end + end_offset) {
		r_vis_data.viewport_state &= ~p_viewport_mask;
		return -1;
	} else if (r_vis_data.range_begin > 0.0f && dist < r_vis_data.range_begin + begin_offset) {
		r_vis_data.viewport_state &= ~p_viewport_mask;
		return 1;
	} else {
		r_vis_data.viewport_state |= p_viewport_mask;
		if (p_fade_check) {
			if (fade_mode != RSE::VISIBILITY_RANGE_FADE_DISABLED) {
				r_vis_data.children_fade_alpha = 1.0f;
				if (r_vis_data.range_end > 0.0f && dist > r_vis_data.range_end - end_offset) {
					if (fade_mode == RSE::VISIBILITY_RANGE_FADE_DEPENDENCIES) {
						r_vis_data.children_fade_alpha = MIN(1.0f, (dist - (r_vis_data.range_end - end_offset)) / (2.0f * r_vis_data.range_end_margin));
					}
					return 2;
				} else if (r_vis_data.range_begin > 0.0f && dist < r_vis_data.range_begin - begin_offset) {
					if (fade_mode == RSE::VISIBILITY_RANGE_FADE_DEPENDENCIES) {
						r_vis_data.children_fade_alpha = MIN(1.0f, 1.0 - (dist - (r_vis_data.range_begin + begin_offset)) / (2.0f * r_vis_data.range_begin_margin));
					}
					return 2;
				}
			}
		}
		return 0;
	}
}

float RendererSceneCull::_change_fade_seconds_passed(uint64_t p_frame) {
	if (change_fade_time_frame != p_frame) {
		const uint64_t now = OS::get_singleton()->get_ticks_usec();
		change_fade_time_step = MIN(float(double(now - change_fade_time_usec) * 0.000001), 0.05f);
		change_fade_time_usec = now;
		change_fade_time_frame = p_frame;
	}
	return change_fade_time_step;
}

bool RendererSceneCull::_visibility_change_fade(InstanceVisibilityData &r_vis_data, bool p_has_parent, bool p_in_range, const CullData &p_cull_data, uint64_t p_frame) {
	const float step = p_cull_data.change_fade_step;
	if (likely(step <= 0.0f) || p_has_parent || r_vis_data.fade_mode != RSE::VISIBILITY_RANGE_FADE_DISABLED) {
		return p_in_range;
	}
	if (r_vis_data.change_frame != p_frame) {
		const bool seen_last_frame = r_vis_data.change_frame + 1 == p_frame;
		r_vis_data.change_frame = p_frame;
		if (!seen_last_frame) {
			r_vis_data.change_alpha = p_in_range ? 1.0f : 0.0f;
			r_vis_data.change_hold = p_in_range ? 1.0f : 0.0f;
		} else if (p_in_range) {
			r_vis_data.change_alpha = MIN(1.0f, r_vis_data.change_alpha + step);
			r_vis_data.change_hold = 1.0f;
		} else if (r_vis_data.change_hold > 0.0f) {
			r_vis_data.change_hold -= step;
		} else {
			r_vis_data.change_alpha = MAX(0.0f, r_vis_data.change_alpha - step);
		}
	}
	return r_vis_data.change_alpha > 0.0f;
}

bool RendererSceneCull::_visibility_parent_check(const CullData &p_cull_data, const InstanceData &p_instance_data) {
	if (p_instance_data.parent_array_index == -1) {
		return true;
	}
	const uint32_t &parent_flags = p_cull_data.scenario->instance_data[p_instance_data.parent_array_index].flags;
	return ((parent_flags & InstanceData::FLAG_VISIBILITY_DEPENDENCY_NEEDS_CHECK) == InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN_CLOSE_RANGE) || (parent_flags & InstanceData::FLAG_VISIBILITY_DEPENDENCY_FADE_CHILDREN);
}

void RendererSceneCull::_finish_cull_group(WorkerThreadPool::GroupID p_group) const {
	if (cull_caller_helps) {
		WorkerThreadPool::get_singleton()->help_and_wait_for_group_task_completion(p_group);
	} else {
		WorkerThreadPool::get_singleton()->wait_for_group_task_completion(p_group);
	}
}

void RendererSceneCull::_scene_cull_threaded(uint32_t p_thread, CullData *cull_data) {
	_scene_cull(*cull_data, scene_cull_result_threads[p_thread], cull_part_starts[p_thread], cull_part_starts[p_thread + 1]);
}

bool RendererSceneCull::_are_all_sun_shadows_kept(const Cull &p_cull) {
	const Cull::Shadow &shadow = p_cull.shadows[0];
	if (p_cull.shadow_count != 1 || shadow.cascade_count == 0) {
		return false;
	}
	for (uint32_t i = 0; i < shadow.cascade_count; i++) {
		if (!shadow.cascades[i].static_cache_hit || shadow.cascades[i].static_cache_append || shadow.cascades[i].static_cache_tiles.has_area()) {
			return false;
		}
	}
	return true;
}

uint64_t RendererSceneCull::_choose_objects_to_visit(CullData &r_cull_data, bool p_groups_first) {
	Scenario *scenario = r_cull_data.scenario;
	const Cull &state = *r_cull_data.cull;
	const uint64_t objects = scenario->instance_data.size();
	const Frustum *drawn_suns[RendererSceneRender::MAX_DIRECTIONAL_LIGHTS * RendererSceneRender::MAX_DIRECTIONAL_LIGHT_CASCADES * 2 + 1];
	uint32_t drawn_sun_count = 0;
	bool sun_is_redrawn = false;
	for (uint32_t i = 0; i < state.shadow_count; i++) {
		for (uint32_t j = 0; j < state.shadows[i].cascade_count; j++) {
			const Cull::Shadow::Cascade &cascade = state.shadows[i].cascades[j];
			sun_is_redrawn = sun_is_redrawn || cascade.static_cache_rebuild;
			if (cascade.static_cache_append || !cascade.static_cache_hit) {
				drawn_suns[drawn_sun_count++] = &cascade.frustum;
			}
			if (cascade.static_cache_tiles.has_area()) {
				drawn_suns[drawn_sun_count++] = &cascade.static_cache_tile_frustum;
			}
		}
	}
	const bool spread_draws = state.shadow_count > 0 && state.spread.draw_cascade >= 0;
	if (spread_draws) {
		drawn_suns[drawn_sun_count++] = &state.spread.cascade.frustum;
	}

	r_cull_data.kept_skip = KeptCullBlocks::SKIP_NONE;
	if ((p_groups_first || r_cull_data.skips_cluster_list) && !state.ray_scene_region.has_volume() && state.sdfgi.region_count == 0 && !(state.shadow_count > 0 && state.spread.adopt_cascade >= 0)) {
		r_cull_data.kept_skip = state.shadow_count == 0 || (_are_all_sun_shadows_kept(state) && !spread_draws) ? KeptCullBlocks::SKIP_SETTLED : KeptCullBlocks::SKIP_NEVER_CASTS;
	}
	if (p_groups_first) {
		scenario->kept_cull.tighten(objects, 64, [scenario](uint64_t p_index) { return scenario->instance_aabbs[p_index].bounds; });
	}
	const auto with_margin = [](const real_t p_bounds[6]) {
		const real_t margin = 1.0 / 16.0;
		const real_t bounds[6] = { p_bounds[0] - margin, p_bounds[1] - margin, p_bounds[2] - margin, p_bounds[3] + margin, p_bounds[4] + margin, p_bounds[5] + margin };
		return InstanceBounds(bounds);
	};
	const auto out_of_camera = [&](const real_t p_bounds[6]) {
		return p_groups_first && !with_margin(p_bounds).in_frustum(state.frustum);
	};
	const auto out_of_sun = [&](const real_t p_bounds[6]) {
		if (!p_groups_first || sun_is_redrawn) {
			return false;
		}
		const InstanceBounds bounds = with_margin(p_bounds);
		for (uint32_t i = 0; i < drawn_sun_count; i++) {
			if (bounds.in_frustum(*drawn_suns[i])) {
				return false;
			}
		}
		return true;
	};
	return scenario->kept_cull.choose(objects, r_cull_data.kept_skip, r_cull_data.skips_cluster_list, out_of_camera, out_of_sun);
}

void RendererSceneCull::_scene_cull(CullData &cull_data, InstanceCullResult &cull_result, uint64_t p_from, uint64_t p_to) {
	uint64_t frame_number = RSG::rasterizer->get_frame_number();
	float lightmap_probe_update_speed = RSG::light_storage->lightmap_get_probe_capture_update_speed() * RSG::rasterizer->get_frame_delta_time();

	uint32_t sdfgi_last_light_index = 0xFFFFFFFF;
	uint32_t sdfgi_last_light_cascade = 0xFFFFFFFF;

	RID instance_pair_buffer[MAX_INSTANCE_PAIRS];

	// Minimize allocations when picking the most relevant lights per mesh.
	// We need to track the score and current index of the best N lights.
	thread_local LocalVector<Pair<float, uint32_t>> omni_score_idx, spot_score_idx, area_score_idx;
	omni_score_idx.clear();
	spot_score_idx.clear();
	area_score_idx.clear();
	uint32_t max_lights_per_mesh = scene_render->get_max_lights_per_mesh();
	uint32_t max_lights_total = scene_render->get_max_lights_total();

	const bool has_occlusion = cull_data.occlusion_buffer != nullptr;
	const uint32_t last_depth_types = cull_data.last_depth_types;
	uint32_t last_depth_asked = 0;
	uint32_t last_depth_hidden = 0;
	const auto hidden_by_last_depth = [&](const InstanceData &p_data, const real_t p_bounds[6]) {
		const bool hidden = RendererSceneSeenDepth::shared.hides(p_bounds) && !(((1u << (p_data.flags & InstanceData::FLAG_BASE_TYPE_MASK)) & RSE::INSTANCE_GEOMETRY_MASK) != 0 && p_data.instance->base_data && static_cast<const InstanceGeometryData *>(p_data.instance->base_data)->material_ignores_depth);
		last_depth_asked++;
		last_depth_hidden += hidden;
		return hidden;
	};
	Transform3D inv_cam_transform;
	float z_near = 0.0f;
	bool is_orthogonal = false;
	if (has_occlusion) {
		inv_cam_transform = cull_data.cam_transform.inverse();
		z_near = cull_data.camera_matrix->get_z_near();
		is_orthogonal = cull_data.camera_matrix->is_orthogonal();
	}
	Scenario *const scenario = cull_data.scenario;
	Cull *const cull_state = cull_data.cull;
	const uint32_t visible_layers = cull_data.visible_layers;
	const uint32_t skipped_in_camera = cull_data.skips_cluster_list ? uint32_t(InstanceData::FLAG_IN_CLUSTER_LIST) : 0u;
	const bool has_ray_scene = cull_state->ray_scene_region.has_volume();
	const uint32_t shadow_count = cull_state->shadow_count;
	const uint32_t sdfgi_region_count = cull_state->sdfgi.region_count;
	bool static_shadow_cache_active = false;
	bool static_shadow_cache_any_hit = false;
	query_static_shadow_cache_state(cull_state, static_shadow_cache_active, static_shadow_cache_any_hit);
	const bool all_dir_cascades_cached = _are_all_sun_shadows_kept(*cull_state);

	const bool follow_range_ends = GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/directional_shadow/range_end_redraw_interval_ms") >= 0;
	uint8_t redrawn_cascades = 0;
	if (shadow_count > 0) {
		for (uint32_t k = 0; k < cull_state->shadows[0].cascade_count && k < 8; k++) {
			redrawn_cascades |= cull_state->shadows[0].cascades[k].static_cache_rebuild ? uint8_t(1u << k) : uint8_t(0);
		}
	}
	const uint8_t spread_adopt_bit = shadow_count > 0 && cull_state->spread.adopt_cascade >= 0 ? uint8_t(1u << cull_state->spread.adopt_cascade) : uint8_t(0);
	const uint32_t spread_adopt_id = cull_state->spread.adopt_id;
	const bool spread_draw = shadow_count > 0 && cull_state->spread.draw_cascade >= 0;
	const uint32_t spread_slice = cull_state->spread.slice;
	const uint32_t spread_slice_count = MAX(1u, cull_state->spread.slice_count);
	const uint64_t most_added_casters = cull_state->spread.most_casters;
	uint64_t most_settling = most_added_casters > 0 ? most_added_casters : UINT64_MAX;
	for (uint32_t k = 0; cull_state->spread.caches && k < cull_state->shadows[0].cascade_count; k++) {
		if (cull_state->spread.caches[k].casters_left || cull_state->shadows[0].cascades[k].static_cache_append) {
			most_settling = 0;
		}
	}

	KeptCullBlocks &kept_cull = scenario->kept_cull;
	const KeptCullBlocks::Skip kept_skip = cull_data.kept_skip;

	uint32_t geometry_dirty_flags = InstanceData::FLAG_GEOM_PROJECTOR_SOFTSHADOW_DIRTY | InstanceData::FLAG_GEOM_VOXEL_GI_DIRTY;
	if (geometry_instance_pair_mask & (1 << RSE::INSTANCE_LIGHT)) {
		geometry_dirty_flags |= InstanceData::FLAG_GEOM_LIGHTING_DIRTY;
	}
	if (geometry_instance_pair_mask & (1 << RSE::INSTANCE_REFLECTION_PROBE)) {
		geometry_dirty_flags |= InstanceData::FLAG_GEOM_REFLECTION_DIRTY;
	}
	if (geometry_instance_pair_mask & (1 << RSE::INSTANCE_DECAL)) {
		geometry_dirty_flags |= InstanceData::FLAG_GEOM_DECAL_DIRTY;
	}

	for (uint64_t i = kept_cull.next_chosen(p_from, p_to); i < p_to; i = kept_cull.next_chosen(i + 1, p_to)) {
		bool mesh_visible = false;

		InstanceData &idata = scenario->instance_data[i];
		if (unlikely(spread_adopt_bit != 0)) {
			uint8_t &cached_cascades = idata.static_shadow.cached_cascades;
			cached_cascades = idata.static_shadow.spread_id == spread_adopt_id ? uint8_t(cached_cascades | spread_adopt_bit) : uint8_t(cached_cascades & ~spread_adopt_bit);
		}
		if (unlikely(redrawn_cascades != 0) && (idata.visibility_index != -1 || idata.parent_array_index != -1)) {
			idata.static_shadow.cached_cascades &= uint8_t(~redrawn_cascades);
		}
		uint32_t visibility_flags = idata.flags & (InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN_CLOSE_RANGE | InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN | InstanceData::FLAG_VISIBILITY_DEPENDENCY_FADE_CHILDREN);
		int32_t visibility_check = -1;

#define HIDDEN_BY_VISIBILITY_CHECKS (visibility_flags == InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN_CLOSE_RANGE || visibility_flags == InstanceData::FLAG_VISIBILITY_DEPENDENCY_HIDDEN)
#define LAYER_CHECK (visible_layers & idata.layer_mask)
#define IN_FRUSTUM(f) (ibounds.in_frustum(f))
#define VIS_RANGE_CHECK ((idata.visibility_index == -1) || _visibility_change_fade(scenario->instance_visibility[idata.visibility_index], idata.parent_array_index != -1, _visibility_range_check<false>(scenario->instance_visibility[idata.visibility_index], cull_data.cam_transform.origin, cull_data.visibility_viewport_mask, cull_data.visibility_range_scale) == 0, cull_data, frame_number))
#define VIS_PARENT_CHECK (_visibility_parent_check(cull_data, idata))
#define VIS_CHECK (visibility_check < 0 ? (visibility_check = (visibility_flags != InstanceData::FLAG_VISIBILITY_DEPENDENCY_NEEDS_CHECK || (VIS_RANGE_CHECK && VIS_PARENT_CHECK))) : visibility_check)
#define OCCLUSION_CULLED (has_occlusion && (idata.flags & InstanceData::FLAG_IGNORE_OCCLUSION_CULLING) == 0 && cull_data.occlusion_buffer->is_occluded(ibounds.bounds, cull_data.cam_transform.origin, inv_cam_transform, *cull_data.camera_matrix, z_near, is_orthogonal, idata.occlusion_timeout))
#define HIDDEN_BY_LAST_DEPTH ((last_depth_types & (1u << (idata.flags & InstanceData::FLAG_BASE_TYPE_MASK))) != 0 && (idata.flags & InstanceData::FLAG_IGNORE_OCCLUSION_CULLING) == 0 && hidden_by_last_depth(idata, ibounds.bounds))

		if (!HIDDEN_BY_VISIBILITY_CHECKS) {
			const InstanceBounds &ibounds = scenario->instance_aabbs[i];
			if (has_ray_scene && !(idata.flags & InstanceData::FLAG_RAY_SCENE_EXCLUDE) && LAYER_CHECK) {
				uint32_t base_type = idata.flags & InstanceData::FLAG_BASE_TYPE_MASK;
				if (InstanceData::enters_ray_scene(idata.flags)) {
					if (ibounds.in_aabb(cull_state->ray_scene_region) && VIS_CHECK) {
						cull_result.ray_scene_geometry_instances.push_back(idata.instance_geometry);
					}
				} else if (base_type == RSE::INSTANCE_LIGHT) {
					if (ibounds.in_aabb(cull_state->ray_scene_light_region) && VIS_CHECK && RSG::light_storage->light_get_type(idata.base_rid) != RSE::LIGHT_DIRECTIONAL) {
						cull_result.ray_scene_lights.push_back(RID::from_uint64(idata.instance_data_rid));
					}
				}
			}

			if (!(idata.flags & skipped_in_camera) && InstanceData::draws_in_camera(idata.flags) && ((LAYER_CHECK && IN_FRUSTUM(cull_state->frustum) && VIS_CHECK && !OCCLUSION_CULLED && !HIDDEN_BY_LAST_DEPTH) || (idata.flags & InstanceData::FLAG_IGNORE_ALL_CULLING))) {
				uint32_t base_type = idata.flags & InstanceData::FLAG_BASE_TYPE_MASK;
				if (base_type == RSE::INSTANCE_LIGHT) {
					cull_result.lights.push_back(idata.instance);
					cull_result.light_instances.push_back(RID::from_uint64(idata.instance_data_rid));
					if (cull_data.shadow_atlas.is_valid() && RSG::light_storage->light_has_shadow(idata.base_rid)) {
						RSG::light_storage->light_instance_mark_visible(RID::from_uint64(idata.instance_data_rid)); //mark it visible for shadow allocation later
					}

				} else if (base_type == RSE::INSTANCE_REFLECTION_PROBE) {
					if (cull_data.render_reflection_probe != idata.instance) {
						//avoid entering The Matrix

						if ((idata.flags & InstanceData::FLAG_REFLECTION_PROBE_DIRTY) || RSG::light_storage->reflection_probe_instance_needs_redraw(RID::from_uint64(idata.instance_data_rid))) {
							InstanceReflectionProbeData *reflection_probe = static_cast<InstanceReflectionProbeData *>(idata.instance->base_data);
							cull_data.cull->lock.lock();
							if (!reflection_probe->update_list.in_list()) {
								reflection_probe->render_step = 0;
								reflection_probe_render_list.add_last(&reflection_probe->update_list);
								idata.flags &= ~InstanceData::FLAG_REFLECTION_PROBE_DIRTY;
							}
							cull_data.cull->lock.unlock();
						}

						if (RSG::light_storage->reflection_probe_instance_has_reflection(RID::from_uint64(idata.instance_data_rid))) {
							cull_result.reflections.push_back(RID::from_uint64(idata.instance_data_rid));
						}
					}
				} else if (base_type == RSE::INSTANCE_DECAL) {
					cull_result.decals.push_back(RID::from_uint64(idata.instance_data_rid));

				} else if (base_type == RSE::INSTANCE_VOXEL_GI) {
					InstanceVoxelGIData *voxel_gi = static_cast<InstanceVoxelGIData *>(idata.instance->base_data);
					cull_data.cull->lock.lock();
					if (!voxel_gi->update_element.in_list()) {
						voxel_gi_update_list.add(&voxel_gi->update_element);
					}
					cull_data.cull->lock.unlock();
					cull_result.voxel_gi_instances.push_back(RID::from_uint64(idata.instance_data_rid));

				} else if (base_type == RSE::INSTANCE_LIGHTMAP) {
					cull_result.lightmaps.push_back(RID::from_uint64(idata.instance_data_rid));
				} else if (base_type == RSE::INSTANCE_FOG_VOLUME) {
					cull_result.fog_volumes.push_back(RID::from_uint64(idata.instance_data_rid));
				} else if (base_type == RSE::INSTANCE_VISIBLITY_NOTIFIER) {
					InstanceVisibilityNotifierData *vnd = idata.visibility_notifier;
					if (!vnd->list_element.in_list()) {
						visible_notifier_list_lock.lock();
						visible_notifier_list.add(&vnd->list_element);
						visible_notifier_list_lock.unlock();
						vnd->just_visible = true;
					}
					vnd->visible_in_frame = frame_number;
				} else if (((1 << base_type) & RSE::INSTANCE_GEOMETRY_MASK) && !(idata.flags & InstanceData::FLAG_CAST_SHADOWS_ONLY)) {
					bool keep = true;

					if (idata.flags & InstanceData::FLAG_REDRAW_IF_VISIBLE) {
						RenderingServerDefault::redraw_request();
					}

					if (base_type == RSE::INSTANCE_MESH) {
						mesh_visible = true;
					} else if (base_type == RSE::INSTANCE_PARTICLES) {
						//particles visible? process them
						if (RSG::particles_storage->particles_is_inactive(idata.base_rid)) {
							//but if nothing is going on, don't do it.
							keep = false;
						} else {
							cull_data.cull->lock.lock();
							RSG::particles_storage->particles_request_process(idata.base_rid);
							visible_particles.push_back(idata.base_rid);
							cull_data.cull->lock.unlock();
							//particles visible? request redraw
							RenderingServerDefault::redraw_request();
						}
					}

					if (idata.parent_array_index != -1) {
						float fade = 1.0f;
						const uint32_t &parent_flags = cull_data.scenario->instance_data[idata.parent_array_index].flags;
						if (parent_flags & InstanceData::FLAG_VISIBILITY_DEPENDENCY_FADE_CHILDREN) {
							const int32_t &parent_idx = cull_data.scenario->instance_data[idata.parent_array_index].visibility_index;
							fade = cull_data.scenario->instance_visibility[parent_idx].children_fade_alpha;
						}
						idata.instance_geometry->set_parent_fade_alpha(fade);
					}
					if (unlikely(change_fade_used)) {
						float change_fade = 1.0f;
						if (cull_data.change_fade_step > 0.0f && idata.visibility_index != -1 && !(idata.flags & InstanceData::FLAG_IGNORE_ALL_CULLING)) {
							const InstanceVisibilityData &vis_data = scenario->instance_visibility[idata.visibility_index];
							if (vis_data.change_frame == frame_number && vis_data.change_alpha < 1.0f) {
								change_fade = Math::smoothstep(0.0f, 1.0f, vis_data.change_alpha);
							}
						}
						idata.instance_geometry->set_change_fade_alpha(change_fade);
					}

					if (unlikely(idata.flags & geometry_dirty_flags)) {
						if (geometry_instance_pair_mask & (1 << RSE::INSTANCE_LIGHT) && (idata.flags & InstanceData::FLAG_GEOM_LIGHTING_DIRTY)) {
							InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(idata.instance->base_data);
							ERR_FAIL_NULL(geom->geometry_instance);
							// Clear any existing light instances for this mesh and find the max count per-mesh, and total (per-scene).
							geom->geometry_instance->clear_light_instances();
							if ((max_lights_per_mesh > 0) && (max_lights_total > 0)) {
								// For the top N lights, track the score and the index into the internal light storage array.
								uint32_t total_omni_count = 0, total_spot_count = 0, total_area_count = 0;
								bool omni_needs_heap = true, spot_needs_heap = true, area_needs_heap = true;
								uint32_t omni_count = 0, spot_count = 0, area_count = 0;
								omni_score_idx.clear();
								spot_score_idx.clear();
								area_score_idx.clear();
								SortArray<Pair<float, uint32_t>> heapify; // SortArray has heap functions, but no local storage.
								// Iterate over the lights (possibly > max_renderable_lights), keeping the closest to the mesh center.
								Vector3 mesh_center = idata.instance->transformed_aabb.get_center();
								for (const Instance *E : geom->lights) {
									RSE::LightType light_type = RSG::light_storage->light_get_type(E->base);
									if (((RSE::LIGHT_OMNI == light_type) && (total_omni_count++ < max_lights_total)) ||
											((RSE::LIGHT_SPOT == light_type) && (total_spot_count++ < max_lights_total)) ||
											((RSE::LIGHT_AREA == light_type) && (total_area_count++ < max_lights_total))) {
										// Perform culling.
										if (!(RSG::light_storage->light_get_cull_mask(E->base) & idata.layer_mask)) {
											continue;
										}
										if ((RSG::light_storage->light_get_bake_mode(E->base) == RSE::LIGHT_BAKE_STATIC) && idata.instance->lightmap) {
											continue;
										}

										InstanceLightData *light = static_cast<InstanceLightData *>(E->base_data);
										// Large scores are worse, so linear with distance, inverse with energy and range.
										Vector3 light_center = E->transformed_aabb.get_center();
										float light_range_energy =
												RSG::light_storage->light_get_param(E->base, RSE::LightParam::LIGHT_PARAM_RANGE) *
												RSG::light_storage->light_get_param(E->base, RSE::LightParam::LIGHT_PARAM_ENERGY);
										float light_inst_score = mesh_center.distance_to(light_center) / MAX(0.01f, light_range_energy);
										// Of the N lights (on a per-light-type basis, Omni or Spot) keep only the M "best" lights.
										// If N <= M, we can simply store the lights, but once we exceed M, we need check each new
										// light and see if it's score is better than the worst light stored to date.  If the new
										// light is better, we can replace the current worst light with the new one.  In order to
										// efficiently track our currently worst light we use a "max heap".  This loosely orders
										// the elements in an array as a binary-tree structure, and has the properties that finding
										// the worst score element is O(1) (it will always be stored in element [0]), and removing
										// the old max and inserting a new value is O(log M).
#define VERIFY_RELEVANT_LIGHT_HEAP 0
#if VERIFY_RELEVANT_LIGHT_HEAP
										WARN_PRINT_ONCE("VERIFY_RELEVANT_LIGHT_HEAP is True");
#endif
										switch (light_type) {
											case RSE::LIGHT_OMNI: {
												if (omni_count < max_lights_per_mesh) {
													// We have room to just add it, and track the score and where it goes.
													omni_score_idx.push_back(Pair(light_inst_score, omni_count));
													geom->geometry_instance->pair_light_instance(light->instance, light_type, omni_count++);
												} else {
													if (omni_needs_heap) {
														// We need to make this a heap one time.
														heapify.make_heap(0, omni_count, &omni_score_idx[0]);
														omni_needs_heap = false;
													}
													if (light_inst_score < omni_score_idx[0].first) {
#if VERIFY_RELEVANT_LIGHT_HEAP
														// The [0] element should have the max score.
														for (uint32_t vi = 1; vi < max_lights_per_mesh; ++vi) {
															if (omni_score_idx[vi].first > omni_score_idx[0].first) {
																ERR_PRINT_ONCE("Relevant Omni Light Heap Error");
															}
														}
#endif
														uint32_t replace_index = omni_score_idx[0].second;
														geom->geometry_instance->pair_light_instance(light->instance, light_type, replace_index);
														heapify.adjust_heap(0, 0, omni_count, Pair(light_inst_score, replace_index), &omni_score_idx[0]);
													}
												}
											} break;
											case RSE::LIGHT_SPOT: {
												if (spot_count < max_lights_per_mesh) {
													// We have room to just add it, and track the score and where it goes.
													spot_score_idx.push_back(Pair(light_inst_score, spot_count));
													geom->geometry_instance->pair_light_instance(light->instance, light_type, spot_count++);
												} else {
													if (spot_needs_heap) {
														// We need to make this a heap one time.
														heapify.make_heap(0, spot_count, &spot_score_idx[0]);
														spot_needs_heap = false;
													}
													if (light_inst_score < spot_score_idx[0].first) {
#if VERIFY_RELEVANT_LIGHT_HEAP
														// The [0] element should have the max score.
														for (uint32_t vi = 1; vi < max_lights_per_mesh; ++vi) {
															if (spot_score_idx[vi].first > spot_score_idx[0].first) {
																ERR_PRINT_ONCE("Relevant Spot Light Heap Error");
															}
														}
#endif
														uint32_t replace_index = spot_score_idx[0].second;
														geom->geometry_instance->pair_light_instance(light->instance, light_type, replace_index);
														heapify.adjust_heap(0, 0, spot_count, Pair(light_inst_score, replace_index), &spot_score_idx[0]);
													}
												}
											} break;
											case RSE::LIGHT_AREA: {
												if (area_count < max_lights_per_mesh) {
													// We have room to just add it, and track the score and where it goes.
													area_score_idx.push_back(Pair(light_inst_score, area_count));
													geom->geometry_instance->pair_light_instance(light->instance, light_type, area_count++);
												} else {
													if (area_needs_heap) {
														// We need to make this a heap one time.
														heapify.make_heap(0, area_count, &area_score_idx[0]);
														area_needs_heap = false;
													}
													if (light_inst_score < area_score_idx[0].first) {
#if VERIFY_RELEVANT_LIGHT_HEAP
														// The [0] element should have the max score.
														for (uint32_t vi = 1; vi < max_lights_per_mesh; ++vi) {
															if (area_score_idx[vi].first > area_score_idx[0].first) {
																ERR_PRINT_ONCE("Relevant Area Light Heap Error");
															}
														}
#endif
														uint32_t replace_index = area_score_idx[0].second;
														geom->geometry_instance->pair_light_instance(light->instance, light_type, replace_index);
														heapify.adjust_heap(0, 0, area_count, Pair(light_inst_score, replace_index), &area_score_idx[0]);
													}
												}
											} break;
											default:
												break;
										}
									}
								}
							}
							idata.flags &= ~InstanceData::FLAG_GEOM_LIGHTING_DIRTY;
						}

						if (idata.flags & InstanceData::FLAG_GEOM_PROJECTOR_SOFTSHADOW_DIRTY) {
							InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(idata.instance->base_data);

							ERR_FAIL_NULL(geom->geometry_instance);
							cull_data.cull->lock.lock();
							geom->geometry_instance->set_softshadow_projector_pairing(geom->softshadow_count > 0, geom->projector_count > 0);
							cull_data.cull->lock.unlock();
							idata.flags &= ~InstanceData::FLAG_GEOM_PROJECTOR_SOFTSHADOW_DIRTY;
						}

						if (geometry_instance_pair_mask & (1 << RSE::INSTANCE_REFLECTION_PROBE) && (idata.flags & InstanceData::FLAG_GEOM_REFLECTION_DIRTY)) {
							InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(idata.instance->base_data);
							uint32_t idx = 0;

							for (const Instance *E : geom->reflection_probes) {
								InstanceReflectionProbeData *reflection_probe = static_cast<InstanceReflectionProbeData *>(E->base_data);

								instance_pair_buffer[idx++] = reflection_probe->instance;
								if (idx == MAX_INSTANCE_PAIRS) {
									break;
								}
							}

							ERR_FAIL_NULL(geom->geometry_instance);
							geom->geometry_instance->pair_reflection_probe_instances(instance_pair_buffer, idx);
							idata.flags &= ~InstanceData::FLAG_GEOM_REFLECTION_DIRTY;
						}

						if (geometry_instance_pair_mask & (1 << RSE::INSTANCE_DECAL) && (idata.flags & InstanceData::FLAG_GEOM_DECAL_DIRTY)) {
							InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(idata.instance->base_data);
							uint32_t idx = 0;

							for (const Instance *E : geom->decals) {
								InstanceDecalData *decal = static_cast<InstanceDecalData *>(E->base_data);

								instance_pair_buffer[idx++] = decal->instance;
								if (idx == MAX_INSTANCE_PAIRS) {
									break;
								}
							}

							ERR_FAIL_NULL(geom->geometry_instance);
							geom->geometry_instance->pair_decal_instances(instance_pair_buffer, idx);

							idata.flags &= ~InstanceData::FLAG_GEOM_DECAL_DIRTY;
						}

						if (idata.flags & InstanceData::FLAG_GEOM_VOXEL_GI_DIRTY) {
							InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(idata.instance->base_data);
							uint32_t idx = 0;
							for (const Instance *E : geom->voxel_gi_instances) {
								InstanceVoxelGIData *voxel_gi = static_cast<InstanceVoxelGIData *>(E->base_data);

								instance_pair_buffer[idx++] = voxel_gi->probe_instance;
								if (idx == MAX_INSTANCE_PAIRS) {
									break;
								}
							}

							ERR_FAIL_NULL(geom->geometry_instance);
							cull_data.cull->lock.lock();
							geom->geometry_instance->pair_voxel_gi_instances(instance_pair_buffer, idx);
							cull_data.cull->lock.unlock();

							idata.flags &= ~InstanceData::FLAG_GEOM_VOXEL_GI_DIRTY;
						}
					}

					if ((idata.flags & InstanceData::FLAG_LIGHTMAP_CAPTURE) && idata.instance->last_frame_pass != frame_number && !idata.instance->lightmap_target_sh.is_empty() && !idata.instance->lightmap_sh.is_empty()) {
						InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(idata.instance->base_data);
						Color *sh = idata.instance->lightmap_sh.ptrw();
						const Color *target_sh = idata.instance->lightmap_target_sh.ptr();
						for (uint32_t j = 0; j < 9; j++) {
							sh[j] = sh[j].lerp(target_sh[j], MIN(1.0, lightmap_probe_update_speed));
						}
						ERR_FAIL_NULL(geom->geometry_instance);
						cull_data.cull->lock.lock();
						geom->geometry_instance->set_lightmap_capture(sh);
						cull_data.cull->lock.unlock();
						idata.instance->last_frame_pass = frame_number;
					}

					if (keep) {
						cull_result.geometry_instances.push_back(idata.instance_geometry);
					}
				}
			}

			const uint32_t shadow_base_type = idata.flags & InstanceData::FLAG_BASE_TYPE_MASK;
			if (shadow_count > 0 && ((1 << shadow_base_type) & RSE::INSTANCE_GEOMETRY_MASK) && InstanceData::casts_raster_shadow(idata.flags)) {
				const bool fast_skip_cached_static = all_dir_cascades_cached &&
						!(idata.flags & (InstanceData::FLAG_DYNAMIC_SHADOW_CASTER | InstanceData::FLAG_ALWAYS_DYNAMIC_SHADOW)) &&
						idata.visibility_index == -1 && idata.parent_array_index == -1;
				if (!fast_skip_cached_static) {
				const bool is_inactive_particle = (shadow_base_type == RSE::INSTANCE_PARTICLES) && RSG::particles_storage->particles_is_inactive(idata.base_rid);
				const bool vis_ok = !is_inactive_particle && VIS_CHECK;
				const bool promoted_this_frame = static_shadow_cache_active && !is_inactive_particle && most_settling > 0 && try_promote_settled_dynamic_shadow_caster<InstanceData, InstanceGeometryData>(idata, shadow_base_type, scenario, frame_number, static_shadow_cache_any_hit);
				most_settling -= promoted_this_frame ? 1 : 0;
				bool popped_in = false;
				if (unlikely(static_shadow_cache_active && !is_inactive_particle && (idata.visibility_index != -1 || idata.parent_array_index != -1) && ((!vis_ok) != ((idata.flags & InstanceData::FLAG_STATIC_SHADOW_VIS_HIDDEN) != 0)))) {
					const real_t min_cached_split = cull_state->shadows[0].cascade_count > 0 ? cull_state->shadows[0].cascades[0].split : -1.0;
					const uint8_t static_cascade_mask = static_shadow_cascade_mask_for_instance(cull_state->shadows[0], idata.instance);
					popped_in = sync_static_shadow_visibility_transition<InstanceData, InstanceGeometryData>(idata, scenario, !vis_ok, static_shadow_cache_any_hit, min_cached_split, static_cascade_mask, &idata.static_shadow.cached_cascades, follow_range_ends);
				}
				if (vis_ok) {
					const bool skip_static_vis_hit = all_dir_cascades_cached && !popped_in && !promoted_this_frame &&
							!(idata.flags & (InstanceData::FLAG_DYNAMIC_SHADOW_CASTER | InstanceData::FLAG_ALWAYS_DYNAMIC_SHADOW)) &&
							(idata.visibility_index == -1 || !follow_range_ends || !is_range_end_only_visibility(idata.instance));
					if (!skip_static_vis_hit) {
					const InstanceBounds &sb = ibounds;
					const bool range_end_only = (idata.visibility_index != -1) && is_range_end_only_visibility(idata.instance);
					real_t cam_dist = -1.0;
					for (uint32_t j = 0; j < shadow_count; j++) {
						if (!(LAYER_CHECK & cull_state->shadows[j].caster_mask)) {
							continue;
						}
						const bool always_dynamic = popped_in || promoted_this_frame || ((idata.flags & (InstanceData::FLAG_DYNAMIC_SHADOW_CASTER | InstanceData::FLAG_ALWAYS_DYNAMIC_SHADOW)) != 0);
						static const bool dir_dbg = getenv("GARDEN_SHADOW_DEBUG") != nullptr;
						uint8_t *cached_mask = (j == 0 && !always_dynamic) ? &idata.static_shadow.cached_cascades : nullptr;
						if (j == 0 && always_dynamic) {
							idata.static_shadow.cached_cascades = 0;
						}
						for (uint32_t k = 0; k < cull_state->shadows[j].cascade_count; k++) {
							const uint8_t cascade_bit = uint8_t(k < 8 ? (1u << k) : 0u);
							if (cull_state->shadows[j].cascades[k].static_cache_hit && cached_mask && cascade_bit != 0 && (*cached_mask & cascade_bit) != 0) {
								if (cull_state->shadows[j].cascades[k].static_cache_tiles.has_area() && IN_FRUSTUM(cull_state->shadows[j].cascades[k].static_cache_tile_frustum)) {
									cull_result.directional_shadows[j].static_cascade_geometry_instances[k].push_back(idata.instance_geometry);
									mesh_visible = true;
								}
								continue;
							}
							bool is_dynamic_caster = always_dynamic;
							bool dyn_by_range = false;
							if (!is_dynamic_caster && range_end_only && follow_range_ends) {
								if (cam_dist < 0.0) {
									cam_dist = idata.instance->transformed_aabb.get_center().distance_to(cull_data.cam_transform.origin);
								}
								is_dynamic_caster = is_range_end_caster_missing_from_static(cull_state->shadows[j].cascades[k], idata.instance, cam_dist);
								dyn_by_range = is_dynamic_caster;
							}
							const uint32_t prev_dyn_sz = unlikely(dir_dbg) ? cull_result.directional_shadows[j].cascade_geometry_instances[k].size() : 0u;
							route_directional_shadow_caster(cull_state->shadows[j].cascades[k], is_dynamic_caster, DirectionalShadowRouteTarget<PagedArray<RenderGeometryInstance *>, RenderGeometryInstance *>{ &cull_result.directional_shadows[j].static_cascade_geometry_instances[k], &cull_result.directional_shadows[j].cascade_geometry_instances[k], idata.instance_geometry, &mesh_visible, j == 0 && k < 8 ? most_added_casters : uint64_t(0), &cull_result.sun_splits_left, range_end_only && follow_range_ends }, [&]() { return IN_FRUSTUM(cull_state->shadows[j].cascades[k].frustum); }, [&]() { return light_culler->cull_directional_light(sb, j, k); }, cached_mask, cascade_bit);
							if (unlikely(dir_dbg && j == 0 && cull_result.directional_shadows[j].cascade_geometry_instances[k].size() > prev_dyn_sz)) {
								static std::atomic<uint32_t> c_flag{ 0 }, c_skel{ 0 }, c_anim{ 0 }, c_range{ 0 }, c_part{ 0 }, c_pop{ 0 }, c_tot{ 0 };
								if (popped_in || promoted_this_frame) {
									c_pop.fetch_add(1, std::memory_order_relaxed);
								} else if (idata.flags & InstanceData::FLAG_DYNAMIC_SHADOW_CASTER) {
									c_flag.fetch_add(1, std::memory_order_relaxed);
								} else if (shadow_base_type == RSE::INSTANCE_PARTICLES) {
									c_part.fetch_add(1, std::memory_order_relaxed);
								} else if (idata.instance->skeleton.is_valid()) {
									c_skel.fetch_add(1, std::memory_order_relaxed);
								} else if (idata.instance->base_data && static_cast<const InstanceGeometryData *>(idata.instance->base_data)->material_is_animated) {
									c_anim.fetch_add(1, std::memory_order_relaxed);
								} else if (dyn_by_range) {
									c_range.fetch_add(1, std::memory_order_relaxed);
								}
								uint32_t n = c_tot.fetch_add(1, std::memory_order_relaxed) + 1;
								if ((n % 60000u) == 0u) {
									print_line(vformat("[GARDEN_DIR_DYN] tot=%d flag=%d skel=%d anim=%d range=%d part=%d pop=%d",
											n, c_flag.load(), c_skel.load(), c_anim.load(), c_range.load(), c_part.load(), c_pop.load()));
								}
							}
						}
					}
					}
				}
				}
				if (unlikely(spread_draw) && DirectionalShadowSpreadRedraw::get_slice(uint32_t(idata.base_rid.get_local_index()), idata.instance, spread_slice_count, cull_state->spread.splits_meshes) == spread_slice && !(idata.flags & (InstanceData::FLAG_DYNAMIC_SHADOW_CASTER | InstanceData::FLAG_ALWAYS_DYNAMIC_SHADOW)) && (LAYER_CHECK & cull_state->shadows[0].caster_mask) && IN_FRUSTUM(cull_state->spread.cascade.frustum) && VIS_CHECK && !(follow_range_ends && idata.visibility_index != -1 && is_range_end_dynamic_for_cascade(idata.instance, 0.0, idata.instance->transformed_aabb.get_center().distance_to(cull_data.cam_transform.origin), real_t(idata.instance->visibility_range_end_margin)))) {
					idata.static_shadow.spread_id = cull_state->spread.draw_id;
					cull_result.spread_shadow_instances.push_back(idata.instance_geometry);
					mesh_visible = true;
				}
			}
		} else if (unlikely(static_shadow_cache_active && shadow_count > 0 && (idata.visibility_index != -1 || idata.parent_array_index != -1) && !(idata.flags & InstanceData::FLAG_STATIC_SHADOW_VIS_HIDDEN) && InstanceData::casts_raster_shadow(idata.flags) && ((1 << (idata.flags & InstanceData::FLAG_BASE_TYPE_MASK)) & RSE::INSTANCE_GEOMETRY_MASK))) {
			const real_t min_cached_split = cull_state->shadows[0].cascade_count > 0 ? cull_state->shadows[0].cascades[0].split : -1.0;
			const uint8_t static_cascade_mask = static_shadow_cascade_mask_for_instance(cull_state->shadows[0], idata.instance);
			sync_static_shadow_visibility_transition<InstanceData, InstanceGeometryData>(idata, scenario, true, static_shadow_cache_any_hit, min_cached_split, static_cascade_mask, &idata.static_shadow.cached_cascades, follow_range_ends);
		}

#undef HIDDEN_BY_VISIBILITY_CHECKS
#undef LAYER_CHECK
#undef IN_FRUSTUM
#undef VIS_RANGE_CHECK
#undef VIS_PARENT_CHECK
#undef VIS_CHECK
#undef OCCLUSION_CULLED
#undef HIDDEN_BY_LAST_DEPTH

		for (uint32_t j = 0; j < sdfgi_region_count; j++) {
			if (scenario->instance_aabbs[i].in_aabb(cull_state->sdfgi.region_aabb[j])) {
				uint32_t base_type = idata.flags & InstanceData::FLAG_BASE_TYPE_MASK;

				if (base_type == RSE::INSTANCE_LIGHT) {
					InstanceLightData *instance_light = (InstanceLightData *)idata.instance->base_data;
					if (instance_light->bake_mode == RSE::LIGHT_BAKE_STATIC && cull_data.cull->sdfgi.region_cascade[j] <= instance_light->max_sdfgi_cascade) {
						if (sdfgi_last_light_index != i || sdfgi_last_light_cascade != cull_data.cull->sdfgi.region_cascade[j]) {
							sdfgi_last_light_index = i;
							sdfgi_last_light_cascade = cull_data.cull->sdfgi.region_cascade[j];
							cull_result.sdfgi_cascade_lights[sdfgi_last_light_cascade].push_back(instance_light->instance);
						}
					}
				} else if ((1 << base_type) & RSE::INSTANCE_GEOMETRY_MASK) {
					if ((idata.flags & InstanceData::FLAG_USES_BAKED_LIGHT) && (cull_data.visible_layers & idata.layer_mask)) {
						cull_result.sdfgi_region_geometry_instances[j].push_back(idata.instance_geometry);
						mesh_visible = true;
					}
				}
			}
		}

		if (mesh_visible && (idata.flags & InstanceData::FLAG_USES_MESH_INSTANCE)) {
			cull_result.mesh_instances.push_back(idata.instance->mesh_instance);
		}

		if (kept_skip != KeptCullBlocks::SKIP_NONE && !(idata.flags & InstanceData::FLAG_IGNORE_ALL_CULLING)) {
			const bool casts = idata.static_shadow.cached_cascades != 0 || (((1 << (idata.flags & InstanceData::FLAG_BASE_TYPE_MASK)) & RSE::INSTANCE_GEOMETRY_MASK) && InstanceData::casts_raster_shadow(idata.flags));
			const bool still = !(idata.flags & (InstanceData::FLAG_DYNAMIC_SHADOW_CASTER | InstanceData::FLAG_ALWAYS_DYNAMIC_SHADOW)) && idata.visibility_index == -1 && idata.parent_array_index == -1;
			kept_cull.learn(i, idata.flags & InstanceData::FLAG_IN_CLUSTER_LIST, casts, still);
		}
	}
	if (last_depth_asked > 0) {
		RendererSceneSeenDepth::shared.count(last_depth_asked, last_depth_hidden);
	}
}

void RendererSceneCull::_render_scene(const RendererSceneRender::CameraData *p_camera_data, const Ref<RenderSceneBuffers> &p_render_buffers, RID p_environment, RID p_force_camera_attributes, RID p_compositor, uint32_t p_visible_layers, RID p_scenario, RID p_viewport, RID p_shadow_atlas, RID p_reflection_probe, int p_reflection_probe_pass, float p_screen_mesh_lod_threshold, float p_window_output_max_value, bool p_using_shadows, RenderingServerTypes::RenderInfo *r_render_info) {
	Instance *render_reflection_probe = instance_owner.get_or_null(p_reflection_probe); //if null, not rendering to it

	// Prepare the light - camera volume culling system.
	light_culler->prepare_camera(p_camera_data->main_transform, p_camera_data->main_projection);

	static const uint64_t garden_rs_stall_usec = []() -> uint64_t {
		String env = OS::get_singleton() ? OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS") : String();
		return env.to_float() > 0.0 ? MIN(4000, uint64_t(env.to_float() * 1000.0)) : 0;
	}();
	const bool grs_timing = garden_rs_stall_usec > 0 || RSG::frame_times.enabled;
	const uint64_t grs_t0 = unlikely(grs_timing) ? OS::get_singleton()->get_ticks_usec() : 0;
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL(scenario);
	Vector3 camera_position = p_camera_data->main_transform.origin;

	ERR_FAIL_COND(p_render_buffers.is_null());

	render_pass++;

	scene_render->set_scene_pass(render_pass);

	const RSE::ViewportDebugDraw debug_draw = scene_render->get_debug_draw_mode();
	const bool unshaded_or_overdraw = debug_draw == RSE::VIEWPORT_DEBUG_DRAW_UNSHADED || debug_draw == RSE::VIEWPORT_DEBUG_DRAW_OVERDRAW;

	if (p_reflection_probe.is_null() && !unshaded_or_overdraw) {
		//no rendering code here, this is only to set up what needs to be done, request regions, etc.
		scene_render->sdfgi_update(p_render_buffers, p_environment, camera_position); //update conditions for SDFGI (whether its used or not)
	}

	RENDER_TIMESTAMP("Update Visibility Dependencies");

	if (scenario->instance_visibility.get_bin_count() > 0) {
		if (!scenario->viewport_visibility_masks.has(p_viewport)) {
			scenario_add_viewport_visibility_mask(scenario->self, p_viewport);
		}

		VisibilityCullData visibility_cull_data;
		visibility_cull_data.scenario = scenario;
		visibility_cull_data.viewport_mask = scenario->viewport_visibility_masks[p_viewport];
		visibility_cull_data.camera_position = camera_position;
		visibility_cull_data.visibility_range_scale = p_camera_data->visibility_range_scale;

		for (int i = scenario->instance_visibility.get_bin_count() - 1; i > 0; i--) { // We skip bin 0
			visibility_cull_data.cull_offset = scenario->instance_visibility.get_bin_start(i);
			visibility_cull_data.cull_count = scenario->instance_visibility.get_bin_size(i);

			if (visibility_cull_data.cull_count == 0) {
				continue;
			}

			if (visibility_cull_data.cull_count > thread_cull_threshold) {
				WorkerThreadPool::GroupID group_task = WorkerThreadPool::get_singleton()->add_template_group_task(this, &RendererSceneCull::_visibility_cull_threaded, &visibility_cull_data, WorkerThreadPool::get_singleton()->get_thread_count(), -1, true, SNAME("VisibilityCullInstances"));
				_finish_cull_group(group_task);
			} else {
				_visibility_cull(visibility_cull_data, visibility_cull_data.cull_offset, visibility_cull_data.cull_offset + visibility_cull_data.cull_count);
			}
		}
	}

	const uint64_t grs_t_visibility = unlikely(grs_timing) ? OS::get_singleton()->get_ticks_usec() : 0;
	RENDER_TIMESTAMP("Cull 3D Scene");

	//rasterizer->set_camera(p_camera_data->main_transform, p_camera_data.main_projection, p_camera_data.is_orthogonal);

	/* STEP 2 - CULL */

	Vector<Plane> planes = p_camera_data->main_projection.get_projection_planes(p_camera_data->main_transform);
	cull.frustum = Frustum(planes);

	Vector<RID> directional_lights;
	const bool using_shadows = p_using_shadows && !unshaded_or_overdraw;
	{
		cull.shadow_count = 0;
		cull.spread.reset();
		Vector<Instance *> lights_with_shadow;
		for (Instance *E : scenario->directional_lights) {
			if (!E->visible || !(E->layer_mask & p_visible_layers)) {
				continue;
			}
			if (directional_lights.size() >= RendererSceneRender::MAX_DIRECTIONAL_LIGHTS) {
				break;
			}
			InstanceLightData *light = static_cast<InstanceLightData *>(E->base_data);
			if (light) {
				if (using_shadows && p_shadow_atlas.is_valid() && RSG::light_storage->light_has_shadow(E->base) && RSG::light_storage->light_get_param(E->base, RSE::LIGHT_PARAM_SHADOW_OPACITY) > 0.001 && !(RSG::light_storage->light_get_type(E->base) == RSE::LIGHT_DIRECTIONAL && RSG::light_storage->light_directional_get_sky_mode(E->base) == RSE::LIGHT_DIRECTIONAL_SKY_MODE_SKY_ONLY)) {
					lights_with_shadow.push_back(E);
				}
				directional_lights.push_back(light->instance);
			}
		}
		RSG::light_storage->set_directional_shadow_count(lights_with_shadow.size());
		if (!lights_with_shadow.is_empty()) {
			shadow_camera_layers.note(p_visible_layers);
		}

		for (int i = 0; i < lights_with_shadow.size(); i++) {
			_light_instance_setup_directional_shadow(i, lights_with_shadow[i], p_camera_data->main_transform, p_camera_data->main_projection, p_camera_data->is_orthogonal, p_camera_data->vaspect, make_directional_shadow_cache_context(p_viewport, scenario ? &scenario->static_shadow_invalidation : nullptr, p_visible_layers, scenario ? scenario->instance_data.size() : 0, view_pixels, RSG::rasterizer->get_frame_number(), directional_shadow_static_cache_enabled && scene_render->directional_shadow_static_cache_supported() && !render_reflection_probe && p_viewport.is_valid() && scenario != nullptr, has_round_directional_zones(scene_render->directional_shadow_static_cache_supported(), p_camera_data->is_orthogonal, p_camera_data->view_count, render_reflection_probe != nullptr)));
		}
	}

	{ //sdfgi
		cull.sdfgi.region_count = 0;
		if (p_reflection_probe.is_null() && !unshaded_or_overdraw) {
			cull.sdfgi.cascade_light_count = 0;

			uint32_t prev_cascade = 0xFFFFFFFF;
			uint32_t pending_region_count = scene_render->sdfgi_get_pending_region_count(p_render_buffers);

			for (uint32_t i = 0; i < pending_region_count; i++) {
				cull.sdfgi.region_aabb[i] = scene_render->sdfgi_get_pending_region_bounds(p_render_buffers, i);
				uint32_t region_cascade = scene_render->sdfgi_get_pending_region_cascade(p_render_buffers, i);
				cull.sdfgi.region_cascade[i] = region_cascade;

				if (region_cascade != prev_cascade) {
					cull.sdfgi.cascade_light_index[cull.sdfgi.cascade_light_count] = region_cascade;
					cull.sdfgi.cascade_light_count++;
					prev_cascade = region_cascade;
				}
			}

			cull.sdfgi.region_count = pending_region_count;
		}
	}

	const bool ray_scene_wanted = p_reflection_probe.is_null() && !unshaded_or_overdraw && !scene_render->get_gi_hold();
	cull.ray_scene_region = ray_scene_wanted ? scene_render->ray_scene_get_region(p_camera_data->main_transform.origin) : AABB();
	cull.ray_scene_light_region = ray_scene_wanted ? scene_render->ray_scene_get_light_region(p_camera_data->main_transform.origin) : AABB();

	scene_cull_result.clear(cull.shadow_count, cull.sdfgi.region_count);

	const uint64_t grs_t_setup = unlikely(grs_timing) ? OS::get_singleton()->get_ticks_usec() : 0;
	uint64_t grs_t_cull = 0;
	{
		uint64_t cull_from = 0;
		uint64_t cull_to = scenario->instance_data.size();

		CullData cull_data;

		cull_data.cull = &cull;
		cull_data.scenario = scenario;
		cull_data.shadow_atlas = using_shadows ? p_shadow_atlas : RID();
		cull_data.cam_transform = p_camera_data->main_transform;
		cull_data.visible_layers = p_visible_layers;
		cull_data.skips_cluster_list = scene_render->begin_cluster_list(p_render_buffers, p_scenario, p_visible_layers, p_reflection_probe);
		cull_data.render_reflection_probe = render_reflection_probe;
		cull_data.occlusion_buffer = RendererSceneOcclusionCull::get_singleton()->buffer_get_ptr(p_viewport);
		cull_data.camera_matrix = &p_camera_data->main_projection;
		const int last_depth_hides = GLOBAL_GET_CACHED(int, "rendering/occlusion/last_depth_hides");
		if (last_depth_hides != 0 && render_reflection_probe == nullptr && p_render_buffers.is_valid() && RendererSceneSeenDepth::shared.prepare(p_render_buffers->get_instance_id(), p_camera_data->main_transform, p_camera_data->main_projection, RSG::rasterizer->get_frame_number(), OS::get_singleton()->get_ticks_usec(), (last_depth_hides & RendererSceneSeenDepth::KIND_EDGES) != 0)) {
			cull_data.last_depth_types = ((last_depth_hides & RendererSceneSeenDepth::KIND_OBJECTS) ? (uint32_t(RSE::INSTANCE_GEOMETRY_MASK) & ~(1u << RSE::INSTANCE_PARTICLES)) | (1u << RSE::INSTANCE_DECAL) : 0u) | ((last_depth_hides & RendererSceneSeenDepth::KIND_LAMPS) ? 1u << RSE::INSTANCE_LIGHT : 0u);
		}
		cull_data.visibility_viewport_mask = scenario->viewport_visibility_masks.has(p_viewport) ? scenario->viewport_visibility_masks[p_viewport] : 0;
		cull_data.visibility_range_scale = p_camera_data->visibility_range_scale;
		const float change_fade_seconds = dithered_instance_fade && cull_data.visibility_viewport_mask != 0 && render_reflection_probe == nullptr ? GLOBAL_GET_CACHED(float, "rendering/visibility/range_change_fade_seconds") : 0.0f;
		if (change_fade_seconds > 0.0f) {
			const uint64_t fade_frame = RSG::rasterizer->get_frame_number();
			const float seconds_passed = _change_fade_seconds_passed(fade_frame);
			if (scenario->change_fade_viewport == p_viewport || scenario->change_fade_viewport_frame + 1 < fade_frame) {
				scenario->change_fade_viewport = p_viewport;
				scenario->change_fade_viewport_frame = fade_frame;
				cull_data.change_fade_step = MAX(seconds_passed / change_fade_seconds, 0.0001f);
			}
			change_fade_used = true;
		}
		const bool groups_first = GLOBAL_GET_CACHED(bool, "rendering/limits/spatial_indexer/cull_groups_first");
		const uint64_t objects_to_visit = _choose_objects_to_visit(cull_data, groups_first);
		const uint32_t active_cull_threads = MIN((uint32_t)scene_cull_result_threads.size(), MAX(1u, groups_first ? uint32_t((objects_to_visit + 1023u) / 1024u) : uint32_t((cull_to + 2047u) / 2048u)));
		RSG::frame_times.cull_instances = MAX(RSG::frame_times.cull_instances, uint32_t(cull_to));
		RSG::frame_times.cull_chunks = MAX(RSG::frame_times.cull_chunks, active_cull_threads);
#ifdef DEBUG_CULL_TIME
		uint64_t time_from = OS::get_singleton()->get_ticks_usec();
#endif

		if (cull_to > thread_cull_threshold && active_cull_threads > 1u) {
			scenario->kept_cull.split_chosen(cull_to, objects_to_visit, active_cull_threads, cull_part_starts);
			for (uint32_t t = 0; t < active_cull_threads; t++) {
				scene_cull_result_threads[t].clear(cull.shadow_count, cull.sdfgi.region_count);
			}

			WorkerThreadPool::GroupID group_task = WorkerThreadPool::get_singleton()->add_template_group_task(this, &RendererSceneCull::_scene_cull_threaded, &cull_data, active_cull_threads, -1, true, SNAME("RenderCullInstances"));
			_finish_cull_group(group_task);

			for (uint32_t t = 0; t < active_cull_threads; t++) {
				scene_cull_result.append_from(scene_cull_result_threads[t], cull.shadow_count, cull.sdfgi.region_count);
			}

		} else {
			_scene_cull(cull_data, scene_cull_result, cull_from, cull_to);
		}

		for (const RID &particles : visible_particles) {
			RSG::particles_storage->particles_set_view_axis(particles, -cull_data.cam_transform.basis.get_column(2).normalized(), cull_data.cam_transform.basis.get_column(1).normalized());
		}
		visible_particles.clear();

#ifdef DEBUG_CULL_TIME
		static float time_avg = 0;
		static uint32_t time_count = 0;
		time_avg += double(OS::get_singleton()->get_ticks_usec() - time_from) / 1000.0;
		time_count++;
		print_line("time taken: " + rtos(time_avg / time_count));
#endif

		grs_t_cull = unlikely(grs_timing) ? OS::get_singleton()->get_ticks_usec() : 0;
		if (scene_cull_result.mesh_instances.size()) {
			for (uint64_t i = 0; i < scene_cull_result.mesh_instances.size(); i++) {
				RSG::mesh_storage->mesh_instance_check_for_update(scene_cull_result.mesh_instances[i]);
			}
			RSG::mesh_storage->update_mesh_instances();
		}
	}

	const uint64_t grs_t_meshes = unlikely(grs_timing) ? OS::get_singleton()->get_ticks_usec() : 0;
	//render shadows

	max_shadows_used = 0;

	if (using_shadows) {

		// Directional Shadows

		for (uint32_t i = 0; i < cull.shadow_count; i++) {
			for (uint32_t j = 0; j < cull.shadows[i].cascade_count; j++) {
				const Cull::Shadow::Cascade &c = cull.shadows[i].cascades[j];
				//			print_line("shadow " + itos(i) + " cascade " + itos(j) + " elements: " + itos(c.cull_result.size()));
				RSG::light_storage->light_instance_set_shadow_transform(cull.shadows[i].light_instance, c.projection, c.transform, c.zfar, c.split - c.short_by, j, c.shadow_texel_size, c.bias_scale, c.range_begin, c.uv_scale);
				if (max_shadows_used == MAX_UPDATE_SHADOWS) {
					continue;
				}
				render_shadow_data[max_shadows_used].light = cull.shadows[i].light_instance;
				render_shadow_data[max_shadows_used].pass = j;
				render_shadow_data[max_shadows_used].instances.merge_unordered(scene_cull_result.directional_shadows[i].cascade_geometry_instances[j]);
				copy_directional_shadow_static_cache(render_shadow_data[max_shadows_used], c, scene_cull_result.directional_shadows[i].static_cascade_geometry_instances[j]);
				render_shadow_data[max_shadows_used].static_cache_adopt = i == 0 && int(j) == cull.spread.adopt_cascade;
				max_shadows_used++;
			}
		}
		if (cull.shadow_count > 0 && cull.spread.draw_cascade >= 0 && max_shadows_used < MAX_UPDATE_SHADOWS) {
			const Cull::Shadow::Cascade &c = cull.spread.cascade;
			RSG::light_storage->light_instance_set_shadow_transform(cull.shadows[0].light_instance, c.projection, c.transform, c.zfar, c.split, RendererSceneRender::MAX_DIRECTIONAL_LIGHT_CASCADES, c.shadow_texel_size, c.bias_scale, c.range_begin, c.uv_scale);
			render_shadow_data[max_shadows_used].light = cull.shadows[0].light_instance;
			render_shadow_data[max_shadows_used].pass = cull.spread.draw_cascade;
			render_shadow_data[max_shadows_used].spread_slice = int(cull.spread.slice);
			render_shadow_data[max_shadows_used].static_instances.merge_unordered(scene_cull_result.spread_shadow_instances);
			*cull.spread.drawn_casters += render_shadow_data[max_shadows_used].static_instances.size();
			max_shadows_used++;
		}
		if (cull.shadow_count > 0) {
			for (uint32_t i = 0; cull.spread.caches && i < cull.shadows[0].cascade_count; i++) {
				if (scene_cull_result.sun_splits_left & (1u << i)) {
					cull.spread.caches[i].append_waits = true;
					cull.spread.caches[i].casters_left = true;
				}
			}
			uint64_t casters = 0;
			uint32_t whole_zones = 0;
			for (int i = 0; i < max_shadows_used; i++) {
				casters += render_shadow_data[i].static_instances.size();
				if (cull.spread.redraw && render_shadow_data[i].spread_slice < 0 && render_shadow_data[i].static_cache_tiles.has_area() && render_shadow_data[i].light == cull.shadows[0].light_instance) {
					cull.spread.redraw->note_tiles(render_shadow_data[i].pass, render_shadow_data[i].static_cache_tiles, render_shadow_data[i].static_instances.size());
				}
				if (render_shadow_data[i].static_cache_rebuild) {
					whole_zones++;
					if (cull.spread.casters && render_shadow_data[i].light == cull.shadows[0].light_instance) {
						cull.spread.casters[render_shadow_data[i].pass & 7] = render_shadow_data[i].static_instances.size();
					}
				}
			}
			note_kept_shadow_casters(casters, whole_zones);
		}

		// Positional Shadows
		for (uint32_t i = 0; i < (uint32_t)scene_cull_result.lights.size(); i++) {
			Instance *ins = scene_cull_result.lights[i];

			if (!p_shadow_atlas.is_valid()) {
				continue;
			}

			InstanceLightData *light = static_cast<InstanceLightData *>(ins->base_data);

			if (!RSG::light_storage->light_instance_is_shadow_visible_at_position(light->instance, camera_position)) {
				continue;
			}

			float coverage = 0.f;

			{ //compute coverage

				Transform3D cam_xf = p_camera_data->main_transform;
				float zn = p_camera_data->main_projection.get_z_near();
				Plane p(-cam_xf.basis.get_column(2), cam_xf.origin + cam_xf.basis.get_column(2) * -zn); //camera near plane

				// near plane half width and height
				Vector2 vp_half_extents = p_camera_data->main_projection.get_viewport_half_extents();

				switch (RSG::light_storage->light_get_type(ins->base)) {
					case RSE::LIGHT_OMNI: {
						float radius = RSG::light_storage->light_get_param(ins->base, RSE::LIGHT_PARAM_RANGE);

						//get two points parallel to near plane
						Vector3 points[2] = {
							ins->transform.origin,
							ins->transform.origin + cam_xf.basis.get_column(0) * radius
						};

						if (!p_camera_data->is_orthogonal) {
							//if using perspetive, map them to near plane
							for (int j = 0; j < 2; j++) {
								if (p.distance_to(points[j]) < 0) {
									points[j].z = -zn; //small hack to keep size constant when hitting the screen
								}

								p.intersects_segment(cam_xf.origin, points[j], &points[j]); //map to plane
							}
						}

						float screen_diameter = points[0].distance_to(points[1]) * 2;
						coverage = screen_diameter / (vp_half_extents.x + vp_half_extents.y);
					} break;
					case RSE::LIGHT_SPOT: {
						float radius = RSG::light_storage->light_get_param(ins->base, RSE::LIGHT_PARAM_RANGE);
						float angle = RSG::light_storage->light_get_param(ins->base, RSE::LIGHT_PARAM_SPOT_ANGLE);

						float w = radius * Math::sin(Math::deg_to_rad(angle));
						float d = radius * Math::cos(Math::deg_to_rad(angle));

						Vector3 base = ins->transform.origin - ins->transform.basis.get_column(2).normalized() * d;

						Vector3 points[2] = {
							base,
							base + cam_xf.basis.get_column(0) * w
						};

						if (!p_camera_data->is_orthogonal) {
							//if using perspetive, map them to near plane
							for (int j = 0; j < 2; j++) {
								if (p.distance_to(points[j]) < 0) {
									points[j].z = -zn; //small hack to keep size constant when hitting the screen
								}

								p.intersects_segment(cam_xf.origin, points[j], &points[j]); //map to plane
							}
						}

						float screen_diameter = points[0].distance_to(points[1]) * 2;
						coverage = screen_diameter / (vp_half_extents.x + vp_half_extents.y);

					} break;
					case RSE::LIGHT_AREA: {
						float diagonal = RSG::light_storage->light_area_get_size(ins->base).length();
						float radius = RSG::light_storage->light_get_param(ins->base, RSE::LIGHT_PARAM_RANGE) + diagonal;

						//get two points parallel to near plane
						Vector3 points[2] = {
							ins->transform.origin,
							ins->transform.origin + cam_xf.basis.get_column(0) * radius
						};

						if (!p_camera_data->is_orthogonal) {
							//if using perspetive, map them to near plane
							for (int j = 0; j < 2; j++) {
								if (p.distance_to(points[j]) < 0) {
									points[j].z = -zn; //small hack to keep size constant when hitting the screen
								}

								p.intersects_segment(cam_xf.origin, points[j], &points[j]); //map to plane
							}
						}

						float screen_diameter = points[0].distance_to(points[1]) * 2;
						coverage = screen_diameter / (vp_half_extents.x + vp_half_extents.y);
					} break;
					default: {
						ERR_PRINT("Invalid Light Type");
					}
				}
			}

			// We can detect whether multiple cameras are hitting this light, whether or not the shadow is dirty,
			// so that we can turn off tighter caster culling.
			light->detect_light_intersects_multiple_cameras(Engine::get_singleton()->get_frames_drawn());

			if (light->is_shadow_dirty()) {
				// Dirty shadows have no need to be drawn if
				// the light volume doesn't intersect the camera frustum.

				// Returns false if the entire light can be culled.
				bool allow_redraw = light_culler->prepare_regular_light(*ins);

				// Directional lights aren't handled here, _light_instance_update_shadow is called from elsewhere.
				// Checking for this in case this changes, as this is assumed.
				DEV_CHECK_ONCE(RSG::light_storage->light_get_type(ins->base) != RSE::LIGHT_DIRECTIONAL);

				// Tighter caster culling to the camera frustum should work correctly with multiple viewports + cameras.
				// The first camera will cull tightly, but if the light is present on more than 1 camera, the second will
				// do a full render, and mark the light as non-dirty.
				// There is however a cost to tighter shadow culling in this situation (2 shadow updates in 1 frame),
				// so we should detect this and switch off tighter caster culling automatically.
				// This is done in the logic for `decrement_shadow_dirty()`.
				if (allow_redraw) {
					light->last_version++;
					light->decrement_shadow_dirty();
				}
			}

			bool redraw = RSG::light_storage->shadow_atlas_update_light(p_shadow_atlas, light->instance, coverage, light->last_version);

			if (redraw && max_shadows_used < MAX_UPDATE_SHADOWS) {
				//must redraw!
				RENDER_TIMESTAMP("> Render Light3D " + itos(i));
				if (_light_instance_update_shadow(ins, p_camera_data->main_transform, p_camera_data->main_projection, p_camera_data->is_orthogonal, p_camera_data->vaspect, p_shadow_atlas, scenario, p_screen_mesh_lod_threshold, p_visible_layers)) {
					light->make_shadow_dirty();
				}
				RENDER_TIMESTAMP("< Render Light3D " + itos(i));
			} else {
				if (redraw) {
					light->make_shadow_dirty();
				}
			}
		}
	}

	//render SDFGI

	{
		// Q: Should this whole block be skipped if we're rendering our reflection probe?

		sdfgi_update_data.update_static = false;

		if (cull.sdfgi.region_count > 0) {
			//update regions
			for (uint32_t i = 0; i < cull.sdfgi.region_count; i++) {
				render_sdfgi_data[i].instances.merge_unordered(scene_cull_result.sdfgi_region_geometry_instances[i]);
				render_sdfgi_data[i].region = i;
			}
			//check if static lights were culled
			bool static_lights_culled = false;
			for (uint32_t i = 0; i < cull.sdfgi.cascade_light_count; i++) {
				if (scene_cull_result.sdfgi_cascade_lights[i].size()) {
					static_lights_culled = true;
					break;
				}
			}

			if (static_lights_culled) {
				sdfgi_update_data.static_cascade_count = cull.sdfgi.cascade_light_count;
				sdfgi_update_data.static_cascade_indices = cull.sdfgi.cascade_light_index;
				sdfgi_update_data.static_positional_lights = scene_cull_result.sdfgi_cascade_lights;
				sdfgi_update_data.update_static = true;
			}
		}

		if (p_reflection_probe.is_null()) {
			sdfgi_update_data.directional_lights = &directional_lights;
			sdfgi_update_data.positional_light_instances = scenario->dynamic_lights.ptr();
			sdfgi_update_data.positional_light_count = scenario->dynamic_lights.size();
		}
	}

	//append the directional lights to the lights culled
	for (int i = 0; i < directional_lights.size(); i++) {
		scene_cull_result.light_instances.push_back(directional_lights[i]);
	}

	RID camera_attributes;
	if (p_force_camera_attributes.is_valid()) {
		camera_attributes = p_force_camera_attributes;
	} else {
		camera_attributes = scenario->camera_attributes;
	}

	/* PROCESS GEOMETRY AND DRAW SCENE */

	RID occluders_tex;
	const RendererSceneRender::CameraData *prev_camera_data = p_camera_data;
	if (p_viewport.is_valid()) {
		occluders_tex = RSG::viewport->viewport_get_occluder_debug_texture(p_viewport);
		prev_camera_data = RSG::viewport->viewport_get_prev_camera_data(p_viewport);
	}

	if (cull.ray_scene_region.has_volume()) {
		scene_render->ray_scene_update(scene_cull_result.ray_scene_geometry_instances, scene_cull_result.ray_scene_lights, directional_lights, camera_attributes, p_camera_data->main_transform.origin);
	}

	const uint64_t grs_t_pre_rs = unlikely(grs_timing) ? OS::get_singleton()->get_ticks_usec() : 0;
	RENDER_TIMESTAMP("Render 3D Scene");
	scene_render->render_scene(p_render_buffers, p_camera_data, prev_camera_data, scene_cull_result.geometry_instances, scene_cull_result.light_instances, scene_cull_result.reflections, scene_cull_result.voxel_gi_instances, scene_cull_result.decals, scene_cull_result.lightmaps, scene_cull_result.fog_volumes, p_environment, camera_attributes, p_compositor, p_shadow_atlas, occluders_tex, p_reflection_probe.is_valid() ? RID() : scenario->reflection_atlas, p_reflection_probe, p_reflection_probe_pass, p_screen_mesh_lod_threshold, render_shadow_data, max_shadows_used, render_sdfgi_data, cull.sdfgi.region_count, p_window_output_max_value, &sdfgi_update_data, r_render_info);
	if (unlikely(grs_timing)) {
		const uint64_t grs_t_end = OS::get_singleton()->get_ticks_usec();
		uint64_t *times = RSG::frame_times.usec;
		times[RenderFrameTimes::PART_VISIBILITY] += grs_t_visibility - grs_t0;
		times[RenderFrameTimes::PART_CULL_SETUP] += grs_t_setup - grs_t_visibility;
		times[RenderFrameTimes::PART_CULL] += grs_t_cull - grs_t_setup;
		times[RenderFrameTimes::PART_MESHES] += grs_t_meshes - grs_t_cull;
		times[RenderFrameTimes::PART_SHADOW_LISTS] += grs_t_pre_rs - grs_t_meshes;
		times[RenderFrameTimes::PART_RENDER_SCENE] += grs_t_end - grs_t_pre_rs;
		if (garden_rs_stall_usec > 0 && (grs_t_end - grs_t0) >= garden_rs_stall_usec) {
			print_line(vformat("[GARDEN_RS_STALL] total=%.2fms pre_rs=%.2fms (visibility=%.2f setup=%.2f cull=%.2f meshes=%.2f lights=%.2f) rs_render=%.2fms shd_passes=%d geom=%d",
					(double)(grs_t_end - grs_t0) * 0.001,
					(double)(grs_t_pre_rs - grs_t0) * 0.001,
					(double)(grs_t_visibility - grs_t0) * 0.001,
					(double)(grs_t_setup - grs_t_visibility) * 0.001,
					(double)(grs_t_cull - grs_t_setup) * 0.001,
					(double)(grs_t_meshes - grs_t_cull) * 0.001,
					(double)(grs_t_pre_rs - grs_t_meshes) * 0.001,
					(double)(grs_t_end - grs_t_pre_rs) * 0.001,
					(int64_t)max_shadows_used,
					(int64_t)scene_cull_result.geometry_instances.size()));
		}
	}

	if (p_viewport.is_valid()) {
		RSG::viewport->viewport_set_prev_camera_data(p_viewport, p_camera_data);
	}

	for (uint32_t i = 0; i < max_shadows_used; i++) {
		render_shadow_data[i].instances.clear();
		clear_directional_shadow_static_cache(render_shadow_data[i]);
	}
	max_shadows_used = 0;

	for (uint32_t i = 0; i < cull.sdfgi.region_count; i++) {
		render_sdfgi_data[i].instances.clear();
	}
}

RID RendererSceneCull::_render_get_environment(RID p_camera, RID p_scenario) {
	Camera *camera = camera_owner.get_or_null(p_camera);
	if (camera && scene_render->is_environment(camera->env)) {
		return camera->env;
	}

	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	if (!scenario) {
		return RID();
	}
	if (scene_render->is_environment(scenario->environment)) {
		return scenario->environment;
	}

	if (scene_render->is_environment(scenario->fallback_environment)) {
		return scenario->fallback_environment;
	}

	return RID();
}

RID RendererSceneCull::_render_get_compositor(RID p_camera, RID p_scenario) {
	Camera *camera = camera_owner.get_or_null(p_camera);
	if (camera && scene_render->is_compositor(camera->compositor)) {
		return camera->compositor;
	}

	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	if (scenario && scene_render->is_compositor(scenario->compositor)) {
		return scenario->compositor;
	}

	return RID();
}

void RendererSceneCull::render_empty_scene(const Ref<RenderSceneBuffers> &p_render_buffers, RID p_scenario, RID p_shadow_atlas, float p_window_output_max_value) {
#ifndef _3D_DISABLED
	Scenario *scenario = scenario_owner.get_or_null(p_scenario);
	ERR_FAIL_NULL(scenario);

	RID environment;
	if (scenario->environment.is_valid()) {
		environment = scenario->environment;
	} else {
		environment = scenario->fallback_environment;
	}
	RID compositor = scenario->compositor;
	RENDER_TIMESTAMP("Render Empty 3D Scene");

	RendererSceneRender::CameraData camera_data;
	camera_data.set_camera(Transform3D(), Projection(), true, false);

	scene_render->render_scene(p_render_buffers, &camera_data, &camera_data, PagedArray<RenderGeometryInstance *>(), PagedArray<RID>(), PagedArray<RID>(), PagedArray<RID>(), PagedArray<RID>(), PagedArray<RID>(), PagedArray<RID>(), environment, RID(), compositor, p_shadow_atlas, RID(), scenario->reflection_atlas, RID(), 0, 0, nullptr, 0, nullptr, 0, p_window_output_max_value, nullptr);
#endif
}

bool RendererSceneCull::_render_reflection_probe_step(Instance *p_instance, int p_step) {
	InstanceReflectionProbeData *reflection_probe = static_cast<InstanceReflectionProbeData *>(p_instance->base_data);
	Scenario *scenario = p_instance->scenario;
	ERR_FAIL_NULL_V(scenario, true);

	RenderingServerDefault::redraw_request(); //update, so it updates in editor

	if (p_step == 0) {
		if (!RSG::light_storage->reflection_probe_instance_begin_render(reflection_probe->instance, scenario->reflection_atlas)) {
			return true;
		}
	} else if (!RSG::light_storage->reflection_probe_has_atlas_index(reflection_probe->instance)) {
		return true;
	}

	if (p_step < 6) {
		static const Vector3 view_normals[6] = {
			Vector3(+1, 0, 0), Vector3(-1, 0, 0),
			Vector3(0, +1, 0), Vector3(0, -1, 0),
			Vector3(0, 0, +1), Vector3(0, 0, -1)
		};
		static const Vector3 view_up[6] = {
			Vector3(0, -1, 0), Vector3(0, -1, 0),
			Vector3(0, 0, +1), Vector3(0, 0, -1),
			Vector3(0, -1, 0), Vector3(0, -1, 0)
		};

		const uint32_t face = uint32_t(p_step);
		Vector3 probe_size = RSG::light_storage->reflection_probe_get_size(p_instance->base);
		Vector3 origin_offset = RSG::light_storage->reflection_probe_get_origin_offset(p_instance->base);
		float max_distance = RSG::light_storage->reflection_probe_get_origin_max_distance(p_instance->base);
		float atlas_size = RSG::light_storage->reflection_atlas_get_size(scenario->reflection_atlas);
		float mesh_lod_threshold = atlas_size > 0.0f ? (RSG::light_storage->reflection_probe_get_mesh_lod_threshold(p_instance->base) / atlas_size) : 0.0f;
		bool use_shadows = RSG::light_storage->reflection_probe_renders_shadows(p_instance->base);
		RID shadow_atlas = use_shadows ? scenario->reflection_probe_shadow_atlas : RID();
		RID environment = scenario->environment.is_valid() ? scenario->environment : scenario->fallback_environment;
		Ref<RenderSceneBuffers> render_buffers = RSG::light_storage->reflection_probe_atlas_get_render_buffers(scenario->reflection_atlas);
		for (uint32_t f = 0; f <= face; f++) {
			Vector3 edge = view_normals[f] * probe_size / 2;
			float distance = Math::abs(view_normals[f].dot(edge) - view_normals[f].dot(origin_offset));
			max_distance = MAX(max_distance, distance);
		}
		Projection cm;
		cm.set_perspective(90, 1, 0.01, MAX(max_distance, 0.02f));
		Transform3D local_view;
		local_view.set_look_at(origin_offset, origin_offset + view_normals[face], view_up[face]);
		RendererSceneRender::CameraData camera_data;
		Transform3D xform = p_instance->transform * local_view;
		camera_data.set_camera(xform, cm, false, false);
		RENDER_TIMESTAMP("Render ReflectionProbe, Face " + itos(face));
		_render_scene(&camera_data, render_buffers, environment, RID(), RID(), RSG::light_storage->reflection_probe_get_cull_mask(p_instance->base), p_instance->scenario->self, RID(), shadow_atlas, reflection_probe->instance, face, mesh_lod_threshold, use_shadows);
		if (face == 5) {
			RSG::light_storage->reflection_probe_instance_end_render(reflection_probe->instance, scenario->reflection_atlas);
		}
	} else {
		RENDER_TIMESTAMP("Post-Process ReflectionProbe, Step " + itos(p_step));
		return RSG::light_storage->reflection_probe_instance_postprocess_step(reflection_probe->instance);
	}
	return false;
}

void RendererSceneCull::render_probes() {
	/* REFLECTION PROBES */

	SelfList<InstanceReflectionProbeData> *ref_probe = reflection_probe_render_list.first();
	Vector<SelfList<InstanceReflectionProbeData> *> done_list;

	bool busy = false;

	if (ref_probe) {
		RENDER_TIMESTAMP("Render ReflectionProbes");
		bool has_update_always = false;
		for (SelfList<InstanceReflectionProbeData> *it = ref_probe; it; it = it->next()) {
			if (RSG::light_storage->reflection_probe_get_update_mode(it->self()->owner->base) == RSE::REFLECTION_PROBE_UPDATE_ALWAYS) {
				has_update_always = true;
				break;
			}
		}

		while (ref_probe) {
			SelfList<InstanceReflectionProbeData> *next = ref_probe->next();
			RID base = ref_probe->self()->owner->base;

			switch (RSG::light_storage->reflection_probe_get_update_mode(base)) {
				case RSE::REFLECTION_PROBE_UPDATE_ONCE: {
					if (busy) {
						break;
					}

					bool done = false;
					do {
						done = _render_reflection_probe_step(ref_probe->self()->owner, ref_probe->self()->render_step);
						if (done) {
							done_list.push_back(ref_probe);
							break;
						}
						ref_probe->self()->render_step++;
					} while (has_update_always && ref_probe->self()->render_step < 6);

					busy = true;
				} break;
				case RSE::REFLECTION_PROBE_UPDATE_ALWAYS: {
					int step = 0;
					bool done = false;
					while (!done) {
						done = _render_reflection_probe_step(ref_probe->self()->owner, step);
						step++;
					}

					done_list.push_back(ref_probe);
				} break;
			}

			ref_probe = next;
		}

		// Now remove from our list
		for (SelfList<InstanceReflectionProbeData> *rp : done_list) {
			reflection_probe_render_list.remove(rp);
		}
	}

	/* VOXEL GIS */

	SelfList<InstanceVoxelGIData> *voxel_gi = voxel_gi_update_list.first();

	if (voxel_gi) {
		RENDER_TIMESTAMP("Render VoxelGI");
	}

	while (voxel_gi) {
		SelfList<InstanceVoxelGIData> *next = voxel_gi->next();

		InstanceVoxelGIData *probe = voxel_gi->self();
		//Instance *instance_probe = probe->owner;

		//check if probe must be setup, but don't do if on the lighting thread

		bool cache_dirty = false;
		int cache_count = 0;
		{
			int light_cache_size = probe->light_cache.size();
			const InstanceVoxelGIData::LightCache *caches = probe->light_cache.ptr();
			const RID *instance_caches = probe->light_instances.ptr();

			int idx = 0; //must count visible lights
			for (Instance *E : probe->lights) {
				Instance *instance = E;
				InstanceLightData *instance_light = (InstanceLightData *)instance->base_data;
				if (!instance->visible) {
					continue;
				}
				if (cache_dirty) {
					//do nothing, since idx must count all visible lights anyway
				} else if (idx >= light_cache_size) {
					cache_dirty = true;
				} else {
					const InstanceVoxelGIData::LightCache *cache = &caches[idx];

					if (
							instance_caches[idx] != instance_light->instance ||
							cache->has_shadow != RSG::light_storage->light_has_shadow(instance->base) ||
							cache->type != RSG::light_storage->light_get_type(instance->base) ||
							cache->transform != instance->transform ||
							cache->color != RSG::light_storage->light_get_color(instance->base) ||
							cache->energy != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_ENERGY) ||
							cache->intensity != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_INTENSITY) ||
							cache->bake_energy != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_INDIRECT_ENERGY) ||
							cache->radius != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_RANGE) ||
							cache->attenuation != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_ATTENUATION) ||
							cache->spot_angle != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_SPOT_ANGLE) ||
							cache->spot_attenuation != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_SPOT_ATTENUATION) ||
							cache->area_size != RSG::light_storage->light_area_get_size(instance->base) ||
							cache->area_normalize_energy != RSG::light_storage->light_area_get_normalize_energy(instance->base) ||
							cache->area_texture != RSG::light_storage->light_area_get_texture(instance->base)) {
						cache_dirty = true;
					}
				}

				idx++;
			}

			for (const Instance *instance : probe->owner->scenario->directional_lights) {
				InstanceLightData *instance_light = (InstanceLightData *)instance->base_data;
				if (!instance->visible) {
					continue;
				}
				if (cache_dirty) {
					//do nothing, since idx must count all visible lights anyway
				} else if (idx >= light_cache_size) {
					cache_dirty = true;
				} else {
					const InstanceVoxelGIData::LightCache *cache = &caches[idx];

					if (
							instance_caches[idx] != instance_light->instance ||
							cache->has_shadow != RSG::light_storage->light_has_shadow(instance->base) ||
							cache->type != RSG::light_storage->light_get_type(instance->base) ||
							cache->transform != instance->transform ||
							cache->color != RSG::light_storage->light_get_color(instance->base) ||
							cache->energy != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_ENERGY) ||
							cache->intensity != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_INTENSITY) ||
							cache->bake_energy != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_INDIRECT_ENERGY) ||
							cache->radius != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_RANGE) ||
							cache->attenuation != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_ATTENUATION) ||
							cache->spot_angle != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_SPOT_ANGLE) ||
							cache->spot_attenuation != RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_SPOT_ATTENUATION) ||
							cache->sky_mode != RSG::light_storage->light_directional_get_sky_mode(instance->base)) {
						cache_dirty = true;
					}
				}

				idx++;
			}

			if (idx != light_cache_size) {
				cache_dirty = true;
			}

			cache_count = idx;
		}

		bool update_lights = scene_render->voxel_gi_needs_update(probe->probe_instance);

		if (cache_dirty) {
			probe->light_cache.resize(cache_count);
			probe->light_instances.resize(cache_count);

			if (cache_count) {
				InstanceVoxelGIData::LightCache *caches = probe->light_cache.ptrw();
				RID *instance_caches = probe->light_instances.ptrw();

				int idx = 0; //must count visible lights
				for (Instance *E : probe->lights) {
					Instance *instance = E;
					InstanceLightData *instance_light = (InstanceLightData *)instance->base_data;
					if (!instance->visible) {
						continue;
					}

					InstanceVoxelGIData::LightCache *cache = &caches[idx];

					instance_caches[idx] = instance_light->instance;
					cache->has_shadow = RSG::light_storage->light_has_shadow(instance->base);
					cache->type = RSG::light_storage->light_get_type(instance->base);
					cache->transform = instance->transform;
					cache->color = RSG::light_storage->light_get_color(instance->base);
					cache->energy = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_ENERGY);
					cache->intensity = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_INTENSITY);
					cache->bake_energy = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_INDIRECT_ENERGY);
					cache->radius = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_RANGE);
					cache->attenuation = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_ATTENUATION);
					cache->spot_angle = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_SPOT_ANGLE);
					cache->spot_attenuation = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_SPOT_ATTENUATION);
					cache->area_size = RSG::light_storage->light_area_get_size(instance->base);
					cache->area_normalize_energy = RSG::light_storage->light_area_get_normalize_energy(instance->base);
					cache->area_texture = RSG::light_storage->light_area_get_texture(instance->base);
					idx++;
				}
				for (const Instance *instance : probe->owner->scenario->directional_lights) {
					InstanceLightData *instance_light = (InstanceLightData *)instance->base_data;
					if (!instance->visible) {
						continue;
					}

					InstanceVoxelGIData::LightCache *cache = &caches[idx];

					instance_caches[idx] = instance_light->instance;
					cache->has_shadow = RSG::light_storage->light_has_shadow(instance->base);
					cache->type = RSG::light_storage->light_get_type(instance->base);
					cache->transform = instance->transform;
					cache->color = RSG::light_storage->light_get_color(instance->base);
					cache->energy = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_ENERGY);
					cache->intensity = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_INTENSITY);
					cache->bake_energy = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_INDIRECT_ENERGY);
					cache->radius = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_RANGE);
					cache->attenuation = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_ATTENUATION);
					cache->spot_angle = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_SPOT_ANGLE);
					cache->spot_attenuation = RSG::light_storage->light_get_param(instance->base, RSE::LIGHT_PARAM_SPOT_ATTENUATION);
					cache->sky_mode = RSG::light_storage->light_directional_get_sky_mode(instance->base);

					idx++;
				}
			}

			update_lights = true;
		}

		scene_cull_result.geometry_instances.clear();

		RID instance_pair_buffer[MAX_INSTANCE_PAIRS];

		for (Instance *E : probe->dynamic_geometries) {
			Instance *ins = E;
			if (!ins->visible) {
				continue;
			}
			InstanceGeometryData *geom = (InstanceGeometryData *)ins->base_data;

			if (ins->scenario && ins->array_index >= 0 && (ins->scenario->instance_data[ins->array_index].flags & InstanceData::FLAG_GEOM_VOXEL_GI_DIRTY)) {
				uint32_t idx = 0;
				for (const Instance *F : geom->voxel_gi_instances) {
					InstanceVoxelGIData *voxel_gi2 = static_cast<InstanceVoxelGIData *>(F->base_data);

					instance_pair_buffer[idx++] = voxel_gi2->probe_instance;
					if (idx == MAX_INSTANCE_PAIRS) {
						break;
					}
				}

				ERR_FAIL_NULL(geom->geometry_instance);
				geom->geometry_instance->pair_voxel_gi_instances(instance_pair_buffer, idx);

				ins->scenario->instance_data[ins->array_index].flags &= ~InstanceData::FLAG_GEOM_VOXEL_GI_DIRTY;
			}

			ERR_FAIL_NULL(geom->geometry_instance);
			scene_cull_result.geometry_instances.push_back(geom->geometry_instance);
		}

		scene_render->voxel_gi_update(probe->probe_instance, update_lights, probe->light_instances, scene_cull_result.geometry_instances);

		voxel_gi_update_list.remove(voxel_gi);

		voxel_gi = next;
	}
}

void RendererSceneCull::render_particle_colliders() {
	while (heightfield_particle_colliders_update_list.begin()) {
		Instance *hfpc = *heightfield_particle_colliders_update_list.begin();

		if (hfpc->scenario && hfpc->base_type == RSE::INSTANCE_PARTICLES_COLLISION && RSG::particles_storage->particles_collision_is_heightfield(hfpc->base)) {
			//update heightfield
			instance_cull_result.clear();
			scene_cull_result.geometry_instances.clear();

			struct CullAABB {
				PagedArray<Instance *> *result;
				uint32_t heightfield_mask;
				_FORCE_INLINE_ bool operator()(void *p_data) {
					Instance *p_instance = (Instance *)p_data;
					if (p_instance->layer_mask & heightfield_mask) {
						result->push_back(p_instance);
					}
					return false;
				}
			};

			CullAABB cull_aabb;
			cull_aabb.result = &instance_cull_result;
			cull_aabb.heightfield_mask = RSG::particles_storage->particles_collision_get_height_field_mask(hfpc->base);
			hfpc->scenario->indexers[Scenario::INDEXER_GEOMETRY].aabb_query(hfpc->transformed_aabb, cull_aabb);
			hfpc->scenario->indexers[Scenario::INDEXER_VOLUMES].aabb_query(hfpc->transformed_aabb, cull_aabb);

			for (int i = 0; i < (int)instance_cull_result.size(); i++) {
				Instance *instance = instance_cull_result[i];
				if (!instance || !((1 << instance->base_type) & (RSE::INSTANCE_GEOMETRY_MASK & (~(1 << RSE::INSTANCE_PARTICLES))))) { //all but particles to avoid self collision
					continue;
				}
				InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(instance->base_data);
				ERR_FAIL_NULL(geom->geometry_instance);
				scene_cull_result.geometry_instances.push_back(geom->geometry_instance);
			}

			scene_render->render_particle_collider_heightfield(hfpc->base, hfpc->transform, scene_cull_result.geometry_instances);
		}
		heightfield_particle_colliders_update_list.remove(heightfield_particle_colliders_update_list.begin());
	}
}

void RendererSceneCull::_update_dirty_instance(Instance *p_instance) const {
	static const bool diag_split = []() -> bool {
		String env = OS::get_singleton() ? OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS") : String();
		return env.to_float() > 0.0 && env.to_float() <= 20.0;
	}();
	const uint64_t t0 = unlikely(diag_split) ? OS::get_singleton()->get_ticks_usec() : 0;
	if (p_instance->update_aabb) {
		_update_instance_aabb(p_instance);
	}
	const uint64_t t1 = unlikely(diag_split) ? OS::get_singleton()->get_ticks_usec() : 0;

	if (p_instance->update_dependencies) {
		p_instance->dependency_tracker.update_begin();

		if (p_instance->base.is_valid()) {
			RSG::utilities->base_update_dependency(p_instance->base, &p_instance->dependency_tracker);
		}

		if (p_instance->material_override.is_valid()) {
			RSG::material_storage->material_update_dependency(p_instance->material_override, &p_instance->dependency_tracker);
		}

		if (p_instance->material_overlay.is_valid()) {
			RSG::material_storage->material_update_dependency(p_instance->material_overlay, &p_instance->dependency_tracker);
		}

		if (p_instance->base_type == RSE::INSTANCE_MESH) {
			int new_mat_count = RSG::mesh_storage->mesh_get_surface_count(p_instance->base);
			p_instance->materials.resize(new_mat_count);

			_instance_update_mesh_instance(p_instance);
		} else if (p_instance->base_type == RSE::INSTANCE_MULTIMESH) {
			RID mesh = RSG::mesh_storage->multimesh_get_mesh(p_instance->base);
			if (mesh.is_valid()) {
				int new_mat_count = RSG::mesh_storage->mesh_get_surface_count(mesh);
				p_instance->materials.resize(new_mat_count);
			}
		}

		if (p_instance->base_type == RSE::INSTANCE_PARTICLES) {
			// update the process material dependency

			RID particle_material = RSG::particles_storage->particles_get_process_material(p_instance->base);
			if (particle_material.is_valid()) {
				RSG::material_storage->material_update_dependency(particle_material, &p_instance->dependency_tracker);
			}
		}

		if ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) {
			InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(p_instance->base_data);

			bool can_cast_shadows = true;
			bool is_animated = false;
			bool ignores_depth = false;

			p_instance->instance_uniforms.materials_start();

			if (p_instance->cast_shadows == RSE::SHADOW_CASTING_SETTING_OFF) {
				can_cast_shadows = false;
			}

			if (p_instance->material_override.is_valid()) {
				if (!RSG::material_storage->material_casts_shadows(p_instance->material_override)) {
					can_cast_shadows = false;
				}
				is_animated = RSG::material_storage->material_is_animated(p_instance->material_override);
				ignores_depth = RSG::material_storage->material_ignores_depth(p_instance->material_override);
				p_instance->instance_uniforms.materials_append(p_instance->material_override);
			} else {
				if (p_instance->base_type == RSE::INSTANCE_MESH) {
					RID mesh = p_instance->base;

					if (mesh.is_valid()) {
						bool cast_shadows = false;

						for (int i = 0; i < p_instance->materials.size(); i++) {
							RID mat = p_instance->materials[i].is_valid() ? p_instance->materials[i] : RSG::mesh_storage->mesh_surface_get_material(mesh, i);

							if (!mat.is_valid()) {
								cast_shadows = true;
							} else {
								if (RSG::material_storage->material_casts_shadows(mat)) {
									cast_shadows = true;
								}

								if (RSG::material_storage->material_is_animated(mat)) {
									is_animated = true;
								}

								p_instance->instance_uniforms.materials_append(mat);

								ignores_depth = ignores_depth || RSG::material_storage->material_ignores_depth(mat);

								RSG::material_storage->material_update_dependency(mat, &p_instance->dependency_tracker);
							}
						}

						if (!cast_shadows) {
							can_cast_shadows = false;
						}
					}

				} else if (p_instance->base_type == RSE::INSTANCE_MULTIMESH) {
					RID mesh = RSG::mesh_storage->multimesh_get_mesh(p_instance->base);
					if (mesh.is_valid()) {
						bool cast_shadows = false;

						int sc = RSG::mesh_storage->mesh_get_surface_count(mesh);
						int ovr_count = p_instance->materials.size();
						for (int i = 0; i < sc; i++) {
							RID mat = (i < ovr_count && p_instance->materials[i].is_valid()) ? p_instance->materials[i] : RSG::mesh_storage->mesh_surface_get_material(mesh, i);

							if (!mat.is_valid()) {
								cast_shadows = true;

							} else {
								if (RSG::material_storage->material_casts_shadows(mat)) {
									cast_shadows = true;
								}
								if (RSG::material_storage->material_is_animated(mat)) {
									is_animated = true;
								}

								p_instance->instance_uniforms.materials_append(mat);

								ignores_depth = ignores_depth || RSG::material_storage->material_ignores_depth(mat);

								RSG::material_storage->material_update_dependency(mat, &p_instance->dependency_tracker);
							}
						}

						if (!cast_shadows) {
							can_cast_shadows = false;
						}

						RSG::utilities->base_update_dependency(mesh, &p_instance->dependency_tracker);
					}
				} else if (p_instance->base_type == RSE::INSTANCE_PARTICLES) {
					bool cast_shadows = false;

					int dp = RSG::particles_storage->particles_get_draw_passes(p_instance->base);

					for (int i = 0; i < dp; i++) {
						RID mesh = RSG::particles_storage->particles_get_draw_pass_mesh(p_instance->base, i);
						if (!mesh.is_valid()) {
							continue;
						}

						int sc = RSG::mesh_storage->mesh_get_surface_count(mesh);
						for (int j = 0; j < sc; j++) {
							RID mat = RSG::mesh_storage->mesh_surface_get_material(mesh, j);

							if (!mat.is_valid()) {
								cast_shadows = true;
							} else {
								if (RSG::material_storage->material_casts_shadows(mat)) {
									cast_shadows = true;
								}

								if (RSG::material_storage->material_is_animated(mat)) {
									is_animated = true;
								}

								p_instance->instance_uniforms.materials_append(mat);

								ignores_depth = ignores_depth || RSG::material_storage->material_ignores_depth(mat);

								RSG::material_storage->material_update_dependency(mat, &p_instance->dependency_tracker);
							}
						}
					}

					if (!cast_shadows) {
						can_cast_shadows = false;
					}
				}
			}

			if (p_instance->material_overlay.is_valid()) {
				can_cast_shadows = can_cast_shadows && RSG::material_storage->material_casts_shadows(p_instance->material_overlay);
				is_animated = is_animated || RSG::material_storage->material_is_animated(p_instance->material_overlay);
				ignores_depth = ignores_depth || RSG::material_storage->material_ignores_depth(p_instance->material_overlay);
				p_instance->instance_uniforms.materials_append(p_instance->material_overlay);
			}

			if (can_cast_shadows != geom->can_cast_shadows) {
				//ability to cast shadows change, let lights now
				if (!p_instance->no_raster_shadow) {
					mark_paired_lights_shadow_dirty_for_geom<Instance, InstanceData, InstanceGeometryData, HashSet<Instance *>, InstanceLightData>(p_instance, geom->lights);
				}

				geom->can_cast_shadows = can_cast_shadows;
			}

			if (is_animated != geom->material_is_animated) {
				mark_paired_lights_shadow_dirty_for_geom<Instance, InstanceData, InstanceGeometryData, HashSet<Instance *>, InstanceLightData>(nullptr, geom->lights);
			}
			geom->material_is_animated = is_animated;
			geom->material_ignores_depth = ignores_depth;
			if (p_instance->scenario && p_instance->array_index >= 0) {
				if (is_animated || p_instance->base_type == RSE::INSTANCE_PARTICLES || p_instance->skeleton.is_valid()) {
					p_instance->scenario->instance_data[p_instance->array_index].flags |= InstanceData::FLAG_ALWAYS_DYNAMIC_SHADOW;
				} else {
					p_instance->scenario->instance_data[p_instance->array_index].flags &= ~InstanceData::FLAG_ALWAYS_DYNAMIC_SHADOW;
				}
			}
			handle_static_shadow_dependency_update<Instance, InstanceData>(p_instance, is_animated, RSG::rasterizer ? RSG::rasterizer->get_frame_number() : 0);
			_visit_kept_again(p_instance);

			if (p_instance->instance_uniforms.materials_finish(p_instance->self)) {
				geom->geometry_instance->set_instance_shader_uniforms_offset(p_instance->instance_uniforms.location());
			}
		}

		if (p_instance->skeleton.is_valid()) {
			RSG::mesh_storage->skeleton_update_dependency(p_instance->skeleton, &p_instance->dependency_tracker);
		}

		p_instance->dependency_tracker.update_end();

		if ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) {
			InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(p_instance->base_data);
			ERR_FAIL_NULL(geom->geometry_instance);
			geom->geometry_instance->set_surface_materials(p_instance->materials);
		}
	}

	const uint64_t t2 = unlikely(diag_split) ? OS::get_singleton()->get_ticks_usec() : 0;
	p_instance->put_off_since_usec = 0;
	_instance_update_list.remove(&p_instance->update_item);

	UpdateTimes parts;
	update_times = unlikely(diag_split) ? &parts : nullptr;
	_update_instance(p_instance);
	update_times = nullptr;

	p_instance->teleported = false;
	p_instance->update_aabb = false;
	p_instance->update_dependencies = false;
	if (unlikely(diag_split)) {
		const uint64_t t3 = OS::get_singleton()->get_ticks_usec();
		static uint64_t s_win = 0;
		static uint64_t s_aabb = 0;
		static uint64_t s_deps = 0;
		static uint64_t s_upd = 0;
		static uint32_t s_n = 0;
		if (s_win == 0) {
			s_win = t3;
		}
		s_aabb += (t1 - t0);
		s_deps += (t2 - t1);
		s_upd += (t3 - t2);
		s_n++;
		enum UpdateKind {
			KIND_LIGHT,
			KIND_SKINNED,
			KIND_MESH,
			KIND_MULTIMESH,
			KIND_PARTICLES,
			KIND_OTHER,
			KIND_MAX,
		};
		struct KindTimes {
			uint32_t n = 0;
			uint32_t moved = 0;
			uint64_t head = 0;
			uint64_t tree = 0;
			uint64_t pair = 0;
			uint64_t pairs = 0;
			uint32_t wrong = 0;
			uint64_t checked = 0;
		};
		static KindTimes s_kinds[KIND_MAX];
		static const char *kind_names[KIND_MAX] = { "light", "skinned", "mesh", "multimesh", "particles", "other" };
		UpdateKind kind = KIND_OTHER;
		if (p_instance->base_type == RSE::INSTANCE_LIGHT) {
			kind = KIND_LIGHT;
		} else if (p_instance->base_type == RSE::INSTANCE_MESH) {
			kind = p_instance->mesh_instance.is_valid() ? KIND_SKINNED : KIND_MESH;
		} else if (p_instance->base_type == RSE::INSTANCE_MULTIMESH) {
			kind = KIND_MULTIMESH;
		} else if (p_instance->base_type == RSE::INSTANCE_PARTICLES) {
			kind = KIND_PARTICLES;
		}
		KindTimes &k = s_kinds[kind];
		static HashMap<RID, uint32_t> s_meshes;
		if (kind == KIND_MESH || kind == KIND_SKINNED || kind == KIND_MULTIMESH) {
			const RID mesh = kind == KIND_MULTIMESH ? RSG::mesh_storage->multimesh_get_mesh(p_instance->base) : p_instance->base;
			s_meshes[mesh]++;
		}
		k.n++;
		if (parts.pair_begin != 0) {
			k.moved++;
			k.head += parts.tree_begin - t2;
			k.tree += parts.pair_begin - parts.tree_begin;
			k.pair += parts.pair_end - parts.pair_begin;
			k.pairs += parts.pairs;
		} else {
			k.head += t3 - t2;
			k.checked += parts.found;
		}
		k.wrong += parts.pairs != parts.found;
		if (t3 - s_win >= 1000000u) {
			String kinds;
			for (int i = 0; i < KIND_MAX; i++) {
				if (s_kinds[i].n > 0) {
					kinds += vformat(" | %s n=%d moved=%d head=%.2f tree=%.2f pair=%.2f pairs=%d checked=%d wrong=%d", kind_names[i], s_kinds[i].n, s_kinds[i].moved, (double)s_kinds[i].head * 0.001, (double)s_kinds[i].tree * 0.001, (double)s_kinds[i].pair * 0.001, (int64_t)s_kinds[i].pairs, (int64_t)s_kinds[i].checked, s_kinds[i].wrong);
				}
				s_kinds[i] = KindTimes();
			}
			print_line(vformat("[GARDEN_DIRTY_KIND] ms per second%s", kinds));
			String names;
			for (int i = 0; i < 6 && !s_meshes.is_empty(); i++) {
				HashMap<RID, uint32_t>::Iterator most = s_meshes.begin();
				for (HashMap<RID, uint32_t>::Iterator E = s_meshes.begin(); E; ++E) {
					if (E->value > most->value) {
						most = E;
					}
				}
				names += vformat(" | %d %s", most->value, RSG::mesh_storage->mesh_get_path(most->key));
				s_meshes.remove(most);
			}
			s_meshes.clear();
			print_line("[GARDEN_DIRTY_MESH]" + names);
			print_line(vformat("[GARDEN_DIRTY_SPLIT] win_ms=%.0f n=%d aabb=%.2fms deps=%.2fms upd=%.2fms",
					(double)(t3 - s_win) * 0.001, (int)s_n, (double)s_aabb * 0.001, (double)s_deps * 0.001, (double)s_upd * 0.001));
			s_win = t3;
			s_aabb = 0;
			s_deps = 0;
			s_upd = 0;
			s_n = 0;
		}
	}
}

void RendererSceneCull::update_dirty_instances() const {
	const uint64_t inst_t0 = OS::get_singleton() ? OS::get_singleton()->get_ticks_usec() : 0;
	uint32_t inst_processed = 0;
	const bool waits_for_pipelines = GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/add_objects_when_pipelines_ready");
	_deferred_bounds.clear();
	if (waits_for_pipelines) {
		_new_instances_budget_usec = GLOBAL_GET_CACHED(float, "rendering/limits/forward_renderer/add_at_once_above_size") > 0.0f ? CLAMP((inst_t0 - _last_instance_update_usec) / 20, 1500u, 20000u) : 1500u;
		_new_instances_budget_usec = MAX(_new_instances_budget_usec, _least_new_instances_budget_usec);
	} else {
		_new_instances_budget_usec = UINT64_MAX;
	}
	_last_instance_update_usec = inst_t0;
	static const bool log_put_off = OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0;
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	SelfList<Instance>::List new_instances;
	SelfList<Instance>::List new_unseen_instances;
	const auto update_known_instances = [&]() {
		while (_instance_update_list.first()) {
			Instance *inst = _instance_update_list.first()->self();
			if (!inst->indexer_id.is_valid() && !inst->was_in_scene && !inst->pipeline_wait_item.in_list() && inst->known_until_frame < frame && (inst->base_type == RSE::INSTANCE_MESH || inst->base_type == RSE::INSTANCE_MULTIMESH)) {
				_instance_update_list.remove(&inst->update_item);
				(inst->visible && inst->scenario != nullptr ? new_instances : new_unseen_instances).add(&inst->update_item);
				continue;
			}
			if (unlikely(log_put_off) && inst_processed >= 64u && !inst->indexer_id.is_valid() && inst->visible && inst->scenario != nullptr && (inst->base_type == RSE::INSTANCE_MESH || inst->base_type == RSE::INSTANCE_MULTIMESH) && OS::get_singleton()->get_ticks_usec() - inst_t0 >= _new_instances_budget_usec) {
				_put_off_log.shown_again_late++;
			}
			_update_dirty_instance(inst);
			inst_processed++;
		}
	};
	update_known_instances();
	const uint64_t new_t0 = OS::get_singleton()->get_ticks_usec();
	uint32_t new_added = 0;
	while (SelfList<Instance> *E = new_instances.first()) {
		if (new_added >= LEAST_NEW_INSTANCES && OS::get_singleton()->get_ticks_usec() - new_t0 >= _new_instances_budget_usec) {
			break;
		}
		Instance *inst = E->self();
		new_instances.remove(E);
		_instance_update_list.add(E);
		if (inst->put_off_since_usec > 0u) {
			_put_off_log.longest_usec = MAX(_put_off_log.longest_usec, new_t0 - inst->put_off_since_usec);
		}
		_update_dirty_instance(inst);
		new_added++;
	}
	while (SelfList<Instance> *E = new_unseen_instances.first()) {
		if (OS::get_singleton()->get_ticks_usec() - new_t0 >= _new_instances_budget_usec) {
			break;
		}
		new_unseen_instances.remove(E);
		_instance_update_list.add(E);
		_update_dirty_instance(E->self());
	}
	if (unlikely(log_put_off) && new_added > 0u) {
		const uint64_t work_usec = OS::get_singleton()->get_ticks_usec() - new_t0;
		if (work_usec > _put_off_log.most_work_usec) {
			_put_off_log.most_work_usec = work_usec;
			_put_off_log.most_work_objects = new_added;
		}
	}
	update_known_instances();
	while (SelfList<Instance> *E = new_unseen_instances.first()) {
		new_unseen_instances.remove(E);
		_instance_update_list.add(E);
	}
	uint32_t put_off = 0;
	while (SelfList<Instance> *E = new_instances.first()) {
		Instance *inst = E->self();
		new_instances.remove(E);
		_instance_update_list.add(E);
		inst->put_off_since_usec = inst->put_off_since_usec > 0u ? inst->put_off_since_usec : inst_t0;
		put_off++;
		if (waits_for_pipelines) {
			if (inst->update_aabb) {
				_update_instance_aabb(inst);
			}
			_deferred_bounds.push_back(inst->transform.xform(inst->aabb));
		}
	}
	if (unlikely(log_put_off)) {
		_put_off_log.most_in_picture = MAX(_put_off_log.most_in_picture, put_off);
		_put_off_log.pictures += put_off > 0u ? 1u : 0u;
		if (inst_t0 - _put_off_log.printed_usec >= 1000000u) {
			if (_put_off_log.pictures > 0u || _put_off_log.shown_again_late > 0u || _put_off_log.most_work_usec > 0u) {
				print_line(vformat("[GARDEN_PUT_OFF] new objects waiting now=%d most in one picture=%d pictures with waiting=%d longest wait=%.1f ms, most work in one picture=%.2f ms for %d new objects, shown again when the time was used up=%d", put_off, _put_off_log.most_in_picture, _put_off_log.pictures, _put_off_log.longest_usec * 0.001, _put_off_log.most_work_usec * 0.001, _put_off_log.most_work_objects, _put_off_log.shown_again_late));
			}
			_put_off_log = PutOffLog();
			_put_off_log.printed_usec = inst_t0;
		}
	}

	// Update dirty resources after dirty instances as instance updates may affect resources.
	RSG::utilities->update_dirty_resources();

	if (_instance_pipeline_wait_list.first() != nullptr && _add_ready_instances()) {
		RSG::utilities->update_dirty_resources();
	}
	_publish_waiting_bounds();
}

void RendererSceneCull::set_new_instances_budget(int p_usec) {
	_least_new_instances_budget_usec = MAX(0, p_usec);
	scene_render->set_covered_by_loading_screen(p_usec > 0);
}

bool RendererSceneCull::_add_at_once(const Instance *p_instance) const {
	const float size = GLOBAL_GET_CACHED(float, "rendering/limits/forward_renderer/add_at_once_above_size");
	return size > 0.0f && (p_instance->object_id.is_null() || p_instance->transformed_aabb.get_longest_axis_size() > size);
}

void RendererSceneCull::_publish_waiting_bounds() const {
	if (_instance_pipeline_wait_list.first() == nullptr && _deferred_bounds.is_empty() && _waiting_bounds.is_empty()) {
		return;
	}
	MutexLock lock(_waiting_bounds_mutex);
	_waiting_bounds = _deferred_bounds;
	for (const SelfList<Instance> *E = _instance_pipeline_wait_list.first(); E != nullptr; E = E->next()) {
		_waiting_bounds.push_back(E->self()->transformed_aabb);
	}
}

bool RendererSceneCull::instance_waits_for_pipelines(RID p_instance) const {
	if (!instance_owner.owns(p_instance)) {
		return false;
	}
	const Instance *instance = instance_owner.get_address_unchecked(p_instance);
	return instance->self != p_instance || !instance->was_in_scene;
}

int RendererSceneCull::count_instances_waiting_for_pipelines(const AABB &p_box) const {
	MutexLock lock(_waiting_bounds_mutex);
	int count = 0;
	for (const AABB &bounds : _waiting_bounds) {
		count += p_box.intersects_inclusive(bounds);
	}
	return count + int(scene_render->leaves_out_surfaces(RSG::rasterizer->get_frame_number()));
}

void RendererSceneCull::_update_captures_around(const Instance *p_instance) const {
	struct MarkCapture {
		const RendererSceneCull *cull;
		_FORCE_INLINE_ bool operator()(void *p_data) {
			Instance *volume = (Instance *)p_data;
			if (volume->base_type == RSE::INSTANCE_REFLECTION_PROBE) {
				volume->scenario->instance_data[volume->array_index].flags |= InstanceData::FLAG_REFLECTION_PROBE_DIRTY;
			} else if (volume->base_type == RSE::INSTANCE_PARTICLES_COLLISION && RSG::particles_storage->particles_collision_is_heightfield(volume->base)) {
				cull->heightfield_particle_colliders_update_list.insert(volume);
			}
			return false;
		}
	};
	MarkCapture mark;
	mark.cull = this;
	p_instance->scenario->indexers[Scenario::INDEXER_VOLUMES].aabb_query(p_instance->transformed_aabb, mark);
}

bool RendererSceneCull::_add_ready_instances() const {
	const uint64_t start_usec = OS::get_singleton()->get_ticks_usec();
	scene_render->begin_pipelines_ready_checks();
	uint32_t added = 0;
	uint32_t waiting = 0;
	const uint64_t now_msec = OS::get_singleton()->get_ticks_msec();
	static const bool log_waiting = OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0;
	_adding_ready_instances = true;
	SelfList<Instance> *next = nullptr;
	for (SelfList<Instance> *E = _instance_pipeline_wait_list.first(); E != nullptr; E = next) {
		next = E->next();
		if (added >= 64u && (OS::get_singleton()->get_ticks_usec() - start_usec) >= _new_instances_budget_usec) {
			break;
		}
		Instance *inst = E->self();
		if (inst->scenario == nullptr || !inst->visible || inst->indexer_id.is_valid() || !((1 << inst->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
			_instance_pipeline_wait_list.remove(E);
			continue;
		}
		InstanceGeometryData *geom = static_cast<InstanceGeometryData *>(inst->base_data);
		if (inst->update_item.in_list() && inst->update_dependencies) {
			_adding_ready_instances = false;
			_update_dirty_instance(inst);
			_adding_ready_instances = true;
			if (inst->indexer_id.is_valid()) {
				_instance_pipeline_wait_list.remove(E);
				_update_captures_around(inst);
				added++;
				continue;
			}
		}
		if (!geom->geometry_instance->are_pipelines_ready() && now_msec - inst->pipeline_wait_start_msec < 30000u) {
			if (unlikely(log_waiting && !inst->pipeline_wait_reported && now_msec - inst->pipeline_wait_start_msec > 1000u)) {
				inst->pipeline_wait_reported = true;
				const Vector3 center = inst->transformed_aabb.get_center();
				print_line(vformat("[GARDEN_OBJECT_WAITS] over 1 s for its shaders: %s at (%.1f, %.1f, %.1f) object=%d", inst->base_type == RSE::INSTANCE_MESH ? RSG::mesh_storage->mesh_get_path(inst->base) : String("no mesh"), center.x, center.y, center.z, (int64_t)(uint64_t)inst->object_id));
			}
			waiting++;
			continue;
		}
		_instance_pipeline_wait_list.remove(E);
		_update_instance(inst);
		if (unlikely(inst->pipeline_wait_reported)) {
			print_line(vformat("[GARDEN_OBJECT_WAITS] added after %d ms, object=%d", (int64_t)(now_msec - inst->pipeline_wait_start_msec), (int64_t)(uint64_t)inst->object_id));
		}
		if (now_msec > inst->pipeline_wait_start_msec && inst->indexer_id.is_valid()) {
			_update_captures_around(inst);
		}
		added++;
	}
	_adding_ready_instances = false;
	if (unlikely(log_waiting) && waiting != _instances_waiting_logged) {
		print_line(vformat("[GARDEN_WAITING_OBJECTS] n=%d added=%d", (int)waiting, (int)added));
	}
	_instances_waiting_logged = waiting;
	return added > 0;
}

void RendererSceneCull::update() {
	static const uint64_t garden_upd_stall_usec = []() -> uint64_t {
		String env = OS::get_singleton() ? OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS") : String();
		return env.to_float() > 0.0 ? 3000 : 0;
	}();
	const uint64_t gu_t0 = unlikely(garden_upd_stall_usec > 0) ? OS::get_singleton()->get_ticks_usec() : 0;

	static uint32_t garden_bvh_opt_tick = 0;
	if ((garden_bvh_opt_tick++ & 3u) == 0u) {
		uint32_t rid_count = scenario_owner.get_rid_count();
		RID *rids = (RID *)alloca(sizeof(RID) * rid_count);
		scenario_owner.fill_owned_buffer(rids);
		for (uint32_t i = 0; i < rid_count; i++) {
			Scenario *s = scenario_owner.get_or_null(rids[i]);
			s->indexers[Scenario::INDEXER_GEOMETRY].optimize_incremental(indexer_update_iterations);
			s->indexers[Scenario::INDEXER_VOLUMES].optimize_incremental(indexer_update_iterations);
		}
	}
	const uint64_t gu_t1 = unlikely(garden_upd_stall_usec > 0) ? OS::get_singleton()->get_ticks_usec() : 0;
	scene_render->update();
	const uint64_t gu_t2 = unlikely(garden_upd_stall_usec > 0) ? OS::get_singleton()->get_ticks_usec() : 0;
	update_dirty_instances();
	const uint64_t gu_t3 = unlikely(garden_upd_stall_usec > 0) ? OS::get_singleton()->get_ticks_usec() : 0;
	render_particle_colliders();
	if (unlikely(garden_upd_stall_usec > 0)) {
		const uint64_t gu_t4 = OS::get_singleton()->get_ticks_usec();
		if ((gu_t4 - gu_t0) >= garden_upd_stall_usec) {
			print_line(vformat("[GARDEN_UPD_STALL] total=%.2fms opt=%.2fms sr_upd=%.2fms dirty_inst=%.2fms pcoll=%.2fms",
					(double)(gu_t4 - gu_t0) * 0.001,
					(double)(gu_t1 - gu_t0) * 0.001,
					(double)(gu_t2 - gu_t1) * 0.001,
					(double)(gu_t3 - gu_t2) * 0.001,
					(double)(gu_t4 - gu_t3) * 0.001));
		}
	}
}

bool RendererSceneCull::free(RID p_rid) {
	if (p_rid.is_null()) {
		return true;
	}

	if (scene_render->free(p_rid)) {
		return true;
	}

	if (camera_owner.owns(p_rid)) {
		camera_owner.free(p_rid);

	} else if (scenario_owner.owns(p_rid)) {
		Scenario *scenario = scenario_owner.get_or_null(p_rid);

		while (scenario->instances.first()) {
			instance_set_scenario(scenario->instances.first()->self()->self, RID());
		}
		scenario->instance_aabbs.reset();
		scenario->instance_data.reset();
		scenario->instance_visibility.reset();

		RSG::light_storage->shadow_atlas_free(scenario->reflection_probe_shadow_atlas);
		RSG::light_storage->reflection_atlas_free(scenario->reflection_atlas);
		scenario_owner.free(p_rid);
		RendererSceneOcclusionCull::get_singleton()->remove_scenario(p_rid);

	} else if (RendererSceneOcclusionCull::get_singleton() && RendererSceneOcclusionCull::get_singleton()->is_occluder(p_rid)) {
		RendererSceneOcclusionCull::get_singleton()->free_occluder(p_rid);
	} else if (instance_owner.owns(p_rid)) {
		Instance *instance = instance_owner.get_or_null(p_rid);
		if (instance->update_item.in_list()) {
			_instance_update_list.remove(&instance->update_item);
		}
		static const bool diag_free = []() -> bool {
			String env = OS::get_singleton() ? OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS") : String();
			return env.to_float() > 0.0 && env.to_float() <= 20.0;
		}();
		const uint64_t fd0 = unlikely(diag_free) ? OS::get_singleton()->get_ticks_usec() : 0;
		uint32_t fd_cnt = 0;
		const bool update_all = GLOBAL_GET_CACHED(bool, "rendering/limits/spatial_indexer/update_all_on_free");
		while (!update_all && !instance->visibility_dependencies.is_empty()) {
			instance_set_visibility_parent((*instance->visibility_dependencies.begin())->self, RID());
		}
		while (update_all && _instance_update_list.first()) {
			_update_dirty_instance(_instance_update_list.first()->self());
			fd_cnt++;
		}
		if (unlikely(diag_free) && fd_cnt > 0u) {
			const uint64_t fdt = OS::get_singleton()->get_ticks_usec() - fd0;
			if (fdt >= 2000u) {
				print_line(vformat("[GARDEN_FREE_DRAIN] ms=%.2f n=%d", (double)fdt * 0.001, (int)fd_cnt));
			}
		}

		instance_geometry_set_lightmap(p_rid, RID(), Rect2(), 0);
		instance_set_scenario(p_rid, RID());
		instance_set_base(p_rid, RID());
		instance_geometry_set_material_override(p_rid, RID());
		instance_geometry_set_material_overlay(p_rid, RID());
		instance_attach_skeleton(p_rid, RID());

		instance->instance_uniforms.free(instance->self);
		if (instance->update_item.in_list()) {
			_instance_update_list.remove(&instance->update_item);
		}
		instance->dependency_tracker.clear();

		instance_owner.free(p_rid);
	} else {
		return false;
	}

	return true;
}

TypedArray<Image> RendererSceneCull::bake_render_uv2(RID p_base, const TypedArray<RID> &p_material_overrides, const Size2i &p_image_size) {
	return scene_render->bake_render_uv2(p_base, p_material_overrides, p_image_size);
}

PackedByteArray RendererSceneCull::bake_render_area_light_atlas(const TypedArray<RID> &p_area_light_textures, const TypedArray<Rect2> &p_area_light_atlas_texture_rects, const Size2i &p_size, int p_mipmaps) {
	return scene_render->bake_render_area_light_atlas(p_area_light_textures, p_area_light_atlas_texture_rects, p_size, p_mipmaps);
}

void RendererSceneCull::update_visibility_notifiers() {
	SelfList<InstanceVisibilityNotifierData> *E = visible_notifier_list.first();
	while (E) {
		SelfList<InstanceVisibilityNotifierData> *N = E->next();

		InstanceVisibilityNotifierData *visibility_notifier = E->self();
		if (visibility_notifier->just_visible) {
			visibility_notifier->just_visible = false;

			RSG::utilities->visibility_notifier_call(visibility_notifier->base, true, RSG::threaded);
		} else {
			if (visibility_notifier->visible_in_frame != RSG::rasterizer->get_frame_number()) {
				visible_notifier_list.remove(E);

				RSG::utilities->visibility_notifier_call(visibility_notifier->base, false, RSG::threaded);
			}
		}

		E = N;
	}
}

/*******************************/
/* Passthrough to Scene Render */
/*******************************/

/* ENVIRONMENT API */

RendererSceneCull *RendererSceneCull::singleton = nullptr;

void RendererSceneCull::set_scene_render(RendererSceneRender *p_scene_render) {
	scene_render = p_scene_render;
	geometry_instance_pair_mask = scene_render->geometry_instance_get_pair_mask();
}

/* INTERPOLATION API */

void RendererSceneCull::update_interpolation_tick(bool p_process) {
	// MultiMesh: Update interpolation in storage.
	RSG::mesh_storage->update_interpolation_tick(p_process);
}

void RendererSceneCull::update_interpolation_frame(bool p_process) {
	// MultiMesh: Update interpolation in storage.
	RSG::mesh_storage->update_interpolation_frame(p_process);
}

void RendererSceneCull::set_physics_interpolation_enabled(bool p_enabled) {
	_interpolation_data.interpolation_enabled = p_enabled;
}

RendererSceneCull::RendererSceneCull() {
	render_pass = 1;
	singleton = this;

	for (float &alpha : RenderGeometryInstanceBase::fade_group_alpha) {
		alpha = 1.0f;
	}

	instance_cull_result.set_page_pool(&instance_cull_page_pool);
	instance_shadow_cull_result.set_page_pool(&instance_cull_page_pool);

	for (uint32_t i = 0; i < MAX_UPDATE_SHADOWS; i++) {
		render_shadow_data[i].instances.set_page_pool(&geometry_instance_cull_page_pool);
		render_shadow_data[i].static_instances.set_page_pool(&geometry_instance_cull_page_pool);
	}
	for (uint32_t i = 0; i < SDFGI_MAX_CASCADES * SDFGI_MAX_REGIONS_PER_CASCADE; i++) {
		render_sdfgi_data[i].instances.set_page_pool(&geometry_instance_cull_page_pool);
	}

	scene_cull_result.init(&rid_cull_page_pool, &geometry_instance_cull_page_pool, &instance_cull_page_pool);
	scene_cull_result_threads.resize(WorkerThreadPool::get_singleton()->get_thread_count());
	for (InstanceCullResult &thread : scene_cull_result_threads) {
		thread.init(&rid_cull_page_pool, &geometry_instance_cull_page_pool, &instance_cull_page_pool);
	}

	indexer_update_iterations = GLOBAL_GET("rendering/limits/spatial_indexer/update_iterations_per_frame");
	thread_cull_threshold = GLOBAL_GET("rendering/limits/spatial_indexer/threaded_cull_minimum_instances");
	cull_caller_helps = GLOBAL_GET("rendering/limits/spatial_indexer/caller_helps_workers");
	thread_cull_threshold = MAX(thread_cull_threshold, (uint32_t)WorkerThreadPool::get_singleton()->get_thread_count()); //make sure there is at least one thread per CPU
	RendererSceneOcclusionCull::HZBuffer::occlusion_jitter_enabled = GLOBAL_GET("rendering/occlusion_culling/jitter_projection");
	dithered_instance_fade = GLOBAL_GET("rendering/visibility/dithered_instance_fade");
	directional_shadow_static_cache_enabled = GLOBAL_DEF("rendering/lights_and_shadows/directional_shadow/static_cache_enabled", false);

	dummy_occlusion_culling = memnew(RendererSceneOcclusionCull);

	light_culler = memnew(RenderingLightCuller);

	bool tighter_caster_culling = GLOBAL_DEF("rendering/lights_and_shadows/tighter_shadow_caster_culling", true);
	light_culler->set_caster_culling_active(tighter_caster_culling);
	light_culler->set_light_culling_active(tighter_caster_culling);
}

RendererSceneCull::~RendererSceneCull() {
	instance_cull_result.reset();
	instance_shadow_cull_result.reset();

	for (uint32_t i = 0; i < MAX_UPDATE_SHADOWS; i++) {
		render_shadow_data[i].instances.reset();
		render_shadow_data[i].static_instances.reset();
	}
	for (uint32_t i = 0; i < SDFGI_MAX_CASCADES * SDFGI_MAX_REGIONS_PER_CASCADE; i++) {
		render_sdfgi_data[i].instances.reset();
	}

	scene_cull_result.reset();
	for (InstanceCullResult &thread : scene_cull_result_threads) {
		thread.reset();
	}
	scene_cull_result_threads.clear();

	memdelete(dummy_occlusion_culling);

	if (light_culler) {
		memdelete(light_culler);
		light_culler = nullptr;
	}
}
