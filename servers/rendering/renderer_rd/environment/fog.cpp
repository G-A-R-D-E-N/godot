/**************************************************************************/
/*  fog.cpp                                                               */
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

#include "fog.h"

#include "GardenCore/rendering/gi_stack/fog_ddgi.h"
#include "GardenCore/rendering/gi_stack/fog_precision.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/cluster_builder_rd.h"
#include "servers/rendering/renderer_rd/environment/sky.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_default.h"
#include "servers/rendering/storage/environment_storage.h"

using namespace RendererRD;

Fog *Fog::singleton = nullptr;

Fog::Fog() {
	singleton = this;
}

Fog::~Fog() {
	singleton = nullptr;
}

int Fog::_get_fog_shader_group() {
	RenderingDevice *rd = RD::get_singleton();
	bool use_32_bit_atomics = rd->has_feature(RD::SUPPORTS_IMAGE_ATOMIC_32_BIT);
	bool use_vulkan_memory_model = rd->has_feature(RD::SUPPORTS_VULKAN_MEMORY_MODEL);
	if (use_vulkan_memory_model) {
		return use_32_bit_atomics ? VolumetricFogShader::SHADER_GROUP_VULKAN_MEMORY_MODEL : VolumetricFogShader::SHADER_GROUP_VULKAN_MEMORY_MODEL_NO_ATOMICS;
	} else {
		return use_32_bit_atomics ? VolumetricFogShader::SHADER_GROUP_BASE : VolumetricFogShader::SHADER_GROUP_NO_ATOMICS;
	}
}

int Fog::_get_fog_variant() {
	RenderingDevice *rd = RD::get_singleton();
	bool use_32_bit_atomics = rd->has_feature(RD::SUPPORTS_IMAGE_ATOMIC_32_BIT);
	bool use_vulkan_memory_model = rd->has_feature(RD::SUPPORTS_VULKAN_MEMORY_MODEL);
	return (use_vulkan_memory_model ? 2 : 0) + (use_32_bit_atomics ? 0 : 1);
}

int Fog::_get_fog_process_variant(int p_idx) {
	RenderingDevice *rd = RD::get_singleton();
	bool use_32_bit_atomics = rd->has_feature(RD::SUPPORTS_IMAGE_ATOMIC_32_BIT);
	bool use_vulkan_memory_model = rd->has_feature(RD::SUPPORTS_VULKAN_MEMORY_MODEL);
	return (use_vulkan_memory_model ? (VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_MAX * 2) : 0) + (use_32_bit_atomics ? 0 : VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_MAX) + p_idx;
}

/* FOG VOLUMES */

RID Fog::fog_volume_allocate() {
	return fog_volume_owner.allocate_rid();
}

void Fog::fog_volume_initialize(RID p_rid) {
	fog_volume_owner.initialize_rid(p_rid, FogVolume());
}

void Fog::fog_volume_free(RID p_rid) {
	FogVolume *fog_volume = fog_volume_owner.get_or_null(p_rid);
	ERR_FAIL_NULL(fog_volume);
	fog_volume->dependency.deleted_notify(p_rid);
	fog_volume_owner.free(p_rid);
}

Dependency *Fog::fog_volume_get_dependency(RID p_fog_volume) const {
	FogVolume *fog_volume = fog_volume_owner.get_or_null(p_fog_volume);
	ERR_FAIL_NULL_V(fog_volume, nullptr);

	return &fog_volume->dependency;
}

void Fog::fog_volume_set_shape(RID p_fog_volume, RSE::FogVolumeShape p_shape) {
	FogVolume *fog_volume = fog_volume_owner.get_or_null(p_fog_volume);
	ERR_FAIL_NULL(fog_volume);

	if (p_shape == fog_volume->shape) {
		return;
	}

	fog_volume->shape = p_shape;
	fog_volume->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_AABB);
}

void Fog::fog_volume_set_size(RID p_fog_volume, const Vector3 &p_size) {
	FogVolume *fog_volume = fog_volume_owner.get_or_null(p_fog_volume);
	ERR_FAIL_NULL(fog_volume);

	fog_volume->size = p_size;
	fog_volume->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_AABB);
}

void Fog::fog_volume_set_material(RID p_fog_volume, RID p_material) {
	FogVolume *fog_volume = fog_volume_owner.get_or_null(p_fog_volume);
	ERR_FAIL_NULL(fog_volume);
	fog_volume->material = p_material;
}

RID Fog::fog_volume_get_material(RID p_fog_volume) const {
	FogVolume *fog_volume = fog_volume_owner.get_or_null(p_fog_volume);
	ERR_FAIL_NULL_V(fog_volume, RID());

	return fog_volume->material;
}

RSE::FogVolumeShape Fog::fog_volume_get_shape(RID p_fog_volume) const {
	FogVolume *fog_volume = fog_volume_owner.get_or_null(p_fog_volume);
	ERR_FAIL_NULL_V(fog_volume, RSE::FOG_VOLUME_SHAPE_BOX);

	return fog_volume->shape;
}

AABB Fog::fog_volume_get_aabb(RID p_fog_volume) const {
	FogVolume *fog_volume = fog_volume_owner.get_or_null(p_fog_volume);
	ERR_FAIL_NULL_V(fog_volume, AABB());

	switch (fog_volume->shape) {
		case RSE::FOG_VOLUME_SHAPE_ELLIPSOID:
		case RSE::FOG_VOLUME_SHAPE_CONE:
		case RSE::FOG_VOLUME_SHAPE_CYLINDER:
		case RSE::FOG_VOLUME_SHAPE_BOX: {
			AABB aabb;
			aabb.position = -fog_volume->size / 2;
			aabb.size = fog_volume->size;
			return aabb;
		}
		default: {
			// Need some size otherwise will get culled
			return AABB(Vector3(-1, -1, -1), Vector3(2, 2, 2));
		}
	}
}

Vector3 Fog::fog_volume_get_size(RID p_fog_volume) const {
	const FogVolume *fog_volume = fog_volume_owner.get_or_null(p_fog_volume);
	ERR_FAIL_NULL_V(fog_volume, Vector3());
	return fog_volume->size;
}

////////////////////////////////////////////////////////////////////////////////
// Fog material

bool Fog::FogMaterialData::update_parameters(const HashMap<StringName, Variant> &p_parameters, bool p_uniform_dirty, bool p_textures_dirty) {
	uniform_set_updated = true;

	return update_parameters_uniform_set(p_parameters, p_uniform_dirty, p_textures_dirty, shader_data->uniforms, shader_data->ubo_offsets.ptr(), shader_data->texture_uniforms, shader_data->default_texture_params, shader_data->ubo_size, uniform_set, Fog::get_singleton()->volumetric_fog.shader.version_get_shader(shader_data->version, _get_fog_variant()), VolumetricFogShader::FogSet::FOG_SET_MATERIAL, true, true);
}

Fog::FogMaterialData::~FogMaterialData() {
	free_parameters_uniform_set(uniform_set);
}

RendererRD::MaterialStorage::ShaderData *Fog::_create_fog_shader_func() {
	FogShaderData *shader_data = memnew(FogShaderData);
	return shader_data;
}

RendererRD::MaterialStorage::ShaderData *Fog::_create_fog_shader_funcs() {
	return Fog::get_singleton()->_create_fog_shader_func();
}

RendererRD::MaterialStorage::MaterialData *Fog::_create_fog_material_func(FogShaderData *p_shader) {
	FogMaterialData *material_data = memnew(FogMaterialData);
	material_data->shader_data = p_shader;
	//update will happen later anyway so do nothing.
	return material_data;
}

RendererRD::MaterialStorage::MaterialData *Fog::_create_fog_material_funcs(RendererRD::MaterialStorage::ShaderData *p_shader) {
	return Fog::get_singleton()->_create_fog_material_func(static_cast<FogShaderData *>(p_shader));
}

////////////////////////////////////////////////////////////////////////////////
// FOG VOLUMES INSTANCE

RID Fog::fog_volume_instance_create(RID p_fog_volume) {
	FogVolumeInstance fvi;
	fvi.volume = p_fog_volume;
	return fog_volume_instance_owner.make_rid(fvi);
}

void Fog::fog_instance_free(RID p_rid) {
	fog_volume_instance_owner.free(p_rid);
}

////////////////////////////////////////////////////////////////////////////////
// Volumetric Fog Shader

