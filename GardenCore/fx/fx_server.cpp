/**************************************************************************/
/*  fx_server.cpp                                                         */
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

#include "fx_server.h"

#include "GardenCore/rendering/garden_render_hooks.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/os/os.h"
#include "scene/3d/camera_3d.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/shader.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_default.h"
#include "servers/rendering/rendering_server_globals.h"

static void _fx_store_rows(const Transform3D &p_transform, float *r_rows) {
	for (int r = 0; r < 3; r++) {
		r_rows[r * 4 + 0] = float(p_transform.basis.rows[r].x);
		r_rows[r * 4 + 1] = float(p_transform.basis.rows[r].y);
		r_rows[r * 4 + 2] = float(p_transform.basis.rows[r].z);
		r_rows[r * 4 + 3] = float(p_transform.origin[r]);
	}
}

static uint32_t _fx_mix_seed(uint32_t p_seed, uint32_t p_index) {
	uint32_t h = p_seed ^ (p_index * 0x9E3779B9u);
	h ^= h >> 16;
	h *= 0x7FEB352Du;
	h ^= h >> 15;
	return h;
}

Ref<Mesh> FxServer::_get_default_quad() {
	if (default_quad.is_null()) {
		Ref<QuadMesh> quad;
		quad.instantiate();
		quad->set_size(Size2(1, 1));
		default_quad = quad;
	}
	return default_quad;
}

Ref<Material> FxServer::_get_default_material() {
	if (default_material.is_null()) {
		Ref<StandardMaterial3D> material;
		material.instantiate();
		material->set_billboard_mode(BaseMaterial3D::BILLBOARD_PARTICLES);
		material->set_transparency(BaseMaterial3D::TRANSPARENCY_ALPHA);
		material->set_flag(BaseMaterial3D::FLAG_ALBEDO_FROM_VERTEX_COLOR, true);
		material->set_flag(BaseMaterial3D::FLAG_BILLBOARD_KEEP_SCALE, true);
		default_material = material;
	}
	return default_material;
}

Ref<Material> FxServer::_get_default_velocity_material() {
	if (default_velocity_material.is_null()) {
		Ref<Shader> shader;
		shader.instantiate();
		shader->set_code(R"(shader_type spatial;
render_mode blend_mix, cull_disabled, depth_draw_opaque;

void vertex() {
	vec3 origin = MODEL_MATRIX[3].xyz;
	vec3 axis = MODEL_MATRIX[1].xyz;
	float height = length(axis);
	float width = length(MODEL_MATRIX[0].xyz);
	vec3 along = height > 1.0e-6 ? axis / height : vec3(0.0, 1.0, 0.0);
	vec3 view = PROJECTION_MATRIX[3][3] != 0.0 ? INV_VIEW_MATRIX[2].xyz : CAMERA_POSITION_WORLD - origin;
	vec3 side = cross(along, view);
	float side_length = length(side);
	side = side_length > 1.0e-6 ? side / side_length : INV_VIEW_MATRIX[0].xyz;
	vec3 facing = cross(side, along);
	MODELVIEW_MATRIX = VIEW_MATRIX * mat4(vec4(side * width, 0.0), vec4(along * height, 0.0), vec4(facing, 0.0), vec4(origin, 1.0));
	MODELVIEW_NORMAL_MATRIX = mat3(VIEW_MATRIX) * mat3(side, along, facing);
}

void fragment() {
	ALBEDO = COLOR.rgb;
	ALPHA = COLOR.a;
}
)");
		Ref<ShaderMaterial> material;
		material.instantiate();
		material->set_shader(shader);
		default_velocity_material = material;
	}
	return default_velocity_material;
}

static Vector4 _fx_fade(const Ref<FxEmitter> &p_emitter) {
	return Vector4(p_emitter->get_fade_near_begin(), p_emitter->get_fade_near_end(), p_emitter->get_fade_far_begin(), p_emitter->get_fade_far_end());
}

static bool _fx_lod_view(RID &r_scenario, Vector3 &r_eye) {
	SceneTree *tree = SceneTree::get_singleton();
	Window *root = tree ? tree->get_root() : nullptr;
	Camera3D *camera = root ? root->get_camera_3d() : nullptr;
	if (camera == nullptr || !camera->is_inside_tree()) {
		return false;
	}
	Ref<World3D> world = camera->get_world_3d();
	if (world.is_null()) {
		return false;
	}
	r_scenario = world->get_scenario();
	r_eye = camera->get_global_transform().origin;
	return true;
}

Transform3D FxServer::_sim_to_world(const Instance *p_instance, const EmitterState &p_state) const {
	return p_state.local_space ? p_instance->transform : Transform3D(Basis(), p_instance->anchor);
}

Transform3D FxServer::_sim_emitter(const Instance *p_instance, const EmitterState &p_state) const {
	return p_state.local_space ? Transform3D() : Transform3D(Basis(), -p_instance->anchor) * p_instance->transform;
}

void FxServer::_free_emitters(Instance *p_instance) {
	RenderingServer *rs = RenderingServer::get_singleton();
	for (EmitterState &es : p_instance->emitters) {
		if (rs) {
			if (es.instance.is_valid()) {
				rs->free_rid(es.instance);
			}
			if (es.multimesh.is_valid()) {
				rs->free_rid(es.multimesh);
			}
		}
		freed_ids.push_back(es.id);
	}
	p_instance->emitters.clear();
}

