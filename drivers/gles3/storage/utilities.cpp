/**************************************************************************/
/*  utilities.cpp                                                         */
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

#include "utilities.h"

#ifdef GLES3_ENABLED

#include "core/config/engine.h"
#include "core/os/os.h"
#include "drivers/gles3/storage/config.h"
#include "drivers/gles3/storage/light_storage.h"
#include "drivers/gles3/storage/material_storage.h"
#include "drivers/gles3/storage/mesh_storage.h"
#include "drivers/gles3/storage/particles_storage.h"
#include "drivers/gles3/storage/texture_storage.h"

#ifdef GL_API_ENABLED
#include "drivers/gles3/rasterizer_util_gles3.h"
#endif

using namespace GLES3;

Utilities *Utilities::singleton = nullptr;

Utilities::Utilities() {
	singleton = this;
	frame = 0;
	for (int i = 0; i < FRAME_COUNT; i++) {
		frames[i].index = 0;
		glGenQueries(max_timestamp_query_elements, frames[i].queries);

		frames[i].timestamp_names.resize(max_timestamp_query_elements);
		frames[i].timestamp_cpu_values.resize(max_timestamp_query_elements);
		frames[i].timestamp_count = 0;

		frames[i].timestamp_result_names.resize(max_timestamp_query_elements);
		frames[i].timestamp_cpu_result_values.resize(max_timestamp_query_elements);
		frames[i].timestamp_result_values.resize(max_timestamp_query_elements);
		frames[i].timestamp_result_count = 0;
	}
}

Utilities::~Utilities() {
	singleton = nullptr;
	for (int i = 0; i < FRAME_COUNT; i++) {
		glDeleteQueries(max_timestamp_query_elements, frames[i].queries);
	}

	if (texture_mem_cache) {
		uint32_t leaked_data_size = 0;
		for (const KeyValue<GLuint, ResourceAllocation> &E : texture_allocs_cache) {
#ifdef DEV_ENABLED
			ERR_PRINT(E.value.name + ": leaked " + itos(E.value.size) + " bytes.");
#else
			ERR_PRINT("Texture with GL ID of " + itos(E.key) + ": leaked " + itos(E.value.size) + " bytes.");
#endif
			leaked_data_size += E.value.size;
		}
		if (leaked_data_size < texture_mem_cache) {
			ERR_PRINT("Texture cache is not empty. There may be an additional texture leak of " + itos(texture_mem_cache - leaked_data_size) + " bytes.");
		}
	}

	if (render_buffer_mem_cache) {
		uint32_t leaked_data_size = 0;
		for (const KeyValue<GLuint, ResourceAllocation> &E : render_buffer_allocs_cache) {
#ifdef DEV_ENABLED
			ERR_PRINT(E.value.name + ": leaked " + itos(E.value.size) + " bytes.");
#else
			ERR_PRINT("Render buffer with GL ID of " + itos(E.key) + ": leaked " + itos(E.value.size) + " bytes.");
#endif
			leaked_data_size += E.value.size;
		}
		if (leaked_data_size < render_buffer_mem_cache) {
			ERR_PRINT("Render buffer cache is not empty. There may be an additional render buffer leak of " + itos(render_buffer_mem_cache - leaked_data_size) + " bytes.");
		}
	}

	if (buffer_mem_cache) {
		uint32_t leaked_data_size = 0;

		for (const KeyValue<GLuint, ResourceAllocation> &E : buffer_allocs_cache) {
#ifdef DEV_ENABLED
			ERR_PRINT(E.value.name + ": leaked " + itos(E.value.size) + " bytes.");
#else
			ERR_PRINT("Buffer with GL ID of " + itos(E.key) + ": leaked " + itos(E.value.size) + " bytes.");
#endif
			leaked_data_size += E.value.size;
		}
		if (leaked_data_size < buffer_mem_cache) {
			ERR_PRINT("Buffer cache is not empty. There may be an additional buffer leak of " + itos(buffer_mem_cache - leaked_data_size) + " bytes.");
		}
	}
}