void Fog::init_fog_shader(uint32_t p_max_directional_lights, int p_roughness_layers, bool p_is_using_radiance_octmap_array) {
	MaterialStorage *material_storage = MaterialStorage::get_singleton();

	{
		String defines = "#define SAMPLERS_BINDING_FIRST_INDEX " + itos(SAMPLERS_BINDING_FIRST_INDEX) + "\n";
		// Initialize local fog shader
		Vector<ShaderRD::VariantDefine> volumetric_fog_modes;
		volumetric_fog_modes.push_back(ShaderRD::VariantDefine(VolumetricFogShader::SHADER_GROUP_BASE, "", false));
		volumetric_fog_modes.push_back(ShaderRD::VariantDefine(VolumetricFogShader::SHADER_GROUP_NO_ATOMICS, "#define NO_IMAGE_ATOMICS\n", false));
		volumetric_fog_modes.push_back(ShaderRD::VariantDefine(VolumetricFogShader::SHADER_GROUP_VULKAN_MEMORY_MODEL, "#define USE_VULKAN_MEMORY_MODEL\n", false));
		volumetric_fog_modes.push_back(ShaderRD::VariantDefine(VolumetricFogShader::SHADER_GROUP_VULKAN_MEMORY_MODEL_NO_ATOMICS, "#define USE_VULKAN_MEMORY_MODEL\n#define NO_IMAGE_ATOMICS\n", false));

		volumetric_fog.shader.initialize(volumetric_fog_modes, defines);
		volumetric_fog.shader.enable_group(_get_fog_shader_group());

		material_storage->shader_set_data_request_function(RendererRD::MaterialStorage::SHADER_TYPE_FOG, _create_fog_shader_funcs);
		material_storage->material_set_data_request_function(RendererRD::MaterialStorage::SHADER_TYPE_FOG, _create_fog_material_funcs);
		volumetric_fog.volume_ubo = RD::get_singleton()->uniform_buffer_create(sizeof(VolumetricFogShader::VolumeUBO));
	}

	{
		ShaderCompiler::DefaultIdentifierActions actions;

		actions.renames["TIME"] = "scene_params.time";
		actions.renames["PI"] = String::num(Math::PI);
		actions.renames["TAU"] = String::num(Math::TAU);
		actions.renames["E"] = String::num(Math::E);
		actions.renames["WORLD_POSITION"] = "world.xyz";
		actions.renames["OBJECT_POSITION"] = "params.position";
		actions.renames["UVW"] = "uvw";
		actions.renames["SIZE"] = "params.size";
		actions.renames["ALBEDO"] = "albedo";
		actions.renames["DENSITY"] = "density";
		actions.renames["EMISSION"] = "emission";
		actions.renames["SDF"] = "sdf";

		actions.usage_defines["SDF"] = "#define SDF_USED\n";
		actions.usage_defines["DENSITY"] = "#define DENSITY_USED\n";
		actions.usage_defines["ALBEDO"] = "#define ALBEDO_USED\n";
		actions.usage_defines["EMISSION"] = "#define EMISSION_USED\n";

		actions.base_texture_binding_index = 1;
		actions.texture_layout_set = VolumetricFogShader::FogSet::FOG_SET_MATERIAL;
		actions.base_uniform_string = "material.";

		actions.default_filter = ShaderLanguage::FILTER_LINEAR_MIPMAP;
		actions.default_repeat = ShaderLanguage::REPEAT_DISABLE;
		actions.global_buffer_array_variable = "global_shader_uniforms.data";

		volumetric_fog.compiler.initialize(actions);
	}

	{
		// default material and shader for fog shader
		volumetric_fog.default_shader = material_storage->shader_allocate();
		material_storage->shader_initialize(volumetric_fog.default_shader);
		material_storage->shader_set_code(volumetric_fog.default_shader, R"(
// Default fog shader.

shader_type fog;

void fog() {
DENSITY = 1.0;
ALBEDO = vec3(1.0);
}
)");
		volumetric_fog.default_material = material_storage->material_allocate();
		material_storage->material_initialize(volumetric_fog.default_material);
		material_storage->material_set_shader(volumetric_fog.default_material, volumetric_fog.default_shader);

		FogMaterialData *md = static_cast<FogMaterialData *>(material_storage->material_get_data(volumetric_fog.default_material, RendererRD::MaterialStorage::SHADER_TYPE_FOG));
		volumetric_fog.default_shader_rd = volumetric_fog.shader.version_get_shader(md->shader_data->version, _get_fog_variant());

		Vector<RD::Uniform> uniforms;

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.binding = 2;
			u.append_id(RendererRD::MaterialStorage::get_singleton()->global_shader_uniforms_get_storage_buffer());
			uniforms.push_back(u);
		}

		material_storage->samplers_rd_get_default().append_uniforms(uniforms, SAMPLERS_BINDING_FIRST_INDEX);

		volumetric_fog.base_uniform_set = RD::get_singleton()->uniform_set_create(uniforms, volumetric_fog.default_shader_rd, VolumetricFogShader::FogSet::FOG_SET_BASE);
	}

	{
		String defines = "\n#define MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS " + itos(p_max_directional_lights) + "\n";
		defines += "\n#define MAX_SKY_LOD " + itos(p_roughness_layers - 1) + ".0\n";
		if (p_is_using_radiance_octmap_array) {
			defines += "\n#define USE_RADIANCE_OCTMAP_ARRAY \n";
		}
		Vector<ShaderRD::VariantDefine> volumetric_fog_modes;
		int shader_group = 0;
		for (int vk_memory_model = 0; vk_memory_model < 2; vk_memory_model++) {
			for (int no_atomics = 0; no_atomics < 2; no_atomics++) {
				String base_define = vk_memory_model ? "\n#define USE_VULKAN_MEMORY_MODEL" : "";
				base_define += no_atomics ? "\n#define NO_IMAGE_ATOMICS" : "";
				volumetric_fog_modes.push_back(ShaderRD::VariantDefine(shader_group, base_define + "\n#define MODE_DENSITY\n", false));
				volumetric_fog_modes.push_back(ShaderRD::VariantDefine(shader_group, base_define + "\n#define MODE_DENSITY\n#define ENABLE_SDFGI\n", false));
				volumetric_fog_modes.push_back(ShaderRD::VariantDefine(shader_group, base_define + "\n#define MODE_FILTER\n", false));
				volumetric_fog_modes.push_back(ShaderRD::VariantDefine(shader_group, base_define + "\n#define MODE_FILTER\n#define FILTER_AXIS_Y\n", false));
				volumetric_fog_modes.push_back(ShaderRD::VariantDefine(shader_group, base_define + "\n#define MODE_FOG\n", false));
				volumetric_fog_modes.push_back(ShaderRD::VariantDefine(shader_group, base_define + "\n#define MODE_COPY\n", false));
				volumetric_fog_modes.push_back(ShaderRD::VariantDefine(shader_group, base_define + "\n#define MODE_TEMPORAL\n", false));
				shader_group++;
			}
		}

		volumetric_fog.process_defines = defines;
		volumetric_fog.process_shader.initialize(volumetric_fog_modes, defines);
		volumetric_fog.process_shader.enable_group(_get_fog_shader_group());

		volumetric_fog.process_shader_version = volumetric_fog.process_shader.version_create();
		for (int i = 0; i < VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_MAX; i++) {
			volumetric_fog.process_pipelines[i].create_compute_pipeline(volumetric_fog.process_shader.version_get_shader(volumetric_fog.process_shader_version, _get_fog_process_variant(i)));
		}
		volumetric_fog.params_ubo = RD::get_singleton()->uniform_buffer_create(sizeof(VolumetricFogShader::ParamsUBO));
	}
}