void FxServer::_build_emitters(Instance *p_instance) {
	_free_emitters(p_instance);
	p_instance->dirty = false;
	p_instance->preprocess_pending = true;
	if (p_instance->system.is_null()) {
		return;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	TypedArray<FxEmitter> list = p_instance->system->get_emitters();
	for (int i = 0; i < list.size(); i++) {
		Ref<FxEmitter> em = list[i];
		if (em.is_null()) {
			continue;
		}
		EmitterState es;
		es.id = next_emitter_id++;
		es.index = uint32_t(i);
		es.emitter = em;
		es.revision = 0;
		es.ring = uint32_t(em->get_capacity());
		es.child_capacity = uint32_t(em->get_child_capacity());
		es.capacity = es.ring + es.child_capacity;
		es.render_mode = em->get_render_mode();
		es.alignment = em->get_alignment();
		es.mesh = em->get_mesh();
		es.material = em->get_material();
		es.cast_shadows = em->is_casting_shadows();
		es.local_space = em->is_local_space();
		es.aabb = em->get_visibility_aabb();
		es.fade = _fx_fade(em);
		if (es.render_mode != FxEmitter::RENDER_MEDIUM && rs) {
			Ref<Mesh> mesh = es.mesh.is_valid() ? es.mesh : _get_default_quad();
			Ref<Material> material = es.material;
			if (material.is_null() && es.mesh.is_null()) {
				material = es.alignment == FxEmitter::ALIGN_VELOCITY ? _get_default_velocity_material() : _get_default_material();
			}
			es.multimesh = rs->multimesh_create();
			rs->multimesh_allocate_data(es.multimesh, int(es.capacity), RSE::MULTIMESH_TRANSFORM_3D, true, true);
			rs->multimesh_set_mesh(es.multimesh, mesh->get_rid());
			es.instance = rs->instance_create2(es.multimesh, p_instance->scenario);
			if (material.is_valid()) {
				rs->instance_geometry_set_material_override(es.instance, material->get_rid());
			}
			rs->instance_geometry_set_cast_shadows_setting(es.instance, es.cast_shadows ? RSE::SHADOW_CASTING_SETTING_ON : RSE::SHADOW_CASTING_SETTING_OFF);
			float near_begin = float(es.fade.x);
			float near_end = MAX(float(es.fade.y), near_begin);
			float far_begin = float(es.fade.z);
			float far_end = MAX(float(es.fade.w), far_begin);
			float begin = near_end > 0.0f ? 0.5f * (near_begin + near_end) : 0.0f;
			float end = far_end > 0.0f ? 0.5f * (far_begin + far_end) : 0.0f;
			if (begin > 0.0f || end > 0.0f) {
				float begin_margin = 0.5f * (near_end - near_begin);
				float end_margin = 0.5f * (far_end - far_begin);
				RSE::VisibilityRangeFadeMode mode = (begin_margin > 0.0f || end_margin > 0.0f) ? RSE::VISIBILITY_RANGE_FADE_SELF : RSE::VISIBILITY_RANGE_FADE_DISABLED;
				rs->instance_geometry_set_visibility_range(es.instance, begin, end, begin_margin, end_margin, mode);
			}
		}
		p_instance->emitters.push_back(es);
	}
	_update_rs(p_instance);
}

void FxServer::_update_rs(Instance *p_instance) {
	RenderingServer *rs = RenderingServer::get_singleton();
	if (rs == nullptr) {
		return;
	}
	for (EmitterState &es : p_instance->emitters) {
		if (es.instance.is_null()) {
			continue;
		}
		rs->instance_set_transform(es.instance, _sim_to_world(p_instance, es));
		AABB aabb = es.local_space ? es.aabb : _sim_emitter(p_instance, es).xform(es.aabb);
		rs->multimesh_set_custom_aabb(es.multimesh, aabb);
		rs->instance_set_visible(es.instance, p_instance->visible);
	}
}

bool FxServer::_needs_rebuild(const Instance *p_instance) const {
	if (p_instance->dirty) {
		return true;
	}
	for (const EmitterState &es : p_instance->emitters) {
		const Ref<FxEmitter> &em = es.emitter;
		if (es.revision == em->get_revision()) {
			continue;
		}
		if (es.capacity != uint32_t(em->get_total_capacity()) || es.child_capacity != uint32_t(em->get_child_capacity()) || es.render_mode != em->get_render_mode() || es.alignment != em->get_alignment() || es.mesh != em->get_mesh() || es.material != em->get_material() || es.cast_shadows != em->is_casting_shadows() || es.local_space != em->is_local_space() || es.aabb != em->get_visibility_aabb() || es.fade != _fx_fade(em)) {
			return true;
		}
	}
	return false;
}

void FxServer::_frame_pre_draw() {
	if (instances.is_empty() && freed_ids.is_empty()) {
		return;
	}
	double raw_step = MAX(Engine::get_singleton()->get_process_step() * Engine::get_singleton()->get_effective_time_scale(), 0.0);
	double step = MIN(raw_step, 0.1);
	bool active = false;
	Packet packet;
	packet.freed = std::move(freed_ids);
	freed_ids.clear();
	float lod_scale = MAX(GLOBAL_GET_CACHED(float, "rendering/garden_fx/lod_distance_scale"), 0.0f);
	float lod_floor = CLAMP(GLOBAL_GET_CACHED(float, "rendering/garden_fx/lod_min_spawn_scale"), 0.0f, 1.0f);
	bool medium_due = RendererRD::MediaRenderer::take_update(GLOBAL_GET_CACHED(int, "rendering/garden_fx/medium_updates_per_second"), OS::get_singleton()->get_ticks_usec(), medium_updated_usec);
	RID lod_scenario;
	Vector3 lod_eye;
	if (lod_scale > 0.0f) {
		_fx_lod_view(lod_scenario, lod_eye);
	}
	for (const RID &rid : instances) {
		Instance *inst = instance_owner.get_or_null(rid);
		if (inst == nullptr) {
			continue;
		}
		inst->light_flux = 0.0f;
		if (!inst->visible || !inst->anchored) {
			for (EmitterState &es : inst->emitters) {
				es.has_previous = false;
				es.held_dt = 0.0;
				es.held_raw_dt = 0.0;
				es.held_emitting = false;
			}
			continue;
		}
		if (_needs_rebuild(inst)) {
			_build_emitters(inst);
		}
		if (inst->emitters.is_empty()) {
			continue;
		}
		if (!medium_due && inst->preprocess_pending) {
			bool has_medium = false;
			for (const EmitterState &es : inst->emitters) {
				has_medium = has_medium || es.render_mode == FxEmitter::RENDER_MEDIUM;
			}
			if (has_medium) {
				active = true;
				continue;
			}
		}
		if (packet.emitters.is_empty()) {
			packet.emitters.reserve(instances.size());
			packet.frames.reserve(instances.size());
		}
		double scale = double(inst->speed_scale) * (inst->system.is_valid() ? double(inst->system->get_speed_scale()) : 1.0);
		double dt = inst->paused ? 0.0 : step * scale;
		double raw_dt = inst->paused ? 0.0 : raw_step * scale;
		uint32_t pre_iterations = 0;
		double pre_dt = 0.0;
		if (inst->preprocess_pending) {
			inst->preprocess_pending = false;
			float pre = inst->system.is_valid() ? inst->system->get_preprocess() : 0.0f;
			if (pre > 0.0f) {
				pre_iterations = uint32_t(CLAMP(int(Math::ceil(pre * 30.0f)), 1, 600));
				pre_dt = double(pre) / double(pre_iterations);
			}
		}
		for (EmitterState &es : inst->emitters) {
			const Ref<FxEmitter> &em = es.emitter;
			if (!medium_due && es.render_mode == FxEmitter::RENDER_MEDIUM) {
				es.held_dt += dt;
				es.held_raw_dt += raw_dt;
				es.held_emitting = es.held_emitting || inst->emitting;
				inst->light_flux += es.light_flux;
				active = true;
				continue;
			}
			double emitter_dt = dt + es.held_dt;
			double emitter_raw_dt = raw_dt + es.held_raw_dt;
			bool emitting = inst->emitting || es.held_emitting;
			es.held_dt = 0.0;
			es.held_raw_dt = 0.0;
			es.held_emitting = false;
			PacketEmitter pe;
			pe.id = es.id;
			pe.capacity = es.capacity;
			pe.ring = es.ring;
			pe.child_capacity = es.child_capacity;
			pe.event_step = es.event_step;
			pe.reset = es.reset;
			es.reset = false;
			pe.multimesh = es.multimesh;
			if (pe.reset || es.revision != em->get_revision()) {
				pe.params_index = int32_t(packet.params.size());
				packet.params.push_back(GardenFx::EmitterParamsGPU());
				em->fill_params(packet.params[packet.params.size() - 1]);
				pe.emission_update = true;
				pe.emission = em->get_emission_data();
				es.revision = em->get_revision();
			}
			Transform3D sim_emitter = _sim_emitter(inst, es);
			Plane source_plane = em->get_collision_plane();
			if (source_plane.normal.length_squared() > 1.0e-12) {
				source_plane.normalize();
			}
			Plane plane = sim_emitter.xform(source_plane);
			Transform3D emit_xform = sim_emitter * em->get_emitter_transform();
			pe.sim_to_world = _sim_to_world(inst, es);
			Transform3D world_to_sim(pe.sim_to_world.basis.orthonormalized().transposed(), Vector3());
			float lod_t = 0.0f;
			float lod_begin = em->get_lod_begin_distance() * lod_scale;
			float lod_end = em->get_lod_end_distance() * lod_scale;
			if (lod_end > lod_begin && lod_scenario.is_valid() && lod_scenario == inst->scenario && es.render_mode != FxEmitter::RENDER_MEDIUM) {
				float distance = float(lod_eye.distance_to(pe.sim_to_world.xform(emit_xform.origin)));
				lod_t = CLAMP((distance - lod_begin) / (lod_end - lod_begin), 0.0f, 1.0f);
			}
			double spawn_scale = double(Math::lerp(1.0f, MAX(em->get_lod_end_spawn_scale(), lod_floor), lod_t));
			float size_scale = Math::lerp(1.0f, em->get_lod_end_size_scale(), lod_t);
			if (es.render_mode == FxEmitter::RENDER_MEDIUM) {
				pe.medium_target = inst->medium_target;
				pe.medium_density = em->get_medium_density();
				pe.medium_max_radius = em->get_medium_max_radius();
				pe.medium_temperature[0] = em->get_medium_temperature();
				pe.medium_temperature[1] = em->get_medium_temperature_end();
			}
			pe.frame_first = packet.frames.size();
			pe.frame_count = pre_iterations + 1;
			uint32_t seed = _fx_mix_seed(inst->seed, es.index);
			Vector3 air = wind * em->get_wind_influence();
			for (uint32_t it = 0; it < pe.frame_count; it++) {
				double d = it < pre_iterations ? pre_dt : emitter_dt;
				GardenFx::EmitterDynamic dyn;
				em->fill_dynamic(dyn);
				if (inst->system.is_valid()) {
					FxTrack::apply_tracks(inst->system->get_tracks(), es.time, dyn);
				}
				FxTrack::apply_tracks(em->get_tracks(), es.time, dyn);
				float duration = em->get_emission_duration();
				bool spawn_now = emitting && dyn.active && (duration <= 0.0f || es.time < double(duration));
				double born = 0.0;
				if (spawn_now) {
					born = double(MAX(dyn.spawn_rate, 0.0f)) * d;
					if (!es.burst_done) {
						born += double(em->get_burst_count());
						es.burst_done = true;
					}
				}
				es.spawn_accum += born * spawn_scale;
				es.light_accum += born;
				double whole = Math::floor(es.spawn_accum);
				es.spawn_accum -= whole;
				uint32_t count = uint32_t(MIN(whole, double(es.ring)));
				double light_whole = Math::floor(es.light_accum);
				es.light_accum -= light_whole;
				uint32_t light_count = uint32_t(MIN(light_whole, double(es.ring)));
				es.since_spawn = (count > 0 || light_count > 0) ? 0.0 : es.since_spawn + d;
				if (count > 0 || light_count > 0) {
					float life = em->get_dynamic_max_lifetime(dyn);
					es.longest_life = MAX(es.longest_life, double(life + em->get_spawn_tail(life)));
				}
				if (light_count > 0 && em->get_light_lumens() > 0.0f) {
					LightBatch batch;
					batch.born = es.time + d;
					batch.life = MAX(dyn.lifetime, 0.001f);
					batch.absolute = em->get_variation_mode() == FxEmitter::VARIATION_ABSOLUTE;
					batch.spread = batch.absolute ? MAX(dyn.lifetime_random, 0.0f) : CLAMP(dyn.lifetime_random, 0.0f, 1.0f);
					batch.count = light_count;
					es.light_batches.push_back(batch);
				}
				GardenFx::EmitterFrameGPU f = {};
				_fx_store_rows(emit_xform, f.emitter_rows);
				em->store_dynamic(dyn, f);
				_fx_store_rows(world_to_sim, f.world_rows);
				f.wind[0] = float(air.x);
				f.wind[1] = float(air.y);
				f.wind[2] = float(air.z);
				em->store_colliders(sim_emitter, f);
				Vector3 velocity;
				if (es.has_previous && raw_dt > 0.0 && it == pre_iterations) {
					velocity = (emit_xform.origin - es.previous_origin) / emitter_raw_dt;
					if (velocity.length_squared() > MAX_INHERIT_SPEED * MAX_INHERIT_SPEED) {
						velocity = Vector3();
					}
				}
				f.velocity_dt[0] = float(velocity.x);
				f.velocity_dt[1] = float(velocity.y);
				f.velocity_dt[2] = float(velocity.z);
				f.velocity_dt[3] = float(d);
				f.plane[0] = float(plane.normal.x);
				f.plane[1] = float(plane.normal.y);
				f.plane[2] = float(plane.normal.z);
				f.plane[3] = float(-plane.d);
				f.spawn[0] = es.cursor;
				f.spawn[1] = count;
				f.spawn[2] = es.serial;
				f.spawn[3] = seed;
				f.time[0] = float(Math::fmod(es.time, 3600.0));
				f.time[2] = size_scale;
				es.cursor = (es.cursor + count) % es.ring;
				es.serial += count;
				es.time += d;
				packet.frames.push_back(f);
			}
			es.previous_origin = emit_xform.origin;
			es.event_step += pe.frame_count;
			es.has_previous = true;
			es.light_flux = _light_flux(es);
			inst->light_flux += es.light_flux;
			float duration = em->get_emission_duration();
			bool tracked = !em->get_tracks().is_empty() || (inst->system.is_valid() && !inst->system->get_tracks().is_empty());
			bool spawning = inst->emitting && (em->is_emitter_active() || tracked) && (duration <= 0.0f || es.time < double(duration));
			if (!inst->paused && (spawning || es.since_spawn < es.longest_life)) {
				active = true;
			}
			packet.emitters.push_back(pe);
		}
	}
	fx_active.set_to(active);
	if (packet.emitters.is_empty() && packet.freed.is_empty()) {
		return;
	}
	{
		MutexLock lock(queue_mutex);
		queue.push_back(std::move(packet));
	}
	RenderingServer::get_singleton()->call_on_render_thread(callable_mp(this, &FxServer::_render_frame));
}

bool FxServer::_ensure_device() {
	if (device_tried) {
		return device_ok;
	}
	device_tried = true;
	RenderingDevice *rd = RD::get_singleton();
	if (rd == nullptr) {
		return false;
	}
	sim_shader = memnew(FxSimShaderRD);
	Vector<String> modes;
	modes.push_back("\n");
	modes.push_back("\n#define MODE_SPLAT\n");
	sim_shader->initialize(modes, "");
	sim_version = sim_shader->version_create();
	if (!sim_shader->version_is_valid(sim_version)) {
		ERR_PRINT("Garden effects: the simulation shader did not compile, so effects stay off.");
		return false;
	}
	for (int i = 0; i < SIM_VARIANT_MAX; i++) {
		pipelines[i].create_compute_pipeline(sim_shader->version_get_shader(sim_version, i));
	}
	LocalVector<uint8_t> zeros;
	zeros.resize_initialized(256);
	dummy_buffer = rd->storage_buffer_create(256, zeros.span());
	rd->set_resource_name(dummy_buffer, "Garden Fx Dummy");
	device_ok = dummy_buffer.is_valid();
	return device_ok;
}

void FxServer::_free_render_emitter(RenderEmitter &r_emitter) {
	RenderingDevice *rd = RD::get_singleton();
	if (rd == nullptr) {
		return;
	}
	if (r_emitter.particles.is_valid()) {
		rd->free_rid(r_emitter.particles);
		r_emitter.particles = RID();
	}
	if (r_emitter.params.is_valid()) {
		rd->free_rid(r_emitter.params);
		r_emitter.params = RID();
	}
	if (r_emitter.emission.is_valid()) {
		rd->free_rid(r_emitter.emission);
		r_emitter.emission = RID();
	}
	if (r_emitter.events.is_valid()) {
		rd->free_rid(r_emitter.events);
		r_emitter.events = RID();
	}
	r_emitter.capacity = 0;
	r_emitter.emission_bytes = 0;
	r_emitter.event_bytes = 0;
}

void FxServer::_render_frame() {
	Packet packet;
	{
		MutexLock lock(queue_mutex);
		if (queue.is_empty()) {
			return;
		}
		packet = std::move(queue[0]);
		queue.remove_at(0);
	}
	RenderingDevice *rd = RD::get_singleton();
	if (rd == nullptr) {
		return;
	}
	RENDER_TIMESTAMP("Garden Fx Simulation");
	for (uint64_t id : packet.freed) {
		RenderEmitter *re = render_emitters.getptr(id);
		if (re) {
			_free_render_emitter(*re);
			render_emitters.erase(id);
		}
	}
	if (packet.emitters.is_empty() || !_ensure_device()) {
		return;
	}

	uint32_t frame_bytes = packet.frames.size() * sizeof(GardenFx::EmitterFrameGPU);
	if (frame_bytes > 0) {
		if (frame_buffer.is_null() || frame_capacity < packet.frames.size()) {
			if (frame_buffer.is_valid()) {
				rd->free_rid(frame_buffer);
			}
			frame_capacity = MAX(packet.frames.size(), frame_capacity * 2u);
			frame_buffer = rd->storage_buffer_create(frame_capacity * sizeof(GardenFx::EmitterFrameGPU));
			rd->set_resource_name(frame_buffer, "Garden Fx Frames");
		}
		rd->buffer_update(frame_buffer, 0, frame_bytes, packet.frames.ptr());
	}

	struct Prepared {
		RID particles;
		RID params;
		RID instances;
		RID emission;
		RID events;
		uint32_t current = 0;
		uint32_t previous = 0;
		uint32_t stride = 0;
		bool write = false;
		bool write_previous = false;
		bool splat = false;
		RID sim_set;
		RID accum;
		SplatPushGPU splat_push = {};
	};
	thread_local LocalVector<Prepared> prepared;
	prepared.clear();
	prepared.resize_initialized(packet.emitters.size());
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	RendererRD::MediaRenderer *media = RendererRD::MediaRenderer::get_singleton();
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	RID sim = sim_shader->version_get_shader(sim_version, SIM_VARIANT_SIM);
	uint32_t max_steps = 0;
	bool any_splat = false;
	bool splats_ready = false;
	if (media) {
		for (const PacketEmitter &pe : packet.emitters) {
			if (pe.medium_target.is_valid()) {
				splats_ready = media->begin_splats();
				break;
			}
		}
	}
	for (uint32_t i = 0; i < packet.emitters.size(); i++) {
		const PacketEmitter &pe = packet.emitters[i];
		Prepared &pr = prepared[i];
		RenderEmitter &re = render_emitters[pe.id];
		bool fresh = false;
		if (re.particles.is_null() || re.capacity != pe.capacity) {
			if (re.particles.is_valid()) {
				rd->free_rid(re.particles);
			}
			re.capacity = pe.capacity;
			re.particles = rd->storage_buffer_create(re.capacity * PARTICLE_BYTES);
			rd->set_resource_name(re.particles, "Garden Fx Particles");
			fresh = true;
		}
		if (fresh || pe.reset) {
			rd->buffer_clear(re.particles, 0, re.capacity * PARTICLE_BYTES);
		}
		uint32_t event_bytes = pe.child_capacity > 0 ? EVENT_HEADER_BYTES + 3u * pe.child_capacity * uint32_t(sizeof(GardenFx::SpawnRecordGPU)) : 0u;
		if (re.events.is_valid() && re.event_bytes != event_bytes) {
			rd->free_rid(re.events);
			re.events = RID();
			re.event_bytes = 0;
		}
		if (event_bytes > 0 && re.events.is_null()) {
			re.events = rd->storage_buffer_create(event_bytes);
			rd->set_resource_name(re.events, "Garden Fx Events");
			re.event_bytes = event_bytes;
			rd->buffer_clear(re.events, 0, event_bytes);
		} else if (re.events.is_valid() && (fresh || pe.reset)) {
			rd->buffer_clear(re.events, 0, event_bytes);
		}
		if (re.params.is_null()) {
			re.params = rd->storage_buffer_create(sizeof(GardenFx::EmitterParamsGPU));
			rd->set_resource_name(re.params, "Garden Fx Params");
		}
		if (pe.params_index >= 0) {
			rd->buffer_update(re.params, 0, sizeof(GardenFx::EmitterParamsGPU), &packet.params[pe.params_index]);
		}
		if (pe.emission_update) {
			uint32_t bytes = uint32_t(pe.emission.size()) * sizeof(float);
			if (re.emission.is_valid() && re.emission_bytes != bytes) {
				rd->free_rid(re.emission);
				re.emission = RID();
				re.emission_bytes = 0;
			}
			if (bytes > 0) {
				if (re.emission.is_null()) {
					re.emission = rd->storage_buffer_create(bytes);
					rd->set_resource_name(re.emission, "Garden Fx Emission");
					re.emission_bytes = bytes;
				}
				rd->buffer_update(re.emission, 0, bytes, pe.emission.ptr());
			}
		}
		pr.emission = re.emission.is_valid() ? re.emission : dummy_buffer;
		pr.events = re.events.is_valid() ? re.events : dummy_buffer;
		pr.particles = re.particles;
		pr.params = re.params;
		pr.instances = dummy_buffer;
		if (pe.multimesh.is_valid() && mesh_storage) {
			RID buffer;
			if (mesh_storage->multimesh_gpu_write_begin(pe.multimesh, buffer, pr.current, pr.previous, pr.stride)) {
				pr.instances = buffer;
				pr.write = true;
				pr.write_previous = fresh || pe.reset;
			}
		}
		if (pe.medium_target.is_valid() && splats_ready) {
			RendererRD::MediaSplatTarget target;
			if (media->get_splat_target(pe.medium_target, target) && target.accum_buffer.is_valid()) {
				Transform3D sim_to_lattice = target.world_to_lattice * pe.sim_to_world;
				Vector3 scale = sim_to_lattice.basis.get_scale().abs();
				_fx_store_rows(sim_to_lattice, pr.splat_push.lattice_rows);
				pr.splat_push.target[0] = target.accum_offset;
				pr.splat_push.target[1] = uint32_t(target.lattice.x);
				pr.splat_push.target[2] = uint32_t(target.lattice.y);
				pr.splat_push.target[3] = uint32_t(target.lattice.z);
				pr.splat_push.splat[0] = target.splat_scale;
				pr.splat_push.splat[1] = float((scale.x + scale.y + scale.z) / 3.0);
				pr.splat_push.splat[2] = pe.medium_density;
				pr.splat_push.splat[3] = pe.medium_max_radius;
				pr.splat_push.info[0] = pe.capacity;
				pr.splat_push.info[1] = target.heat_offset;
				pr.splat_push.heat[0] = MIN(pe.medium_temperature[0], RendererRD::MEDIA_MAX_KELVIN) * 0.001f;
				pr.splat_push.heat[1] = MIN(pe.medium_temperature[1], RendererRD::MEDIA_MAX_KELVIN) * 0.001f;
				pr.accum = target.accum_buffer;
				pr.splat = true;
			}
		}
		any_splat = any_splat || pr.splat;
		max_steps = MAX(max_steps, pe.frame_count);
		if (pe.frame_count > 0) {
			pr.sim_set = uniform_set_cache->get_cache(sim, 0,
					RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, pr.particles),
					RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, pr.params),
					RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, frame_buffer),
					RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, pr.instances),
					RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, pr.emission),
					RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, pr.events));
		}
	}
	if (max_steps == 0 && !any_splat) {
		return;
	}
	rd->draw_command_begin_label("Garden Fx Simulation");
	if (max_steps > 0) {
		RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, pipelines[SIM_VARIANT_SIM].get_rid());
		for (uint32_t it = 0; it < max_steps; it++) {
			for (uint32_t i = 0; i < packet.emitters.size(); i++) {
				const PacketEmitter &pe = packet.emitters[i];
				if (it >= pe.frame_count) {
					continue;
				}
				const Prepared &pr = prepared[i];
				bool last = it + 1 == pe.frame_count;
				SimPushGPU push = { pe.frame_first + it, pe.capacity, pr.current, pr.previous, pr.write ? pr.stride : 0u, (last && pr.write ? DISPATCH_WRITE : 0u) | (last && pr.write_previous ? DISPATCH_WRITE_PREVIOUS : 0u), pe.ring, pe.event_step + it };
				rd->compute_list_bind_uniform_set(list, pr.sim_set, 0);
				rd->compute_list_set_push_constant(list, &push, sizeof(SimPushGPU));
				rd->compute_list_dispatch(list, Math::division_round_up(pe.capacity, GROUP_SIZE), 1, 1);
			}
			if (it + 1 < max_steps) {
				rd->compute_list_add_barrier(list);
			}
		}
		rd->compute_list_end();
	}
	if (any_splat) {
		RID splat = sim_shader->version_get_shader(sim_version, SIM_VARIANT_SPLAT);
		RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, pipelines[SIM_VARIANT_SPLAT].get_rid());
		for (uint32_t i = 0; i < packet.emitters.size(); i++) {
			const Prepared &pr = prepared[i];
			if (!pr.splat) {
				continue;
			}
			RID splat_set = uniform_set_cache->get_cache(splat, 0,
					RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, pr.particles),
					RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, pr.params),
					RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, pr.accum));
			rd->compute_list_bind_uniform_set(list, splat_set, 0);
			rd->compute_list_set_push_constant(list, &pr.splat_push, sizeof(SplatPushGPU));
			const uint32_t groups = Math::division_round_up(packet.emitters[i].capacity, GROUP_SIZE);
			const uint32_t layers = uint32_t(Math::floor(2.0f * pr.splat_push.splat[3] + 0.01f)) + 1u;
			const uint32_t slices = CLAMP(SPLAT_MOST_GROUPS / MAX(groups, 1u), 1u, layers);
			const uint32_t rows = CLAMP(SPLAT_MOST_GROUPS / (MAX(groups, 1u) * slices), 1u, MIN(layers, SPLAT_MOST_ROWS));
			rd->compute_list_dispatch(list, groups, slices, rows);
		}
		rd->compute_list_end();
	}
	rd->draw_command_end_label();
}

