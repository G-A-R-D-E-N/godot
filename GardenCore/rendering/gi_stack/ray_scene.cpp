/**************************************************************************/
/*  ray_scene.cpp                                                         */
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

#include "ray_scene.h"

#include "GardenCore/rendering/garden_render_hooks.h"
#include "GardenCore/rendering/gi_stack/gi_epochs.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "core/templates/hashfuncs.h"
#include "core/templates/sort_array.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_method.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"

#include <cfloat>
#include <cstring>

using namespace RendererRD;

RayScene *RayScene::singleton = nullptr;

bool RayScene::is_needed() {
	return GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ddgi/enabled") || GLOBAL_GET_CACHED(bool, "rendering/global_illumination/direct/enabled") || GLOBAL_GET_CACHED(bool, "rendering/global_illumination/rtgi/enabled") || GLOBAL_GET_CACHED(bool, "rendering/global_illumination/path_tracing/enabled");
}

void RayScene::release_unused() {
	if (singleton && !is_needed()) {
		singleton->_release();
	}
}

static bool _alpha_texture_live(RID p_texture) {
	return TextureStorage::get_singleton()->owns_texture(p_texture);
}

RayScene::RayScene() {
	singleton = this;
	_init_budget_settings();
	alpha_enabled = GLOBAL_GET("rendering/global_illumination/ray_scene/alpha_test");
	alpha_store.set_liveness(&_alpha_texture_live);
	RD::TextureFormat emission_format;
	emission_format.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
	emission_format.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
	emission_format.width = 1;
	emission_format.height = 1;
	emission_format.array_layers = 2;
	emission_format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;
	emission_dummy = RD::get_singleton()->texture_create(emission_format, RD::TextureView());
	RD::get_singleton()->set_resource_name(emission_dummy, "Ray Scene Emission Dummy");
	if (emission_dummy.is_valid()) {
		for (int64_t layer = 0; layer < 2; layer++) {
			RD::get_singleton()->texture_update(emission_dummy, layer, Vector<uint8_t>({ 255, 255, 255, 255 }));
		}
	}
	RD::TextureFormat room_format;
	room_format.format = RD::DATA_FORMAT_R8_UNORM;
	room_format.width = 1;
	room_format.height = 1;
	room_format.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;
	room_grid_dummy = RD::get_singleton()->texture_create(room_format, RD::TextureView());
	RD::get_singleton()->set_resource_name(room_grid_dummy, "Ray Scene Room Grid Dummy");
	if (room_grid_dummy.is_valid()) {
		RD::get_singleton()->texture_update(room_grid_dummy, 0, Vector<uint8_t>({ 0 }));
	}
}

RayScene::~RayScene() {
	_print_tlas_rebuilds(true);
	sharc_cache.release();
	_hw_free();
	_free_buffers();
	for (RID *rid : { &emission_dummy, &room_grid_dummy }) {
		if (rid->is_valid()) {
			RD::get_singleton()->free_rid(*rid);
			*rid = RID();
		}
	}
	singleton = nullptr;
}

void RayScene::_free_buffers() {
	RID *owned[] = { &blas_node_buffer, &triangle_buffer, &instance_buffer, &tlas_node_buffer, &material_buffer, &light_buffer, &direct_light_energy_buffer, &direct_light_exclude_buffer, &emitter_cdf_buffer, &scene_data_buffer, &light_grid_offset_buffer, &light_grid_entry_buffer, &triangle_uv_buffer, &triangle_emitter_buffer };
	for (RID *rid : owned) {
		if (rid->is_valid()) {
			RD::get_singleton()->free_rid(*rid);
			*rid = RID();
		}
	}
	blas_node_capacity = 0;
	triangle_capacity = 0;
	triangle_uv_capacity = 0;
	triangle_emitter_capacity = 0;
	instance_capacity = 0;
	tlas_node_capacity = 0;
	material_capacity = 0;
	light_capacity = 0;
	light_grid_offset_capacity = 0;
	light_grid_entry_capacity = 0;
	direct_light_energy_capacity = 0;
	direct_light_exclude_capacity = 0;
	emitter_cdf_capacity = 0;
}

