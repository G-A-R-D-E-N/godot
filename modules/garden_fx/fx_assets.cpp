/**************************************************************************/
/*  fx_assets.cpp                                                         */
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

#include "fx_assets.h"

#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"

void FxEmitter::_changed() {
	revision++;
	emit_changed();
}

void FxEmitter::fill_params(GardenFx::EmitterParamsGPU &r_params) const {
	r_params = {};
	r_params.shape_extents[0] = float(shape_extents.x);
	r_params.shape_extents[1] = float(shape_extents.y);
	r_params.shape_extents[2] = float(shape_extents.z);
	Vector3 dir = direction.length_squared() > 1.0e-12 ? direction.normalized() : Vector3(0, 1, 0);
	r_params.direction_spread[0] = float(dir.x);
	r_params.direction_spread[1] = float(dir.y);
	r_params.direction_spread[2] = float(dir.z);
	r_params.direction_spread[3] = Math::cos(Math::deg_to_rad(CLAMP(spread, 0.0f, 180.0f)));
	bool relative = variation_mode == VARIATION_RELATIVE;
	r_params.speed[2] = inherit_velocity;
	r_params.speed[3] = speed_stretch;
	r_params.aspect[0] = aspect_ratio;
	r_params.aspect[1] = speed_aspect_ratio;
	r_params.aspect[2] = speed_aspect_low;
	r_params.aspect[3] = speed_aspect_high;
	r_params.size[3] = turbulence_scale;
	r_params.size[0] = air_turbulence;
	r_params.size[1] = 1.0f / MAX(air_turbulence_scale, 0.01f);
	r_params.size[2] = 1.0f / MAX(air_turbulence_time, 0.01f);
	r_params.speed[0] = air_turbulence_floor;
	r_params.speed[1] = rest_lift_wind;
	r_params.collision[3] = rest_scuttle;
	r_params.shape_extents[3] = rest_offset;
	int end = _flipbook_end();
	int start = CLAMP(flipbook_start_frame, 0, end);
	int start_count = flipbook_random_start ? end + 1 - start : MAX(flipbook_start_random, 0);
	r_params.flipbook[0] = float(MAX(flipbook_frames, 1));
	r_params.flipbook[1] = flipbook_fps;
	r_params.flipbook[2] = float(end);
	r_params.flipbook[3] = float(CLAMP(flipbook_loop_start, 0, end));
	r_params.flipbook_range[0] = float(start);
	r_params.flipbook_range[1] = float(start_count);
	r_params.flipbook_range[2] = float(MAX(flipbook_loop_start_random, 0));
	r_params.flipbook_range[3] = MAX(flipbook_fps_random, 0.0f);
	r_params.color[0] = color.r;
	r_params.color[1] = color.g;
	r_params.color[2] = color.b;
	r_params.color[3] = color.a;
	r_params.collision[0] = collision_bounce;
	r_params.collision[1] = collision_friction;
	r_params.collision[2] = medium_density;
	r_params.motion[0] = CLAMP(inherit_velocity_chance, 0.0f, 1.0f);
	r_params.motion[1] = MAX(inherit_velocity_random, 0.0f);
	r_params.motion[2] = flutter_fraction;
	r_params.motion[3] = flutter_amplitude;
	Vector3 spin_axis = rotation_axis.length_squared() > 1.0e-12 ? rotation_axis.normalized() : Vector3(0, 1, 0);
	r_params.rotation_axis[0] = float(spin_axis.x);
	r_params.rotation_axis[1] = float(spin_axis.y);
	r_params.rotation_axis[2] = float(spin_axis.z);
	r_params.rotation_axis[3] = render_mode == RENDER_MESH && alignment != ALIGN_VELOCITY ? plate_drag : 0.0f;
	uint32_t force_count = uint32_t(MIN(forces.size(), int(GardenFx::MAX_FORCES)));
	for (uint32_t i = 0; i < force_count; i++) {
		Ref<FxForce> force = forces[i];
		if (force.is_valid()) {
			force->fill_gpu(r_params.forces[i]);
		}
	}
	r_params.info[0] = uint32_t(shape);
	uint32_t child_slots = uint32_t(get_child_capacity());
	if (child_slots > 0) {
		r_params.spawn_rule[0] = spawn_rule->get_chance();
		r_params.spawn_rule[1] = spawn_rule->get_speed_random();
		r_params.spawn_rule[2] = Math::cos(Math::deg_to_rad(spawn_rule->get_direction_random()));
		r_params.spawn_rule[3] = spawn_rule->get_lifetime();
		r_params.spawn_extra[0] = spawn_rule->get_lifetime_random();
		r_params.spawn_extra[1] = spawn_rule->get_inherit_velocity();
		r_params.spawn_extra[2] = spawn_rule->get_size_scale();
		r_params.spawn_info[0] = child_slots;
		r_params.spawn_info[1] = uint32_t(spawn_rule->get_generations());
		r_params.spawn_info[2] = spawn_rule->is_spawn_on_death() ? uint32_t(GardenFx::SPAWN_ON_DEATH) : 0u;
		r_params.spawn_info[3] = uint32_t(spawn_rule->get_count_min()) | (uint32_t(spawn_rule->get_count_max()) << 16);
	}
	uint32_t collider_count = 0;
	bool rest = false;
	int collider_entries = MIN(colliders.size(), int(GardenFx::MAX_COLLIDERS));
	for (int i = 0; i < collider_entries; i++) {
		Ref<FxCollider> collider = colliders[i];
		if (collider.is_valid() && collider->is_enabled()) {
			collider->fill_response(r_params.colliders[collider_count]);
			collider_count++;
			rest = rest || (collider->is_rest() && !collider->is_die_on_collide());
		}
	}
	if (rest) {
		if (flipbook_fps_random > 0.0f) {
			WARN_PRINT_ONCE("FxEmitter with a resting collider ignores flipbook_fps_random; the particle stores its rest state there.");
		}
		r_params.flipbook_range[3] = 0.0f;
	}
	uint32_t flags = 0;
	if (rest) {
		flags |= GardenFx::STATIC_REST;
	}
	if (collision_enabled) {
		flags |= GardenFx::STATIC_COLLIDE;
	}
	if (start_count > 0) {
		flags |= GardenFx::STATIC_FLIPBOOK_RANDOM;
	}
	if (render_mode == RENDER_MESH) {
		flags |= GardenFx::STATIC_MESH_ROTATION;
	}
	if (flipbook_mode == FLIPBOOK_FPS) {
		flags |= GardenFx::STATIC_FLIPBOOK_FPS;
	}
	if (medium_conserve_mass) {
		flags |= GardenFx::STATIC_CONSERVE_MASS;
	}
	if (direction_mode == DIRECTION_ANGLES) {
		flags |= GardenFx::STATIC_DIRECTION_ANGLES;
	}
	if (!relative) {
		flags |= GardenFx::STATIC_VARIATION_ABSOLUTE;
	}
	if (speed_aspect_enabled) {
		flags |= GardenFx::STATIC_SPEED_ASPECT;
	}
	if (!flipbook_loop) {
		flags |= GardenFx::STATIC_FLIPBOOK_HOLD;
	}
	if (angular_speed_random_sign) {
		flags |= GardenFx::STATIC_SPIN_RANDOM_SIGN;
	}
	if (rotation_random_axis) {
		flags |= GardenFx::STATIC_ROTATION_RANDOM_AXIS;
	}
	if (rotation_axis_horizontal) {
		flags |= GardenFx::STATIC_ROTATION_HORIZONTAL_AXIS;
	}
	if (gravity_world_aligned) {
		flags |= GardenFx::STATIC_GRAVITY_WORLD;
	}
	r_params.info[1] = flags;
	r_params.info[2] = uint32_t(render_mode);
	r_params.info[3] = uint32_t(alignment) | (uint32_t(mesh_emission) << 4) | (uint32_t(mesh_velocity) << 8) | (force_count << 12) | (collider_count << 16);
	for (uint32_t i = 0; i < GardenFx::CURVE_SAMPLES; i++) {
		float t = float(i) / float(GardenFx::CURVE_SAMPLES - 1);
		r_params.size_curve[i] = size_curve.is_valid() ? float(size_curve->sample_baked(size_curve->get_min_domain() + t * size_curve->get_domain_range())) : 1.0f;
		Color c = color_ramp.is_valid() ? color_ramp->get_color_at_offset(t) : Color(1, 1, 1, 1);
		r_params.color_curve[i * 4 + 0] = c.r;
		r_params.color_curve[i * 4 + 1] = c.g;
		r_params.color_curve[i * 4 + 2] = c.b;
		r_params.color_curve[i * 4 + 3] = c.a;
	}
}

float FxEmitter::get_max_lifetime() const {
	return variation_mode == VARIATION_RELATIVE ? lifetime : lifetime + lifetime_random;
}

void FxEmitter::fill_dynamic(GardenFx::EmitterDynamic &r_dynamic) const {
	r_dynamic = GardenFx::EmitterDynamic();
	r_dynamic.spawn_rate = spawn_rate;
	r_dynamic.active = emitter_active;
	r_dynamic.speed = speed;
	r_dynamic.speed_random = speed_random;
	r_dynamic.lifetime = lifetime;
	r_dynamic.lifetime_random = lifetime_random;
	r_dynamic.size = size;
	r_dynamic.size_random = size_random;
	r_dynamic.declination = declination;
	r_dynamic.declination_random = declination_random;
	r_dynamic.planar_angle = planar_angle;
	r_dynamic.planar_angle_random = planar_angle_random;
	r_dynamic.rotation = rotation;
	r_dynamic.rotation_random = rotation_random;
	r_dynamic.angular_speed = angular_speed;
	r_dynamic.angular_speed_random = angular_speed_random;
	r_dynamic.gravity = gravity;
	r_dynamic.drag = drag;
	r_dynamic.radial_accel = radial_accel;
	r_dynamic.turbulence_strength = turbulence_strength;
	int force_count = MIN(forces.size(), int(GardenFx::MAX_FORCES));
	for (int i = 0; i < force_count; i++) {
		Ref<FxForce> force = forces[i];
		r_dynamic.force_strength[i] = force.is_valid() ? force->get_strength() : 0.0f;
		r_dynamic.force_inactive[i] = force.is_null() || !force->is_enabled();
	}
}