RID FxServer::instance_create() {
	RID rid = instance_owner.make_rid();
	instances.push_back(rid);
	return rid;
}

void FxServer::instance_free(RID p_instance) {
	Instance *inst = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(inst);
	_free_emitters(inst);
	instances.erase(p_instance);
	instance_owner.free(p_instance);
}

void FxServer::instance_set_system(RID p_instance, const Ref<FxSystem> &p_system) {
	Instance *inst = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(inst);
	inst->system = p_system;
	inst->dirty = true;
}

void FxServer::instance_set_transform(RID p_instance, const Transform3D &p_transform) {
	Instance *inst = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(inst);
	if (inst->anchored && inst->transform == p_transform) {
		return;
	}
	inst->transform = p_transform;
	if (!inst->anchored) {
		inst->anchor = p_transform.origin;
		inst->anchored = true;
	}
	_update_rs(inst);
}

void FxServer::instance_set_scenario(RID p_instance, RID p_scenario) {
	Instance *inst = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(inst);
	inst->scenario = p_scenario;
	RenderingServer *rs = RenderingServer::get_singleton();
	for (EmitterState &es : inst->emitters) {
		if (es.instance.is_valid() && rs) {
			rs->instance_set_scenario(es.instance, p_scenario);
		}
	}
}

void FxServer::instance_set_emitting(RID p_instance, bool p_emitting) {
	Instance *inst = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(inst);
	if (p_emitting && !inst->emitting) {
		for (EmitterState &es : inst->emitters) {
			for (LightBatch &batch : es.light_batches) {
				batch.born -= es.time;
			}
			es.burst_done = false;
			es.time = 0.0;
		}
	}
	inst->emitting = p_emitting;
	if (p_emitting) {
		RenderingServerDefault::redraw_request();
	}
}