Vector<uint8_t> Utilities::buffer_get_data(GLenum p_target, GLuint p_buffer, uint32_t p_buffer_size) {
	Vector<uint8_t> ret;

	if (p_buffer_size == 0) {
		return ret;
	}

	ret.resize_uninitialized(p_buffer_size);
	glBindBuffer(p_target, p_buffer);

#if defined(__EMSCRIPTEN__)
	{
		uint8_t *w = ret.ptrw();
		godot_webgl2_glGetBufferSubData(p_target, 0, p_buffer_size, w);
	}
#else
	void *data = glMapBufferRange(p_target, 0, p_buffer_size, GL_MAP_READ_BIT);
	ERR_FAIL_NULL_V(data, Vector<uint8_t>());
	{
		uint8_t *w = ret.ptrw();
		memcpy(w, data, p_buffer_size);
	}
	glUnmapBuffer(p_target);
#endif
	glBindBuffer(p_target, 0);
	return ret;
}

/* INSTANCES */

RSE::InstanceType Utilities::get_base_type(RID p_rid) const {
	MeshStorage *mesh_storage = GLES3::MeshStorage::get_singleton();
	if (mesh_storage->owns_mesh(p_rid)) {
		return RSE::INSTANCE_MESH;
	} else if (mesh_storage->owns_multimesh(p_rid)) {
		return RSE::INSTANCE_MULTIMESH;
	}
	LightStorage *light_storage = GLES3::LightStorage::get_singleton();
	if (light_storage->owns_light(p_rid)) {
		return RSE::INSTANCE_LIGHT;
	} else if (light_storage->owns_lightmap(p_rid)) {
		return RSE::INSTANCE_LIGHTMAP;
	}
	ParticlesStorage *particles_storage = GLES3::ParticlesStorage::get_singleton();
	if (particles_storage->owns_particles(p_rid)) {
		return RSE::INSTANCE_PARTICLES;
	} else if (light_storage->owns_reflection_probe(p_rid)) {
		return RSE::INSTANCE_REFLECTION_PROBE;
	} else if (particles_storage->owns_particles_collision(p_rid)) {
		return RSE::INSTANCE_PARTICLES_COLLISION;
	} else if (GLES3::TextureStorage::get_singleton()->owns_decal(p_rid)) {
		return RSE::INSTANCE_DECAL;
	} else if (owns_visibility_notifier(p_rid)) {
		return RSE::INSTANCE_VISIBLITY_NOTIFIER;
	}
	return RSE::INSTANCE_NONE;
}

bool Utilities::free(RID p_rid) {
	TextureStorage *texture_storage = GLES3::TextureStorage::get_singleton();
	if (texture_storage->owns_render_target(p_rid)) {
		texture_storage->render_target_free(p_rid);
		return true;
	} else if (texture_storage->owns_texture(p_rid)) {
		texture_storage->texture_free(p_rid);
		return true;
	} else if (texture_storage->owns_canvas_texture(p_rid)) {
		texture_storage->canvas_texture_free(p_rid);
		return true;
	}
	MaterialStorage *material_storage = GLES3::MaterialStorage::get_singleton();
	if (material_storage->owns_shader(p_rid)) {
		material_storage->shader_free(p_rid);
		return true;
	} else if (material_storage->owns_material(p_rid)) {
		material_storage->material_free(p_rid);
		return true;
	}
	MeshStorage *mesh_storage = GLES3::MeshStorage::get_singleton();
	if (mesh_storage->owns_mesh(p_rid)) {
		mesh_storage->mesh_free(p_rid);
		return true;
	} else if (mesh_storage->owns_multimesh(p_rid)) {
		mesh_storage->multimesh_free(p_rid);
		return true;
	} else if (mesh_storage->owns_mesh_instance(p_rid)) {
		mesh_storage->mesh_instance_free(p_rid);
		return true;
	}
	LightStorage *light_storage = GLES3::LightStorage::get_singleton();
	if (light_storage->owns_light(p_rid)) {
		light_storage->light_free(p_rid);
		return true;
	} else if (light_storage->owns_lightmap(p_rid)) {
		light_storage->lightmap_free(p_rid);
		return true;
	} else if (light_storage->owns_reflection_probe(p_rid)) {
		light_storage->reflection_probe_free(p_rid);
		return true;
	} else if (light_storage->owns_reflection_atlas(p_rid)) {
		light_storage->reflection_atlas_free(p_rid);
		return true;
	} else if (light_storage->owns_reflection_probe_instance(p_rid)) {
		light_storage->reflection_probe_instance_free(p_rid);
		return true;
	}
	ParticlesStorage *particles_storage = GLES3::ParticlesStorage::get_singleton();
	if (particles_storage->owns_particles(p_rid)) {
		particles_storage->particles_free(p_rid);
		return true;
	} else if (particles_storage->owns_particles_collision(p_rid)) {
		particles_storage->particles_collision_free(p_rid);
		return true;
	} else if (particles_storage->owns_particles_collision_instance(p_rid)) {
		particles_storage->particles_collision_instance_free(p_rid);
		return true;
	} else if (mesh_storage->owns_skeleton(p_rid)) {
		mesh_storage->skeleton_free(p_rid);
		return true;
	} else if (texture_storage->owns_decal(p_rid)) {
		texture_storage->decal_free(p_rid);
		return true;
	} else if (owns_visibility_notifier(p_rid)) {
		visibility_notifier_free(p_rid);
		return true;
	} else {
		return false;
	}
}