void FxEmitter::store_dynamic(const GardenFx::EmitterDynamic &p_dynamic, GardenFx::EmitterFrameGPU &r_frame) const {
	bool relative = variation_mode == VARIATION_RELATIVE;
	auto amount = [relative](float p_amount) { return relative ? CLAMP(p_amount, 0.0f, 1.0f) : MAX(p_amount, 0.0f); };
	r_frame.birth[0] = p_dynamic.speed;
	r_frame.birth[1] = amount(p_dynamic.speed_random);
	r_frame.birth[2] = MAX(p_dynamic.lifetime, 0.001f);
	r_frame.birth[3] = amount(p_dynamic.lifetime_random);
	r_frame.birth_size[0] = MAX(p_dynamic.size, 0.0f);
	r_frame.birth_size[1] = amount(p_dynamic.size_random);
	r_frame.birth_size[2] = Math::deg_to_rad(p_dynamic.rotation);
	r_frame.birth_size[3] = Math::deg_to_rad(MAX(p_dynamic.rotation_random, 0.0f));
	r_frame.birth_angles[0] = Math::deg_to_rad(p_dynamic.declination);
	r_frame.birth_angles[1] = Math::deg_to_rad(MAX(p_dynamic.declination_random, 0.0f));
	r_frame.birth_angles[2] = Math::deg_to_rad(p_dynamic.planar_angle);
	r_frame.birth_angles[3] = Math::deg_to_rad(MAX(p_dynamic.planar_angle_random, 0.0f));
	r_frame.field[0] = p_dynamic.spin_active ? Math::deg_to_rad(p_dynamic.angular_speed) : 0.0f;
	r_frame.field[1] = p_dynamic.spin_active ? Math::deg_to_rad(MAX(p_dynamic.angular_speed_random, 0.0f)) : 0.0f;
	r_frame.field[2] = p_dynamic.radial_active ? p_dynamic.radial_accel : 0.0f;
	r_frame.field[3] = p_dynamic.turbulence_active ? p_dynamic.turbulence_strength : 0.0f;
	Vector3 g = p_dynamic.gravity_active ? p_dynamic.gravity : Vector3();
	r_frame.forces[0] = float(g.x);
	r_frame.forces[1] = float(g.y);
	r_frame.forces[2] = float(g.z);
	r_frame.forces[3] = p_dynamic.drag_active ? MAX(p_dynamic.drag, 0.0f) : 0.0f;
	r_frame.time[1] = p_dynamic.spin_active ? 1.0f : 0.0f;
	for (uint32_t i = 0; i < GardenFx::MAX_FORCES; i++) {
		r_frame.force_scale[i] = p_dynamic.force_inactive[i] ? 0.0f : p_dynamic.force_strength[i];
	}
}

int FxEmitter::get_child_capacity() const {
	if (spawn_rule.is_null() || !spawn_rule->is_enabled() || spawn_rule->get_generations() <= 0 || spawn_rule->get_count_max() <= 0) {
		return 0;
	}
	bool used = spawn_rule->is_spawn_on_death();
	int count = MIN(colliders.size(), int(GardenFx::MAX_COLLIDERS));
	for (int i = 0; i < count && !used; i++) {
		Ref<FxCollider> collider = colliders[i];
		used = collider.is_valid() && collider->is_enabled() && collider->is_spawn_on_collide();
	}
	return used ? spawn_rule->get_capacity() : 0;
}

float FxEmitter::get_spawn_tail(float p_parent_life) const {
	return get_child_capacity() > 0 ? spawn_rule->get_tail(p_parent_life) : 0.0f;
}

void FxEmitter::store_colliders(const Transform3D &p_sim_from_system, GardenFx::EmitterFrameGPU &r_frame) const {
	uint32_t slot = 0;
	int count = MIN(colliders.size(), int(GardenFx::MAX_COLLIDERS));
	for (int i = 0; i < count; i++) {
		Ref<FxCollider> collider = colliders[i];
		if (collider.is_valid() && collider->is_enabled()) {
			collider->fill_frame(p_sim_from_system, &r_frame.colliders[slot * 12]);
			slot++;
		}
	}
}

float FxEmitter::get_dynamic_max_lifetime(const GardenFx::EmitterDynamic &p_dynamic) const {
	float life = MAX(p_dynamic.lifetime, 0.001f);
	return variation_mode == VARIATION_RELATIVE ? life : life + MAX(p_dynamic.lifetime_random, 0.0f);
}

int FxEmitter::_flipbook_end() const {
	int last = MAX(flipbook_frames, 1) - 1;
	return flipbook_end_frame < 0 ? last : MIN(flipbook_end_frame, last);
}

Vector<float> FxEmitter::get_emission_data() const {
	if (shape != SHAPE_MESH || emission_mesh.is_null()) {
		return Vector<float>();
	}
	if (emission_cache_revision != revision) {
		emission_cache = _bake_emission();
		emission_cache_revision = revision;
	}
	return emission_cache;
}

Vector<float> FxEmitter::_bake_emission() const {
	bool faces = mesh_emission == MESH_EMIT_FACE_CENTERS || mesh_emission == MESH_EMIT_FACE_SURFACE;
	bool edges = mesh_emission == MESH_EMIT_EDGE_CENTERS || mesh_emission == MESH_EMIT_EDGE_SURFACE;
	uint32_t corners = mesh_emission == MESH_EMIT_FACE_SURFACE ? 3 : (mesh_emission == MESH_EMIT_EDGE_SURFACE ? 2 : 1);
	uint32_t stride = corners * 6;
	LocalVector<float> weights;
	LocalVector<float> elements;
	bool truncated = false;
	auto push = [&elements](const Vector3 &p_pos, const Vector3 &p_normal) {
		elements.push_back(float(p_pos.x));
		elements.push_back(float(p_pos.y));
		elements.push_back(float(p_pos.z));
		elements.push_back(float(p_normal.x));
		elements.push_back(float(p_normal.y));
		elements.push_back(float(p_normal.z));
	};
	auto unit = [](const Vector3 &p_vector) { return p_vector.length_squared() > 1.0e-24 ? p_vector.normalized() : Vector3(); };
	for (int s = 0; s < emission_mesh->get_surface_count() && !truncated; s++) {
		if (emission_mesh->surface_get_primitive_type(s) != Mesh::PRIMITIVE_TRIANGLES) {
			continue;
		}
		Array arrays = emission_mesh->surface_get_arrays(s);
		if (arrays.size() != Mesh::ARRAY_MAX || arrays[Mesh::ARRAY_VERTEX].get_type() != Variant::PACKED_VECTOR3_ARRAY) {
			continue;
		}
		PackedVector3Array verts = arrays[Mesh::ARRAY_VERTEX];
		PackedVector3Array normals;
		if (arrays[Mesh::ARRAY_NORMAL].get_type() == Variant::PACKED_VECTOR3_ARRAY) {
			normals = arrays[Mesh::ARRAY_NORMAL];
		}
		PackedInt32Array indices;
		if (arrays[Mesh::ARRAY_INDEX].get_type() == Variant::PACKED_INT32_ARRAY) {
			indices = arrays[Mesh::ARRAY_INDEX];
		}
		int vcount = verts.size();
		LocalVector<int> tris;
		if (indices.is_empty()) {
			for (int i = 0; i + 2 < vcount; i += 3) {
				tris.push_back(i);
				tris.push_back(i + 1);
				tris.push_back(i + 2);
			}
		} else {
			for (int i = 0; i + 2 < indices.size(); i += 3) {
				int a = indices[i];
				int b = indices[i + 1];
				int c = indices[i + 2];
				if (a >= 0 && b >= 0 && c >= 0 && a < vcount && b < vcount && c < vcount) {
					tris.push_back(a);
					tris.push_back(b);
					tris.push_back(c);
				}
			}
		}
		LocalVector<Vector3> vn;
		vn.resize(uint32_t(vcount));
		if (normals.size() == vcount) {
			for (int i = 0; i < vcount; i++) {
				vn[i] = normals[i];
			}
		} else {
			for (uint32_t t = 0; t + 2 < tris.size(); t += 3) {
				const Vector3 &a = verts[tris[t]];
				const Vector3 &b = verts[tris[t + 1]];
				const Vector3 &c = verts[tris[t + 2]];
				Vector3 n = (a - c).cross(a - b);
				vn[tris[t]] += n;
				vn[tris[t + 1]] += n;
				vn[tris[t + 2]] += n;
			}
			for (int i = 0; i < vcount; i++) {
				vn[i] = unit(vn[i]);
			}
		}
		uint32_t first = weights.size();
		if (faces) {
			for (uint32_t t = 0; t + 2 < tris.size(); t += 3) {
				int ia = tris[t];
				int ib = tris[t + 1];
				int ic = tris[t + 2];
				const Vector3 &a = verts[ia];
				const Vector3 &b = verts[ib];
				const Vector3 &c = verts[ic];
				if (corners == 3) {
					push(a, vn[ia]);
					push(b, vn[ib]);
					push(c, vn[ic]);
				} else {
					push((a + b + c) / 3.0, unit(vn[ia] + vn[ib] + vn[ic]));
				}
				weights.push_back(0.5f * float((a - c).cross(a - b).length()));
			}
		} else if (edges) {
			HashSet<uint64_t> seen;
			for (uint32_t t = 0; t + 2 < tris.size(); t += 3) {
				for (uint32_t e = 0; e < 3; e++) {
					int i0 = tris[t + e];
					int i1 = tris[t + (e + 1) % 3];
					uint64_t key = (uint64_t(MIN(i0, i1)) << 32) | uint64_t(MAX(i0, i1));
					if (seen.has(key)) {
						continue;
					}
					seen.insert(key);
					const Vector3 &a = verts[i0];
					const Vector3 &b = verts[i1];
					if (corners == 2) {
						push(a, vn[i0]);
						push(b, vn[i1]);
					} else {
						push((a + b) * 0.5, unit(vn[i0] + vn[i1]));
					}
					weights.push_back(float(a.distance_to(b)));
				}
			}
		} else {
			for (int i = 0; i < vcount; i++) {
				push(verts[i], vn[i]);
				weights.push_back(1.0f);
			}
		}
		uint32_t added = weights.size() - first;
		if (!mesh_area_weighted && added > 0) {
			for (uint32_t i = first; i < weights.size(); i++) {
				weights[i] = 1.0f / float(added);
			}
		}
		if (weights.size() > GardenFx::EMISSION_MAX_ELEMENTS) {
			weights.resize(GardenFx::EMISSION_MAX_ELEMENTS);
			elements.resize(GardenFx::EMISSION_MAX_ELEMENTS * stride);
			truncated = true;
		}
	}
	if (truncated) {
		WARN_PRINT(vformat("Garden effects: the emission mesh has more than %d emission points; the rest are left out.", int(GardenFx::EMISSION_MAX_ELEMENTS)));
	}
	uint32_t count = weights.size();
	if (count == 0) {
		return Vector<float>();
	}
	double total = 0.0;
	for (uint32_t i = 0; i < count; i++) {
		total += double(weights[i]);
	}
	bool uniform = !(total > 0.0);
	Vector<float> out;
	out.resize(GardenFx::EMISSION_HEADER + count + elements.size());
	float *w = out.ptrw();
	double run = 0.0;
	for (uint32_t i = 0; i < count; i++) {
		run += uniform ? 1.0 : double(weights[i]);
		w[GardenFx::EMISSION_HEADER + i] = float(run);
	}
	w[0] = GardenFx::bits_to_float(count);
	w[1] = w[GardenFx::EMISSION_HEADER + count - 1];
	w[2] = GardenFx::bits_to_float(stride);
	w[3] = 0.0f;
	memcpy(w + GardenFx::EMISSION_HEADER + count, elements.ptr(), elements.size() * sizeof(float));
	return out;
}