void RayScene::_release() {
	MutexLock lock(mesh_mutex);
	if (meshes.is_empty() && scene_data_buffer.is_null()) {
		return;
	}
	_feed_stop();
	_hw_free();
	_free_buffers();
	sharc_cache.release();
	alpha_store.release();
	backend_requested = -1;

	meshes.clear();
	assembled_meshes.reset();
	assembly_dirty = false;
	dead_assembled_triangles = 0;
	material_cache.clear();
	shell_ranges.clear();
	direct_energy_by_pad.clear();
	geometry_records.clear();
	geometry_records_source = 0;
	geometry_on = false;
	geometry_added.reset();
	geometry_removed.reset();
	hw_skinned.reset();
	skinned_moved.reset();
	moved_state = MovedState();
	placed_instances.reset();

	sorted_instances.reset();
	skinned_candidates_scratch.reset();
	referenced_scratch.reset();
	skinned_characters_scratch.reset();
	shell_geometry_scratch.clear();
	primitives_scratch.reset();
	emitter_sources_scratch.reset();
	scene_hashes_scratch.reset();
	instance_sources_scratch.reset();
	blas_nodes.reset();
	triangles.reset();
	instances.reset();
	materials.reset();
	lights.reset();
	local_lights.reset();
	tlas_nodes.reset();
	tlas_instance_order.reset();
	scene_members.reset();
	local_ids.reset();
	last_candidates.reset();
	instance_mesh_names.reset();
	instance_mesh_positions.reset();

	instance_signature = 0;
	material_buffer_hash = 0;
	material_buffer_uploaded.reset();
	light_buffer_hash = 0;
	light_buffer_uploaded.reset();
	direct_light_energy_hash = 0;
	direct_light_energy_uploaded.reset();
	direct_light_energy_scratch.reset();
	direct_light_exclude_hash = 0;
	direct_light_exclude_uploaded.reset();
	direct_light_exclude_scratch.reset();
	emitter_cdf_generation = 0;
	emitter_cdf_count = 0;
	emitter_cdf_proxy_traced = false;

	light_grid_offsets.reset();
	light_grid_entries.reset();
	light_grid_shape.reset();
	light_grid_shape_scratch.reset();
	light_grid_cell_setting = -1.0f;
	light_grid_on = false;
	light_grid_built = false;

	triangle_emitters.reset();
	emitter_inputs = EmitterInputs();
	emitter_inputs_scratch = EmitterInputs();
	triangle_emitter_count = 0;
	triangle_emitters_capped = false;
	triangle_emitters_built = false;
	uploaded_proxy_emitters_traced = false;
	room_grid_source = RID();
	room_grid_texture = RID();
	room_grid_origin = Vector4();
	emitter_room_grid = EmitterRoomGrid();
	emitter_room_grid_read = RID();
	emitter_room_grid_read_origin = Vector4();
	emitter_room_grid_read_done = false;
	emitter_room_count = 0;
	emitter_room_starts.reset();
	emitter_room_table_generation++;
	structure_generation++;
}

static float _param_float(const Variant &p_value, float p_default) {
	return (p_value.get_type() == Variant::FLOAT || p_value.get_type() == Variant::INT) ? float(p_value) : p_default;
}

static float _instance_float(int32_t p_offset, int32_t p_index) {
	if (p_offset < 0 || p_index < 0) {
		return 1.0f;
	}
	float value = 1.0f;
	return MaterialStorage::get_singleton()->global_shader_parameters_instance_read_float(p_offset + p_index, value) ? value : 1.0f;
}

static bool _instance_color(int32_t p_offset, int32_t p_index, Color &r_color) {
	if (p_offset < 0 || p_index < 0) {
		return false;
	}
	return MaterialStorage::get_singleton()->global_shader_parameters_instance_read_vec4(p_offset + p_index, r_color) && r_color.a > 0.0f;
}

static float light_pick_cell() {
	const int cell = GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/light_pick_cell");
	return (cell == 8 || cell == 32 || cell == 64) ? float(cell) : 16.0f;
}

bool RayScene::shell_material_range(RID p_instance, uint32_t &r_offset, uint32_t &r_count) const {
	const ShellRange *range = shell_ranges.getptr(p_instance);
	if (!range || range->count == 0) {
		return false;
	}
	r_offset = range->offset;
	r_count = range->count;
	return true;
}