void Fog::free_fog_shader() {
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	for (int i = 0; i < VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_MAX; i++) {
		volumetric_fog.process_pipelines[i].free();
	}
	if (volumetric_fog.process_shader_version.is_valid()) {
		volumetric_fog.process_shader.version_free(volumetric_fog.process_shader_version);
	}
	for (uint32_t d = 0; d < VolumetricFogShader::DDGI_SHADER_OBJECTS; d++) {
		for (uint32_t v = 0; v < VolumetricFogShader::DDGI_VISIBILITY_VARIANTS; v++) {
			volumetric_fog.ddgi_pipelines[d][v].free();
		}
		if (volumetric_fog.ddgi_shader_version[d].is_valid()) {
			volumetric_fog.ddgi_shader[d].version_free(volumetric_fog.ddgi_shader_version[d]);
			volumetric_fog.ddgi_shader_version[d] = RID();
		}
		volumetric_fog.ddgi_shader_state[d] = VolumetricFogShader::DDGI_SHADER_UNTRIED;
	}
	if (volumetric_fog.volume_ubo.is_valid()) {
		RD::get_singleton()->free_rid(volumetric_fog.volume_ubo);
	}
	if (volumetric_fog.params_ubo.is_valid()) {
		RD::get_singleton()->free_rid(volumetric_fog.params_ubo);
	}
	if (volumetric_fog.default_shader.is_valid()) {
		material_storage->shader_free(volumetric_fog.default_shader);
	}
	if (volumetric_fog.default_material.is_valid()) {
		material_storage->material_free(volumetric_fog.default_material);
	}
}

bool Fog::_ensure_ddgi_shader(uint32_t p_directional) {
	ERR_FAIL_UNSIGNED_INDEX_V(p_directional, VolumetricFogShader::DDGI_SHADER_OBJECTS, false);
	VolumetricFogShader::DDGIShaderState &state = volumetric_fog.ddgi_shader_state[p_directional];
	if (state != VolumetricFogShader::DDGI_SHADER_UNTRIED) {
		return state == VolumetricFogShader::DDGI_SHADER_READY;
	}

	const String directional_define = p_directional ? "#define DDGI_MEDIUM_DIRECTIONAL\n" : "";
	Vector<ShaderRD::VariantDefine> ddgi_modes;
	int shader_group = 0;
	for (int vk_memory_model = 0; vk_memory_model < 2; vk_memory_model++) {
		for (int no_atomics = 0; no_atomics < 2; no_atomics++) {
			String base_define = vk_memory_model ? "\n#define USE_VULKAN_MEMORY_MODEL" : "";
			base_define += no_atomics ? "\n#define NO_IMAGE_ATOMICS" : "";
			ddgi_modes.push_back(ShaderRD::VariantDefine(shader_group, base_define + "\n#define MODE_DENSITY\n#define ENABLE_DDGI\n" + directional_define, false));
			ddgi_modes.push_back(ShaderRD::VariantDefine(shader_group, base_define + "\n#define MODE_DENSITY\n#define ENABLE_DDGI\n#define DDGI_MEDIUM_VISIBILITY\n" + directional_define, false));
			shader_group++;
		}
	}

	VolumetricFogProcessShaderRD &shader = volumetric_fog.ddgi_shader[p_directional];
	if (shader.get_variant_count() == 0) {
		shader.initialize(ddgi_modes, volumetric_fog.process_defines);
	}
	shader.enable_group(_get_fog_shader_group());
	volumetric_fog.ddgi_shader_version[p_directional] = shader.version_create();

	if (!shader.version_is_valid(volumetric_fog.ddgi_shader_version[p_directional])) {
		state = VolumetricFogShader::DDGI_SHADER_FAILED;
		ERR_PRINT(vformat("Volumetric fog DDGI shader %d failed to compile; the fog uses %s from now on.", p_directional, p_directional ? "the non-directional DDGI shader" : "the stock GI path"));
		return false;
	}

	bool pipelines_valid = true;
	for (uint32_t v = 0; v < VolumetricFogShader::DDGI_VISIBILITY_VARIANTS; v++) {
		volumetric_fog.ddgi_pipelines[p_directional][v].create_compute_pipeline(shader.version_get_shader(volumetric_fog.ddgi_shader_version[p_directional], fog_ddgi_variant(_get_fog_variant(), v)));
	}
	for (uint32_t v = 0; v < VolumetricFogShader::DDGI_VISIBILITY_VARIANTS; v++) {
		pipelines_valid = pipelines_valid && volumetric_fog.ddgi_pipelines[p_directional][v].get_rid().is_valid();
	}
	if (!pipelines_valid) {
		for (uint32_t v = 0; v < VolumetricFogShader::DDGI_VISIBILITY_VARIANTS; v++) {
			volumetric_fog.ddgi_pipelines[p_directional][v].free();
		}
		shader.version_free(volumetric_fog.ddgi_shader_version[p_directional]);
		volumetric_fog.ddgi_shader_version[p_directional] = RID();
		state = VolumetricFogShader::DDGI_SHADER_FAILED;
		ERR_PRINT(vformat("Volumetric fog DDGI pipelines %d could not be made; the fog uses %s from now on.", p_directional, p_directional ? "the non-directional DDGI shader" : "the stock GI path"));
		return false;
	}

	state = VolumetricFogShader::DDGI_SHADER_READY;
	return true;
}

void Fog::FogShaderData::set_code(const String &p_code) {
	//compile

	code = p_code;
	valid = false;
	ubo_size = 0;
	uniforms.clear();

	if (code.is_empty()) {
		return; //just invalid, but no error
	}

	ShaderCompiler::GeneratedCode gen_code;
	ShaderCompiler::IdentifierActions actions;
	actions.entry_point_stages["fog"] = ShaderCompiler::STAGE_COMPUTE;

	uses_time = false;

	actions.usage_flag_pointers["TIME"] = &uses_time;

	actions.uniforms = &uniforms;

	Fog *fog_singleton = Fog::get_singleton();

	Error err = fog_singleton->volumetric_fog.compiler.compile(RSE::SHADER_FOG, code, &actions, path, gen_code);
	ERR_FAIL_COND_MSG(err != OK, "Fog shader compilation failed.");

	if (version.is_null()) {
		version = fog_singleton->volumetric_fog.shader.version_create();
	} else {
		pipeline.free();
	}

	fog_singleton->volumetric_fog.shader.version_set_compute_code(version, gen_code.code, gen_code.uniforms, gen_code.stage_globals[ShaderCompiler::STAGE_COMPUTE], gen_code.defines);
	ERR_FAIL_COND(!fog_singleton->volumetric_fog.shader.version_is_valid(version));

	ubo_size = gen_code.uniform_total_size;
	ubo_offsets = gen_code.uniform_offsets;
	texture_uniforms = gen_code.texture_uniforms;

	finish_or_defer_code();
}

void Fog::FogShaderData::finish_code() {
	Fog *fog_singleton = Fog::get_singleton();
	pipeline.create_compute_pipeline(fog_singleton->volumetric_fog.shader.version_get_shader(version, _get_fog_variant()));

	valid = true;
}

bool Fog::FogShaderData::is_animated() const {
	return false;
}

bool Fog::FogShaderData::casts_shadows() const {
	return false;
}

RenderingServerTypes::ShaderNativeSourceCode Fog::FogShaderData::get_native_source_code() const {
	Fog *fog_singleton = Fog::get_singleton();

	return fog_singleton->volumetric_fog.shader.version_get_native_source_code(version);
}

Pair<ShaderRD *, RID> Fog::FogShaderData::get_native_shader_and_version() const {
	Fog *fog_singleton = Fog::get_singleton();
	return { &fog_singleton->volumetric_fog.shader, version };
}

Fog::FogShaderData::~FogShaderData() {
	pipeline.free();

	Fog *fog_singleton = Fog::get_singleton();
	ERR_FAIL_NULL(fog_singleton);
	if (version.is_valid()) {
		fog_singleton->volumetric_fog.shader.version_free(version);
	}
}

////////////////////////////////////////////////////////////////////////////////
// Volumetric Fog

bool Fog::VolumetricFog::sync_gi_dependent_sets_validity(bool p_ensure_freed) {
	RD *rd = RD::get_singleton();
	const bool density_valid = gi_dependent_sets.process_uniform_set_density.is_valid() && rd->uniform_set_is_valid(gi_dependent_sets.process_uniform_set_density);
	const bool density2_valid = gi_dependent_sets.process_uniform_set_density2.is_valid() && rd->uniform_set_is_valid(gi_dependent_sets.process_uniform_set_density2);
	const bool process_valid = gi_dependent_sets.process_uniform_set.is_valid() && rd->uniform_set_is_valid(gi_dependent_sets.process_uniform_set);
	const bool process2_valid = gi_dependent_sets.process_uniform_set2.is_valid() && rd->uniform_set_is_valid(gi_dependent_sets.process_uniform_set2);

	const bool all_valid = density_valid && density2_valid && process_valid && process2_valid;
	if (all_valid && !p_ensure_freed) {
		return true;
	}

	if (density_valid) {
		rd->free_rid(gi_dependent_sets.process_uniform_set_density);
	}
	if (density2_valid) {
		rd->free_rid(gi_dependent_sets.process_uniform_set_density2);
	}
	if (process_valid) {
		rd->free_rid(gi_dependent_sets.process_uniform_set);
	}
	if (process2_valid) {
		rd->free_rid(gi_dependent_sets.process_uniform_set2);
	}

	gi_dependent_sets = {};
	sky_radiance_rid = RID();
	return false;
}