void FxEmitter::set_tracks(const TypedArray<FxTrack> &p_tracks) {
	tracks = p_tracks;
	_changed();
}

template <typename T>
static void _fx_relink(const Callable &p_changed, const TypedArray<T> &p_items, Vector<Ref<T>> &r_links, int p_max, const String &p_what) {
	for (const Ref<T> &link : r_links) {
		link->disconnect_changed(p_changed);
	}
	r_links.clear();
	if (p_items.size() > p_max) {
		WARN_PRINT(vformat("FxEmitter has %d %s; only the first %d are simulated.", p_items.size(), p_what, p_max));
	}
	for (int i = 0; i < p_items.size(); i++) {
		Ref<T> item = p_items[i];
		if (item.is_valid()) {
			item->connect_changed(p_changed);
			r_links.push_back(item);
		}
	}
}

void FxEmitter::set_forces(const TypedArray<FxForce> &p_forces) {
	forces = p_forces;
	_fx_relink(callable_mp(this, &FxEmitter::_changed), forces, force_links, int(GardenFx::MAX_FORCES), "forces");
	_changed();
}

void FxEmitter::set_capacity(int p_capacity) {
	capacity = CLAMP(p_capacity, 1, 1 << 20);
	_changed();
}

void FxEmitter::set_spawn_rate(float p_rate) {
	spawn_rate = MAX(p_rate, 0.0f);
	_changed();
}

void FxEmitter::set_burst_count(int p_count) {
	burst_count = MAX(p_count, 0);
	_changed();
}

void FxEmitter::set_lifetime(float p_lifetime) {
	lifetime = MAX(p_lifetime, 0.001f);
	_changed();
}

void FxEmitter::set_lifetime_random(float p_random) {
	lifetime_random = MAX(p_random, 0.0f);
	_changed();
}

void FxEmitter::set_emission_duration(float p_duration) {
	emission_duration = MAX(p_duration, 0.0f);
	_changed();
}

void FxEmitter::set_local_space(bool p_local) {
	local_space = p_local;
	_changed();
}

void FxEmitter::set_emitter_active(bool p_active) {
	emitter_active = p_active;
	_changed();
}

void FxEmitter::set_variation_mode(VariationMode p_mode) {
	variation_mode = p_mode;
	_changed();
}

void FxEmitter::set_emitter_transform(const Transform3D &p_transform) {
	emitter_transform = p_transform;
	_changed();
}

void FxEmitter::set_direction_mode(DirectionMode p_mode) {
	direction_mode = p_mode;
	_changed();
}

void FxEmitter::set_declination(float p_degrees) {
	declination = CLAMP(p_degrees, -180.0f, 180.0f);
	_changed();
}

void FxEmitter::set_declination_random(float p_degrees) {
	declination_random = CLAMP(p_degrees, 0.0f, 180.0f);
	_changed();
}

void FxEmitter::set_planar_angle(float p_degrees) {
	planar_angle = CLAMP(p_degrees, -360.0f, 360.0f);
	_changed();
}

void FxEmitter::set_planar_angle_random(float p_degrees) {
	planar_angle_random = CLAMP(p_degrees, 0.0f, 180.0f);
	_changed();
}

void FxEmitter::set_fade_near_begin(float p_distance) {
	fade_near_begin = MAX(p_distance, 0.0f);
	_changed();
}

void FxEmitter::set_fade_near_end(float p_distance) {
	fade_near_end = MAX(p_distance, 0.0f);
	_changed();
}

void FxEmitter::set_fade_far_begin(float p_distance) {
	fade_far_begin = MAX(p_distance, 0.0f);
	_changed();
}

void FxEmitter::set_fade_far_end(float p_distance) {
	fade_far_end = MAX(p_distance, 0.0f);
	_changed();
}

void FxEmitter::set_lod_begin_distance(float p_distance) {
	lod_begin_distance = MAX(p_distance, 0.0f);
	_changed();
}

void FxEmitter::set_lod_end_distance(float p_distance) {
	lod_end_distance = MAX(p_distance, 0.0f);
	_changed();
}

void FxEmitter::set_lod_end_spawn_scale(float p_scale) {
	lod_end_spawn_scale = MAX(p_scale, 0.0f);
	_changed();
}

void FxEmitter::set_lod_end_size_scale(float p_scale) {
	lod_end_size_scale = MAX(p_scale, 0.0f);
	_changed();
}

void FxEmitter::set_shape(Shape p_shape) {
	shape = p_shape;
	_changed();
}

void FxEmitter::set_shape_extents(const Vector3 &p_extents) {
	shape_extents = Vector3(MAX(p_extents.x, 0.0), MAX(p_extents.y, 0.0), MAX(p_extents.z, 0.0));
	_changed();
}

