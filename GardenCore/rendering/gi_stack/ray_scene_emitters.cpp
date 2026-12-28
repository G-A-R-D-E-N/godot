/**************************************************************************/
/*  ray_scene_emitters.cpp                                               */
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

#include "GardenCore/rendering/garden_render_hooks.h"
#include "GardenCore/rendering/gi_stack/gi_epochs.h"
#include "ray_scene.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "core/os/spin_lock.h"
#include "core/templates/hashfuncs.h"
#include "core/templates/sort_array.h"
#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_method.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"

#include <cfloat>

using namespace RendererRD;

static constexpr uint32_t LIGHT_GRID_SHAPE_STRIDE = 12;
static constexpr double LIGHT_GRID_MAX_CELLS = 262144.0;
static constexpr double LIGHT_GRID_MAX_ENTRIES = 524288.0;
static constexpr double LIGHT_GRID_MAX_EXTENT = 1.0e7;

static bool light_grid_everywhere(const RayScene::Light &p_light) {
	if (p_light.type == uint32_t(RSE::LIGHT_DIRECTIONAL)) {
		return true;
	}
	if (!(p_light.inv_radius > 0.0f && Math::is_finite(p_light.inv_radius)) || !(p_light.attenuation >= 0.0f && p_light.attenuation <= 12.0f)) {
		return true;
	}
	for (int k = 0; k < 3; k++) {
		if (!Math::is_finite(p_light.position[k]) || !Math::is_finite(p_light.direction[k]) || !Math::is_finite(p_light.half_a[k]) || !Math::is_finite(p_light.half_b[k])) {
			return true;
		}
	}
	if (p_light.type == uint32_t(RSE::LIGHT_SPOT) && !(p_light.cos_spot_angle < 1.0f && Math::is_finite(p_light.cos_spot_angle) && Math::is_finite(p_light.inv_spot_attenuation))) {
		return true;
	}
	return p_light.type == uint32_t(RSE::LIGHT_AREA) && !Math::is_finite(p_light.area);
}