void FxServer::instance_set_visible(RID p_instance, bool p_visible) {
	Instance *inst = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(inst);
	if (inst->visible == p_visible) {
		return;
	}
	inst->visible = p_visible;
	_update_rs(inst);
}

void FxServer::instance_set_paused(RID p_instance, bool p_paused) {
	Instance *inst = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(inst);
	inst->paused = p_paused;
}

void FxServer::instance_set_seed(RID p_instance, uint32_t p_seed) {
	Instance *inst = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(inst);
	inst->seed = p_seed;
}

void FxServer::instance_set_speed_scale(RID p_instance, float p_scale) {
	Instance *inst = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(inst);
	inst->speed_scale = MAX(p_scale, 0.0f);
}

void FxServer::instance_set_medium_target(RID p_instance, RID p_medium) {
	Instance *inst = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(inst);
	inst->medium_target = p_medium;
}

void FxServer::instance_restart(RID p_instance) {
	Instance *inst = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(inst);
	for (EmitterState &es : inst->emitters) {
		es.spawn_accum = 0.0;
		es.light_accum = 0.0;
		es.cursor = 0;
		es.serial = 0;
		es.time = 0.0;
		es.held_dt = 0.0;
		es.held_raw_dt = 0.0;
		es.held_emitting = false;
		es.burst_done = false;
		es.reset = true;
		es.has_previous = false;
		es.longest_life = 0.0;
		es.light_batches.clear();
		es.light_flux = 0.0f;
	}
	inst->light_flux = 0.0f;
	inst->preprocess_pending = true;
}