void FxEmitter::set_emission_mesh(const Ref<Mesh> &p_mesh) {
	if (emission_mesh.is_valid()) {
		emission_mesh->disconnect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	emission_mesh = p_mesh;
	if (emission_mesh.is_valid()) {
		emission_mesh->connect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	_changed();
}

void FxEmitter::set_mesh_emission(MeshEmission p_mode) {
	mesh_emission = p_mode;
	_changed();
}

void FxEmitter::set_mesh_velocity(MeshVelocity p_mode) {
	mesh_velocity = p_mode;
	_changed();
}

void FxEmitter::set_mesh_area_weighted(bool p_weighted) {
	mesh_area_weighted = p_weighted;
	_changed();
}

void FxEmitter::set_direction(const Vector3 &p_direction) {
	direction = p_direction;
	_changed();
}

void FxEmitter::set_spread(float p_degrees) {
	spread = CLAMP(p_degrees, 0.0f, 180.0f);
	_changed();
}

void FxEmitter::set_speed(float p_speed) {
	speed = p_speed;
	_changed();
}

void FxEmitter::set_speed_random(float p_random) {
	speed_random = MAX(p_random, 0.0f);
	_changed();
}

void FxEmitter::set_inherit_velocity(float p_amount) {
	inherit_velocity = p_amount;
	_changed();
}

void FxEmitter::set_inherit_velocity_chance(float p_chance) {
	inherit_velocity_chance = CLAMP(p_chance, 0.0f, 1.0f);
	_changed();
}

void FxEmitter::set_inherit_velocity_random(float p_random) {
	inherit_velocity_random = MAX(p_random, 0.0f);
	_changed();
}

void FxEmitter::set_gravity(const Vector3 &p_gravity) {
	gravity = p_gravity;
	_changed();
}

void FxEmitter::set_gravity_world_aligned(bool p_world) {
	gravity_world_aligned = p_world;
	_changed();
}

void FxEmitter::set_drag(float p_drag) {
	drag = MAX(p_drag, 0.0f);
	_changed();
}

void FxEmitter::set_wind_influence(float p_influence) {
	wind_influence = MAX(p_influence, 0.0f);
	_changed();
}

void FxEmitter::set_radial_accel(float p_accel) {
	radial_accel = p_accel;
	_changed();
}

void FxEmitter::set_turbulence_strength(float p_strength) {
	turbulence_strength = MAX(p_strength, 0.0f);
	_changed();
}

void FxEmitter::set_turbulence_scale(float p_scale) {
	turbulence_scale = MAX(p_scale, 0.001f);
	_changed();
}

void FxEmitter::set_plate_drag(float p_ratio) {
	plate_drag = CLAMP(p_ratio, 0.0f, 32.0f);
	_changed();
}

void FxEmitter::set_air_turbulence(float p_fraction) {
	air_turbulence = CLAMP(p_fraction, 0.0f, 4.0f);
	_changed();
}

void FxEmitter::set_air_turbulence_scale(float p_meters) {
	air_turbulence_scale = MAX(p_meters, 0.01f);
	_changed();
}

void FxEmitter::set_air_turbulence_time(float p_seconds) {
	air_turbulence_time = MAX(p_seconds, 0.01f);
	_changed();
}

void FxEmitter::set_air_turbulence_floor(float p_speed) {
	air_turbulence_floor = MAX(p_speed, 0.0f);
	_changed();
}

void FxEmitter::set_rotation(float p_degrees) {
	rotation = p_degrees;
	_changed();
}

void FxEmitter::set_rotation_random(float p_degrees) {
	rotation_random = MAX(p_degrees, 0.0f);
	_changed();
}

void FxEmitter::set_angular_speed(float p_degrees) {
	angular_speed = p_degrees;
	_changed();
}

void FxEmitter::set_angular_speed_random(float p_degrees) {
	angular_speed_random = MAX(p_degrees, 0.0f);
	_changed();
}

void FxEmitter::set_angular_speed_random_sign(bool p_random) {
	angular_speed_random_sign = p_random;
	_changed();
}

void FxEmitter::set_rotation_axis(const Vector3 &p_axis) {
	rotation_axis = p_axis;
	_changed();
}

void FxEmitter::set_rotation_random_axis(bool p_random) {
	rotation_random_axis = p_random;
	_changed();
}

void FxEmitter::set_rotation_axis_horizontal(bool p_horizontal) {
	rotation_axis_horizontal = p_horizontal;
	_changed();
}

void FxEmitter::set_flutter_fraction(float p_fraction) {
	flutter_fraction = CLAMP(p_fraction, 0.0f, 1.0f);
	_changed();
}

void FxEmitter::set_flutter_amplitude(float p_radians) {
	flutter_amplitude = CLAMP(p_radians, 0.0f, float(Math::PI * 0.5));
	_changed();
}

void FxEmitter::set_size(float p_size) {
	size = MAX(p_size, 0.0f);
	_changed();
}

void FxEmitter::set_size_random(float p_random) {
	size_random = MAX(p_random, 0.0f);
	_changed();
}

void FxEmitter::set_size_curve(const Ref<Curve> &p_curve) {
	if (size_curve.is_valid()) {
		size_curve->disconnect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	size_curve = p_curve;
	if (size_curve.is_valid()) {
		size_curve->connect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	_changed();
}

void FxEmitter::set_color(const Color &p_color) {
	color = p_color;
	_changed();
}

void FxEmitter::set_color_ramp(const Ref<Gradient> &p_ramp) {
	if (color_ramp.is_valid()) {
		color_ramp->disconnect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	color_ramp = p_ramp;
	if (color_ramp.is_valid()) {
		color_ramp->connect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	_changed();
}

void FxEmitter::set_flipbook_mode(FlipbookMode p_mode) {
	flipbook_mode = p_mode;
	_changed();
}

void FxEmitter::set_flipbook_frames(int p_frames) {
	flipbook_frames = MAX(p_frames, 1);
	_changed();
}

void FxEmitter::set_flipbook_fps(float p_fps) {
	flipbook_fps = MAX(p_fps, 0.0f);
	_changed();
}

void FxEmitter::set_flipbook_random_start(bool p_random) {
	flipbook_random_start = p_random;
	_changed();
}

void FxEmitter::set_flipbook_start_frame(int p_frame) {
	flipbook_start_frame = MAX(p_frame, 0);
	_changed();
}

void FxEmitter::set_flipbook_start_random(int p_frames) {
	flipbook_start_random = MAX(p_frames, 0);
	_changed();
}

void FxEmitter::set_flipbook_end_frame(int p_frame) {
	flipbook_end_frame = MAX(p_frame, -1);
	_changed();
}

void FxEmitter::set_flipbook_loop_start(int p_frame) {
	flipbook_loop_start = MAX(p_frame, 0);
	_changed();
}

void FxEmitter::set_flipbook_loop_start_random(int p_frames) {
	flipbook_loop_start_random = MAX(p_frames, 0);
	_changed();
}

void FxEmitter::set_flipbook_loop(bool p_loop) {
	flipbook_loop = p_loop;
	_changed();
}

void FxEmitter::set_flipbook_fps_random(float p_fps) {
	flipbook_fps_random = MAX(p_fps, 0.0f);
	_changed();
}

void FxEmitter::set_collision_enabled(bool p_enabled) {
	collision_enabled = p_enabled;
	_changed();
}

void FxEmitter::set_collision_plane(const Plane &p_plane) {
	collision_plane = p_plane;
	_changed();
}

void FxEmitter::set_collision_bounce(float p_bounce) {
	collision_bounce = CLAMP(p_bounce, 0.0f, 1.0f);
	_changed();
}

void FxEmitter::set_collision_friction(float p_friction) {
	collision_friction = CLAMP(p_friction, 0.0f, 1.0f);
	_changed();
}

void FxEmitter::set_colliders(const TypedArray<FxCollider> &p_colliders) {
	colliders = p_colliders;
	_fx_relink(callable_mp(this, &FxEmitter::_changed), colliders, collider_links, int(GardenFx::MAX_COLLIDERS), "colliders");
	_changed();
}

void FxEmitter::set_rest_lift_wind(float p_speed) {
	rest_lift_wind = MAX(p_speed, 0.0f);
	_changed();
}

void FxEmitter::set_rest_scuttle(float p_fraction) {
	rest_scuttle = CLAMP(p_fraction, 0.0f, 1.0f);
	_changed();
}

void FxEmitter::set_rest_offset(float p_meters) {
	rest_offset = MAX(p_meters, 0.0f);
	_changed();
}

void FxEmitter::set_spawn_rule(const Ref<FxSpawnRule> &p_rule) {
	if (spawn_rule.is_valid()) {
		spawn_rule->disconnect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	spawn_rule = p_rule;
	if (spawn_rule.is_valid()) {
		spawn_rule->connect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	_changed();
}

void FxEmitter::set_render_mode(RenderMode p_mode) {
	render_mode = p_mode;
	_changed();
}

void FxEmitter::set_alignment(Alignment p_alignment) {
	alignment = p_alignment;
	_changed();
}

void FxEmitter::set_aspect_ratio(float p_ratio) {
	aspect_ratio = MAX(p_ratio, 0.0f);
	_changed();
}

void FxEmitter::set_speed_aspect_enabled(bool p_enabled) {
	speed_aspect_enabled = p_enabled;
	_changed();
}

void FxEmitter::set_speed_aspect_ratio(float p_ratio) {
	speed_aspect_ratio = MAX(p_ratio, 0.0f);
	_changed();
}

void FxEmitter::set_speed_aspect_low(float p_speed) {
	speed_aspect_low = MAX(p_speed, 0.0f);
	_changed();
}

void FxEmitter::set_speed_aspect_high(float p_speed) {
	speed_aspect_high = MAX(p_speed, 0.0f);
	_changed();
}

void FxEmitter::set_speed_stretch(float p_seconds) {
	speed_stretch = MAX(p_seconds, 0.0f);
	_changed();
}

void FxEmitter::set_mesh(const Ref<Mesh> &p_mesh) {
	mesh = p_mesh;
	_changed();
}

void FxEmitter::set_material(const Ref<Material> &p_material) {
	material = p_material;
	_changed();
}

void FxEmitter::set_cast_shadows(bool p_cast) {
	cast_shadows = p_cast;
	_changed();
}

void FxEmitter::set_medium_density(float p_density) {
	medium_density = MAX(p_density, 0.0f);
	_changed();
}

void FxEmitter::set_medium_max_radius(float p_voxels) {
	medium_max_radius = CLAMP(p_voxels, 1.0f, 8.0f);
	_changed();
}

void FxEmitter::set_medium_temperature(float p_kelvin) {
	medium_temperature = MAX(p_kelvin, 0.0f);
	_changed();
}

void FxEmitter::set_medium_temperature_end(float p_kelvin) {
	medium_temperature_end = MAX(p_kelvin, 0.0f);
	_changed();
}

void FxEmitter::set_light_lumens(float p_lumens) {
	light_lumens = Math::is_finite(p_lumens) ? MAX(p_lumens, 0.0f) : 0.0f;
	_changed();
}

void FxEmitter::set_light_curve(const Ref<Curve> &p_curve) {
	if (light_curve.is_valid()) {
		light_curve->disconnect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	light_curve = p_curve;
	if (light_curve.is_valid()) {
		light_curve->connect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	_changed();
}

float FxEmitter::sample_light(float p_age_fraction) const {
	if (light_curve.is_null()) {
		return 1.0f;
	}
	float t = CLAMP(p_age_fraction, 0.0f, 1.0f);
	return MAX(float(light_curve->sample_baked(light_curve->get_min_domain() + t * light_curve->get_domain_range())), 0.0f);
}

void FxEmitter::set_medium_conserve_mass(bool p_conserve) {
	medium_conserve_mass = p_conserve;
	_changed();
}

void FxEmitter::set_visibility_aabb(const AABB &p_aabb) {
	visibility_aabb = p_aabb;
	_changed();
}

void FxEmitter::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_revision"), &FxEmitter::get_revision);
	ClassDB::bind_method(D_METHOD("set_capacity", "capacity"), &FxEmitter::set_capacity);
	ClassDB::bind_method(D_METHOD("get_capacity"), &FxEmitter::get_capacity);
	ClassDB::bind_method(D_METHOD("set_spawn_rate", "rate"), &FxEmitter::set_spawn_rate);
	ClassDB::bind_method(D_METHOD("get_spawn_rate"), &FxEmitter::get_spawn_rate);
	ClassDB::bind_method(D_METHOD("set_burst_count", "count"), &FxEmitter::set_burst_count);
	ClassDB::bind_method(D_METHOD("get_burst_count"), &FxEmitter::get_burst_count);
	ClassDB::bind_method(D_METHOD("set_lifetime", "seconds"), &FxEmitter::set_lifetime);
	ClassDB::bind_method(D_METHOD("get_lifetime"), &FxEmitter::get_lifetime);
	ClassDB::bind_method(D_METHOD("set_lifetime_random", "amount"), &FxEmitter::set_lifetime_random);
	ClassDB::bind_method(D_METHOD("get_lifetime_random"), &FxEmitter::get_lifetime_random);
	ClassDB::bind_method(D_METHOD("set_emission_duration", "seconds"), &FxEmitter::set_emission_duration);
	ClassDB::bind_method(D_METHOD("get_emission_duration"), &FxEmitter::get_emission_duration);
	ClassDB::bind_method(D_METHOD("set_local_space", "local"), &FxEmitter::set_local_space);
	ClassDB::bind_method(D_METHOD("is_local_space"), &FxEmitter::is_local_space);
	ClassDB::bind_method(D_METHOD("set_emitter_active", "active"), &FxEmitter::set_emitter_active);
	ClassDB::bind_method(D_METHOD("is_emitter_active"), &FxEmitter::is_emitter_active);
	ClassDB::bind_method(D_METHOD("set_variation_mode", "mode"), &FxEmitter::set_variation_mode);
	ClassDB::bind_method(D_METHOD("get_variation_mode"), &FxEmitter::get_variation_mode);
	ClassDB::bind_method(D_METHOD("get_max_lifetime"), &FxEmitter::get_max_lifetime);
	ClassDB::bind_method(D_METHOD("set_emitter_transform", "transform"), &FxEmitter::set_emitter_transform);
	ClassDB::bind_method(D_METHOD("get_emitter_transform"), &FxEmitter::get_emitter_transform);
	ClassDB::bind_method(D_METHOD("set_direction_mode", "mode"), &FxEmitter::set_direction_mode);
	ClassDB::bind_method(D_METHOD("get_direction_mode"), &FxEmitter::get_direction_mode);
	ClassDB::bind_method(D_METHOD("set_declination", "degrees"), &FxEmitter::set_declination);
	ClassDB::bind_method(D_METHOD("get_declination"), &FxEmitter::get_declination);
	ClassDB::bind_method(D_METHOD("set_declination_random", "degrees"), &FxEmitter::set_declination_random);
	ClassDB::bind_method(D_METHOD("get_declination_random"), &FxEmitter::get_declination_random);
	ClassDB::bind_method(D_METHOD("set_planar_angle", "degrees"), &FxEmitter::set_planar_angle);
	ClassDB::bind_method(D_METHOD("get_planar_angle"), &FxEmitter::get_planar_angle);
	ClassDB::bind_method(D_METHOD("set_planar_angle_random", "degrees"), &FxEmitter::set_planar_angle_random);
	ClassDB::bind_method(D_METHOD("get_planar_angle_random"), &FxEmitter::get_planar_angle_random);
	ClassDB::bind_method(D_METHOD("set_fade_near_begin", "distance"), &FxEmitter::set_fade_near_begin);
	ClassDB::bind_method(D_METHOD("get_fade_near_begin"), &FxEmitter::get_fade_near_begin);
	ClassDB::bind_method(D_METHOD("set_fade_near_end", "distance"), &FxEmitter::set_fade_near_end);
	ClassDB::bind_method(D_METHOD("get_fade_near_end"), &FxEmitter::get_fade_near_end);
	ClassDB::bind_method(D_METHOD("set_fade_far_begin", "distance"), &FxEmitter::set_fade_far_begin);
	ClassDB::bind_method(D_METHOD("get_fade_far_begin"), &FxEmitter::get_fade_far_begin);
	ClassDB::bind_method(D_METHOD("set_fade_far_end", "distance"), &FxEmitter::set_fade_far_end);
	ClassDB::bind_method(D_METHOD("get_fade_far_end"), &FxEmitter::get_fade_far_end);
	ClassDB::bind_method(D_METHOD("set_lod_begin_distance", "distance"), &FxEmitter::set_lod_begin_distance);
	ClassDB::bind_method(D_METHOD("get_lod_begin_distance"), &FxEmitter::get_lod_begin_distance);
	ClassDB::bind_method(D_METHOD("set_lod_end_distance", "distance"), &FxEmitter::set_lod_end_distance);
	ClassDB::bind_method(D_METHOD("get_lod_end_distance"), &FxEmitter::get_lod_end_distance);
	ClassDB::bind_method(D_METHOD("set_lod_end_spawn_scale", "scale"), &FxEmitter::set_lod_end_spawn_scale);
	ClassDB::bind_method(D_METHOD("get_lod_end_spawn_scale"), &FxEmitter::get_lod_end_spawn_scale);
	ClassDB::bind_method(D_METHOD("set_lod_end_size_scale", "scale"), &FxEmitter::set_lod_end_size_scale);
	ClassDB::bind_method(D_METHOD("get_lod_end_size_scale"), &FxEmitter::get_lod_end_size_scale);
	ClassDB::bind_method(D_METHOD("set_tracks", "tracks"), &FxEmitter::set_tracks);
	ClassDB::bind_method(D_METHOD("get_tracks"), &FxEmitter::get_tracks);
	ClassDB::bind_method(D_METHOD("set_forces", "forces"), &FxEmitter::set_forces);
	ClassDB::bind_method(D_METHOD("get_forces"), &FxEmitter::get_forces);
	ClassDB::bind_method(D_METHOD("set_shape", "shape"), &FxEmitter::set_shape);
	ClassDB::bind_method(D_METHOD("get_shape"), &FxEmitter::get_shape);
	ClassDB::bind_method(D_METHOD("set_shape_extents", "extents"), &FxEmitter::set_shape_extents);
	ClassDB::bind_method(D_METHOD("get_shape_extents"), &FxEmitter::get_shape_extents);
	ClassDB::bind_method(D_METHOD("set_emission_mesh", "mesh"), &FxEmitter::set_emission_mesh);
	ClassDB::bind_method(D_METHOD("get_emission_mesh"), &FxEmitter::get_emission_mesh);
	ClassDB::bind_method(D_METHOD("set_mesh_emission", "mode"), &FxEmitter::set_mesh_emission);
	ClassDB::bind_method(D_METHOD("get_mesh_emission"), &FxEmitter::get_mesh_emission);
	ClassDB::bind_method(D_METHOD("set_mesh_velocity", "mode"), &FxEmitter::set_mesh_velocity);
	ClassDB::bind_method(D_METHOD("get_mesh_velocity"), &FxEmitter::get_mesh_velocity);
	ClassDB::bind_method(D_METHOD("set_mesh_area_weighted", "weighted"), &FxEmitter::set_mesh_area_weighted);
	ClassDB::bind_method(D_METHOD("is_mesh_area_weighted"), &FxEmitter::is_mesh_area_weighted);
	ClassDB::bind_method(D_METHOD("set_direction", "direction"), &FxEmitter::set_direction);
	ClassDB::bind_method(D_METHOD("get_direction"), &FxEmitter::get_direction);
	ClassDB::bind_method(D_METHOD("set_spread", "degrees"), &FxEmitter::set_spread);
	ClassDB::bind_method(D_METHOD("get_spread"), &FxEmitter::get_spread);
	ClassDB::bind_method(D_METHOD("set_speed", "speed"), &FxEmitter::set_speed);
	ClassDB::bind_method(D_METHOD("get_speed"), &FxEmitter::get_speed);
	ClassDB::bind_method(D_METHOD("set_speed_random", "amount"), &FxEmitter::set_speed_random);
	ClassDB::bind_method(D_METHOD("get_speed_random"), &FxEmitter::get_speed_random);
	ClassDB::bind_method(D_METHOD("set_inherit_velocity", "amount"), &FxEmitter::set_inherit_velocity);
	ClassDB::bind_method(D_METHOD("get_inherit_velocity"), &FxEmitter::get_inherit_velocity);
	ClassDB::bind_method(D_METHOD("set_inherit_velocity_chance", "chance"), &FxEmitter::set_inherit_velocity_chance);
	ClassDB::bind_method(D_METHOD("get_inherit_velocity_chance"), &FxEmitter::get_inherit_velocity_chance);
	ClassDB::bind_method(D_METHOD("set_inherit_velocity_random", "amount"), &FxEmitter::set_inherit_velocity_random);
	ClassDB::bind_method(D_METHOD("get_inherit_velocity_random"), &FxEmitter::get_inherit_velocity_random);
	ClassDB::bind_method(D_METHOD("set_gravity", "gravity"), &FxEmitter::set_gravity);
	ClassDB::bind_method(D_METHOD("get_gravity"), &FxEmitter::get_gravity);
	ClassDB::bind_method(D_METHOD("set_gravity_world_aligned", "world"), &FxEmitter::set_gravity_world_aligned);
	ClassDB::bind_method(D_METHOD("is_gravity_world_aligned"), &FxEmitter::is_gravity_world_aligned);
	ClassDB::bind_method(D_METHOD("set_drag", "drag"), &FxEmitter::set_drag);
	ClassDB::bind_method(D_METHOD("get_drag"), &FxEmitter::get_drag);
	ClassDB::bind_method(D_METHOD("set_wind_influence", "influence"), &FxEmitter::set_wind_influence);
	ClassDB::bind_method(D_METHOD("get_wind_influence"), &FxEmitter::get_wind_influence);
	ClassDB::bind_method(D_METHOD("set_radial_accel", "accel"), &FxEmitter::set_radial_accel);
	ClassDB::bind_method(D_METHOD("get_radial_accel"), &FxEmitter::get_radial_accel);
	ClassDB::bind_method(D_METHOD("set_turbulence_strength", "strength"), &FxEmitter::set_turbulence_strength);
	ClassDB::bind_method(D_METHOD("get_turbulence_strength"), &FxEmitter::get_turbulence_strength);
	ClassDB::bind_method(D_METHOD("set_turbulence_scale", "scale"), &FxEmitter::set_turbulence_scale);
	ClassDB::bind_method(D_METHOD("get_turbulence_scale"), &FxEmitter::get_turbulence_scale);
	ClassDB::bind_method(D_METHOD("set_plate_drag", "ratio"), &FxEmitter::set_plate_drag);
	ClassDB::bind_method(D_METHOD("get_plate_drag"), &FxEmitter::get_plate_drag);
	ClassDB::bind_method(D_METHOD("set_air_turbulence", "fraction"), &FxEmitter::set_air_turbulence);
	ClassDB::bind_method(D_METHOD("get_air_turbulence"), &FxEmitter::get_air_turbulence);
	ClassDB::bind_method(D_METHOD("set_air_turbulence_scale", "meters"), &FxEmitter::set_air_turbulence_scale);
	ClassDB::bind_method(D_METHOD("get_air_turbulence_scale"), &FxEmitter::get_air_turbulence_scale);
	ClassDB::bind_method(D_METHOD("set_air_turbulence_time", "seconds"), &FxEmitter::set_air_turbulence_time);
	ClassDB::bind_method(D_METHOD("get_air_turbulence_time"), &FxEmitter::get_air_turbulence_time);
	ClassDB::bind_method(D_METHOD("set_air_turbulence_floor", "speed"), &FxEmitter::set_air_turbulence_floor);
	ClassDB::bind_method(D_METHOD("get_air_turbulence_floor"), &FxEmitter::get_air_turbulence_floor);
	ClassDB::bind_method(D_METHOD("set_rotation", "degrees"), &FxEmitter::set_rotation);
	ClassDB::bind_method(D_METHOD("get_rotation"), &FxEmitter::get_rotation);
	ClassDB::bind_method(D_METHOD("set_rotation_random", "degrees"), &FxEmitter::set_rotation_random);
	ClassDB::bind_method(D_METHOD("get_rotation_random"), &FxEmitter::get_rotation_random);
	ClassDB::bind_method(D_METHOD("set_angular_speed", "degrees"), &FxEmitter::set_angular_speed);
	ClassDB::bind_method(D_METHOD("get_angular_speed"), &FxEmitter::get_angular_speed);
	ClassDB::bind_method(D_METHOD("set_angular_speed_random", "degrees"), &FxEmitter::set_angular_speed_random);
	ClassDB::bind_method(D_METHOD("get_angular_speed_random"), &FxEmitter::get_angular_speed_random);
	ClassDB::bind_method(D_METHOD("set_angular_speed_random_sign", "random"), &FxEmitter::set_angular_speed_random_sign);
	ClassDB::bind_method(D_METHOD("is_angular_speed_random_sign"), &FxEmitter::is_angular_speed_random_sign);
	ClassDB::bind_method(D_METHOD("set_rotation_axis", "axis"), &FxEmitter::set_rotation_axis);
	ClassDB::bind_method(D_METHOD("get_rotation_axis"), &FxEmitter::get_rotation_axis);
	ClassDB::bind_method(D_METHOD("set_rotation_random_axis", "random"), &FxEmitter::set_rotation_random_axis);
	ClassDB::bind_method(D_METHOD("is_rotation_random_axis"), &FxEmitter::is_rotation_random_axis);
	ClassDB::bind_method(D_METHOD("set_rotation_axis_horizontal", "horizontal"), &FxEmitter::set_rotation_axis_horizontal);
	ClassDB::bind_method(D_METHOD("is_rotation_axis_horizontal"), &FxEmitter::is_rotation_axis_horizontal);
	ClassDB::bind_method(D_METHOD("set_flutter_fraction", "fraction"), &FxEmitter::set_flutter_fraction);
	ClassDB::bind_method(D_METHOD("get_flutter_fraction"), &FxEmitter::get_flutter_fraction);
	ClassDB::bind_method(D_METHOD("set_flutter_amplitude", "radians"), &FxEmitter::set_flutter_amplitude);
	ClassDB::bind_method(D_METHOD("get_flutter_amplitude"), &FxEmitter::get_flutter_amplitude);
	ClassDB::bind_method(D_METHOD("set_size", "size"), &FxEmitter::set_size);
	ClassDB::bind_method(D_METHOD("get_size"), &FxEmitter::get_size);
	ClassDB::bind_method(D_METHOD("set_size_random", "amount"), &FxEmitter::set_size_random);
	ClassDB::bind_method(D_METHOD("get_size_random"), &FxEmitter::get_size_random);
	ClassDB::bind_method(D_METHOD("set_size_curve", "curve"), &FxEmitter::set_size_curve);
	ClassDB::bind_method(D_METHOD("get_size_curve"), &FxEmitter::get_size_curve);
	ClassDB::bind_method(D_METHOD("set_color", "color"), &FxEmitter::set_color);
	ClassDB::bind_method(D_METHOD("get_color"), &FxEmitter::get_color);
	ClassDB::bind_method(D_METHOD("set_color_ramp", "ramp"), &FxEmitter::set_color_ramp);
	ClassDB::bind_method(D_METHOD("get_color_ramp"), &FxEmitter::get_color_ramp);
	ClassDB::bind_method(D_METHOD("set_flipbook_mode", "mode"), &FxEmitter::set_flipbook_mode);
	ClassDB::bind_method(D_METHOD("get_flipbook_mode"), &FxEmitter::get_flipbook_mode);
	ClassDB::bind_method(D_METHOD("set_flipbook_frames", "frames"), &FxEmitter::set_flipbook_frames);
	ClassDB::bind_method(D_METHOD("get_flipbook_frames"), &FxEmitter::get_flipbook_frames);
	ClassDB::bind_method(D_METHOD("set_flipbook_fps", "fps"), &FxEmitter::set_flipbook_fps);
	ClassDB::bind_method(D_METHOD("get_flipbook_fps"), &FxEmitter::get_flipbook_fps);
	ClassDB::bind_method(D_METHOD("set_flipbook_random_start", "random"), &FxEmitter::set_flipbook_random_start);
	ClassDB::bind_method(D_METHOD("is_flipbook_random_start"), &FxEmitter::is_flipbook_random_start);
	ClassDB::bind_method(D_METHOD("set_flipbook_start_frame", "frame"), &FxEmitter::set_flipbook_start_frame);
	ClassDB::bind_method(D_METHOD("get_flipbook_start_frame"), &FxEmitter::get_flipbook_start_frame);
	ClassDB::bind_method(D_METHOD("set_flipbook_start_random", "frames"), &FxEmitter::set_flipbook_start_random);
	ClassDB::bind_method(D_METHOD("get_flipbook_start_random"), &FxEmitter::get_flipbook_start_random);
	ClassDB::bind_method(D_METHOD("set_flipbook_end_frame", "frame"), &FxEmitter::set_flipbook_end_frame);
	ClassDB::bind_method(D_METHOD("get_flipbook_end_frame"), &FxEmitter::get_flipbook_end_frame);
	ClassDB::bind_method(D_METHOD("set_flipbook_loop_start", "frame"), &FxEmitter::set_flipbook_loop_start);
	ClassDB::bind_method(D_METHOD("get_flipbook_loop_start"), &FxEmitter::get_flipbook_loop_start);
	ClassDB::bind_method(D_METHOD("set_flipbook_loop_start_random", "frames"), &FxEmitter::set_flipbook_loop_start_random);
	ClassDB::bind_method(D_METHOD("get_flipbook_loop_start_random"), &FxEmitter::get_flipbook_loop_start_random);
	ClassDB::bind_method(D_METHOD("set_flipbook_loop", "loop"), &FxEmitter::set_flipbook_loop);
	ClassDB::bind_method(D_METHOD("is_flipbook_loop"), &FxEmitter::is_flipbook_loop);
	ClassDB::bind_method(D_METHOD("set_flipbook_fps_random", "fps"), &FxEmitter::set_flipbook_fps_random);
	ClassDB::bind_method(D_METHOD("get_flipbook_fps_random"), &FxEmitter::get_flipbook_fps_random);
	ClassDB::bind_method(D_METHOD("set_collision_enabled", "enabled"), &FxEmitter::set_collision_enabled);
	ClassDB::bind_method(D_METHOD("is_collision_enabled"), &FxEmitter::is_collision_enabled);
	ClassDB::bind_method(D_METHOD("set_collision_plane", "plane"), &FxEmitter::set_collision_plane);
	ClassDB::bind_method(D_METHOD("get_collision_plane"), &FxEmitter::get_collision_plane);
	ClassDB::bind_method(D_METHOD("set_collision_bounce", "bounce"), &FxEmitter::set_collision_bounce);
	ClassDB::bind_method(D_METHOD("get_collision_bounce"), &FxEmitter::get_collision_bounce);
	ClassDB::bind_method(D_METHOD("set_collision_friction", "friction"), &FxEmitter::set_collision_friction);
	ClassDB::bind_method(D_METHOD("get_collision_friction"), &FxEmitter::get_collision_friction);
	ClassDB::bind_method(D_METHOD("set_colliders", "colliders"), &FxEmitter::set_colliders);
	ClassDB::bind_method(D_METHOD("get_colliders"), &FxEmitter::get_colliders);
	ClassDB::bind_method(D_METHOD("set_rest_lift_wind", "speed"), &FxEmitter::set_rest_lift_wind);
	ClassDB::bind_method(D_METHOD("get_rest_lift_wind"), &FxEmitter::get_rest_lift_wind);
	ClassDB::bind_method(D_METHOD("set_rest_scuttle", "fraction"), &FxEmitter::set_rest_scuttle);
	ClassDB::bind_method(D_METHOD("get_rest_scuttle"), &FxEmitter::get_rest_scuttle);
	ClassDB::bind_method(D_METHOD("set_rest_offset", "meters"), &FxEmitter::set_rest_offset);
	ClassDB::bind_method(D_METHOD("get_rest_offset"), &FxEmitter::get_rest_offset);
	ClassDB::bind_method(D_METHOD("set_spawn_rule", "rule"), &FxEmitter::set_spawn_rule);
	ClassDB::bind_method(D_METHOD("get_spawn_rule"), &FxEmitter::get_spawn_rule);
	ClassDB::bind_method(D_METHOD("set_render_mode", "mode"), &FxEmitter::set_render_mode);
	ClassDB::bind_method(D_METHOD("get_render_mode"), &FxEmitter::get_render_mode);
	ClassDB::bind_method(D_METHOD("set_alignment", "alignment"), &FxEmitter::set_alignment);
	ClassDB::bind_method(D_METHOD("get_alignment"), &FxEmitter::get_alignment);
	ClassDB::bind_method(D_METHOD("set_aspect_ratio", "ratio"), &FxEmitter::set_aspect_ratio);
	ClassDB::bind_method(D_METHOD("get_aspect_ratio"), &FxEmitter::get_aspect_ratio);
	ClassDB::bind_method(D_METHOD("set_speed_aspect_enabled", "enabled"), &FxEmitter::set_speed_aspect_enabled);
	ClassDB::bind_method(D_METHOD("is_speed_aspect_enabled"), &FxEmitter::is_speed_aspect_enabled);
	ClassDB::bind_method(D_METHOD("set_speed_aspect_ratio", "ratio"), &FxEmitter::set_speed_aspect_ratio);
	ClassDB::bind_method(D_METHOD("get_speed_aspect_ratio"), &FxEmitter::get_speed_aspect_ratio);
	ClassDB::bind_method(D_METHOD("set_speed_aspect_low", "speed"), &FxEmitter::set_speed_aspect_low);
	ClassDB::bind_method(D_METHOD("get_speed_aspect_low"), &FxEmitter::get_speed_aspect_low);
	ClassDB::bind_method(D_METHOD("set_speed_aspect_high", "speed"), &FxEmitter::set_speed_aspect_high);
	ClassDB::bind_method(D_METHOD("get_speed_aspect_high"), &FxEmitter::get_speed_aspect_high);
	ClassDB::bind_method(D_METHOD("set_speed_stretch", "seconds"), &FxEmitter::set_speed_stretch);
	ClassDB::bind_method(D_METHOD("get_speed_stretch"), &FxEmitter::get_speed_stretch);
	ClassDB::bind_method(D_METHOD("set_mesh", "mesh"), &FxEmitter::set_mesh);
	ClassDB::bind_method(D_METHOD("get_mesh"), &FxEmitter::get_mesh);
	ClassDB::bind_method(D_METHOD("set_material", "material"), &FxEmitter::set_material);
	ClassDB::bind_method(D_METHOD("get_material"), &FxEmitter::get_material);
	ClassDB::bind_method(D_METHOD("set_cast_shadows", "cast"), &FxEmitter::set_cast_shadows);
	ClassDB::bind_method(D_METHOD("is_casting_shadows"), &FxEmitter::is_casting_shadows);
	ClassDB::bind_method(D_METHOD("set_medium_density", "density"), &FxEmitter::set_medium_density);
	ClassDB::bind_method(D_METHOD("get_medium_density"), &FxEmitter::get_medium_density);
	ClassDB::bind_method(D_METHOD("set_medium_temperature", "kelvin"), &FxEmitter::set_medium_temperature);
	ClassDB::bind_method(D_METHOD("get_medium_temperature"), &FxEmitter::get_medium_temperature);
	ClassDB::bind_method(D_METHOD("set_medium_temperature_end", "kelvin"), &FxEmitter::set_medium_temperature_end);
	ClassDB::bind_method(D_METHOD("get_medium_temperature_end"), &FxEmitter::get_medium_temperature_end);
	ClassDB::bind_method(D_METHOD("set_light_lumens", "lumens"), &FxEmitter::set_light_lumens);
	ClassDB::bind_method(D_METHOD("get_light_lumens"), &FxEmitter::get_light_lumens);
	ClassDB::bind_method(D_METHOD("set_light_curve", "curve"), &FxEmitter::set_light_curve);
	ClassDB::bind_method(D_METHOD("get_light_curve"), &FxEmitter::get_light_curve);
	ClassDB::bind_method(D_METHOD("sample_light", "age_fraction"), &FxEmitter::sample_light);
	ClassDB::bind_method(D_METHOD("set_medium_max_radius", "voxels"), &FxEmitter::set_medium_max_radius);
	ClassDB::bind_method(D_METHOD("get_medium_max_radius"), &FxEmitter::get_medium_max_radius);
	ClassDB::bind_method(D_METHOD("set_medium_conserve_mass", "conserve"), &FxEmitter::set_medium_conserve_mass);
	ClassDB::bind_method(D_METHOD("is_medium_conserving_mass"), &FxEmitter::is_medium_conserving_mass);
	ClassDB::bind_method(D_METHOD("set_visibility_aabb", "aabb"), &FxEmitter::set_visibility_aabb);
	ClassDB::bind_method(D_METHOD("get_visibility_aabb"), &FxEmitter::get_visibility_aabb);

	ADD_GROUP("Spawn", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "capacity", PROPERTY_HINT_RANGE, "1,1048576,1"), "set_capacity", "get_capacity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "spawn_rate", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:/s"), "set_spawn_rate", "get_spawn_rate");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "burst_count", PROPERTY_HINT_RANGE, "0,65536,1,or_greater"), "set_burst_count", "get_burst_count");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lifetime", PROPERTY_HINT_RANGE, "0.001,600,0.001,or_greater,suffix:s"), "set_lifetime", "get_lifetime");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lifetime_random", PROPERTY_HINT_RANGE, "0,1,0.001,or_greater"), "set_lifetime_random", "get_lifetime_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "emission_duration", PROPERTY_HINT_RANGE, "0,600,0.01,or_greater,suffix:s"), "set_emission_duration", "get_emission_duration");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "local_space"), "set_local_space", "is_local_space");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "emitter_active"), "set_emitter_active", "is_emitter_active");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "variation_mode", PROPERTY_HINT_ENUM, "Relative,Absolute"), "set_variation_mode", "get_variation_mode");
	ADD_GROUP("Shape", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shape", PROPERTY_HINT_ENUM, "Point,Box,Sphere,Cylinder,Mesh"), "set_shape", "get_shape");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "shape_extents", PROPERTY_HINT_NONE, "suffix:m"), "set_shape_extents", "get_shape_extents");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "emission_mesh", PROPERTY_HINT_RESOURCE_TYPE, "Mesh"), "set_emission_mesh", "get_emission_mesh");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "mesh_emission", PROPERTY_HINT_ENUM, "Vertices,Face Centers,Edge Centers,Face Surface,Edge Surface"), "set_mesh_emission", "get_mesh_emission");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "mesh_velocity", PROPERTY_HINT_ENUM, "Direction,Normals,Random"), "set_mesh_velocity", "get_mesh_velocity");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "mesh_area_weighted"), "set_mesh_area_weighted", "is_mesh_area_weighted");
	ADD_PROPERTY(PropertyInfo(Variant::TRANSFORM3D, "emitter_transform", PROPERTY_HINT_NONE, "suffix:m"), "set_emitter_transform", "get_emitter_transform");
	ADD_GROUP("Velocity", "");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "direction"), "set_direction", "get_direction");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "direction_mode", PROPERTY_HINT_ENUM, "Cone,Angles"), "set_direction_mode", "get_direction_mode");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "spread", PROPERTY_HINT_RANGE, "0,180,0.1,degrees"), "set_spread", "get_spread");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "declination", PROPERTY_HINT_RANGE, "-180,180,0.1,degrees"), "set_declination", "get_declination");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "declination_random", PROPERTY_HINT_RANGE, "0,180,0.1,degrees"), "set_declination_random", "get_declination_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "planar_angle", PROPERTY_HINT_RANGE, "-360,360,0.1,degrees"), "set_planar_angle", "get_planar_angle");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "planar_angle_random", PROPERTY_HINT_RANGE, "0,180,0.1,degrees"), "set_planar_angle_random", "get_planar_angle_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed", PROPERTY_HINT_RANGE, "-100,100,0.001,or_less,or_greater,suffix:m/s"), "set_speed", "get_speed");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed_random", PROPERTY_HINT_RANGE, "0,1,0.001,or_greater"), "set_speed_random", "get_speed_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "inherit_velocity", PROPERTY_HINT_RANGE, "-2,2,0.001"), "set_inherit_velocity", "get_inherit_velocity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "inherit_velocity_chance", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_inherit_velocity_chance", "get_inherit_velocity_chance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "inherit_velocity_random", PROPERTY_HINT_RANGE, "0,1,0.001,or_greater"), "set_inherit_velocity_random", "get_inherit_velocity_random");
	ADD_GROUP("Forces", "");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "gravity", PROPERTY_HINT_NONE, U"suffix:m/s²"), "set_gravity", "get_gravity");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "gravity_world_aligned"), "set_gravity_world_aligned", "is_gravity_world_aligned");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "drag", PROPERTY_HINT_RANGE, "0,50,0.001,or_greater,suffix:1/s"), "set_drag", "get_drag");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "wind_influence", PROPERTY_HINT_RANGE, "0,2,0.001,or_greater"), "set_wind_influence", "get_wind_influence");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "radial_accel", PROPERTY_HINT_RANGE, U"-100,100,0.001,or_less,or_greater,suffix:m/s²"), "set_radial_accel", "get_radial_accel");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "turbulence_strength", PROPERTY_HINT_RANGE, U"0,50,0.001,or_greater,suffix:m/s²"), "set_turbulence_strength", "get_turbulence_strength");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "turbulence_scale", PROPERTY_HINT_RANGE, "0.001,20,0.001,or_greater,suffix:1/m"), "set_turbulence_scale", "get_turbulence_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "plate_drag", PROPERTY_HINT_RANGE, "0,32,0.01"), "set_plate_drag", "get_plate_drag");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "air_turbulence", PROPERTY_HINT_RANGE, "0,4,0.001"), "set_air_turbulence", "get_air_turbulence");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "air_turbulence_scale", PROPERTY_HINT_RANGE, "0.01,100,0.01,or_greater,suffix:m"), "set_air_turbulence_scale", "get_air_turbulence_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "air_turbulence_time", PROPERTY_HINT_RANGE, "0.01,60,0.01,or_greater,suffix:s"), "set_air_turbulence_time", "get_air_turbulence_time");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "air_turbulence_floor", PROPERTY_HINT_RANGE, "0,10,0.001,or_greater,suffix:m/s"), "set_air_turbulence_floor", "get_air_turbulence_floor");
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "forces", PROPERTY_HINT_ARRAY_TYPE, MAKE_RESOURCE_TYPE_HINT("FxForce")), "set_forces", "get_forces");
	ADD_GROUP("Rotation", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rotation", PROPERTY_HINT_RANGE, "-360,360,0.1,degrees"), "set_rotation", "get_rotation");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rotation_random", PROPERTY_HINT_RANGE, "0,180,0.1,degrees"), "set_rotation_random", "get_rotation_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "angular_speed", PROPERTY_HINT_RANGE, U"-720,720,0.1,or_less,or_greater,suffix:°/s"), "set_angular_speed", "get_angular_speed");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "angular_speed_random", PROPERTY_HINT_RANGE, U"0,720,0.1,or_greater,suffix:°/s"), "set_angular_speed_random", "get_angular_speed_random");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "angular_speed_random_sign"), "set_angular_speed_random_sign", "is_angular_speed_random_sign");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "rotation_axis"), "set_rotation_axis", "get_rotation_axis");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "rotation_random_axis"), "set_rotation_random_axis", "is_rotation_random_axis");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "rotation_axis_horizontal"), "set_rotation_axis_horizontal", "is_rotation_axis_horizontal");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "flutter_fraction", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_flutter_fraction", "get_flutter_fraction");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "flutter_amplitude", PROPERTY_HINT_RANGE, "0,1.5708,0.001,suffix:rad"), "set_flutter_amplitude", "get_flutter_amplitude");
	ADD_GROUP("Size and Colour", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "size", PROPERTY_HINT_RANGE, "0,100,0.001,or_greater,suffix:m"), "set_size", "get_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "size_random", PROPERTY_HINT_RANGE, "0,1,0.001,or_greater"), "set_size_random", "get_size_random");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "size_curve", PROPERTY_HINT_RESOURCE_TYPE, "Curve"), "set_size_curve", "get_size_curve");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "color"), "set_color", "get_color");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "color_ramp", PROPERTY_HINT_RESOURCE_TYPE, "Gradient"), "set_color_ramp", "get_color_ramp");
	ADD_GROUP("Flipbook", "flipbook_");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "flipbook_mode", PROPERTY_HINT_ENUM, "Over Life,Frames Per Second"), "set_flipbook_mode", "get_flipbook_mode");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "flipbook_frames", PROPERTY_HINT_RANGE, "1,1024,1"), "set_flipbook_frames", "get_flipbook_frames");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "flipbook_fps", PROPERTY_HINT_RANGE, "0,240,0.01"), "set_flipbook_fps", "get_flipbook_fps");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "flipbook_random_start"), "set_flipbook_random_start", "is_flipbook_random_start");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "flipbook_start_frame", PROPERTY_HINT_RANGE, "0,1023,1"), "set_flipbook_start_frame", "get_flipbook_start_frame");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "flipbook_start_random", PROPERTY_HINT_RANGE, "0,1024,1"), "set_flipbook_start_random", "get_flipbook_start_random");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "flipbook_end_frame", PROPERTY_HINT_RANGE, "-1,1023,1"), "set_flipbook_end_frame", "get_flipbook_end_frame");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "flipbook_loop_start", PROPERTY_HINT_RANGE, "0,1023,1"), "set_flipbook_loop_start", "get_flipbook_loop_start");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "flipbook_loop_start_random", PROPERTY_HINT_RANGE, "0,1024,1"), "set_flipbook_loop_start_random", "get_flipbook_loop_start_random");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "flipbook_loop"), "set_flipbook_loop", "is_flipbook_loop");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "flipbook_fps_random", PROPERTY_HINT_RANGE, "0,240,0.01"), "set_flipbook_fps_random", "get_flipbook_fps_random");
	ADD_GROUP("Collision", "collision_");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "collision_enabled"), "set_collision_enabled", "is_collision_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::PLANE, "collision_plane"), "set_collision_plane", "get_collision_plane");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "collision_bounce", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_collision_bounce", "get_collision_bounce");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "collision_friction", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_collision_friction", "get_collision_friction");
	ADD_GROUP("Colliders", "");
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "colliders", PROPERTY_HINT_ARRAY_TYPE, MAKE_RESOURCE_TYPE_HINT("FxCollider")), "set_colliders", "get_colliders");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rest_lift_wind", PROPERTY_HINT_RANGE, "0,40,0.01,or_greater,suffix:m/s"), "set_rest_lift_wind", "get_rest_lift_wind");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rest_scuttle", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_rest_scuttle", "get_rest_scuttle");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rest_offset", PROPERTY_HINT_RANGE, "0,0.1,0.0001,or_greater,suffix:m"), "set_rest_offset", "get_rest_offset");
	ADD_GROUP("Child Spawning", "");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "spawn_rule", PROPERTY_HINT_RESOURCE_TYPE, "FxSpawnRule"), "set_spawn_rule", "get_spawn_rule");
	ADD_GROUP("Render", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "render_mode", PROPERTY_HINT_ENUM, "Sprite,Mesh,Medium"), "set_render_mode", "get_render_mode");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "alignment", PROPERTY_HINT_ENUM, "Camera,Velocity"), "set_alignment", "get_alignment");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "aspect_ratio", PROPERTY_HINT_RANGE, "0,16,0.001,or_greater"), "set_aspect_ratio", "get_aspect_ratio");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "speed_aspect_enabled"), "set_speed_aspect_enabled", "is_speed_aspect_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed_aspect_ratio", PROPERTY_HINT_RANGE, "0,64,0.001,or_greater"), "set_speed_aspect_ratio", "get_speed_aspect_ratio");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed_aspect_low", PROPERTY_HINT_RANGE, "0,100,0.001,or_greater,suffix:m/s"), "set_speed_aspect_low", "get_speed_aspect_low");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed_aspect_high", PROPERTY_HINT_RANGE, "0,100,0.001,or_greater,suffix:m/s"), "set_speed_aspect_high", "get_speed_aspect_high");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed_stretch", PROPERTY_HINT_RANGE, "0,1,0.0001,or_greater,suffix:s"), "set_speed_stretch", "get_speed_stretch");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "mesh", PROPERTY_HINT_RESOURCE_TYPE, "Mesh"), "set_mesh", "get_mesh");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "material", PROPERTY_HINT_RESOURCE_TYPE, "BaseMaterial3D,ShaderMaterial"), "set_material", "get_material");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "cast_shadows"), "set_cast_shadows", "is_casting_shadows");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "medium_density", PROPERTY_HINT_RANGE, "0,64,0.001,or_greater"), "set_medium_density", "get_medium_density");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "medium_max_radius", PROPERTY_HINT_RANGE, "1,8,0.01,suffix:voxels"), "set_medium_max_radius", "get_medium_max_radius");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "medium_conserve_mass"), "set_medium_conserve_mass", "is_medium_conserving_mass");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "medium_temperature", PROPERTY_HINT_RANGE, "0,6000,1,or_greater,suffix:K"), "set_medium_temperature", "get_medium_temperature");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "medium_temperature_end", PROPERTY_HINT_RANGE, "0,6000,1,or_greater,suffix:K"), "set_medium_temperature_end", "get_medium_temperature_end");
	ADD_PROPERTY(PropertyInfo(Variant::AABB, "visibility_aabb", PROPERTY_HINT_NONE, "suffix:m"), "set_visibility_aabb", "get_visibility_aabb");
	ADD_GROUP("Light", "light_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "light_lumens", PROPERTY_HINT_RANGE, "0,10000,0.001,or_greater,suffix:lm"), "set_light_lumens", "get_light_lumens");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "light_curve", PROPERTY_HINT_RESOURCE_TYPE, "Curve"), "set_light_curve", "get_light_curve");
	ADD_GROUP("Distance Fade", "fade_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fade_near_begin", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:m"), "set_fade_near_begin", "get_fade_near_begin");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fade_near_end", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:m"), "set_fade_near_end", "get_fade_near_end");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fade_far_begin", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:m"), "set_fade_far_begin", "get_fade_far_begin");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fade_far_end", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:m"), "set_fade_far_end", "get_fade_far_end");
	ADD_GROUP("Distance LOD", "lod_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lod_begin_distance", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:m"), "set_lod_begin_distance", "get_lod_begin_distance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lod_end_distance", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:m"), "set_lod_end_distance", "get_lod_end_distance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lod_end_spawn_scale", PROPERTY_HINT_RANGE, "0,1,0.001,or_greater"), "set_lod_end_spawn_scale", "get_lod_end_spawn_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lod_end_size_scale", PROPERTY_HINT_RANGE, "0,4,0.001,or_greater"), "set_lod_end_size_scale", "get_lod_end_size_scale");
	ADD_GROUP("Tracks", "");
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "tracks", PROPERTY_HINT_ARRAY_TYPE, MAKE_RESOURCE_TYPE_HINT("FxTrack")), "set_tracks", "get_tracks");

	BIND_ENUM_CONSTANT(SHAPE_POINT);
	BIND_ENUM_CONSTANT(SHAPE_BOX);
	BIND_ENUM_CONSTANT(SHAPE_SPHERE);
	BIND_ENUM_CONSTANT(SHAPE_CYLINDER);
	BIND_ENUM_CONSTANT(SHAPE_MESH);
	BIND_ENUM_CONSTANT(RENDER_SPRITE);
	BIND_ENUM_CONSTANT(RENDER_MESH);
	BIND_ENUM_CONSTANT(RENDER_MEDIUM);
	BIND_ENUM_CONSTANT(FLIPBOOK_OVER_LIFE);
	BIND_ENUM_CONSTANT(FLIPBOOK_FPS);
	BIND_ENUM_CONSTANT(DIRECTION_CONE);
	BIND_ENUM_CONSTANT(DIRECTION_ANGLES);
	BIND_ENUM_CONSTANT(VARIATION_RELATIVE);
	BIND_ENUM_CONSTANT(VARIATION_ABSOLUTE);
	BIND_ENUM_CONSTANT(MESH_EMIT_VERTICES);
	BIND_ENUM_CONSTANT(MESH_EMIT_FACE_CENTERS);
	BIND_ENUM_CONSTANT(MESH_EMIT_EDGE_CENTERS);
	BIND_ENUM_CONSTANT(MESH_EMIT_FACE_SURFACE);
	BIND_ENUM_CONSTANT(MESH_EMIT_EDGE_SURFACE);
	BIND_ENUM_CONSTANT(MESH_VELOCITY_DIRECTION);
	BIND_ENUM_CONSTANT(MESH_VELOCITY_NORMALS);
	BIND_ENUM_CONSTANT(MESH_VELOCITY_RANDOM);
	BIND_ENUM_CONSTANT(ALIGN_CAMERA);
	BIND_ENUM_CONSTANT(ALIGN_VELOCITY);
}