void Fog::VolumetricFog::init(const Vector3i &fog_size, RID p_sky_shader, bool p_exact_color) {
	width = fog_size.x;
	height = fog_size.y;
	depth = fog_size.z;
	sky_radiance_rid = RID();
	reset_history = true;
	atomic_type = RD::get_singleton()->has_feature(RD::SUPPORTS_IMAGE_ATOMIC_32_BIT) ? RD::UNIFORM_TYPE_IMAGE : RD::UNIFORM_TYPE_STORAGE_BUFFER;
	exact_color_requested = p_exact_color;
	const bool exact_color_active = p_exact_color && atomic_type == RD::UNIFORM_TYPE_IMAGE && uint64_t(fog_size.z) * FogPrecision::LIGHT_WORDS <= RD::get_singleton()->limit_get(RD::LIMIT_MAX_TEXTURE_SIZE_3D);
	if (p_exact_color && !exact_color_active) {
		WARN_PRINT_ONCE("Exact volumetric fog color needs image atomics and a 3D texture depth of 4 times the fog volume depth; using packed fog color instead.");
	}

	RD::TextureFormat tf;
	tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	tf.width = fog_size.x;
	tf.height = fog_size.y;
	tf.depth = fog_size.z;
	tf.texture_type = RD::TEXTURE_TYPE_3D;
	tf.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;

	light_density_map = RD::get_singleton()->texture_create(tf, RD::TextureView());
	RD::get_singleton()->set_resource_name(light_density_map, "Fog light-density map");

	tf.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;

	prev_light_density_map = RD::get_singleton()->texture_create(tf, RD::TextureView());
	RD::get_singleton()->set_resource_name(prev_light_density_map, "Fog previous light-density map");
	RD::get_singleton()->texture_clear(prev_light_density_map, Color(0, 0, 0, 0), 0, 1, 0, 1);

	tf.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;

	fog_map = RD::get_singleton()->texture_create(tf, RD::TextureView());
	RD::get_singleton()->set_resource_name(fog_map, "Fog map");

	if (atomic_type == RD::UNIFORM_TYPE_STORAGE_BUFFER) {
		Vector<uint8_t> dm;
		dm.resize_initialized(fog_size.x * fog_size.y * fog_size.z * 4);
		Vector<uint8_t> dm_density;
		dm_density.resize_initialized(dm.size() * FogPrecision::DENSITY_WORDS);

		density_map = RD::get_singleton()->storage_buffer_create(dm_density.size(), dm_density);
		RD::get_singleton()->set_resource_name(density_map, "Fog density map");
		light_map = RD::get_singleton()->storage_buffer_create(dm.size(), dm);
		RD::get_singleton()->set_resource_name(light_map, "Fog light map");
		emissive_map = RD::get_singleton()->storage_buffer_create(dm.size(), dm);
		RD::get_singleton()->set_resource_name(emissive_map, "Fog emissive map");
	} else {
		const bool split_density_active = uint64_t(fog_size.z) * FogPrecision::DENSITY_WORDS <= RD::get_singleton()->limit_get(RD::LIMIT_MAX_TEXTURE_SIZE_3D);
		tf.format = RD::DATA_FORMAT_R32_UINT;
		tf.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT | RD::TEXTURE_USAGE_STORAGE_ATOMIC_BIT;
		tf.depth = split_density_active ? uint32_t(fog_size.z) * FogPrecision::DENSITY_WORDS : uint32_t(fog_size.z);
		density_map = RD::get_singleton()->texture_create(tf, RD::TextureView());
		RD::get_singleton()->set_resource_name(density_map, "Fog density map");
		RD::get_singleton()->texture_clear(density_map, Color(0, 0, 0, 0), 0, 1, 0, 1);
		tf.depth = exact_color_active ? uint32_t(fog_size.z) * FogPrecision::LIGHT_WORDS : uint32_t(fog_size.z);
		light_map = RD::get_singleton()->texture_create(tf, RD::TextureView());
		RD::get_singleton()->set_resource_name(light_map, "Fog light map");
		RD::get_singleton()->texture_clear(light_map, Color(0, 0, 0, 0), 0, 1, 0, 1);
		tf.depth = exact_color_active ? uint32_t(fog_size.z) * FogPrecision::EMISSION_WORDS : uint32_t(fog_size.z);
		emissive_map = RD::get_singleton()->texture_create(tf, RD::TextureView());
		RD::get_singleton()->set_resource_name(emissive_map, "Fog emissive map");
		RD::get_singleton()->texture_clear(emissive_map, Color(0, 0, 0, 0), 0, 1, 0, 1);

		tf.texture_type = RD::TEXTURE_TYPE_2D;
		tf.depth = 1;
		tf.usage_bits |= RD::TEXTURE_USAGE_SAMPLING_BIT;
		tf.shareable_formats.push_back(RD::DATA_FORMAT_R32_UINT);
		tf.shareable_formats.push_back(RD::DATA_FORMAT_R32_SFLOAT);
		history_clamp_map = RD::get_singleton()->texture_create(tf, RD::TextureView());
		RD::get_singleton()->set_resource_name(history_clamp_map, "Fog history clamp map");
		RD::get_singleton()->texture_clear(history_clamp_map, Color(0, 0, 0, 0), 0, 1, 0, 1);
		RD::TextureView float_view;
		float_view.format_override = RD::DATA_FORMAT_R32_SFLOAT;
		history_clamp_view = RD::get_singleton()->texture_create_shared(float_view, history_clamp_map);
	}

	Vector<RD::Uniform> uniforms;
	{
		RD::Uniform u;
		u.binding = 0;
		u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
		u.append_id(fog_map);
		uniforms.push_back(u);
	}

	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK)));
	sky_uniform_set = RD::get_singleton()->uniform_set_create(uniforms, p_sky_shader, RendererRD::SkyRD::SKY_SET_FOG);
}

Fog::VolumetricFog::~VolumetricFog() {
	RD::get_singleton()->free_rid(prev_light_density_map);
	RD::get_singleton()->free_rid(light_density_map);
	RD::get_singleton()->free_rid(fog_map);
	RD::get_singleton()->free_rid(density_map);
	RD::get_singleton()->free_rid(light_map);
	RD::get_singleton()->free_rid(emissive_map);
	if (history_clamp_map.is_valid()) {
		RD::get_singleton()->free_rid(history_clamp_view);
		RD::get_singleton()->free_rid(history_clamp_map);
	}

	if (fog_uniform_set.is_valid() && RD::get_singleton()->uniform_set_is_valid(fog_uniform_set)) {
		RD::get_singleton()->free_rid(fog_uniform_set);
	}
	if (copy_uniform_set.is_valid() && RD::get_singleton()->uniform_set_is_valid(copy_uniform_set)) {
		RD::get_singleton()->free_rid(copy_uniform_set);
	}

	sync_gi_dependent_sets_validity(true);

	if (sdfgi_uniform_set.is_valid() && RD::get_singleton()->uniform_set_is_valid(sdfgi_uniform_set)) {
		RD::get_singleton()->free_rid(sdfgi_uniform_set);
	}
	if (sky_uniform_set.is_valid() && RD::get_singleton()->uniform_set_is_valid(sky_uniform_set)) {
		RD::get_singleton()->free_rid(sky_uniform_set);
	}
}