void RayScene::update(const PagedArray<RenderGeometryInstance *> &p_instances, const PagedArray<RID> &p_lights, const Vector<RID> &p_directional_lights, RID p_camera_attributes, const Vector3 &p_camera_position, uint64_t p_source) {
	MutexLock lock(mesh_mutex);
	if (!is_needed()) {
		return;
	}
	feed_log_mode = CLAMP(int(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/debug_dirty_feed")), 0, 2);
	if (feed_log_mode != 0) {
		acquire_dirty_feed(FEED_DEBUG);
	} else if (feed_consumers.get() & FEED_DEBUG) {
		release_dirty_feed(FEED_DEBUG);
	}
	const bool feed_on = feed_consumers.get() != 0;
	if (feed_on) {
		feed_update_start = OS::get_singleton()->get_ticks_usec();
	}
	_backend_tick();
	const bool rtgi_on = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/rtgi/enabled");
	const bool alpha_on = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/alpha_test");
	alpha_edge = alpha_on != alpha_enabled;
	if (alpha_edge) {
		alpha_enabled = alpha_on;
		alpha_generation++;
		if (alpha_generation == 0) {
			alpha_generation = 1;
		}
	}

	const Vector3 snapped = (p_camera_position / ANCHOR_GRID).floor() * ANCHOR_GRID;
	const bool anchor_moved = snapped != anchor;
	anchor = snapped;
	if (anchor_moved || GIEpochs::get_singleton()->get(GIEpochs::SOURCE_ORIGIN) == 0) {
		GIEpochs::get_singleton()->bump(GIEpochs::SOURCE_ORIGIN);
		if (anchor_moved) {
			sharc_cache.request_clear();
		}
	}

	sorted_instances.resize(p_instances.size());
	for (uint32_t i = 0; i < p_instances.size(); i++) {
		sorted_instances[i] = p_instances[i];
	}
	sorted_instances.sort();

	hw_skinned.clear();
	skinned_moved.clear();
	const bool dynamic_ray_user = rtgi_on || GLOBAL_GET_CACHED(bool, "rendering/global_illumination/direct/enabled") || GLOBAL_GET_CACHED(int, "rendering/environment/ssgi/backend") == 1 || GLOBAL_GET_CACHED(int, "rendering/environment/screen_space_reflection/backend") == 1;
	const uint32_t skinned_cap = (accel && dynamic_ray_user) ? uint32_t(MAX(0, int(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/skinned_instances")))) : 0u;
	const real_t skinned_reach = MAX(real_t(0.0), real_t(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ray_scene/skinned_distance")));
	const real_t skinned_reach2 = skinned_reach * skinned_reach;
	const bool skinned_hits = skinned_cap > 0 && GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/skinned_hits") && RD::get_singleton()->has_feature(RD::SUPPORTS_RAY_TRACING_POSITION_FETCH);
	LocalVector<SkinnedCandidate> &skinned_candidates = skinned_candidates_scratch;
	skinned_candidates.clear();

	LocalVector<RID> &referenced = referenced_scratch;
	referenced.clear();
	const bool need_assembly = _prepare_referenced_meshes(p_camera_position, skinned_cap, skinned_reach2, referenced, skinned_candidates);
	skinned_candidates.sort();
	HashSet<RID> &skinned_characters = skinned_characters_scratch;
	skinned_characters.clear();
	MeshStorage *skin_storage = MeshStorage::get_singleton();
	for (const SkinnedCandidate &candidate : skinned_candidates) {
		if (!skinned_characters.has(candidate.skeleton)) {
			if (skinned_characters.size() >= skinned_cap) {
				continue;
			}
			skinned_characters.insert(candidate.skeleton);
		}
		hw_skinned.insert(candidate.geometry);
		skin_storage->mesh_instance_check_for_update(static_cast<RenderGeometryInstanceBase *>(candidate.geometry)->mesh_instance);
	}
	if (!hw_skinned.is_empty()) {
		skin_storage->update_mesh_instances();
	}
	if (need_assembly) {
		_assemble(referenced);
	}
	if (accel) {
		_hw_begin();
	}

	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	const bool collect_instance_names = !ray_scene_instance_table_printed && GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/print_instances");
	instances.clear();
	placed_instances.clear();
	instance_mesh_names.clear();
	instance_mesh_positions.clear();
	materials.clear();
	memset(albedo_sources, 0, sizeof(albedo_sources));
	additive_skipped = 0;
	emission_scale = _param_float(MaterialStorage::get_singleton()->global_shader_parameter_get_internal(SNAME("openpbr_emission_scale")), 1.0f);
	const Variant atlas_value = MaterialStorage::get_singleton()->global_shader_parameter_get_internal(SNAME("ray_emission_atlas"));
	const Variant::Type atlas_type = atlas_value.get_type();
	const RID atlas_rid = (atlas_type == Variant::RID || atlas_type == Variant::OBJECT) ? RID(atlas_value) : RID();
	const RID atlas = atlas_rid.is_valid() ? TextureStorage::get_singleton()->texture_get_rd_texture(atlas_rid) : RID();
	const uint32_t atlas_layers = atlas.is_valid() ? RD::get_singleton()->texture_get_format(atlas).array_layers : 0;
	if (atlas != emission_texture_array || atlas_layers != emission_texture_count) {
		emission_texture_array = atlas;
		emission_texture_count = atlas_layers;
		print_line(vformat("Ray scene emission atlas: %d layers, hit emission texel %s", emission_texture_count, GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/hit_emission_texel") ? "on" : "off"));
	}
	skip_additive = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/skip_additive_surfaces");
	shell_ranges.clear();
	HashMap<RenderGeometryInstance *, RID> &shell_geometry = shell_geometry_scratch;
	shell_geometry.clear();
	const HashMap<RID, uint32_t> &shells = LightStorage::get_singleton()->get_direct_shells();
	if (!shells.is_empty()) {
		for (const KeyValue<RID, uint32_t> &shell : shells) {
			RenderGeometryInstance *geometry = RSG::scene->instance_get_geometry_instance(shell.key);
			if (geometry) {
				shell_geometry.insert(geometry, shell.key);
			}
		}
	}
	if (feed_on || feed_was_on) {
		_feed_begin();
	}
	_geometry_begin(p_source);
	alpha_counts = AlphaCounts();
	alpha_store.configure(uint32_t(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/max_alpha_layers")), uint32_t(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/alpha_layer_size")), uint64_t(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/alpha_fill_texels_per_frame")));
	const uint64_t current_frame = RSG::rasterizer->get_frame_number();
	alpha_store.begin_update(current_frame);
	_sync_material_cache_globals(current_frame);
	LocalVector<BuildPrimitive> &primitives = primitives_scratch;
	primitives.clear();
	uint32_t signature = HASH_MURMUR3_SEED;
	uint64_t scene_signature = 0;
	uint32_t emitter_state = HASH_MURMUR3_SEED;
	uint32_t emission_state = HASH_MURMUR3_SEED;
	LocalVector<TriangleEmitterSource> &emitter_sources = emitter_sources_scratch;
	emitter_sources.clear();
	LocalVector<uint32_t> &scene_hashes = scene_hashes_scratch;
	scene_hashes.clear();
	LocalVector<InstanceSource> &instance_sources = instance_sources_scratch;
	instance_sources.clear();
	scene_members.clear();
	for (uint32_t i = 0; i < sorted_instances.size(); i++) {
		RenderGeometryInstanceBase *geometry = static_cast<RenderGeometryInstanceBase *>(sorted_instances[i]);
		if (!geometry->data || geometry->data->base_type != RSE::INSTANCE_MESH) {
			continue;
		}
		const bool skeletal = geometry->data->skeleton.is_valid();
		if (skeletal && !hw_skinned.has(sorted_instances[i])) {
			continue;
		}
		const RID mesh_rid = geometry->data->base;
		MeshEntry *mesh = meshes.getptr(mesh_rid);
		if (!mesh || !mesh->built || !mesh->assembled) {
			continue;
		}
		if (skeletal) {
			bool posed_now = false;
			for (uint32_t s = 0; s < mesh->surface_count && !posed_now; s++) {
				uint64_t last_change = 0;
				posed_now = mesh_storage->mesh_instance_surface_get_deformed_buffer(geometry->mesh_instance, s, last_change).is_valid() && last_change == RSG::rasterizer->get_frame_number();
			}
			if (posed_now) {
				skinned_moved.push_back(geometry->transformed_aabb.grow(0.1));
			}
		}
		if (instances.size() >= (TLAS_LEAF_SIZE << TLAS_MAX_DEPTH)) {
			break;
		}

		Transform3D transform = geometry->transform;
		transform.origin -= anchor;
		const Transform3D inverse = transform.affine_inverse();

		Instance instance = {};
		MaterialStorage::store_transform_transposed_3x4(inverse, instance.world_to_object);
		instance.blas_root = mesh->node_offset;
		instance.material_offset = materials.size();
		instance.layer_mask = geometry->layer_mask;
		if (!shell_geometry.is_empty()) {
			const RID *shell = shell_geometry.getptr(sorted_instances[i]);
			if (shell) {
				ShellRange range;
				range.offset = instance.material_offset;
				range.count = mesh->surface_count;
				shell_ranges.insert(*shell, range);
			}
		}
		const uint32_t cast_flags = (skeletal && !skinned_hits) ? (uint32_t(MATERIAL_FLAG_SHADOW_ONLY) | (shadow_cast_flags(geometry->data->cast_shadows) & uint32_t(MATERIAL_FLAG_SHADOW_TWO_SIDED))) : shadow_cast_flags(geometry->data->cast_shadows, geometry->data->ray_scene_occluder);
		uint64_t material_candidates = 0;
		uint64_t candidates = 0;
		uint64_t alpha_split = 0;
		uint32_t feed_state = hash_murmur3_one_32(geometry->layer_mask);
		bool instance_proxied = false;
		float instance_window_range = 0.0f;

		for (uint32_t s = 0; s < mesh->surface_count; s++) {
			RID material = geometry->data->material_override;
			if (material.is_null() && s < uint32_t(geometry->data->surface_materials.size())) {
				material = geometry->data->surface_materials[s];
			}
			if (material.is_null()) {
				material = mesh_storage->mesh_surface_get_material(mesh_rid, s);
			}
			CachedMaterial *cached = _resolve_cached_material(material, mesh_rid, s, current_frame);
			materials.push_back(cached->entry);
			if ((cached->entry.flags & MATERIAL_ALPHA_MASK) != 0) {
				_alpha_instance(*mesh, s, materials[materials.size() - 1]);
			}
			materials[materials.size() - 1].flags |= slot_cast_flags(materials[materials.size() - 1].flags, cast_flags);
			feed_state = feed_surface_state(feed_state, materials[materials.size() - 1].flags, materials[materials.size() - 1].coverage);
			if (accel) {
				material_candidates |= surface_candidates(s, cached->entry.flags);
				candidates |= surface_candidates(s, materials[materials.size() - 1].flags);
				alpha_split |= alpha_split_bits(s, cached->entry.flags, cached->alpha_flags);
			}
			const float instance_scale = _instance_float(geometry->shader_uniforms_offset, cached->scale_index);
			const float instance_bounce = _instance_float(geometry->shader_uniforms_offset, cached->bounce_index);
			if (instance_bounce <= 0.0f) {
				instance_proxied = true;
				materials[materials.size() - 1].flags |= MATERIAL_FLAG_PROXIED_EMISSION;
			}
			Color placed;
			const bool has_placed = _instance_color(geometry->shader_uniforms_offset, cached->color_index, placed);
			if (has_placed) {
				instance_window_range = MAX(instance_window_range, placed.a);
			}
			if (has_placed && cached->emission_color_luminance > 0.0f && cached->entry.emission_texture == 0) {
				Material &instance_material = materials[materials.size() - 1];
				const float nits = instance_material.emission_mean_luminance / cached->emission_color_luminance;
				instance_material.emission[0] = placed.r * nits;
				instance_material.emission[1] = placed.g * nits;
				instance_material.emission[2] = placed.b * nits;
				instance_material.emission_mean_luminance = 0.2126f * instance_material.emission[0] + 0.7152f * instance_material.emission[1] + 0.0722f * instance_material.emission[2];
			}
			const float factor = MAX(instance_scale, 0.0f);
			if (factor != 1.0f) {
				Material &instance_material = materials[materials.size() - 1];
				for (int k = 0; k < 3; k++) {
					instance_material.emission[k] *= factor;
				}
				instance_material.emission_mean_luminance *= factor;
				instance_material.emission_texel_scale *= factor;
			}
		}
		bool instance_emissive = false;
		for (uint32_t s = instance.material_offset; s < materials.size(); s++) {
			const Material &surface_material = materials[s];
			const bool emissive = surface_material.emission[0] > 0.0f || surface_material.emission[1] > 0.0f || surface_material.emission[2] > 0.0f || surface_material.emission_texture != 0;
			instance_emissive = instance_emissive || emissive;
			emitter_state = hash_murmur3_one_32(emissive ? 1u : 0u, emitter_state);
			emission_state = hash_murmur3_buffer(surface_material.emission, sizeof(surface_material.emission), emission_state);
			emission_state = hash_murmur3_one_32(surface_material.emission_texture, emission_state);
			emission_state = hash_murmur3_one_32(surface_material.emission_flags, emission_state);
			emission_state = hash_murmur3_one_float(surface_material.emission_mean_luminance, emission_state);
			emission_state = hash_murmur3_one_float(surface_material.emission_texel_scale, emission_state);
		}
		if (instance_emissive && !skeletal) {
			emitter_state = hash_murmur3_one_32(instance_proxied ? 1u : 0u, emitter_state);
			emitter_state = hash_murmur3_one_float(instance_window_range, emitter_state);
			TriangleEmitterSource emitter_source;
			emitter_source.transform = transform;
			emitter_source.mesh = mesh_rid;
			emitter_source.instance = instances.size();
			emitter_source.material_offset = instance.material_offset;
			emitter_source.surface_count = mesh->surface_count;
			emitter_source.proxied = instance_proxied;
			emitter_source.window_range = instance_window_range;
			emitter_sources.push_back(emitter_source);
		}
		bool hw_instance_usable = true;
		if (accel) {
			if (hw_split_stale(mesh->hw_generation, mesh->hw_alpha_on, alpha_enabled, alpha_split)) {
				mesh->hw_generation = 0;
				mesh->hw_region = 0;
			}
			const bool hw_fresh = mesh->hw_generation == 0;
			_hw_instance(mesh_rid, *mesh, material_candidates, candidates, transform, instance, skeletal ? geometry->mesh_instance : RID());
			if (hw_fresh) {
				mesh->hw_alpha_on = alpha_enabled;
			}
			hw_instance_usable = hw_usable[hw_usable.size() - 1] != 0;
		}

		if (feed_on) {
			_feed_observe(geometry, geometry->transform, mesh_rid, *mesh, hw_instance_usable, feed_state);
		}
		if (geometry_on) {
			_geometry_observe(geometry, geometry->transform, mesh_rid, *mesh, hw_instance_usable, feed_state, !skeletal);
		}
		instance_sources.push_back({ mesh, geometry });
		if (collect_instance_names) {
			instance_mesh_names.push_back(MeshStorage::get_singleton()->mesh_get_path(mesh_rid));
			instance_mesh_positions.push_back(geometry->transform.origin);
		}
		instances.push_back(instance);
		PlacedInstance placed_instance;
		placed_instance.owner = geometry;
		memcpy(placed_instance.world_to_object, instance.world_to_object, sizeof(instance.world_to_object));
		placed_instance.box = mesh->aabb;
		placed_instances.push_back(placed_instance);
		signature = hash_murmur3_buffer(&instance, sizeof(Instance), signature);

		uint32_t scene_hash = hash_murmur3_one_64(mesh_rid.get_id());
		scene_hash = hash_murmur3_buffer(&geometry->transform, sizeof(Transform3D), scene_hash);
		scene_hash = hash_murmur3_one_32(geometry->layer_mask, scene_hash);
		scene_hash = hash_murmur3_one_32(mesh->build_serial, scene_hash);
		scene_hash = hash_murmur3_buffer(materials.ptr() + instance.material_offset, sizeof(Material) * mesh->surface_count, scene_hash);
		scene_hashes.push_back(scene_hash);
		scene_members.push_back(GISceneTracker::member_key(sorted_instances[i], mesh_rid.get_id()));
	}
	alpha_store.update(alpha_enabled);
	for (uint32_t i = 0; i < instances.size(); i++) {
		uint32_t scene_hash = scene_hashes[i];
		if (alpha_enabled) {
			const uint32_t end = i + 1u < instances.size() ? instances[i + 1u].material_offset : materials.size();
			for (uint32_t s = instances[i].material_offset; s < end; s++) {
				const uint32_t index = materials[s].flags >> MATERIAL_ALPHA_SHIFT;
				if (index != 0) {
					scene_hash = alpha_far_hash(scene_hash, alpha_store.get_entry(index));
					const uint64_t revision = alpha_store.get_content_revision(index);
					if (revision != 0) {
						scene_hash = hash_murmur3_one_64(revision, scene_hash);
					}
				}
			}
		}
		scene_signature = GISceneTracker::add_instance(scene_signature, scene_hash);
	}
	scene_signature = alpha_scene_signature(scene_signature, alpha_enabled);
	const GISceneTracker::Change scene_change = scene_tracker.update(scene_signature, scene_members);
	GIEpochs::get_singleton()->apply(scene_change);
	if (scene_change.world) {
		sharc_cache.request_clear();
	}
	if (alpha_enabled) {
		_print_alpha();
	}

	const bool rebuilt = signature != instance_signature || anchor_moved || need_assembly || tlas_node_buffer.is_null();
	if (rebuilt) {
		primitives.resize(instance_sources.size());
		for (uint32_t i = 0; i < instance_sources.size(); i++) {
			Transform3D t = instance_sources[i].geometry->transform;
			t.origin -= anchor;
			const AABB bounds = t.xform(instance_sources[i].mesh->aabb);
			BuildPrimitive &primitive = primitives[i];
			for (int k = 0; k < 3; k++) {
				primitive.bmin[k] = bounds.position[k];
				primitive.bmax[k] = bounds.position[k] + bounds.size[k];
				primitive.centroid[k] = bounds.position[k] + bounds.size[k] * 0.5f;
			}
			primitive.index = i;
		}
		_rebuild_tlas(primitives, signature);
	}

	_poll_room_grid();
	const bool emitters_dirty = !triangle_emitters_built || rebuilt || emitter_state != triangle_emitter_state;
	if (emitters_dirty && _emitter_inputs_changed(emitter_sources, tlas_instance_order)) {
		_update_triangle_emitters(emitter_sources, tlas_instance_order);
		triangle_emitters_built = true;
	}
	triangle_emitter_state = emitter_state;
	if (emitters_dirty || emission_state != triangle_emitter_emission_state) {
		triangle_emitter_emission_state = emission_state;
		triangle_emitter_generation++;
	}

	const int64_t additive_state = skip_additive ? int64_t(additive_skipped) : -1;
	if (additive_state != reported_additive_state) {
		reported_additive_state = additive_state;
		print_line(vformat("Ray scene additive skip: %s, %d materials skipped.", skip_additive ? "on" : "off", additive_skipped));
	}

	const bool materials_changed = _upload_materials_if_changed();

	const bool physical_units = GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/use_physical_light_units");
	const float exposure = p_camera_attributes.is_valid() ? RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_camera_attributes) : 1.0f;
	const double inv_exposure = exposure > 0.0f ? 1.0 / double(exposure) : 0.0;
	if (sharc_exposure != exposure) {
		// The cache holds light that is already exposed.
		sharc_exposure = exposure;
		sharc_cache.request_clear();
	}
	max_lights = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/max_lights"), int(MIN_LIGHTS), int(MAX_CANDIDATE_LIGHTS)));
	reserved_area_lights = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/reserved_area_lights"), 0, int(max_lights)));
	const bool stable = GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/light_pick_mode") == LIGHT_PICK_STABLE;
	const float cell = light_pick_cell();
	_pick_settings(cell, stable);
	const bool verbose = OS::get_singleton()->is_stdout_verbose();
	const bool reset_on = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ddgi/light_change_reset");
	update_serial++;
	lights.clear();
	local_lights.clear();
	local_ids.clear();
	cloud_mapped_mask = 0;
	light_list_trimmed = false;
	census = LightCensus();
	const uint32_t fired_before = _light_tracker_begin(reset_on, RSG::rasterizer->get_frame_number());
	direct_energy_by_pad.clear();
	tracker_region = tracker_region_for(stable, p_camera_position, region_half);
	const Variant debug_near_var = ProjectSettings::get_singleton()->get_setting("rendering/global_illumination/ray_scene/debug_emitters_near", Variant());
	const bool has_debug_near = debug_near_var.get_type() == Variant::VECTOR3;
	const Vector3 debug_near_world = has_debug_near ? Vector3(debug_near_var) : Vector3();
	const float debug_near_radius = has_debug_near ? float(ProjectSettings::get_singleton()->get_setting("rendering/global_illumination/ray_scene/debug_emitters_radius", 8.0)) : 8.0f;
	const Vector3 *debug_near_ptr = has_debug_near ? &debug_near_world : nullptr;
	for (const RID &light_instance : p_directional_lights) {
		_pack_light(light_instance, physical_units, exposure, max_lights, lights, nullptr, debug_near_ptr, debug_near_radius);
	}
	for (uint32_t i = 0; i < p_lights.size(); i++) {
		_pack_light(p_lights[i], physical_units, exposure, stable ? UINT32_MAX : MAX_CANDIDATE_LIGHTS, local_lights, stable ? &local_ids : nullptr, debug_near_ptr, debug_near_radius);
	}
	uint32_t cand_in = 0;
	uint32_t cand_out = 0;
	uint32_t cand_changed = 0;
	if (verbose) {
		_candidate_changes(inv_exposure, cand_in, cand_out, cand_changed);
	}
	const uint32_t cand = local_lights.size();
	light_list_trimmed |= lights.size() + cand > max_lights;
	const Vector3i cell_key = pick_cell_key(p_camera_position, cell);
	PickCensus pick;
	int64_t slot_index = -1;
	if (stable) {
		const uint32_t slot = region_recorded && region_camera == p_camera_position ? region_slot : match_slot(pick_state, p_camera_position, cell, update_serial);
		region_recorded = false;
		PickParams params;
		for (int k = 0; k < 3; k++) {
			params.cell_origin[k] = real_t(double(cell_key[k]) * double(cell) - double(anchor[k]));
		}
		params.cell_size = cell;
		params.slot = slot;
		params.keep = max_lights - MIN(lights.size(), max_lights);
		params.reserved_area = reserved_area_lights;
		params.keep_share = MAX(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ray_scene/light_keep_share"), 0.0f);
		const float keep_distance = GLOBAL_GET_CACHED(float, "rendering/global_illumination/ray_scene/light_keep_distance");
		params.keep_distance = keep_distance < 0.0f ? cell : keep_distance;
		params.inv_exposure = inv_exposure;
		params.want_held = verbose;
		LocalVector<uint32_t> selected;
		pick_lights(local_lights, local_ids, params, pick_state, selected, pick);
		LocalVector<Light> picked;
		picked.reserve(selected.size());
		for (const uint32_t index : selected) {
			picked.push_back(local_lights[index]);
		}
		local_lights = picked;
		for (const Light &light : local_lights) {
			lights.push_back(light);
		}
		census.area_reserved = pick.area_reserved;
		census.area_packed = pick.area_packed;
		census.masked_cut = pick.masked_cut;
		census.masked_cut_energy = pick.masked_cut_energy;
		census.masked_packed_energy = pick.masked_packed_energy;
		census.cut_area = pick.cut_area;
		census.cut_nonarea = pick.cut_nonarea;
		census.cut_area_power = pick.cut_area_power;
		census.cut_nonarea_power = pick.cut_nonarea_power;
		census.packed_area_power = pick.packed_area_power;
		census.packed_nonarea_power = pick.packed_nonarea_power;
		census.held = pick.held;
		census.region_cell = pick_state.slots[slot].region_key;
		census.has_region = true;
		slot_index = slot;
	} else {
		region_recorded = false;
		_select_lights(p_camera_position - anchor, inv_exposure);
		if (verbose) {
			LocalVector<uint32_t> pads;
			pads.reserve(local_lights.size());
			for (const Light &light : local_lights) {
				pads.push_back(light.pad);
			}
			count_swaps(pick_state.last_packed, pads, pick.packed_in, pick.packed_out);
		}
	}
	census.pick_cell = cell_key;
	census.pick_mode = stable ? LIGHT_PICK_STABLE : LIGHT_PICK_CAMERA;
	census.max_lights = max_lights;
	uint32_t fired = 0;
	uint32_t pending = 0;
	_light_tracker_end(fired_before, fired, pending);
	if (verbose) {
		_print_census();
		const bool region_moved = census.has_region && census.region_cell != last_pick_region;
		const bool moved = !pick_logged || cell_key != last_pick_cell || region_moved || slot_index != last_pick_slot;
		if (moved || pick.slot_new || cand_in || cand_out || cand_changed || pick.packed_in || pick.packed_out || pick.slot_in || pick.slot_out || fired) {
			const String region = census.has_region ? vformat("%d,%d,%d", census.region_cell.x, census.region_cell.y, census.region_cell.z) : String("-");
			const String slot = slot_index >= 0 ? itos(slot_index) : String("-");
			const String fired_text = reset_on ? itos(fired) : String("-");
			const String pending_text = reset_on ? itos(pending) : String("-");
			print_line(vformat("RAYSCENE_PICK serial %d frame %d mode %s cell %d,%d,%d region %s slot %s slot_new %d", update_serial, RSG::rasterizer->get_frame_number(), stable ? "stable" : "camera", cell_key.x, cell_key.y, cell_key.z, region, slot, pick.slot_new ? 1 : 0) +
					vformat(" cand %d cand_in %d cand_out %d cand_changed %d in %d out %d slot_in %d slot_out %d fired %s pending %s", cand, cand_in, cand_out, cand_changed, pick.packed_in, pick.packed_out, pick.slot_in, pick.slot_out, fired_text, pending_text));
		}
		pick_logged = true;
		last_pick_cell = cell_key;
		last_pick_region = census.region_cell;
		last_pick_slot = slot_index;
	}
	const RID prev_light_buffer = light_buffer;
	_ensure_buffer(light_buffer, light_capacity, max_lights, sizeof(Light), "Ray Scene Lights");
	if (light_buffer != prev_light_buffer) {
		light_buffer_uploaded.clear();
	}
	if (lights.size()) {
		_upload_buffer_if_changed(light_buffer, lights, light_buffer_hash, light_buffer_uploaded);
	}
	const bool proxy_emitters_traced = GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/proxy_emitters") != 0;
	if (GLOBAL_GET_CACHED(bool, "rendering/global_illumination/path_tracing/enabled")) {
		_update_pt_direct_buffers(proxy_emitters_traced);
	}
	_update_light_grid();
	sharc_cache.sync_settings();
	if (sharc_cache.is_enabled()) {
		sharc_cache.resolve(sharc_frame_index);
		if (++sharc_frame_index == 0) {
			sharc_frame_index = 1;
			sharc_cache.request_clear();
		}
	}
	if (accel) {
		_hw_update(primitives, rebuilt, materials_changed);
	}
	_print_tlas_rebuilds(false);

	SceneData scene_data = {};
	const Vector3 camera_to_anchor = p_camera_position - anchor;
	scene_data.camera_to_anchor[0] = camera_to_anchor.x;
	scene_data.camera_to_anchor[1] = camera_to_anchor.y;
	scene_data.camera_to_anchor[2] = camera_to_anchor.z;
	scene_data.instance_count = instances.size();
	scene_data.light_count = lights.size();
	scene_data.triangle_emitter_count = triangle_emitter_count;
	scene_data.triangle_emitters_capped = triangle_emitters_capped ? 1u : 0u;
	const float emissive_exposure_normalization = p_camera_attributes.is_valid() ? RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_camera_attributes) : 1.0f;
	scene_data.emissive_exposure_normalization = emissive_exposure_normalization > 0.0f ? emissive_exposure_normalization : 1.0f;
	scene_data.triangle_emitter_generation = triangle_emitter_generation;
	scene_data.emission_texture_count = emission_texture_count;
	scene_data.proxy_emitters_traced = proxy_emitters_traced ? 1u : 0u;
	uploaded_proxy_emitters_traced = proxy_emitters_traced;
	scene_data.hit_emission_texel = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/hit_emission_texel") ? 1u : 0u;
	scene_data.room_grid_origin[0] = float(emitter_room_grid.origin.x - anchor.x);
	scene_data.room_grid_origin[1] = float(emitter_room_grid.origin.y - anchor.z);
	scene_data.room_grid_cell = emitter_room_grid.cell_size;
	scene_data.room_count = emitter_room_count;
	if (emitter_room_count > 0) {
		for (uint32_t r = 0; r <= emitter_room_count + 1; r++) {
			scene_data.room_start[r * 4] = emitter_room_starts[r];
		}
	}
	for (int k = 0; k < 3; k++) {
		scene_data.light_grid_origin[k] = float(light_grid_origin[k]);
		scene_data.light_grid_dims[k] = light_grid_dims[k];
	}
	scene_data.light_grid_inv_cell = light_grid_inv_cell;
	scene_data.light_grid_prefix = light_grid_prefix;
	scene_data.sharc_capacity = sharc_cache.get_active_capacity();
	scene_data.sharc_voxel_size = sharc_cache.get_config().voxel_size;
	scene_data.sharc_frame = sharc_frame_index;
	scene_data.pbr_secondary_hits = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/pbr_secondary_hits") ? 1u : 0u;
	if (scene_data_buffer.is_null()) {
		scene_data_buffer = RD::get_singleton()->uniform_buffer_create(sizeof(SceneData));
		RD::get_singleton()->set_resource_name(scene_data_buffer, "Ray Scene Data");
	}
	RD::get_singleton()->buffer_update(scene_data_buffer, 0, sizeof(SceneData), &scene_data);

	if (feed_on) {
		_feed_end();
	}
	_geometry_end();
	GIEpochs::get_singleton()->sync_ray_scene(feed_was_on ? feed_serial : 0);
	if (feed_was_on) {
		GIEpochs::get_singleton()->publish_dirty_frame(feed.boxes, feed.overflow, real_t(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ray_scene/dirty_merge_distance")));
		_feed_log_line();
	}
}

namespace RendererRD {

void garden_ray_scene_mesh_surface_added(RID p_mesh, uint32_t p_surface_index, const RenderingServerTypes::SurfaceData &p_surface_data) {
	if (RayScene::get_singleton()) {
		RayScene::get_singleton()->mesh_surface_added(p_mesh, p_surface_index, p_surface_data);
	}
}

void garden_ray_scene_mesh_cleared(RID p_mesh) {
	if (RayScene::get_singleton()) {
		RayScene::get_singleton()->mesh_cleared(p_mesh);
	}
}

bool garden_ray_scene_is_needed() {
	return RayScene::is_needed();
}

bool garden_ray_scene_shell_material_range(RID p_instance, uint32_t &r_offset, uint32_t &r_count) {
	const RayScene *ray_scene = RayScene::get_singleton();
	return ray_scene && ray_scene->shell_material_range(p_instance, r_offset, r_count);
}

} // namespace RendererRD