void FxSystem::set_emitters(const TypedArray<FxEmitter> &p_emitters) {
	emitters = p_emitters;
	emit_changed();
}

void FxSystem::set_preprocess(float p_seconds) {
	preprocess = CLAMP(p_seconds, 0.0f, 60.0f);
	emit_changed();
}

void FxSystem::set_speed_scale(float p_scale) {
	speed_scale = MAX(p_scale, 0.0f);
	emit_changed();
}

void FxSystem::set_tracks(const TypedArray<FxTrack> &p_tracks) {
	tracks = p_tracks;
	emit_changed();
}

void FxSystem::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_emitters", "emitters"), &FxSystem::set_emitters);
	ClassDB::bind_method(D_METHOD("get_emitters"), &FxSystem::get_emitters);
	ClassDB::bind_method(D_METHOD("set_preprocess", "seconds"), &FxSystem::set_preprocess);
	ClassDB::bind_method(D_METHOD("get_preprocess"), &FxSystem::get_preprocess);
	ClassDB::bind_method(D_METHOD("set_speed_scale", "scale"), &FxSystem::set_speed_scale);
	ClassDB::bind_method(D_METHOD("get_speed_scale"), &FxSystem::get_speed_scale);
	ClassDB::bind_method(D_METHOD("set_tracks", "tracks"), &FxSystem::set_tracks);
	ClassDB::bind_method(D_METHOD("get_tracks"), &FxSystem::get_tracks);

	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "emitters", PROPERTY_HINT_ARRAY_TYPE, MAKE_RESOURCE_TYPE_HINT("FxEmitter")), "set_emitters", "get_emitters");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "preprocess", PROPERTY_HINT_RANGE, "0,60,0.01,suffix:s"), "set_preprocess", "get_preprocess");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed_scale", PROPERTY_HINT_RANGE, "0,8,0.001,or_greater"), "set_speed_scale", "get_speed_scale");
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "tracks", PROPERTY_HINT_ARRAY_TYPE, MAKE_RESOURCE_TYPE_HINT("FxTrack")), "set_tracks", "get_tracks");
}