Vector3i Fog::_point_get_position_in_froxel_volume(const Vector3 &p_point, float fog_end, const Vector2 &fog_near_size, const Vector2 &fog_far_size, float volumetric_fog_detail_spread, const Vector3 &fog_size, const Transform3D &p_cam_transform) {
	if (!(fog_end > 0.0f)) {
		return Vector3i();
	}
	Vector3 view_position = p_cam_transform.affine_inverse().xform(p_point);
	view_position.z = MIN(view_position.z, -0.01); // Clamp to the front of camera
	Vector3 fog_position = Vector3(0, 0, 0);

	view_position.y = -view_position.y;
	fog_position.z = -view_position.z / fog_end;
	fog_position.x = (view_position.x / (2 * (fog_near_size.x * (1.0 - fog_position.z) + fog_far_size.x * fog_position.z))) + 0.5;
	fog_position.y = (view_position.y / (2 * (fog_near_size.y * (1.0 - fog_position.z) + fog_far_size.y * fog_position.z))) + 0.5;
	fog_position.z = Math::pow(float(fog_position.z), float(1.0 / MAX(volumetric_fog_detail_spread, 1e-4f)));
	fog_position = fog_position * fog_size - Vector3(0.5, 0.5, 0.5);

	fog_position = fog_position.clamp(Vector3(), fog_size);

	return Vector3i(fog_position);
}

bool Fog::_is_fog_process_ready() {
	bool ready = true;
	for (PipelineDeferredRD &pipeline : volumetric_fog.process_pipelines) {
		ready = pipeline.is_ready_to_draw() && ready;
	}
	for (PipelineDeferredRD(&pipelines)[VolumetricFogShader::DDGI_VISIBILITY_VARIANTS] : volumetric_fog.ddgi_pipelines) {
		for (PipelineDeferredRD &pipeline : pipelines) {
			ready = pipeline.is_ready_to_draw() && ready;
		}
	}
	return ready;
}