float FxServer::instance_get_light_flux(RID p_instance) {
	Instance *inst = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL_V(inst, 0.0f);
	return inst->light_flux;
}

float FxServer::_light_flux(EmitterState &r_state) {
	const Ref<FxEmitter> &em = r_state.emitter;
	float lumens = em.is_valid() ? em->get_light_lumens() : 0.0f;
	if (lumens <= 0.0f) {
		r_state.light_batches.clear();
		return 0.0f;
	}
	static constexpr float LIFE_SAMPLES[4] = { 0.125f, 0.375f, 0.625f, 0.875f };
	double flux = 0.0;
	uint32_t kept = 0;
	for (uint32_t i = 0; i < r_state.light_batches.size(); i++) {
		LightBatch batch = r_state.light_batches[i];
		float age = MAX(float(r_state.time - batch.born), 0.0f);
		bool alive = false;
		double sum = 0.0;
		for (float u : LIFE_SAMPLES) {
			float life = batch.absolute ? batch.life + (u * 2.0f - 1.0f) * batch.spread : batch.life * (1.0f - batch.spread * u);
			life = MAX(life, 0.001f);
			if (age >= life) {
				continue;
			}
			alive = true;
			sum += double(em->sample_light(age / life));
		}
		if (!alive) {
			continue;
		}
		flux += double(batch.count) * sum * 0.25;
		r_state.light_batches[kept++] = batch;
	}
	r_state.light_batches.resize(kept);
	return float(flux * double(lumens));
}