/* DEPENDENCIES */

void Utilities::base_update_dependency(RID p_base, DependencyTracker *p_instance) {
	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	if (mesh_storage->owns_mesh(p_base)) {
		Mesh *mesh = mesh_storage->get_mesh(p_base);
		p_instance->update_dependency(&mesh->dependency);
		return;
	} else if (mesh_storage->owns_multimesh(p_base)) {
		MultiMesh *multimesh = mesh_storage->get_multimesh(p_base);
		p_instance->update_dependency(&multimesh->dependency);
		if (multimesh->mesh.is_valid()) {
			base_update_dependency(multimesh->mesh, p_instance);
		}
		return;
	}
	LightStorage *light_storage = LightStorage::get_singleton();
	if (light_storage->owns_reflection_probe(p_base)) {
		Dependency *dependency = light_storage->reflection_probe_get_dependency(p_base);
		p_instance->update_dependency(dependency);
		return;
	} else if (light_storage->owns_light(p_base)) {
		Light *l = light_storage->get_light(p_base);
		p_instance->update_dependency(&l->dependency);
		return;
	}
	ParticlesStorage *particles_storage = ParticlesStorage::get_singleton();
	if (particles_storage->owns_particles(p_base)) {
		Dependency *dependency = particles_storage->particles_get_dependency(p_base);
		p_instance->update_dependency(dependency);
		return;
	} else if (particles_storage->owns_particles_collision(p_base)) {
		Dependency *dependency = particles_storage->particles_collision_get_dependency(p_base);
		p_instance->update_dependency(dependency);
		return;
	}
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	if (texture_storage->owns_decal(p_base)) {
		Dependency *dependency = texture_storage->decal_get_dependency(p_base);
		p_instance->update_dependency(dependency);
	} else if (owns_visibility_notifier(p_base)) {
		VisibilityNotifier *vn = get_visibility_notifier(p_base);
		p_instance->update_dependency(&vn->dependency);
	}
}

/* VISIBILITY NOTIFIER */

RID Utilities::visibility_notifier_allocate() {
	return visibility_notifier_owner.allocate_rid();
}

void Utilities::visibility_notifier_initialize(RID p_notifier) {
	visibility_notifier_owner.initialize_rid(p_notifier, VisibilityNotifier());
}

void Utilities::visibility_notifier_free(RID p_notifier) {
	VisibilityNotifier *vn = visibility_notifier_owner.get_or_null(p_notifier);
	vn->dependency.deleted_notify(p_notifier);
	visibility_notifier_owner.free(p_notifier);
}

void Utilities::visibility_notifier_set_aabb(RID p_notifier, const AABB &p_aabb) {
	VisibilityNotifier *vn = visibility_notifier_owner.get_or_null(p_notifier);
	ERR_FAIL_NULL(vn);
	vn->aabb = p_aabb;
	vn->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_AABB);
}

