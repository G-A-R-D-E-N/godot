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

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "core/templates/hashfuncs.h"
#include "core/templates/sort_array.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/environment/gi_epochs.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_method.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"

#include <cfloat>

using namespace RendererRD;

RayScene *RayScene::singleton = nullptr;
SafeFlag RayScene::needed;

bool RayScene::_settings_need() {
	return GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ddgi/enabled") || GLOBAL_GET_CACHED(bool, "rendering/global_illumination/direct/enabled");
}

bool RayScene::is_needed() {
	if (!needed.is_set() && _settings_need()) {
		needed.set();
	}
	return needed.is_set();
}

void RayScene::watch_needed() {
	if (needed.is_set() && !_settings_need()) {
		WARN_PRINT_ONCE("DDGI and direct shadows were turned off after the ray scene started. The ray scene stays on until the next start.");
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
	RID *owned[] = { &blas_node_buffer, &triangle_buffer, &instance_buffer, &tlas_node_buffer, &material_buffer, &light_buffer, &scene_data_buffer, &light_grid_offset_buffer, &light_grid_entry_buffer, &triangle_uv_buffer, &triangle_emitter_buffer, &emission_dummy, &room_grid_dummy };
	for (RID *rid : owned) {
		if (rid->is_valid()) {
			RD::get_singleton()->free_rid(*rid);
			*rid = RID();
		}
	}
	singleton = nullptr;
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

void RayScene::update(const PagedArray<RenderGeometryInstance *> &p_instances, const PagedArray<RID> &p_lights, const Vector<RID> &p_directional_lights, RID p_camera_attributes, const Vector3 &p_camera_position) {
	MutexLock lock(mesh_mutex);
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
	if (!_settings_need() && !rtgi_on && !feed_on && !feed_was_on) {
		sharc_cache.sync_settings();
		return;
	}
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
	LocalVector<SkinnedCandidate> skinned_candidates;

	LocalVector<RID> referenced;
	const bool need_assembly = _prepare_referenced_meshes(p_camera_position, skinned_cap, skinned_reach2, referenced, skinned_candidates);
	skinned_candidates.sort();
	HashSet<RID> skinned_characters;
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
	const bool collect_instance_names = !ray_scene_instance_table_printed && GLOBAL_GET("rendering/global_illumination/ray_scene/print_instances");
	instances.clear();
	instance_mesh_names.clear();
	instance_mesh_positions.clear();
	materials.clear();
	material_cache.clear();
	memset(albedo_sources, 0, sizeof(albedo_sources));
	additive_skipped = 0;
	emission_scale = _param_float(MaterialStorage::get_singleton()->global_shader_parameter_get_internal(SNAME("openpbr_emission_scale")), 1.0f);
	const Variant atlas_value = MaterialStorage::get_singleton()->global_shader_parameter_get_internal(SNAME("ray_emission_atlas"));
	const Variant::Type atlas_type = atlas_value.get_type();
	const RID atlas_rid = (atlas_type == Variant::RID || atlas_type == Variant::OBJECT) ? RID(atlas_value) : RID();
	const RID atlas = atlas_rid.is_valid() ? TextureStorage::get_singleton()->texture_get_rd_texture(atlas_rid) : RID();
	if (atlas != emission_texture_array) {
		emission_texture_array = atlas;
		emission_texture_count = 0;
		if (atlas.is_valid()) {
			emission_texture_count = RD::get_singleton()->texture_get_format(atlas).array_layers;
		}
		print_line(vformat("Ray scene emission atlas: %d layers, hit emission texel %s", emission_texture_count, GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/hit_emission_texel") ? "on" : "off"));
	}
	skip_additive = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/skip_additive_surfaces");
	shell_ranges.clear();
	HashMap<RenderGeometryInstance *, RID> shell_geometry;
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
	alpha_counts = AlphaCounts();
	alpha_store.configure(uint32_t(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/max_alpha_layers")), uint32_t(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/alpha_layer_size")), uint64_t(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/alpha_fill_texels_per_frame")));
	alpha_store.begin_update(RSG::rasterizer->get_frame_number());
	LocalVector<BuildPrimitive> primitives;
	uint32_t signature = HASH_MURMUR3_SEED;
	uint64_t scene_signature = 0;
	uint32_t emitter_state = HASH_MURMUR3_SEED;
	uint32_t emission_state = HASH_MURMUR3_SEED;
	LocalVector<TriangleEmitterSource> emitter_sources;
	LocalVector<uint32_t> scene_hashes;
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
		if (!mesh || !mesh->built || !assembled_meshes.has(mesh_rid)) {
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
			CachedMaterial *cached = material_cache.getptr(material);
			if (!cached) {
				CachedMaterial entry;
				float alpha_threshold = -1.0f;
				uint32_t cull = 0;
				_material_entry(material, mesh_rid, s, entry.entry, alpha_threshold, cull);
				if (alpha_threshold >= 0.0f && (entry.entry.flags & MATERIAL_FLAG_SKIP) == 0) {
					_alpha_entry(material, entry.entry, alpha_threshold, cull);
				}
				entry.alpha_flags = entry.entry.flags & MATERIAL_ALPHA_MASK;
				entry.entry.flags = alpha_slot_flags(entry.entry.flags, alpha_enabled);
				_instance_slots(material, entry);
				cached = &material_cache.insert(material, entry)->value;
			}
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

		const AABB bounds = transform.xform(mesh->aabb);
		BuildPrimitive primitive;
		for (int k = 0; k < 3; k++) {
			primitive.bmin[k] = bounds.position[k];
			primitive.bmax[k] = bounds.position[k] + bounds.size[k];
			primitive.centroid[k] = bounds.position[k] + bounds.size[k] * 0.5f;
		}
		primitive.index = instances.size();
		if (feed_on) {
			_feed_observe(geometry, geometry->transform, mesh_rid, *mesh, hw_instance_usable, feed_state);
		}
		primitives.push_back(primitive);
		if (collect_instance_names) {
			instance_mesh_names.push_back(MeshStorage::get_singleton()->mesh_get_path(mesh_rid));
			instance_mesh_positions.push_back(geometry->transform.origin);
		}
		instances.push_back(instance);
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
		instance_signature = signature;
		tlas_rebuilds++;
		if (memcmp(albedo_sources, reported_albedo_sources, sizeof(albedo_sources)) != 0) {
			memcpy(reported_albedo_sources, albedo_sources, sizeof(albedo_sources));
			print_verbose(vformat("Ray scene albedo: gi_albedo %d (%d capped at 0.9), textured fallback %d, untextured %d, standard %d, default %d.", albedo_sources[ALBEDO_GI], albedo_sources[ALBEDO_GI_CAPPED], albedo_sources[ALBEDO_TEXTURED], albedo_sources[ALBEDO_UNTEXTURED], albedo_sources[ALBEDO_STANDARD], albedo_sources[ALBEDO_DEFAULT]));
		}
		build_bvh(primitives, TLAS_LEAF_SIZE, TLAS_MAX_DEPTH, tlas_nodes);
		tlas_instance_order.resize(instances.size());
		for (uint32_t i = 0; i < primitives.size(); i++) {
			tlas_instance_order[primitives[i].index] = i;
		}
		LocalVector<Instance> ordered;
		ordered.resize(MAX(1u, instances.size()));
		for (uint32_t i = 0; i < primitives.size(); i++) {
			ordered[i] = instances[primitives[i].index];
		}
		if (!ray_scene_instance_table_printed && GLOBAL_GET("rendering/global_illumination/ray_scene/print_instances")) {
			ray_scene_instance_table_printed = true;
			for (uint32_t order_index = 0; order_index < primitives.size(); order_index++) {
				const uint32_t source_index = primitives[order_index].index;
				if (source_index >= instance_mesh_names.size()) {
					continue;
				}
				const Vector3 origin = instance_mesh_positions[source_index];
				print_line(vformat("Ray scene instance table: %d mesh \"%s\" position %.2f %.2f %.2f", int(order_index), instance_mesh_names[source_index], origin.x, origin.y, origin.z));
			}
		}
		if (instances.is_empty()) {
			ordered[0] = Instance();
		}
		_ensure_buffer(tlas_node_buffer, tlas_node_capacity, tlas_nodes.size(), sizeof(Node), "Ray Scene TLAS Nodes");
		_ensure_buffer(instance_buffer, instance_capacity, ordered.size(), sizeof(Instance), "Ray Scene Instances");
		RD::get_singleton()->buffer_update(tlas_node_buffer, 0, tlas_nodes.size() * sizeof(Node), tlas_nodes.ptr());
		RD::get_singleton()->buffer_update(instance_buffer, 0, ordered.size() * sizeof(Instance), ordered.ptr());
	}

	_poll_room_grid();
	const bool emitters_dirty = !triangle_emitters_built || rebuilt || emitter_state != triangle_emitter_state;
	if (emitters_dirty) {
		_update_triangle_emitters(emitter_sources, tlas_instance_order);
		triangle_emitter_state = emitter_state;
		triangle_emitters_built = true;
	}
	if (emitters_dirty || emission_state != triangle_emitter_emission_state) {
		triangle_emitter_emission_state = emission_state;
		triangle_emitter_generation++;
	}

	const int64_t additive_state = skip_additive ? int64_t(additive_skipped) : -1;
	if (additive_state != reported_additive_state) {
		reported_additive_state = additive_state;
		print_line(vformat("Ray scene additive skip: %s, %d materials skipped.", skip_additive ? "on" : "off", additive_skipped));
	}

	_upload_materials_if_changed();

	const bool physical_units = GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/use_physical_light_units");
	const float exposure = p_camera_attributes.is_valid() ? RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_camera_attributes) : 1.0f;
	const double inv_exposure = exposure > 0.0f ? 1.0 / double(exposure) : 0.0;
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
	tracker_region = tracker_region_for(stable, p_camera_position, region_half);
	for (const RID &light_instance : p_directional_lights) {
		_pack_light(light_instance, physical_units, exposure, max_lights, lights);
	}
	for (uint32_t i = 0; i < p_lights.size(); i++) {
		_pack_light(p_lights[i], physical_units, exposure, stable ? UINT32_MAX : MAX_CANDIDATE_LIGHTS, local_lights, stable ? &local_ids : nullptr);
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
	_ensure_buffer(light_buffer, light_capacity, max_lights, sizeof(Light), "Ray Scene Lights");
	if (lights.size()) {
		RD::get_singleton()->buffer_update(light_buffer, 0, lights.size() * sizeof(Light), lights.ptr());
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
		_hw_update(primitives, rebuilt);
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
	scene_data.proxy_emitters_traced = int(GLOBAL_GET("rendering/global_illumination/ray_scene/proxy_emitters")) != 0 ? 1u : 0u;
	scene_data.hit_emission_texel = GLOBAL_GET("rendering/global_illumination/ray_scene/hit_emission_texel") ? 1u : 0u;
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