int FxServer::get_instance_count() const {
	return int(instances.size());
}

void FxServer::set_wind(const Vector3 &p_wind) {
	ERR_FAIL_COND(!p_wind.is_finite());
	wind = p_wind;
}

void FxServer::_frame_post_draw() {
	if (fx_active.is_set()) {
		RenderingServerDefault::redraw_request();
	}
}

void FxServer::connect_frame() {
	RenderingServer *rs = RenderingServer::get_singleton();
	if (rs && !frame_connected) {
		rs->connect(SNAME("frame_pre_draw"), callable_mp(this, &FxServer::_frame_pre_draw));
		rs->connect(SNAME("frame_post_draw"), callable_mp(this, &FxServer::_frame_post_draw));
		frame_connected = true;
	}
}

void FxServer::shutdown() {
	RenderingServer *rs = RenderingServer::get_singleton();
	if (rs && frame_connected) {
		rs->disconnect(SNAME("frame_pre_draw"), callable_mp(this, &FxServer::_frame_pre_draw));
		rs->disconnect(SNAME("frame_post_draw"), callable_mp(this, &FxServer::_frame_post_draw));
		frame_connected = false;
	}
	for (const RID &rid : instances) {
		Instance *inst = instance_owner.get_or_null(rid);
		if (inst) {
			_free_emitters(inst);
			instance_owner.free(rid);
		}
	}
	instances.clear();
	freed_ids.clear();
	fx_active.clear();
	default_quad.unref();
	default_material.unref();
	default_velocity_material.unref();
}