void Fog::volumetric_fog_update(const VolumetricFogSettings &p_settings, const Projection &p_cam_projection, const Transform3D &p_cam_transform, const Transform3D &p_prev_cam_inv_transform, RID p_shadow_atlas, int p_directional_light_count, bool p_use_directional_shadows, int p_positional_light_count, int p_voxel_gi_count, const PagedArray<RID> &p_fog_volumes) {
	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();
	RendererRD::MaterialStorage *material_storage = RendererRD::MaterialStorage::get_singleton();

	RENDER_TIMESTAMP("> Volumetric Fog");
	RD::get_singleton()->draw_command_begin_label("Volumetric Fog");

	Ref<VolumetricFog> fog = p_settings.vfog;

	const float fog_end = RendererEnvironmentStorage::get_singleton()->environment_get_volumetric_fog_length(p_settings.env);
	if (!(fog_end > 0.0f) || !_is_fog_process_ready()) {
		fog->length = fog_end;
		fog->spread = RendererEnvironmentStorage::get_singleton()->environment_get_volumetric_fog_detail_spread(p_settings.env);
		fog->reset_history = true;
		RD::get_singleton()->texture_clear(fog->fog_map, Color(0, 0, 0, 1), 0, 1, 0, 1);
		RD::get_singleton()->texture_clear(fog->light_density_map, Color(0, 0, 0, 0), 0, 1, 0, 1);
		RD::get_singleton()->texture_clear(fog->prev_light_density_map, Color(0, 0, 0, 0), 0, 1, 0, 1);
		if (p_settings.debug_history_clamp && fog->history_clamp_map.is_valid()) {
			RD::get_singleton()->texture_clear(fog->history_clamp_map, Color(0, 0, 0, 0), 0, 1, 0, 1);
		}
		RENDER_TIMESTAMP("< Volumetric Fog");
		RD::get_singleton()->draw_command_end_label();
		return;
	}

	RendererEnvironmentStorage *env_storage = RendererEnvironmentStorage::get_singleton();
	const bool use_temporal_reprojection = env_storage->environment_get_volumetric_fog_temporal_reprojection(p_settings.env);
	const float detail_spread = env_storage->environment_get_volumetric_fog_detail_spread(p_settings.env);

	const RID default_radiance_texture = texture_storage->texture_rd_get_default(p_settings.is_using_radiance_octmap_array ? RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK : RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	const RID sky_env_rid = env_storage->environment_get_sky(p_settings.env);
	const RID sky_texture = (p_settings.sky != nullptr && sky_env_rid.is_valid()) ? p_settings.sky->sky_get_radiance_texture_rd(sky_env_rid) : RID();
	const RID effective_sky_radiance_rid = sky_texture.is_valid() ? sky_texture : default_radiance_texture;

	const bool sky_changed = fog->sky_radiance_rid != effective_sky_radiance_rid;
	bool gi_dependent_sets_valid = fog->sync_gi_dependent_sets_validity(sky_changed);
	if (sky_changed || !gi_dependent_sets_valid) {
		fog->reset_history = true;
	}

	const bool reset_history = p_settings.reset_history || fog->reset_history || !use_temporal_reprojection || fog->length != fog_end || fog->spread != detail_spread;
	if (reset_history) {
		fog->reset_history = true;
	}
	const float temporal_blend = reset_history ? 0.0f : env_storage->environment_get_volumetric_fog_temporal_reprojection_amount(p_settings.env);
	const uint32_t temporal_frame = RSG::rasterizer->get_frame_number() % VolumetricFog::MAX_TEMPORAL_FRAMES;
	const Transform3D to_prev_cam_view = p_prev_cam_inv_transform * p_cam_transform;

	const Vector2 frustum_near_size = p_cam_projection.get_viewport_half_extents();
	const Vector2 frustum_far_size = p_cam_projection.get_far_plane_half_extents();
	const float z_near = p_cam_projection.get_z_near();
	const float z_far = p_cam_projection.get_z_far();
	const Vector2 fog_far_size = frustum_near_size.lerp(frustum_far_size, (fog_end - z_near) / (z_far - z_near));
	const Vector2 fog_near_size = p_cam_projection.is_orthogonal() ? fog_far_size : frustum_near_size.maxf(0.001);

	bool has_fog_volumes = false;
	if (p_fog_volumes.size() > 0) {
		RD::get_singleton()->draw_command_begin_label("Render Volumetric Fog Volumes");

		RENDER_TIMESTAMP("Render FogVolumes");

		VolumetricFogShader::VolumeUBO params;

		params.fog_frustum_size_begin[0] = fog_near_size.x;
		params.fog_frustum_size_begin[1] = fog_near_size.y;

		params.fog_frustum_size_end[0] = fog_far_size.x;
		params.fog_frustum_size_end[1] = fog_far_size.y;

		params.fog_frustum_end = fog_end;
		params.z_near = z_near;
		params.z_far = z_far;
		params.time = p_settings.time;

		params.fog_volume_size[0] = fog->width;
		params.fog_volume_size[1] = fog->height;
		params.fog_volume_size[2] = fog->depth;

		params.use_temporal_reprojection = use_temporal_reprojection;
		params.temporal_frame = temporal_frame;
		params.detail_spread = detail_spread;
		params.temporal_blend = temporal_blend;

		RendererRD::MaterialStorage::store_transform(to_prev_cam_view, params.to_prev_view);
		RendererRD::MaterialStorage::store_transform(p_cam_transform, params.transform);

		RD::get_singleton()->buffer_update(volumetric_fog.volume_ubo, 0, sizeof(VolumetricFogShader::VolumeUBO), &params);

		if (fog->fog_uniform_set.is_null() || !RD::get_singleton()->uniform_set_is_valid(fog->fog_uniform_set)) {
			Vector<RD::Uniform> uniforms;

			{
				RD::Uniform u;
				u.uniform_type = fog->atomic_type;
				u.binding = 1;
				u.append_id(fog->emissive_map);
				uniforms.push_back(u);
			}

			{
				RD::Uniform u;
				u.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
				u.binding = 2;
				u.append_id(volumetric_fog.volume_ubo);
				uniforms.push_back(u);
			}

			{
				RD::Uniform u;
				u.uniform_type = fog->atomic_type;
				u.binding = 3;
				u.append_id(fog->density_map);
				uniforms.push_back(u);
			}

			{
				RD::Uniform u;
				u.uniform_type = fog->atomic_type;
				u.binding = 4;
				u.append_id(fog->light_map);
				uniforms.push_back(u);
			}

			fog->fog_uniform_set = RD::get_singleton()->uniform_set_create(uniforms, volumetric_fog.default_shader_rd, VolumetricFogShader::FogSet::FOG_SET_UNIFORMS);
		}

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
		bool any_uses_time = false;
		const Vector3 cam_position = p_cam_transform.get_origin();
		const Vector3 fog_size = Vector3(fog->width, fog->height, fog->depth);
		const float expand = Vector3(frustum_near_size.x, frustum_near_size.y, z_near).length();
		RID prev_pipeline;

		for (int i = 0; i < (int)p_fog_volumes.size(); i++) {
			FogVolumeInstance *fog_volume_instance = fog_volume_instance_owner.get_or_null(p_fog_volumes[i]);
			ERR_CONTINUE(!fog_volume_instance);
			const FogVolume *fog_volume_data = fog_volume_owner.get_or_null(fog_volume_instance->volume);
			ERR_CONTINUE(!fog_volume_data);

			RID fog_material = fog_volume_data->material;

			FogMaterialData *material = nullptr;

			if (fog_material.is_valid()) {
				material = static_cast<FogMaterialData *>(material_storage->material_get_data(fog_material, RendererRD::MaterialStorage::SHADER_TYPE_FOG));
				if (material && PipelineBuildTracker::is_closed() && (material->shader_data->programs_pending || !material->shader_data->pipeline.is_ready_to_draw())) {
					RenderingServerDefault::redraw_request();
					continue;
				}
				if (!material || !material->shader_data->valid) {
					material = nullptr;
				}
			}

			if (!material) {
				fog_material = volumetric_fog.default_material;
				material = static_cast<FogMaterialData *>(material_storage->material_get_data(fog_material, RendererRD::MaterialStorage::SHADER_TYPE_FOG));
			}

			ERR_CONTINUE(!material);

			FogShaderData *shader_data = material->shader_data;

			ERR_CONTINUE(!shader_data);

			any_uses_time |= shader_data->uses_time;

			Vector3i froxel_min;
			Vector3i froxel_max;
			Vector3i kernel_size;

			Vector3 fog_position = fog_volume_instance->transform.get_origin();
			RSE::FogVolumeShape volume_type = fog_volume_data->shape;
			Vector3 extents = fog_volume_data->size * 0.5;

			if (volume_type != RSE::FOG_VOLUME_SHAPE_WORLD) {
				// Local fog volume.
				Vector3 corners[8]{
					fog_volume_instance->transform.xform(Vector3(extents.x, extents.y, extents.z)),
					fog_volume_instance->transform.xform(Vector3(-extents.x, extents.y, extents.z)),
					fog_volume_instance->transform.xform(Vector3(extents.x, -extents.y, extents.z)),
					fog_volume_instance->transform.xform(Vector3(-extents.x, -extents.y, extents.z)),
					fog_volume_instance->transform.xform(Vector3(extents.x, extents.y, -extents.z)),
					fog_volume_instance->transform.xform(Vector3(-extents.x, extents.y, -extents.z)),
					fog_volume_instance->transform.xform(Vector3(extents.x, -extents.y, -extents.z)),
					fog_volume_instance->transform.xform(Vector3(-extents.x, -extents.y, -extents.z))
				};
				Vector3i froxels[8];
				Vector3 corner_min = corners[0];
				Vector3 corner_max = corners[0];
				for (int j = 0; j < 8; j++) {
					froxels[j] = _point_get_position_in_froxel_volume(corners[j], fog_end, fog_near_size, fog_far_size, detail_spread, fog_size, p_cam_transform);
					corner_min = corner_min.min(corners[j]);
					corner_max = corner_max.max(corners[j]);
				}

				froxel_min = Vector3i(int32_t(fog->width) - 1, int32_t(fog->height) - 1, int32_t(fog->depth) - 1);
				froxel_max = Vector3i(1, 1, 1);

				// Tracking just the corners of the fog volume can result in missing some fog:
				// when the camera's near plane is inside the fog, we must always consider the entire screen
				if (cam_position.x > (corner_min.x - expand) && cam_position.x < (corner_max.x + expand) &&
						cam_position.y > (corner_min.y - expand) && cam_position.y < (corner_max.y + expand) &&
						cam_position.z > (corner_min.z - expand) && cam_position.z < (corner_max.z + expand)) {
					froxel_min.x = 0;
					froxel_min.y = 0;
					froxel_min.z = 0;
					froxel_max.x = int32_t(fog->width);
					froxel_max.y = int32_t(fog->height);
					for (int j = 0; j < 8; j++) {
						froxel_max.z = MAX(froxel_max.z, froxels[j].z);
					}
				} else {
					// Camera is guaranteed to be outside the fog volume
					for (int j = 0; j < 8; j++) {
						froxel_min = froxel_min.min(froxels[j]);
						froxel_max = froxel_max.max(froxels[j]);
					}
				}

				kernel_size = froxel_max - froxel_min;
			} else {
				// Volume type global runs on all cells
				extents = Vector3(fog->width, fog->height, fog->depth);
				froxel_min = Vector3i(0, 0, 0);
				kernel_size = Vector3i(int32_t(fog->width), int32_t(fog->height), int32_t(fog->depth));
			}

			if (kernel_size.x == 0 || kernel_size.y == 0 || kernel_size.z == 0) {
				continue;
			}

			VolumetricFogShader::FogPushConstant push_constant;
			push_constant.position[0] = fog_position.x;
			push_constant.position[1] = fog_position.y;
			push_constant.position[2] = fog_position.z;
			push_constant.size[0] = extents.x * 2;
			push_constant.size[1] = extents.y * 2;
			push_constant.size[2] = extents.z * 2;
			push_constant.corner[0] = froxel_min.x;
			push_constant.corner[1] = froxel_min.y;
			push_constant.corner[2] = froxel_min.z;
			push_constant.shape = uint32_t(volume_type);
			RendererRD::MaterialStorage::store_transform(fog_volume_instance->transform.affine_inverse(), push_constant.transform);

			RID pipeline_rid = shader_data->pipeline.get_rid();
			if (pipeline_rid != prev_pipeline) {
				RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, pipeline_rid);
				RD::get_singleton()->compute_list_bind_uniform_set(compute_list, fog->fog_uniform_set, VolumetricFogShader::FogSet::FOG_SET_UNIFORMS);
				RD::get_singleton()->compute_list_bind_uniform_set(compute_list, volumetric_fog.base_uniform_set, VolumetricFogShader::FogSet::FOG_SET_BASE);
				prev_pipeline = pipeline_rid;
			}
			RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(VolumetricFogShader::FogPushConstant));
			if (material->uniform_set.is_valid() && RD::get_singleton()->uniform_set_is_valid(material->uniform_set)) { // Material may not have a uniform set.
				RD::get_singleton()->compute_list_bind_uniform_set(compute_list, material->uniform_set, VolumetricFogShader::FogSet::FOG_SET_MATERIAL);
				material->set_as_used();
			}

			has_fog_volumes = true;
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, kernel_size.x, kernel_size.y, kernel_size.z);
		}
		if (any_uses_time || use_temporal_reprojection) {
			RenderingServerDefault::redraw_request();
		}

		RD::get_singleton()->draw_command_end_label();

		RD::get_singleton()->compute_list_end();
	}

	if (!fog->copy_uniform_set.is_null() && !RD::get_singleton()->uniform_set_is_valid(fog->copy_uniform_set)) {
		fog->copy_uniform_set = RID();
	}
	if (!gi_dependent_sets_valid || fog->copy_uniform_set.is_null()) {
		//re create uniform set if needed
		Vector<RD::Uniform> uniforms;
		Vector<RD::Uniform> copy_uniforms;

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.binding = 1;
			if (p_settings.shadow_atlas_depth.is_null()) {
				u.append_id(texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK));
			} else {
				u.append_id(p_settings.shadow_atlas_depth);
			}

			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.binding = 2;
			if (p_settings.directional_shadow_depth.is_valid()) {
				u.append_id(p_settings.directional_shadow_depth);
			} else {
				u.append_id(texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK));
			}
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.binding = 3;
			u.append_id(p_settings.omni_light_buffer);
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.binding = 4;
			u.append_id(p_settings.spot_light_buffer);
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.binding = 5;
			u.append_id(p_settings.area_light_buffer);
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
			u.binding = 6;
			u.append_id(p_settings.directional_light_buffer);
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.binding = 7;
			u.append_id(p_settings.cluster_builder->get_cluster_buffer());
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_SAMPLER;
			u.binding = 8;
			u.append_id(material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED));
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u.binding = 9;
			u.append_id(fog->light_density_map);
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u.binding = 10;
			u.append_id(fog->fog_map);
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u.binding = 10;
			u.append_id(fog->prev_light_density_map);
			copy_uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_SAMPLER;
			u.binding = 11;
			u.append_id(p_settings.shadow_sampler);
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
			u.binding = 12;
			u.append_id(p_settings.voxel_gi_buffer);
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.binding = 13;
			for (int i = 0; i < RendererRD::GI::MAX_VOXEL_GI_INSTANCES; i++) {
				u.append_id(p_settings.rbgi->voxel_gi_textures[i]);
			}
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_SAMPLER;
			u.binding = 14;
			u.append_id(material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED));
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
			u.binding = 15;
			u.append_id(volumetric_fog.params_ubo);
			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.binding = 16;
			u.append_id(fog->prev_light_density_map);
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = fog->atomic_type;
			u.binding = 17;
			u.append_id(fog->density_map);
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = fog->atomic_type;
			u.binding = 18;
			u.append_id(fog->light_map);
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = fog->atomic_type;
			u.binding = 19;
			u.append_id(fog->emissive_map);
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.binding = 20;
			u.append_id(effective_sky_radiance_rid);
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.binding = 21;
			if (p_settings.area_light_atlas.is_null()) {
				u.append_id(texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK));
			} else {
				u.append_id(p_settings.area_light_atlas);
			}

			uniforms.push_back(u);
			copy_uniforms.push_back(u);
		}

		if (fog->history_clamp_map.is_valid()) {
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 22, fog->history_clamp_map));
		}

		if (fog->copy_uniform_set.is_valid() && RD::get_singleton()->uniform_set_is_valid(fog->copy_uniform_set)) {
			RD::get_singleton()->free_rid(fog->copy_uniform_set);
		}
		fog->copy_uniform_set = RD::get_singleton()->uniform_set_create(copy_uniforms, volumetric_fog.process_shader.version_get_shader(volumetric_fog.process_shader_version, _get_fog_process_variant(VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_COPY)), 0);

		if (!gi_dependent_sets_valid) {
			fog->gi_dependent_sets.process_uniform_set = RD::get_singleton()->uniform_set_create(uniforms, volumetric_fog.process_shader.version_get_shader(volumetric_fog.process_shader_version, _get_fog_process_variant(VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_FOG)), 0);

			RID aux8 = uniforms.write[8].get_id(0);
			RID aux9 = uniforms.write[9].get_id(0);

			uniforms.write[8].set_id(0, aux9);
			uniforms.write[9].set_id(0, aux8);

			fog->gi_dependent_sets.process_uniform_set2 = RD::get_singleton()->uniform_set_create(uniforms, volumetric_fog.process_shader.version_get_shader(volumetric_fog.process_shader_version, _get_fog_process_variant(VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_FOG)), 0);

			uniforms.remove_at(9);
			uniforms.write[8].set_id(0, aux8);
			fog->gi_dependent_sets.process_uniform_set_density = RD::get_singleton()->uniform_set_create(uniforms, volumetric_fog.process_shader.version_get_shader(volumetric_fog.process_shader_version, _get_fog_process_variant(VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_DENSITY)), 0);

			uniforms.write[8].set_id(0, aux9);
			fog->gi_dependent_sets.process_uniform_set_density2 = RD::get_singleton()->uniform_set_create(uniforms, volumetric_fog.process_shader.version_get_shader(volumetric_fog.process_shader_version, _get_fog_process_variant(VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_DENSITY)), 0);

			fog->sky_radiance_rid = effective_sky_radiance_rid;
		}
	}

	const float gi_inject = RendererEnvironmentStorage::get_singleton()->environment_get_volumetric_fog_gi_inject(p_settings.env);
	const bool fog_ddgi_setting = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ddgi/volumetric_fog");