void Utilities::visibility_notifier_set_callbacks(RID p_notifier, const Callable &p_enter_callbable, const Callable &p_exit_callable) {
	VisibilityNotifier *vn = visibility_notifier_owner.get_or_null(p_notifier);
	ERR_FAIL_NULL(vn);
	vn->enter_callback = p_enter_callbable;
	vn->exit_callback = p_exit_callable;
}

AABB Utilities::visibility_notifier_get_aabb(RID p_notifier) const {
	const VisibilityNotifier *vn = visibility_notifier_owner.get_or_null(p_notifier);
	ERR_FAIL_NULL_V(vn, AABB());
	return vn->aabb;
}

void Utilities::visibility_notifier_call(RID p_notifier, bool p_enter, bool p_deferred) {
	VisibilityNotifier *vn = visibility_notifier_owner.get_or_null(p_notifier);
	ERR_FAIL_NULL(vn);

	if (p_enter) {
		if (vn->enter_callback.is_valid()) {
			if (p_deferred) {
				vn->enter_callback.call_deferred();
			} else {
				vn->enter_callback.call();
			}
		}
	} else {
		if (vn->exit_callback.is_valid()) {
			if (p_deferred) {
				vn->exit_callback.call_deferred();
			} else {
				vn->exit_callback.call();
			}
		}
	}
}

/* TIMING */

void Utilities::capture_timestamps_begin() {
	capture_timestamp("Frame Begin");
}

void Utilities::capture_timestamp(const String &p_name) {
	Frame &cur_frame = frames[frame];
	const uint32_t ts_idx = cur_frame.timestamp_count;
	ERR_FAIL_COND(ts_idx >= max_timestamp_query_elements);

#ifdef GL_API_ENABLED
	if (RasterizerUtilGLES3::is_gles_over_gl()) {
		glQueryCounter(cur_frame.queries[ts_idx], GL_TIMESTAMP);
	}
#endif // GL_API_ENABLED

	cur_frame.timestamp_names[ts_idx] = p_name;
	cur_frame.timestamp_cpu_values[ts_idx] = OS::get_singleton()->get_ticks_usec();
	cur_frame.timestamp_count = ts_idx + 1;
}

void Utilities::_capture_timestamps_begin() {
	// frame is incremented at the end of the frame so this gives us the queries for frame - 2. By then they should be ready.
	Frame &cur_frame = frames[frame];
	const uint32_t ts_count = cur_frame.timestamp_count;
	if (ts_count) {
#ifdef GL_API_ENABLED
		if (RasterizerUtilGLES3::is_gles_over_gl()) {
			uint64_t *res_ptr = cur_frame.timestamp_result_values.ptr();
			const GLuint *queries = cur_frame.queries;
			for (uint32_t i = 0; i < ts_count; i++) {
				uint64_t temp = 0;
				glGetQueryObjectui64v(queries[i], GL_QUERY_RESULT, &temp);
				res_ptr[i] = temp;
			}
		}
#endif // GL_API_ENABLED
		SWAP(cur_frame.timestamp_names, cur_frame.timestamp_result_names);
		SWAP(cur_frame.timestamp_cpu_values, cur_frame.timestamp_cpu_result_values);
	}

	cur_frame.timestamp_result_count = ts_count;
	cur_frame.timestamp_count = 0;
	cur_frame.index = Engine::get_singleton()->get_frames_drawn();
	capture_timestamp("Internal Begin");
}

void Utilities::capture_timestamps_end() {
	capture_timestamp("Internal End");
	frame = (frame + 1) % FRAME_COUNT;
}

uint32_t Utilities::get_captured_timestamps_count() const {
	return frames[frame].timestamp_result_count;
}

uint64_t Utilities::get_captured_timestamps_frame() const {
	return frames[frame].index;
}

uint64_t Utilities::get_captured_timestamp_gpu_time(uint32_t p_index) const {
	ERR_FAIL_UNSIGNED_INDEX_V(p_index, frames[frame].timestamp_result_count, 0);
	return frames[frame].timestamp_result_values[p_index];
}