void RayScene::_update_light_grid() {
	const bool on = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/light_grid");
	const float cell_setting = MAX(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ray_scene/light_grid_cell"), 0.25f);
	const uint32_t count = lights.size();
	LocalVector<float> &shape = light_grid_shape_scratch;
	shape.resize(count * LIGHT_GRID_SHAPE_STRIDE);
	for (uint32_t i = 0; i < count; i++) {
		const Light &light = lights[i];
		float *key = shape.ptr() + i * LIGHT_GRID_SHAPE_STRIDE;
		memset(key, 0, LIGHT_GRID_SHAPE_STRIDE * sizeof(float));
		if (light_grid_everywhere(light)) {
			key[0] = 1.0f;
			continue;
		}
		const bool area = light.type == uint32_t(RSE::LIGHT_AREA);
		key[1] = area ? 1.0f : 0.0f;
		key[2] = light.inv_radius;
		for (int k = 0; k < 3; k++) {
			key[3 + k] = light.position[k];
			key[6 + k] = area ? light.half_a[k] : 0.0f;
			key[9 + k] = area ? light.half_b[k] : 0.0f;
		}
	}
	const bool same_shape = shape.size() == light_grid_shape.size() && (shape.is_empty() || memcmp(shape.ptr(), light_grid_shape.ptr(), shape.size() * sizeof(float)) == 0);
	if (light_grid_built && same_shape && on == light_grid_on && cell_setting == light_grid_cell_setting) {
		return;
	}
	SWAP(light_grid_shape, light_grid_shape_scratch);
	light_grid_on = on;
	light_grid_cell_setting = cell_setting;
	light_grid_built = true;
	light_grid_prefix = count;
	light_grid_origin = Vector3();
	light_grid_inv_cell = 0.0f;
	light_grid_dims[0] = light_grid_dims[1] = light_grid_dims[2] = 0;
	light_grid_offsets.clear();
	light_grid_entries.clear();

	uint32_t prefix = 0;
	while (prefix < count && light_grid_everywhere(lights[prefix])) {
		prefix++;
	}
	bool usable = on && prefix < count;
	LocalVector<double> bounds;
	double extent = 0.0;
	double lo[3] = { Math::INF, Math::INF, Math::INF };
	double hi[3] = { -Math::INF, -Math::INF, -Math::INF };
	if (usable) {
		bounds.resize((count - prefix) * 4);
		for (uint32_t i = prefix; i < count; i++) {
			const Light &light = lights[i];
			if (light_grid_everywhere(light)) {
				usable = false;
				break;
			}
			double reach = 1.0 / double(light.inv_radius);
			if (light.type == uint32_t(RSE::LIGHT_AREA)) {
				double half_a = 0.0;
				double half_b = 0.0;
				for (int k = 0; k < 3; k++) {
					half_a += double(light.half_a[k]) * double(light.half_a[k]);
					half_b += double(light.half_b[k]) * double(light.half_b[k]);
				}
				reach += Math::sqrt(half_a) + Math::sqrt(half_b);
			}
			double *bound = bounds.ptr() + (i - prefix) * 4;
			for (int k = 0; k < 3; k++) {
				bound[k] = light.position[k];
				extent = MAX(extent, Math::abs(bound[k]) + reach);
			}
			bound[3] = reach;
		}
	}
	if (usable && !(extent <= LIGHT_GRID_MAX_EXTENT)) {
		usable = false;
	}
	if (usable) {
		for (uint32_t b = 0; b < count - prefix; b++) {
			double *bound = bounds.ptr() + b * 4;
			bound[3] = bound[3] * 1.001 + 0.01 + 1.0e-6 * extent;
			for (int k = 0; k < 3; k++) {
				lo[k] = MIN(lo[k], bound[k] - bound[3]);
				hi[k] = MAX(hi[k], bound[k] + bound[3]);
			}
		}
	}
	double cell = cell_setting;
	int64_t dims[3] = { 0, 0, 0 };
	if (usable) {
		usable = false;
		for (int attempt = 0; attempt < 96 && !usable; attempt++, cell *= 1.25) {
			double cells = 1.0;
			for (int k = 0; k < 3; k++) {
				const double span = Math::ceil((hi[k] - lo[k]) / cell);
				cells *= MAX(span, 1.0);
			}
			if (cells > LIGHT_GRID_MAX_CELLS) {
				continue;
			}
			for (int k = 0; k < 3; k++) {
				dims[k] = MAX(int64_t(Math::ceil((hi[k] - lo[k]) / cell)), int64_t(1));
			}
			double entries = 0.0;
			for (uint32_t b = 0; b < count - prefix && entries <= LIGHT_GRID_MAX_ENTRIES; b++) {
				const double *bound = bounds.ptr() + b * 4;
				double touched = 1.0;
				for (int k = 0; k < 3; k++) {
					const int64_t first = CLAMP(int64_t(Math::floor((bound[k] - bound[3] - lo[k]) / cell)), int64_t(0), dims[k] - 1);
					const int64_t last = CLAMP(int64_t(Math::floor((bound[k] + bound[3] - lo[k]) / cell)), int64_t(0), dims[k] - 1);
					touched *= double(last - first + 1);
				}
				entries += touched;
			}
			if (entries <= LIGHT_GRID_MAX_ENTRIES) {
				usable = true;
				break;
			}
		}
	}
	if (usable) {
		const uint32_t cell_count = uint32_t(dims[0] * dims[1] * dims[2]);
		light_grid_offsets.resize(cell_count + 1);
		memset(light_grid_offsets.ptr(), 0, light_grid_offsets.size() * sizeof(uint32_t));
		for (int pass = 0; pass < 2; pass++) {
			for (uint32_t i = prefix; i < count; i++) {
				const double *bound = bounds.ptr() + (i - prefix) * 4;
				const double reach_squared = bound[3] * bound[3];
				int64_t first[3];
				int64_t last[3];
				for (int k = 0; k < 3; k++) {
					first[k] = CLAMP(int64_t(Math::floor((bound[k] - bound[3] - lo[k]) / cell)), int64_t(0), dims[k] - 1);
					last[k] = CLAMP(int64_t(Math::floor((bound[k] + bound[3] - lo[k]) / cell)), int64_t(0), dims[k] - 1);
				}
				for (int64_t z = first[2]; z <= last[2]; z++) {
					const double low_z = lo[2] + double(z) * cell;
					const double dz = bound[2] - CLAMP(bound[2], low_z, low_z + cell);
					const double dz2 = dz * dz;
					if (dz2 > reach_squared) {
						continue;
					}
					for (int64_t y = first[1]; y <= last[1]; y++) {
						const double low_y = lo[1] + double(y) * cell;
						const double dy = bound[1] - CLAMP(bound[1], low_y, low_y + cell);
						const double dzy2 = dz2 + dy * dy;
						if (dzy2 > reach_squared) {
							continue;
						}
						const int64_t row_base = (z * dims[1] + y) * dims[0];
						for (int64_t x = first[0]; x <= last[0]; x++) {
							const double low_x = lo[0] + double(x) * cell;
							const double dx = bound[0] - CLAMP(bound[0], low_x, low_x + cell);
							if (dzy2 + dx * dx > reach_squared) {
								continue;
							}
							const uint32_t flat = uint32_t(row_base + x);
							if (pass == 0) {
								light_grid_offsets[flat + 1]++;
							} else {
								light_grid_entries[light_grid_offsets[flat]++] = i;
							}
						}
					}
				}
			}
			if (pass == 0) {
				for (uint32_t c = 0; c < cell_count; c++) {
					light_grid_offsets[c + 1] += light_grid_offsets[c];
				}
				light_grid_entries.resize(light_grid_offsets[cell_count]);
			} else {
				for (uint32_t c = cell_count; c > 0; c--) {
					light_grid_offsets[c] = light_grid_offsets[c - 1];
				}
				light_grid_offsets[0] = 0;
			}
		}
		light_grid_prefix = prefix;
		light_grid_origin = Vector3(real_t(lo[0]), real_t(lo[1]), real_t(lo[2]));
		light_grid_inv_cell = float(1.0 / cell);
		for (int k = 0; k < 3; k++) {
			light_grid_dims[k] = uint32_t(dims[k]);
		}
	}
	_ensure_buffer(light_grid_offset_buffer, light_grid_offset_capacity, MAX(light_grid_offsets.size(), 1u), sizeof(uint32_t), "Ray Scene Light Grid Offsets");
	_ensure_buffer(light_grid_entry_buffer, light_grid_entry_capacity, MAX(light_grid_entries.size(), 1u), sizeof(uint32_t), "Ray Scene Light Grid Entries");
	if (light_grid_offsets.size()) {
		RD::get_singleton()->buffer_update(light_grid_offset_buffer, 0, light_grid_offsets.size() * sizeof(uint32_t), light_grid_offsets.ptr());
	}
	if (light_grid_entries.size()) {
		RD::get_singleton()->buffer_update(light_grid_entry_buffer, 0, light_grid_entries.size() * sizeof(uint32_t), light_grid_entries.ptr());
	}
	if (OS::get_singleton()->is_stdout_verbose()) {
		print_line(vformat("RAYSCENE_LIGHT_GRID lights %d prefix %d dims %d,%d,%d cell %.3f entries %d", count, light_grid_prefix, light_grid_dims[0], light_grid_dims[1], light_grid_dims[2], light_grid_inv_cell > 0.0f ? 1.0f / light_grid_inv_cell : 0.0f, light_grid_entries.size()));
	}
}

void RayScene::_poll_room_grid() {
	const Variant value = MaterialStorage::get_singleton()->global_shader_parameter_get_internal(SNAME("ray_room_grid"));
	const Variant::Type type = value.get_type();
	const RID source = (type == Variant::RID || type == Variant::OBJECT) ? RID(value) : RID();
	const Variant origin_value = MaterialStorage::get_singleton()->global_shader_parameter_get_internal(SNAME("ray_room_grid_origin_size"));
	const Vector4 origin = origin_value.get_type() == Variant::VECTOR4 ? Vector4(origin_value) : Vector4();
	if (source == room_grid_source && origin == room_grid_origin) {
		return;
	}
	room_grid_origin = origin;
	if (source == room_grid_source) {
		triangle_emitters_built = false;
		return;
	}
	room_grid_source = source;
	room_grid_texture = source.is_valid() ? TextureStorage::get_singleton()->texture_get_rd_texture(source) : RID();
	triangle_emitters_built = false;
	print_line(vformat("Ray scene room grid changed: %s", source.is_valid() ? "valid" : Variant::get_type_name(type)));
}

void RayScene::_refresh_emitter_room_grid() {
	EmitterRoomGrid &grid = emitter_room_grid;
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	const Variant grid_value = material_storage->global_shader_parameter_get_internal(SNAME("ray_room_grid"));
	const Variant origin_size_value = material_storage->global_shader_parameter_get_internal(SNAME("ray_room_grid_origin_size"));
	const Variant::Type grid_type = grid_value.get_type();
	const bool grid_is_texture = grid_type == Variant::RID || grid_type == Variant::OBJECT;
	const RID grid_rid = grid_is_texture ? RID(grid_value) : RID();
	const Vector4 read_origin = origin_size_value.get_type() == Variant::VECTOR4 ? Vector4(origin_size_value) : Vector4();
	if (emitter_room_grid_read_done && grid_rid == emitter_room_grid_read && read_origin == emitter_room_grid_read_origin) {
		return;
	}
	emitter_room_grid_read_done = true;
	emitter_room_grid_read = grid_rid;
	emitter_room_grid_read_origin = read_origin;
	grid.valid = false;
	if (!grid_is_texture || origin_size_value.get_type() != Variant::VECTOR4) {
		print_line(vformat("Ray scene room grid: parameters %s %s", Variant::get_type_name(grid_type), Variant::get_type_name(origin_size_value.get_type())));
		return;
	}
	const Vector4 origin_size = origin_size_value;
	const float cell_size = MAX(origin_size.w, 0.01f);
	Ref<Image> image = TextureStorage::get_singleton()->texture_2d_get(RID(grid_value));
	if (image.is_null() || image->get_format() != Image::FORMAT_R8) {
		print_line(vformat("Ray scene room grid: image %s", image.is_null() ? "null" : itos(int(image->get_format()))));
		return;
	}
	PackedByteArray ids = image->get_data();
	if (int64_t(ids.size()) != int64_t(image->get_width()) * int64_t(image->get_height())) {
		return;
	}
	uint32_t max_room = 0;
	for (int64_t i = 0; i < ids.size(); i++) {
		max_room = MAX(max_room, uint32_t(ids[i]));
	}
	if (max_room == 0 || max_room > MAX_EMITTER_ROOMS) {
		print_line(vformat("Ray scene room grid: max room %d", int(max_room)));
		return;
	}
	grid.origin = Vector2(origin_size.x, origin_size.z);
	grid.cell_size = cell_size;
	grid.size = Vector2i(image->get_width(), image->get_height());
	grid.room_count = max_room;
	grid.ids = ids;
	grid.valid = true;
}

uint32_t RayScene::_emitter_room_at(const Vector3 &p_position) const {
	const EmitterRoomGrid &grid = emitter_room_grid;
	if (!grid.valid) {
		return 0u;
	}
	const Vector2 origin = grid.origin - Vector2(anchor.x, anchor.z);
	const int32_t x = int32_t(Math::floor((p_position.x - origin.x) / grid.cell_size));
	const int32_t z = int32_t(Math::floor((p_position.z - origin.y) / grid.cell_size));
	if (x < 0 || z < 0 || x >= grid.size.x || z >= grid.size.y) {
		return 0u;
	}
	return uint32_t(grid.ids[z * grid.size.x + x]);
}

void RayScene::_update_triangle_emitters(const LocalVector<TriangleEmitterSource> &p_sources, const LocalVector<uint32_t> &p_order) {
	triangle_emitters.clear();
	_refresh_emitter_room_grid();
	const int64_t emitter_filter = int64_t(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/emitter_instance"));
	bool capped = false;
	for (const TriangleEmitterSource &source : p_sources) {
		const MeshEntry *mesh = meshes.getptr(source.mesh);
		if (!mesh || !mesh->built || source.instance >= p_order.size()) {
			continue;
		}
		for (uint32_t t = 0; t < uint32_t(mesh->triangle_surface.size()); t++) {
			const uint32_t surface = mesh->triangle_surface[t];
			if (surface >= source.surface_count || source.material_offset + surface >= materials.size()) {
				continue;
			}
			const Material &material = materials[source.material_offset + surface];
			if (!(material.emission[0] > 0.0f || material.emission[1] > 0.0f || material.emission[2] > 0.0f) && material.emission_texture == 0) {
				continue;
			}
			if ((material.flags & MATERIAL_FLAG_SKIP) != 0u) {
				continue;
			}
			if (triangle_emitters.size() >= MAX_TRIANGLE_EMITTERS) {
				capped = true;
				break;
			}
			TriangleEmitter emitter = {};
			float *const corners[3] = { emitter.v0, emitter.v1, emitter.v2 };
			for (uint32_t v = 0; v < 3; v++) {
				const Vector3 position = source.transform.xform(mesh->positions[mesh->indices[t * 3 + v]]);
				corners[v][0] = position.x;
				corners[v][1] = position.y;
				corners[v][2] = position.z;
			}
			{
				const Vector3 centre = (Vector3(corners[0][0], corners[0][1], corners[0][2]) + Vector3(corners[1][0], corners[1][1], corners[1][2]) + Vector3(corners[2][0], corners[2][1], corners[2][2])) / 3.0f;
				emitter.pad[0] = _emitter_room_at(centre);
			}
			emitter.instance = p_order[source.instance];
			if (emitter_filter >= 0 && int64_t(emitter.instance) != emitter_filter) {
				continue;
			}
			emitter.material = source.material_offset + surface;
			emitter.uv_index = mesh->triangle_offset + t;
			emitter.flags = source.proxied ? TRIANGLE_EMITTER_PROXIED : 0u;
			memcpy(&emitter.pad[1], &source.window_range, sizeof(float));
			triangle_emitters.push_back(emitter);
		}
		if (capped) {
			break;
		}
	}
	Variant debug_near;
	if (ProjectSettings *ps = ProjectSettings::get_singleton()) {
		static SpinLock debug_near_lock;
		static uint64_t debug_near_version = UINT64_MAX;
		static bool has_debug_near = false;
		const uint64_t version = ps->get_version();
		debug_near_lock.lock();
		const bool cached_hit = debug_near_version == version;
		const bool cached_has = has_debug_near;
		debug_near_lock.unlock();
		if (!cached_hit || cached_has) {
			debug_near = ps->get_setting("rendering/global_illumination/ray_scene/debug_emitters_near", Variant());
			if (!cached_hit) {
				debug_near_lock.lock();
				debug_near_version = version;
				has_debug_near = debug_near.get_type() == Variant::VECTOR3;
				debug_near_lock.unlock();
			}
		}
	}
	if (debug_near.get_type() == Variant::VECTOR3) {
		const Vector3 near_world = debug_near;
		const Vector3 near_ray = near_world - anchor;
		const float radius = float(ProjectSettings::get_singleton()->get_setting("rendering/global_illumination/ray_scene/debug_emitters_radius", 8.0));
		print_line(vformat("EMITTER_NEAR query world %s anchor %s radius %.2f sources %d", near_world, anchor, radius, int(p_sources.size())));
		for (const TriangleEmitterSource &source : p_sources) {
			const float distance = source.transform.origin.distance_to(near_ray);
			if (distance > radius) {
				continue;
			}
			const uint32_t instance = source.instance < p_order.size() ? p_order[source.instance] : 0xFFFFFFFFu;
			print_line(vformat("EMITTER_NEAR instance %d distance %.2f origin_world %s proxied %s window_range %.2f mesh \"%s\"", int(instance), distance, source.transform.origin + anchor, source.proxied ? "yes" : "no", source.window_range, MeshStorage::get_singleton()->mesh_get_path(source.mesh)));
			const MeshEntry *near_mesh = meshes.getptr(source.mesh);
			for (uint32_t s = 0; s < source.surface_count && source.material_offset + s < materials.size(); s++) {
				const Material &m = materials[source.material_offset + s];
				if (!(m.emission[0] > 0.0f || m.emission[1] > 0.0f || m.emission[2] > 0.0f) && m.emission_texture == 0) {
					continue;
				}
				double area = 0.0;
				uint32_t surface_triangles = 0;
				if (near_mesh && near_mesh->built) {
					for (uint32_t t = 0; t < uint32_t(near_mesh->triangle_surface.size()); t++) {
						if (near_mesh->triangle_surface[t] != s) {
							continue;
						}
						const Vector3 a = source.transform.xform(near_mesh->positions[near_mesh->indices[t * 3 + 0]]);
						const Vector3 b = source.transform.xform(near_mesh->positions[near_mesh->indices[t * 3 + 1]]);
						const Vector3 c = source.transform.xform(near_mesh->positions[near_mesh->indices[t * 3 + 2]]);
						area += 0.5 * double((b - a).cross(c - a).length());
						surface_triangles++;
					}
				}
				print_line(vformat("EMITTER_NEAR   surface %d triangles %d area_m2 %.6f flux_lm %.2f (pi x area x mean_lum)", int(s), int(surface_triangles), area, Math::PI * area * double(m.emission_mean_luminance)));
				print_line(vformat("EMITTER_NEAR   surface %d emission %.4f %.4f %.4f mean_lum %.4f texture %d texel_scale %.4f nits_range %.2f %.2f ranges %s skip %s", int(s), m.emission[0], m.emission[1], m.emission[2], m.emission_mean_luminance, int(m.emission_texture), m.emission_texel_scale, m.emission_nits_range[0], m.emission_nits_range[1], (m.emission_flags & EMISSION_FLAG_TEXTURE_RANGES) ? "yes" : "no", (m.flags & MATERIAL_FLAG_SKIP) ? "yes" : "no"));
			}
		}
	}
	triangle_emitter_count = triangle_emitters.size();
	triangle_emitters_capped = capped;
	emitter_room_starts.clear();
	LocalVector<uint32_t> room_counts;
	if (emitter_room_grid.valid && !capped) {
		const uint32_t room_count = emitter_room_grid.room_count;
		room_counts.resize(room_count + 1);
		memset(room_counts.ptr(), 0, (room_count + 1) * sizeof(uint32_t));
		for (const TriangleEmitter &emitter : triangle_emitters) {
			room_counts[MIN(emitter.pad[0], room_count)]++;
		}
		emitter_room_starts.resize(room_count + 2);
		uint32_t running = 0;
		for (uint32_t r = 0; r <= room_count; r++) {
			emitter_room_starts[r] = running;
			running += room_counts[r];
		}
		emitter_room_starts[room_count + 1] = running;
		LocalVector<TriangleEmitter> sorted;
		sorted.resize(triangle_emitters.size());
		LocalVector<uint32_t> cursor(emitter_room_starts);
		for (const TriangleEmitter &emitter : triangle_emitters) {
			const uint32_t room = MIN(emitter.pad[0], room_count);
			sorted[cursor[room]++] = emitter;
		}
		SWAP(triangle_emitters, sorted);
		emitter_room_count = room_count;
		emitter_room_table_generation++;
	} else {
		emitter_room_count = 0;
		emitter_room_table_generation++;
	}
	uint32_t emitter_instances = 0;
	uint32_t emitter_proxied_instances = 0;
	{
		HashSet<uint32_t> unique_instances;
		for (const TriangleEmitter &emitter : triangle_emitters) {
			if (unique_instances.has(emitter.instance)) {
				continue;
			}
			unique_instances.insert(emitter.instance);
			emitter_instances++;
			if ((emitter.flags & TRIANGLE_EMITTER_PROXIED) != 0u) {
				emitter_proxied_instances++;
			}
		}
	}
	if (triangle_emitters.is_empty()) {
		triangle_emitters.push_back(TriangleEmitter());
	}
	const uint64_t log_key = (uint64_t(emitter_room_count) << 48) ^ (uint64_t(triangle_emitter_count) << 32) ^ (uint64_t(emitter_instances) << 8) ^ emitter_proxied_instances ^ (triangle_emitters_capped ? (uint64_t(1) << 63) : 0);
	if (log_key != emitter_log_key) {
		emitter_log_key = log_key;
		if (!room_counts.is_empty()) {
			const uint32_t room_count = emitter_room_count;
			String histogram;
			for (uint32_t r = 0; r <= room_count; r++) {
				histogram += String(r > 0 ? "," : "") + itos(room_counts[r]);
			}
			print_line(vformat("Ray scene emitter rooms: %d rooms, grid %dx%d cell %.2f origin %.2f,%.2f anchor %.2f,%.2f, %d emitters sorted, %d unassigned, counts %s", int(room_count), emitter_room_grid.size.x, emitter_room_grid.size.y, emitter_room_grid.cell_size, emitter_room_grid.origin.x - anchor.x, emitter_room_grid.origin.y - anchor.z, anchor.x, anchor.z, int(triangle_emitter_count), int(room_counts[room_count]), histogram));
		}
		print_line(vformat("Ray scene triangle emitters: %d triangles across %d instances (%d proxied)%s", triangle_emitter_count, emitter_instances, emitter_proxied_instances, triangle_emitters_capped ? " (capped)" : ""));
	}
	if (emitter_filter >= 0) {
		print_line(vformat("Ray scene emitter filter: instance %d, %d triangles kept", int(emitter_filter), int(triangle_emitter_count)));
	}
	if (triangles_logged < 64 && OS::get_singleton()->is_stdout_verbose()) {
		triangles_logged++;
		for (const TriangleEmitterSource &source : p_sources) {
			const MeshEntry *mesh = meshes.getptr(source.mesh);
			if (!mesh || !mesh->built || source.instance >= p_order.size()) {
				continue;
			}
			uint32_t instance_triangles = 0;
			HashSet<uint32_t> surfaces;
			for (uint32_t t = 0; t < uint32_t(mesh->triangle_surface.size()); t++) {
				const uint32_t surface = mesh->triangle_surface[t];
				if (surface >= source.surface_count || source.material_offset + surface >= materials.size()) {
					continue;
				}
				const Material &material = materials[source.material_offset + surface];
				if (!(material.emission[0] > 0.0f || material.emission[1] > 0.0f || material.emission[2] > 0.0f) && material.emission_texture == 0) {
					continue;
				}
				instance_triangles++;
				surfaces.insert(surface);
			}
			if (instance_triangles == 0) {
				continue;
			}
			String surface_list;
			for (const uint32_t &surface : surfaces) {
				const Material &material = materials[source.material_offset + surface];
				if (!surface_list.is_empty()) {
					surface_list += ",";
				}
				surface_list += vformat("%d(layer %d scale %.4f flat %.3f)", surface, int(material.emission_texture), material.emission_texel_scale, material.emission_mean_luminance);
			}
			print_line(vformat("Ray scene emitter: mesh \"%s\" instance %d triangles %d surfaces %s proxied %s", MeshStorage::get_singleton()->mesh_get_path(source.mesh), int(p_order[source.instance]), int(instance_triangles), surface_list, source.proxied ? "yes" : "no"));
		}
	}
	_ensure_buffer(triangle_emitter_buffer, triangle_emitter_capacity, triangle_emitters.size(), sizeof(TriangleEmitter), "Ray Scene Triangle Emitters");
	RD::get_singleton()->buffer_update(triangle_emitter_buffer, 0, triangle_emitters.size() * sizeof(TriangleEmitter), triangle_emitters.ptr());
}