#ifdef MODULE_GARDENCORE_ENABLED
	const bool fog_ddgi_valid = p_settings.ddgi.is_valid() && p_settings.ddgi->ubo.is_valid() && p_settings.ddgi->mean.is_valid() && p_settings.ddgi->moment.is_valid();
#else
	const bool fog_ddgi_valid = false;
#endif
	const bool sdfgi_enabled = RendererEnvironmentStorage::get_singleton()->environment_get_sdfgi_enabled(p_settings.env);
	const bool sdfgi_valid = p_settings.sdfgi.is_valid();
	FogGIChoice gi_choice = fog_gi_source(gi_inject, fog_ddgi_setting, fog_ddgi_valid, volumetric_fog.ddgi_shader_state[0] != VolumetricFogShader::DDGI_SHADER_FAILED, sdfgi_enabled, sdfgi_valid, uint32_t(p_voxel_gi_count));
	uint32_t ddgi_object = 0;
	uint32_t ddgi_visibility = 0;
	if (gi_choice.use_ddgi) {
		const float phase_g = RendererEnvironmentStorage::get_singleton()->environment_get_volumetric_fog_anisotropy(p_settings.env);
		ddgi_object = fog_ddgi_directional(GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ddgi/volumetric_fog_directional"), phase_g, volumetric_fog.ddgi_shader_state[1] != VolumetricFogShader::DDGI_SHADER_FAILED);
		if (ddgi_object == 1 && !_ensure_ddgi_shader(1)) {
			ddgi_object = 0;
		}
		if (ddgi_object == 0 && !_ensure_ddgi_shader(0)) {
			gi_choice = fog_gi_source(gi_inject, fog_ddgi_setting, fog_ddgi_valid, false, sdfgi_enabled, sdfgi_valid, uint32_t(p_voxel_gi_count));
		}
		ddgi_visibility = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ddgi/volumetric_fog_visibility") ? 1 : 0;
	}

	if (gi_choice.bind_sdfgi) {
		if (fog->sdfgi_uniform_set.is_null() || !RD::get_singleton()->uniform_set_is_valid(fog->sdfgi_uniform_set)) {
			Vector<RD::Uniform> uniforms;

			{
				RD::Uniform u;
				u.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
				u.binding = 0;
				u.append_id(p_settings.gi->sdfgi_ubo);
				uniforms.push_back(u);
			}

			{
				RD::Uniform u;
				u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
				u.binding = 1;
				u.append_id(p_settings.sdfgi->ambient_texture);
				uniforms.push_back(u);
			}

			{
				RD::Uniform u;
				u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
				u.binding = 2;
				u.append_id(p_settings.sdfgi->occlusion_texture);
				uniforms.push_back(u);
			}

			fog->sdfgi_uniform_set = RD::get_singleton()->uniform_set_create(uniforms, volumetric_fog.process_shader.version_get_shader(volumetric_fog.process_shader_version, _get_fog_process_variant(VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_DENSITY_WITH_SDFGI)), 1);
		}
	}

	fog->length = fog_end;
	fog->spread = detail_spread;

	VolumetricFogShader::ParamsUBO params;

	params.fog_frustum_size_begin[0] = fog_near_size.x;
	params.fog_frustum_size_begin[1] = fog_near_size.y;

	params.fog_frustum_size_end[0] = fog_far_size.x;
	params.fog_frustum_size_end[1] = fog_far_size.y;

	params.ambient_inject = env_storage->environment_get_volumetric_fog_ambient_inject(p_settings.env) * env_storage->environment_get_ambient_light_energy(p_settings.env);
	params.z_far = z_far;

	params.fog_frustum_end = fog_end;

	Color ambient_color = env_storage->environment_get_ambient_light(p_settings.env).srgb_to_linear() * p_settings.exposure_normalization;
	params.ambient_color[0] = ambient_color.r;
	params.ambient_color[1] = ambient_color.g;
	params.ambient_color[2] = ambient_color.b;
	params.sky_contribution = env_storage->environment_get_ambient_sky_contribution(p_settings.env);

	params.fog_volume_size[0] = fog->width;
	params.fog_volume_size[1] = fog->height;
	params.fog_volume_size[2] = fog->depth;

	params.directional_light_count = p_directional_light_count;

	Color emission = env_storage->environment_get_volumetric_fog_emission(p_settings.env).srgb_to_linear();
	float emission_energy = env_storage->environment_get_volumetric_fog_emission_energy(p_settings.env) * p_settings.exposure_normalization;
	params.base_emission[0] = emission.r * emission_energy;
	params.base_emission[1] = emission.g * emission_energy;
	params.base_emission[2] = emission.b * emission_energy;
	params.base_density = env_storage->environment_get_volumetric_fog_density(p_settings.env);

	Color base_scattering = env_storage->environment_get_volumetric_fog_scattering(p_settings.env).srgb_to_linear();
	params.base_scattering[0] = base_scattering.r;
	params.base_scattering[1] = base_scattering.g;
	params.base_scattering[2] = base_scattering.b;
	params.phase_g = env_storage->environment_get_volumetric_fog_anisotropy(p_settings.env);

	params.detail_spread = detail_spread;
	params.gi_inject = gi_inject;

	params.cam_rotation[0] = p_cam_transform.basis[0][0];
	params.cam_rotation[1] = p_cam_transform.basis[1][0];
	params.cam_rotation[2] = p_cam_transform.basis[2][0];
	params.cam_rotation[3] = 0;
	params.cam_rotation[4] = p_cam_transform.basis[0][1];
	params.cam_rotation[5] = p_cam_transform.basis[1][1];
	params.cam_rotation[6] = p_cam_transform.basis[2][1];
	params.cam_rotation[7] = 0;
	params.cam_rotation[8] = p_cam_transform.basis[0][2];
	params.cam_rotation[9] = p_cam_transform.basis[1][2];
	params.cam_rotation[10] = p_cam_transform.basis[2][2];
	params.cam_rotation[11] = 0;
	params.has_fog_volumes = has_fog_volumes ? 1 : 0;
	params.max_voxel_gi_instances = gi_choice.voxel_gi_count;
	params.temporal_frame = temporal_frame;

	RendererRD::MaterialStorage::store_transform(to_prev_cam_view, params.to_prev_view);

	params.use_temporal_reprojection = use_temporal_reprojection;
	params.temporal_blend = temporal_blend;
	params.temporal_clamp = params.use_temporal_reprojection && GLOBAL_GET_CACHED(bool, "rendering/environment/volumetric_fog/use_temporal_clamp");
	params.debug_history_clamp = p_settings.debug_history_clamp && fog->history_clamp_map.is_valid();

	RID sky_rid = env_storage->environment_get_sky(p_settings.env);
	if (p_settings.sky != nullptr && sky_rid.is_valid()) {
		float uv_border_size = p_settings.sky->sky_get_uv_border_size(sky_rid);
		params.sky_border_size[0] = uv_border_size;
		params.sky_border_size[1] = 1.0f - uv_border_size * 2.0f;
	} else {
		params.sky_border_size[0] = 0.0f;
		params.sky_border_size[1] = 1.0f;
	}

	{
		uint32_t cluster_size = p_settings.cluster_builder->get_cluster_size();
		params.cluster_shift = Math::get_shift_from_power_of_2(cluster_size);

		uint32_t cluster_screen_width = Math::division_round_up((uint32_t)p_settings.rb_size.x, cluster_size);
		uint32_t cluster_screen_height = Math::division_round_up((uint32_t)p_settings.rb_size.y, cluster_size);
		params.max_cluster_element_count_div_32 = p_settings.max_cluster_elements / 32;
		params.cluster_type_size = cluster_screen_width * cluster_screen_height * (params.max_cluster_element_count_div_32 + 32);
		params.cluster_width = cluster_screen_width;

		params.screen_size[0] = p_settings.rb_size.x;
		params.screen_size[1] = p_settings.rb_size.y;
	}

	RendererRD::MaterialStorage::store_transform_3x3(p_cam_transform.basis, params.radiance_inverse_xform);

	RD::get_singleton()->draw_command_begin_label("Render Volumetric Fog");

	RENDER_TIMESTAMP("Render Fog");
	RD::get_singleton()->buffer_update(volumetric_fog.params_ubo, 0, sizeof(VolumetricFogShader::ParamsUBO), &params);
	if (params.debug_history_clamp) {
		RD::get_singleton()->texture_clear(fog->history_clamp_map, Color(0, 0, 0, 0), 0, 1, 0, 1);
	}

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();

	int density_variant = gi_choice.bind_sdfgi ? VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_DENSITY_WITH_SDFGI : VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_DENSITY;
	RID density_shader;
	if (gi_choice.use_ddgi) {
		density_shader = volumetric_fog.ddgi_shader[ddgi_object].version_get_shader(volumetric_fog.ddgi_shader_version[ddgi_object], fog_ddgi_variant(_get_fog_variant(), ddgi_visibility));
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, volumetric_fog.ddgi_pipelines[ddgi_object][ddgi_visibility].get_rid());
	} else {
		density_shader = volumetric_fog.process_shader.version_get_shader(volumetric_fog.process_shader_version, _get_fog_process_variant(density_variant));
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, volumetric_fog.process_pipelines[density_variant].get_rid());
	}

	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, params.temporal_clamp ? fog->gi_dependent_sets.process_uniform_set_density2 : fog->gi_dependent_sets.process_uniform_set_density, 0);

	if (gi_choice.use_ddgi) {
#ifdef MODULE_GARDENCORE_ENABLED
		RID ddgi_set = UniformSetCacheRD::get_singleton()->get_cache(density_shader, 1,
				RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, p_settings.ddgi->ubo),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_settings.ddgi->probe_data),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_settings.ddgi->distance),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_settings.ddgi->mean),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_settings.ddgi->moment));
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, ddgi_set, 1);
#endif
	} else if (gi_choice.bind_sdfgi) {
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, fog->sdfgi_uniform_set, 1);
	}

	{
		RD::Uniform u_cloud_shadow_textures;
		u_cloud_shadow_textures.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
		u_cloud_shadow_textures.binding = 0;
		const RID *cloud_shadow_textures = RendererRD::LightStorage::get_singleton()->get_directional_cloud_shadow_textures();
		for (uint32_t i = 0; i < RendererSceneRender::MAX_DIRECTIONAL_LIGHTS; i++) {
			u_cloud_shadow_textures.append_id(cloud_shadow_textures[i].is_valid() ? cloud_shadow_textures[i] : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE));
		}
		RD::Uniform u_cloud_shadow_sampler(RD::UNIFORM_TYPE_SAMPLER, 1, material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_ENABLED));
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, UniformSetCacheRD::get_singleton()->get_cache(density_shader, 2, u_cloud_shadow_textures, u_cloud_shadow_sampler), 2);
	}
	RD::get_singleton()->compute_list_dispatch_threads(compute_list, fog->width, fog->height, fog->depth);
	RD::get_singleton()->compute_list_end();

	if (params.temporal_clamp) {
		compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, volumetric_fog.process_pipelines[VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_TEMPORAL].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, fog->gi_dependent_sets.process_uniform_set2, 0);
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, fog->width, fog->height, fog->depth);
		RD::get_singleton()->compute_list_end();
	}

	// Copy fog to history buffer
	if (use_temporal_reprojection) {
		compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, volumetric_fog.process_pipelines[VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_COPY].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, fog->copy_uniform_set, 0);
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, fog->width, fog->height, fog->depth);
		RD::get_singleton()->compute_list_end();
		fog->reset_history = false;
	} else {
		fog->reset_history = true;
	}
	RD::get_singleton()->draw_command_end_label();

	if (p_settings.volumetric_fog_filter_active) {
		RD::get_singleton()->draw_command_begin_label("Filter Fog");

		RENDER_TIMESTAMP("Filter Fog");

		compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, volumetric_fog.process_pipelines[VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_FILTER].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, fog->gi_dependent_sets.process_uniform_set, 0);
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, fog->width, fog->height, fog->depth);
		RD::get_singleton()->compute_list_end();

		compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, volumetric_fog.process_pipelines[VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_FILTER_Y].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, fog->gi_dependent_sets.process_uniform_set2, 0);
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, fog->width, fog->height, fog->depth);
		RD::get_singleton()->compute_list_end();
		RD::get_singleton()->draw_command_end_label();
	}

	RENDER_TIMESTAMP("Integrate Fog");
	RD::get_singleton()->draw_command_begin_label("Integrate Fog");

	compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, volumetric_fog.process_pipelines[VolumetricFogShader::VOLUMETRIC_FOG_PROCESS_SHADER_FOG].get_rid());
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, fog->gi_dependent_sets.process_uniform_set, 0);
	RD::get_singleton()->compute_list_dispatch_threads(compute_list, fog->width, fog->height, 1);

	RD::get_singleton()->compute_list_end();

	RENDER_TIMESTAMP("< Volumetric Fog");
	RD::get_singleton()->draw_command_end_label();
	RD::get_singleton()->draw_command_end_label();
}