uint64_t Utilities::get_captured_timestamp_cpu_time(uint32_t p_index) const {
	ERR_FAIL_UNSIGNED_INDEX_V(p_index, frames[frame].timestamp_result_count, 0);
	return frames[frame].timestamp_cpu_result_values[p_index];
}

String Utilities::get_captured_timestamp_name(uint32_t p_index) const {
	ERR_FAIL_UNSIGNED_INDEX_V(p_index, frames[frame].timestamp_result_count, String());
	return frames[frame].timestamp_result_names[p_index];
}

/* MISC */

void Utilities::update_dirty_resources() {
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	material_storage->_update_global_shader_uniforms();
	material_storage->_update_queued_materials();
	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	mesh_storage->_update_dirty_skeletons();
	mesh_storage->_update_dirty_multimeshes();
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	texture_storage->texture_atlas_redraw_textures();
	texture_storage->update_texture_atlas();
	texture_storage->update_decal_atlas();
}

void Utilities::set_debug_generate_wireframes(bool p_generate) {
	Config *config = Config::get_singleton();
	config->generate_wireframes = p_generate;
}

bool Utilities::has_os_feature(const String &p_feature) const {
	Config *config = Config::get_singleton();
	if (!config) {
		return false;
	}

	if (p_feature == "rgtc") {
		return config->rgtc_supported;
	}
	if (p_feature == "s3tc") {
		return config->s3tc_supported;
	}
	if (p_feature == "bptc") {
		return config->bptc_supported;
	}
	if (p_feature == "astc") {
		return config->astc_supported;
	}
	if (p_feature == "etc2") {
		return config->etc2_supported;
	}
	if (p_feature == "astc_hdr") {
		return config->astc_hdr_supported;
	}

	return false;
}

void Utilities::update_memory_info() {
}

uint64_t Utilities::get_rendering_info(RSE::RenderingInfo p_info) {
	if (p_info == RSE::RENDERING_INFO_TEXTURE_MEM_USED) {
		return texture_mem_cache + render_buffer_mem_cache; // Add render buffer memory to our texture mem.
	} else if (p_info == RSE::RENDERING_INFO_BUFFER_MEM_USED) {
		return buffer_mem_cache;
	} else if (p_info == RSE::RENDERING_INFO_VIDEO_MEM_USED) {
		return texture_mem_cache + buffer_mem_cache + render_buffer_mem_cache;
	}
	return 0;
}

String Utilities::get_video_adapter_name() const {
	const String rendering_device_name = String::utf8((const char *)glGetString(GL_RENDERER));
	// NVIDIA suffixes all GPU model names with "/PCIe/SSE2" in OpenGL (but not Vulkan). This isn't necessary to display nowadays, so it can be trimmed.
	return rendering_device_name.trim_suffix("/PCIe/SSE2");
}

String Utilities::get_video_adapter_vendor() const {
	const String rendering_device_vendor = String::utf8((const char *)glGetString(GL_VENDOR));
	// NVIDIA suffixes its vendor name with " Corporation". This is neither necessary to process nor display.
	return rendering_device_vendor.trim_suffix(" Corporation");
}

String Utilities::get_video_adapter_api_version() const {
	return String::utf8((const char *)glGetString(GL_VERSION));
}

Size2i Utilities::get_maximum_viewport_size() const {
	Config *config = Config::get_singleton();
	ERR_FAIL_NULL_V(config, Size2i());
	return Size2i(config->max_viewport_size[0], config->max_viewport_size[1]);
}

uint32_t Utilities::get_maximum_shader_varyings() const {
	Config *config = Config::get_singleton();
	ERR_FAIL_NULL_V(config, 31);
	return config->max_shader_varyings;
}

uint64_t Utilities::get_maximum_uniform_buffer_size() const {
	Config *config = Config::get_singleton();
	ERR_FAIL_NULL_V(config, 65536);
	return uint64_t(config->max_uniform_buffer_size);
}

#endif // GLES3_ENABLED