void FxServer::free_device_resources() {
	for (KeyValue<uint64_t, RenderEmitter> &kv : render_emitters) {
		_free_render_emitter(kv.value);
	}
	render_emitters.clear();
	{
		MutexLock lock(queue_mutex);
		queue.clear();
	}
	RenderingDevice *rd = RD::get_singleton();
	if (rd) {
		if (frame_buffer.is_valid()) {
			rd->free_rid(frame_buffer);
			frame_buffer = RID();
		}
		if (dummy_buffer.is_valid()) {
			rd->free_rid(dummy_buffer);
			dummy_buffer = RID();
		}
	}
	frame_capacity = 0;
	for (int i = 0; i < SIM_VARIANT_MAX; i++) {
		pipelines[i].free();
	}
	if (sim_shader) {
		if (sim_version.is_valid()) {
			sim_shader->version_free(sim_version);
			sim_version = RID();
		}
		memdelete(sim_shader);
		sim_shader = nullptr;
	}
	device_tried = false;
	device_ok = false;
}

void FxServer::_bind_methods() {
	ClassDB::bind_method(D_METHOD("instance_create"), &FxServer::instance_create);
	ClassDB::bind_method(D_METHOD("instance_free", "instance"), &FxServer::instance_free);
	ClassDB::bind_method(D_METHOD("instance_set_system", "instance", "system"), &FxServer::instance_set_system);
	ClassDB::bind_method(D_METHOD("instance_set_transform", "instance", "transform"), &FxServer::instance_set_transform);
	ClassDB::bind_method(D_METHOD("instance_set_scenario", "instance", "scenario"), &FxServer::instance_set_scenario);
	ClassDB::bind_method(D_METHOD("instance_set_emitting", "instance", "emitting"), &FxServer::instance_set_emitting);
	ClassDB::bind_method(D_METHOD("instance_set_visible", "instance", "visible"), &FxServer::instance_set_visible);
	ClassDB::bind_method(D_METHOD("instance_set_paused", "instance", "paused"), &FxServer::instance_set_paused);
	ClassDB::bind_method(D_METHOD("instance_set_seed", "instance", "seed"), &FxServer::instance_set_seed);
	ClassDB::bind_method(D_METHOD("instance_set_speed_scale", "instance", "scale"), &FxServer::instance_set_speed_scale);
	ClassDB::bind_method(D_METHOD("instance_set_medium_target", "instance", "medium"), &FxServer::instance_set_medium_target);
	ClassDB::bind_method(D_METHOD("instance_restart", "instance"), &FxServer::instance_restart);
	ClassDB::bind_method(D_METHOD("instance_get_light_flux", "instance"), &FxServer::instance_get_light_flux);
	ClassDB::bind_method(D_METHOD("get_instance_count"), &FxServer::get_instance_count);
	ClassDB::bind_method(D_METHOD("set_wind", "wind"), &FxServer::set_wind);
	ClassDB::bind_method(D_METHOD("get_wind"), &FxServer::get_wind);
}

FxServer::FxServer() {
	singleton = this;
}

FxServer::~FxServer() {
	if (singleton == this) {
		singleton = nullptr;
	}
}
