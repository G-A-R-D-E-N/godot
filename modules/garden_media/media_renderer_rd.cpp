/**************************************************************************/
/*  media_renderer_rd.cpp                                                 */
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

#include "media_renderer_rd.h"

#include "core/config/project_settings.h"
#include "core/math/math_funcs_binary.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/environment/ddgi.h"
#include "servers/rendering/renderer_rd/environment/ray_scene.h"
#include "servers/rendering/renderer_rd/environment/surfel_gi.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"

static void _store_rows(const Transform3D &p_transform, float *r_rows) {
	for (int r = 0; r < 3; r++) {
		r_rows[r * 4 + 0] = float(p_transform.basis.rows[r].x);
		r_rows[r * 4 + 1] = float(p_transform.basis.rows[r].y);
		r_rows[r * 4 + 2] = float(p_transform.basis.rows[r].z);
		r_rows[r * 4 + 3] = float(p_transform.origin[r]);
	}
}

static void _store_projection(const Projection &p_projection, float *r_columns) {
	for (int c = 0; c < 4; c++) {
		for (int r = 0; r < 4; r++) {
			r_columns[c * 4 + r] = float(p_projection.columns[c][r]);
		}
	}
}

static bool _wants_heat(const GardenMediaServer::Snapshot &p_snapshot) {
	return p_snapshot.source == GardenMediaServer::SOURCE_SPLAT && p_snapshot.medium.temperature_scale > 0.0f;
}

static Vector3i _bricks_for(const AABB &p_bounds, float p_voxel) {
	float cell = p_voxel * float(MediaRendererRD::BRICK_CELLS);
	return Vector3i(
			MAX(1, int(Math::ceil(p_bounds.size.x / cell))),
			MAX(1, int(Math::ceil(p_bounds.size.y / cell))),
			MAX(1, int(Math::ceil(p_bounds.size.z / cell))));
}

void MediaRendererRD::register_settings() {
	GLOBAL_DEF(GARDEN_MEDIA_SETTING("enabled"), true);
	GLOBAL_DEF_RST(GARDEN_MEDIA_SETTING("atlas_bricks"), Vector3i(28, 28, 14));
	GLOBAL_DEF_RST(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("splat_capacity"), PROPERTY_HINT_RANGE, "65536,67108864,1,or_greater"), 1 << 22);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("step_scale"), PROPERTY_HINT_RANGE, "0.25,4,0.01"), 1.0);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("max_steps_per_segment"), PROPERTY_HINT_RANGE, "4,512,1"), 96);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("shadow_steps"), PROPERTY_HINT_RANGE, "1,64,1"), 8);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("transmittance_cutoff"), PROPERTY_HINT_RANGE, "0,0.1,0.0001"), 0.003);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("ambient_scale"), PROPERTY_HINT_RANGE, "0,4,0.01"), 1.0);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("sun_scale"), PROPERTY_HINT_RANGE, "0,4,0.01"), 1.0);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("area_scale"), PROPERTY_HINT_RANGE, "0,4,0.01"), 1.0);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("max_view_instances"), PROPERTY_HINT_RANGE, "1,256,1"), 64);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("lamp_rays"), PROPERTY_HINT_RANGE, "0,8,1"), 8);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("lamp_ray_samples"), PROPERTY_HINT_RANGE, "1,16,1"), 4);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("lamp_ray_budget"), PROPERTY_HINT_RANGE, "1024,4194304,1,or_greater"), 65536);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("lamp_ray_refresh"), PROPERTY_HINT_RANGE, "0,600,1"), 60);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("lamp_ray_bias"), PROPERTY_HINT_RANGE, "0,0.5,0.001"), 0.01);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("multi_scatter_octaves"), PROPERTY_HINT_RANGE, "1,4,1"), 3);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("multi_scatter_contribution"), PROPERTY_HINT_RANGE, "0,1,0.01"), 0.5);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("multi_scatter_occlusion"), PROPERTY_HINT_RANGE, "0,1,0.01"), 0.5);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("multi_scatter_eccentricity"), PROPERTY_HINT_RANGE, "0,1,0.01"), 0.5);
	GLOBAL_DEF(GARDEN_MEDIA_SETTING("multi_scatter_grid"), true);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("multi_scatter_grid_cells"), PROPERTY_HINT_RANGE, "4,16,1"), 12);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("multi_scatter_grid_iterations"), PROPERTY_HINT_RANGE, "1,128,1"), 32);
	GLOBAL_DEF_RST(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("multi_scatter_grid_threads"), PROPERTY_HINT_RANGE, "64,256,64"), 256);
	GLOBAL_DEF(GARDEN_MEDIA_SETTING("multi_scatter_grid_split"), true);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("march_downscale"), PROPERTY_HINT_RANGE, "1,4,1"), 2);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("march_depth_sharpness"), PROPERTY_HINT_RANGE, "0,256,0.5"), 32.0);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("march_edge_similarity"), PROPERTY_HINT_RANGE, "0,1,0.01"), 0.25);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("lamp_cull"), PROPERTY_HINT_RANGE, "0,0.05,0.001"), 0.004);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("lamp_min_radius"), PROPERTY_HINT_RANGE, "0,1,0.01,suffix:m"), 0.1);
	GLOBAL_DEF(GARDEN_MEDIA_SETTING("lamp_segment_integral"), true);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("lamp_segment_phase_nodes"), PROPERTY_HINT_RANGE, "1,5,1"), 5);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("detail_samples"), PROPERTY_HINT_RANGE, "1,8,1"), 4);
	GLOBAL_DEF(PropertyInfo(Variant::INT, GARDEN_MEDIA_SETTING("detail_octaves"), PROPERTY_HINT_RANGE, "1,3,1"), 2);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("reactive_strength"), PROPERTY_HINT_RANGE, "0,1,0.01"), 1.0);
	GLOBAL_DEF(GARDEN_MEDIA_SETTING("surfel_ambient"), true);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, GARDEN_MEDIA_SETTING("surfel_ambient_range"), PROPERTY_HINT_RANGE, "0.5,16,0.1,suffix:m"), 4.0);
}

void MediaRendererRD::_read_settings() {
	settings.enabled = GLOBAL_GET(GARDEN_MEDIA_SETTING("enabled"));
	settings.step_scale = CLAMP(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("step_scale"))), 0.25f, 4.0f);
	settings.max_steps = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("max_steps_per_segment"))), 4, 512));
	settings.shadow_steps = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("shadow_steps"))), 1, 64));
	settings.transmittance_cutoff = CLAMP(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("transmittance_cutoff"))), 0.0f, 0.1f);
	settings.ambient_scale = MAX(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("ambient_scale"))), 0.0f);
	settings.sun_scale = MAX(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("sun_scale"))), 0.0f);
	settings.area_scale = MAX(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("area_scale"))), 0.0f);
	settings.max_view_instances = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("max_view_instances"))), 1, int(MAX_VIEW_INSTANCES)));
	settings.lamp_rays = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("lamp_rays"))), 0, int(LAMP_SLOTS)));
	settings.lamp_ray_samples = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("lamp_ray_samples"))), 1, 16));
	settings.lamp_ray_budget = uint32_t(MAX(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("lamp_ray_budget"))), 1024));
	settings.lamp_ray_refresh = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("lamp_ray_refresh"))), 0, 600));
	settings.lamp_ray_bias = CLAMP(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("lamp_ray_bias"))), 0.0f, 0.5f);
	settings.multi_scatter_octaves = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("multi_scatter_octaves"))), 1, 4));
	settings.multi_scatter_contribution = CLAMP(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("multi_scatter_contribution"))), 0.0f, 1.0f);
	settings.multi_scatter_occlusion = CLAMP(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("multi_scatter_occlusion"))), 0.0f, 1.0f);
	settings.multi_scatter_eccentricity = CLAMP(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("multi_scatter_eccentricity"))), 0.0f, 1.0f);
	settings.multi_scatter_grid = GLOBAL_GET(GARDEN_MEDIA_SETTING("multi_scatter_grid"));
	settings.multi_scatter_grid_cells = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("multi_scatter_grid_cells"))), 4, 16));
	settings.multi_scatter_grid_iterations = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("multi_scatter_grid_iterations"))), 1, 128));
	settings.multi_scatter_grid_split = GLOBAL_GET(GARDEN_MEDIA_SETTING("multi_scatter_grid_split"));
	settings.march_downscale = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("march_downscale"))), 1, 4));
	settings.march_depth_sharpness = CLAMP(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("march_depth_sharpness"))), 0.0f, 256.0f);
	settings.march_edge_similarity = CLAMP(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("march_edge_similarity"))), 0.0f, 1.0f);
	settings.lamp_cull = CLAMP(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("lamp_cull"))), 0.0f, 0.05f);
	settings.lamp_min_radius = CLAMP(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("lamp_min_radius"))), 0.0f, 1.0f);
	settings.lamp_segment_integral = GLOBAL_GET(GARDEN_MEDIA_SETTING("lamp_segment_integral"));
	settings.lamp_segment_phase_nodes = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("lamp_segment_phase_nodes"))), 1, 5));
	settings.detail_samples = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("detail_samples"))), 1, 8));
	settings.detail_octaves = uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("detail_octaves"))), 1, 3));
	settings.reactive_strength = CLAMP(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("reactive_strength"))), 0.0f, 1.0f);
	settings.surfel_ambient = GLOBAL_GET(GARDEN_MEDIA_SETTING("surfel_ambient"));
	settings.surfel_ambient_range = CLAMP(float(GLOBAL_GET(GARDEN_MEDIA_SETTING("surfel_ambient_range"))), 0.5f, 16.0f);
}

bool MediaRendererRD::has_work() const {
	GardenMediaServer *server = GardenMediaServer::get_singleton();
	return server != nullptr && server->get_visible_count() > 0 && bool(GLOBAL_GET(GARDEN_MEDIA_SETTING("enabled")));
}

bool MediaRendererRD::_ensure_buffer(RID &r_buffer, uint32_t &r_capacity, uint32_t p_needed, uint32_t p_stride, const char *p_name) {
	RenderingDevice *rd = RD::get_singleton();
	uint32_t needed = MAX(p_needed, 1u);
	if (r_buffer.is_valid() && r_capacity >= needed) {
		return true;
	}
	if (r_buffer.is_valid()) {
		rd->free_rid(r_buffer);
		r_buffer = RID();
	}
	uint32_t capacity = MAX(needed, r_capacity * 2u);
	r_buffer = rd->storage_buffer_create(capacity * p_stride);
	if (r_buffer.is_null()) {
		r_capacity = 0;
		return false;
	}
	rd->set_resource_name(r_buffer, p_name);
	r_capacity = capacity;
	return true;
}

RID MediaRendererRD::_make_lamp_vis(const char *p_name) {
	RD::TextureFormat format;
	format.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
	format.texture_type = RD::TEXTURE_TYPE_3D;
	format.width = uint32_t(atlas_bricks.x) * 2u;
	format.height = uint32_t(atlas_bricks.y) * 2u;
	format.depth = uint32_t(atlas_bricks.z) * 2u;
	format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
	RID texture = RD::get_singleton()->texture_create(format, RD::TextureView());
	if (texture.is_valid()) {
		RD::get_singleton()->set_resource_name(texture, p_name);
	}
	return texture;
}

bool MediaRendererRD::_ensure_lamp_rays(bool p_hardware) {
	int i = p_hardware ? 1 : 0;
	if (lamp_ray_tried[i]) {
		return lamp_ray_valid[i];
	}
	lamp_ray_tried[i] = true;
	lamp_ray_shaders[i] = memnew(MediaLampRaysShaderRD);
	Vector<String> modes;
	modes.push_back("\n");
	String defines = vformat("\n#define RAY_SCENE_BLAS_STACK_SIZE %d\n#define RAY_SCENE_TLAS_STACK_SIZE %d\n", int(RendererRD::RayScene::BLAS_MAX_DEPTH), int(RendererRD::RayScene::TLAS_MAX_DEPTH)) + RendererRD::RayScene::alpha_shader_defines();
	if (p_hardware) {
		defines += "\n#define SHADER_GLSL_VERSION_460\n#extension GL_EXT_ray_query : require\n#define RAY_SCENE_HW\n";
	}
	lamp_ray_shaders[i]->initialize(modes, defines);
	lamp_ray_versions[i] = lamp_ray_shaders[i]->version_create();
	lamp_ray_valid[i] = lamp_ray_shaders[i]->version_is_valid(lamp_ray_versions[i]);
	if (lamp_ray_valid[i]) {
		lamp_ray_pipelines[i].create_compute_pipeline(lamp_ray_shaders[i]->version_get_shader(lamp_ray_versions[i], 0));
		lamp_ray_valid[i] = lamp_ray_pipelines[i].get_rid().is_valid();
	}
	if (!lamp_ray_valid[i]) {
		WARN_PRINT(vformat("Garden media: the %s lamp ray shader did not compile, so media lamps keep their shadow-map shadows.", p_hardware ? "hardware" : "software"));
	}
	return lamp_ray_valid[i];
}

bool MediaRendererRD::_ensure_surfel_ambient() {
	if (surfel_ambient_tried) {
		return surfel_ambient_valid;
	}
	surfel_ambient_tried = true;
	surfel_ambient_shader = memnew(MediaMarchShaderRD);
	Vector<String> modes;
	modes.push_back("\n#define MODE_AMBIENT\n#define USE_DDGI\n#define USE_SURFELS\n");
	surfel_ambient_shader->initialize(modes, march_defines);
	surfel_ambient_version = surfel_ambient_shader->version_create();
	surfel_ambient_valid = surfel_ambient_shader->version_is_valid(surfel_ambient_version);
	if (surfel_ambient_valid) {
		surfel_ambient_pipeline.create_compute_pipeline(surfel_ambient_shader->version_get_shader(surfel_ambient_version, 0));
		surfel_ambient_valid = surfel_ambient_pipeline.get_rid().is_valid();
	}
	if (!surfel_ambient_valid) {
		WARN_PRINT("Garden media: the surfel ambient shader did not compile, so media ambient keeps DDGI only.");
	}
	return surfel_ambient_valid;
}

bool MediaRendererRD::_ensure_device() {
	if (device_tried) {
		return device_ok;
	}
	device_tried = true;
	RenderingDevice *rd = RD::get_singleton();
	if (rd == nullptr) {
		return false;
	}

	resolve_shader = memnew(MediaResolveShaderRD);
	Vector<String> resolve_modes;
	resolve_modes.push_back("\n");
	resolve_shader->initialize(resolve_modes, "");
	resolve_version = resolve_shader->version_create();
	if (!resolve_shader->version_is_valid(resolve_version)) {
		ERR_PRINT("Garden media: the resolve shader did not compile, so participating media stay off.");
		return false;
	}
	resolve_pipeline.create_compute_pipeline(resolve_shader->version_get_shader(resolve_version, 0));

	march_shader = memnew(MediaMarchShaderRD);
	Vector<String> march_modes;
	march_modes.push_back("\n");
	march_modes.push_back("\n#define MODE_AMBIENT\n");
	march_modes.push_back("\n#define MODE_AMBIENT\n#define USE_DDGI\n");
	march_modes.push_back("\n#define MODE_LAMP_PICK\n");
	uint32_t device_threads = uint32_t(MIN(rd->limit_get(RD::LIMIT_MAX_COMPUTE_WORKGROUP_INVOCATIONS), rd->limit_get(RD::LIMIT_MAX_COMPUTE_WORKGROUP_SIZE_X)));
	uint32_t grid_threads = MAX(64u, MIN(uint32_t(CLAMP(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("multi_scatter_grid_threads"))), 64, 256)), device_threads) / 64u * 64u);
	march_modes.push_back("\n#define MODE_MULTISCATTER\n#define MEDIA_GRID_THREADS " + itos(grid_threads) + "\n");
	march_modes.push_back("\n#define MODE_MARCH_LOW\n");
	march_modes.push_back("\n#define MODE_UPSAMPLE\n");
	march_modes.push_back("\n#define MODE_MULTISCATTER\n#define MEDIA_MS_INIT\n#define MEDIA_GRID_THREADS " + itos(MS_INIT_THREADS) + "\n");
	uint32_t shared_cells = CLAMP(uint32_t(rd->limit_get(RD::LIMIT_MAX_COMPUTE_SHARED_MEMORY_SIZE)) / 16u, 1u, MS_SHARED_MAX_CELLS);
	march_modes.push_back("\n#define MODE_MULTISCATTER\n#define MEDIA_MS_SOLVE\n#define MEDIA_GRID_THREADS " + itos(grid_threads) + "\n#define MEDIA_MS_SHARED_CELLS " + itos(shared_cells) + "\n");
	uint32_t max_directional = MAX(RendererRD::LightStorage::get_singleton()->get_max_directional_lights(), 1u);
	march_defines = "\n#define MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS " + itos(max_directional) + "\n#define MEDIA_MAX_DIRECTIONAL_LIGHTS " + itos(RendererSceneRender::MAX_DIRECTIONAL_LIGHTS) + "\n";
	RendererSceneRenderRD *scene_render = RendererSceneRenderRD::get_singleton();
	sky_octmap_array = scene_render != nullptr && scene_render->is_using_radiance_octmap_array();
	int roughness_layers = scene_render != nullptr ? scene_render->get_roughness_layers() : 1;
	march_defines += "\n#define MEDIA_SKY_LOD " + itos(MAX(roughness_layers - 1, 0)) + ".0\n";
	if (sky_octmap_array) {
		march_defines += "\n#define USE_RADIANCE_OCTMAP_ARRAY\n";
	}
	reactive_supported = rd->texture_is_format_supported_for_usage(RD::DATA_FORMAT_R8_UNORM, RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT);
	if (reactive_supported) {
		RD::TextureFormat dummy_format;
		dummy_format.format = RD::DATA_FORMAT_R8_UNORM;
		dummy_format.width = 1;
		dummy_format.height = 1;
		dummy_format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
		reactive_dummy = rd->texture_create(dummy_format, RD::TextureView());
		reactive_supported = reactive_dummy.is_valid();
	}
	if (reactive_supported) {
		rd->set_resource_name(reactive_dummy, "Garden Media Reactive Dummy");
	} else {
		march_defines += "\n#define MEDIA_NO_REACTIVE\n";
	}
	march_shader->initialize(march_modes, march_defines);
	march_version = march_shader->version_create();
	if (!march_shader->version_is_valid(march_version)) {
		ERR_PRINT("Garden media: the march shader did not compile, so participating media stay off.");
		return false;
	}
	for (int i = 0; i < MARCH_VARIANT_MAX; i++) {
		march_pipelines[i].create_compute_pipeline(march_shader->version_get_shader(march_version, i));
	}

	Vector3i requested = GLOBAL_GET(GARDEN_MEDIA_SETTING("atlas_bricks"));
	atlas_bricks = Vector3i(CLAMP(requested.x, 1, 227), CLAMP(requested.y, 1, 227), CLAMP(requested.z, 1, 227));
	atlas_slots = uint32_t(atlas_bricks.x) * uint32_t(atlas_bricks.y) * uint32_t(atlas_bricks.z);
	RD::TextureFormat format;
	format.format = RD::DATA_FORMAT_R16G16_SFLOAT;
	format.texture_type = RD::TEXTURE_TYPE_3D;
	format.width = uint32_t(atlas_bricks.x) * BRICK_SAMPLES;
	format.height = uint32_t(atlas_bricks.y) * BRICK_SAMPLES;
	format.depth = uint32_t(atlas_bricks.z) * BRICK_SAMPLES;
	format.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;
	atlas = rd->texture_create(format, RD::TextureView());
	if (atlas.is_null()) {
		ERR_PRINT("Garden media: the brick atlas could not be made, so participating media stay off.");
		return false;
	}
	rd->set_resource_name(atlas, "Garden Media Brick Atlas");

	occupancy_buffer = rd->storage_buffer_create(atlas_slots * 8u);
	rd->set_resource_name(occupancy_buffer, "Garden Media Occupancy");
	rd->buffer_clear(occupancy_buffer, 0, atlas_slots * 8u);

	accum_capacity = uint32_t(MAX(int(GLOBAL_GET(GARDEN_MEDIA_SETTING("splat_capacity"))), 65536));
	accum_buffer = rd->storage_buffer_create(accum_capacity * 4u);
	rd->set_resource_name(accum_buffer, "Garden Media Splat Accumulator");
	rd->buffer_clear(accum_buffer, 0, accum_capacity * 4u);

	params_buffer = rd->uniform_buffer_create(sizeof(ParamsGPU));
	rd->set_resource_name(params_buffer, "Garden Media Params");

	Vector<float> blackbody = GardenMedia::blackbody_table(BLACKBODY_SAMPLES, 0.0, RendererRD::MEDIA_MAX_KELVIN);
	blackbody_buffer = rd->storage_buffer_create(blackbody.size() * sizeof(float), blackbody.to_byte_array());
	rd->set_resource_name(blackbody_buffer, "Garden Media Blackbody");

	lamp_pick_buffer = rd->storage_buffer_create(MAX_VIEW_INSTANCES * LAMP_STRIDE * 4u);
	rd->set_resource_name(lamp_pick_buffer, "Garden Media Lamp Picks");
	lamp_stamp_buffer = rd->storage_buffer_create(atlas_slots * LAMP_SLOTS * 4u);
	rd->set_resource_name(lamp_stamp_buffer, "Garden Media Lamp Stamps");
	lamp_budget_buffer = rd->storage_buffer_create(16u);
	rd->set_resource_name(lamp_budget_buffer, "Garden Media Lamp Ray Budget");
	lamp_vis[0] = _make_lamp_vis("Garden Media Lamp Visibility A");
	lamp_vis[1] = _make_lamp_vis("Garden Media Lamp Visibility B");

	device_ok = atlas.is_valid() && occupancy_buffer.is_valid() && accum_buffer.is_valid() && params_buffer.is_valid() && blackbody_buffer.is_valid() && lamp_pick_buffer.is_valid() && lamp_stamp_buffer.is_valid() && lamp_budget_buffer.is_valid() && lamp_vis[0].is_valid() && lamp_vis[1].is_valid();
	return device_ok;
}

void MediaRendererRD::_layout() {
	allocations.clear();
	allocation_index.clear();
	LocalVector<uint32_t> pages;
	uint32_t slot_cursor = 0;
	uint32_t accum_cursor = 0;
	for (uint32_t i = 0; i < snapshots.size(); i++) {
		const GardenMediaServer::Snapshot &s = snapshots[i];
		Allocation a;
		a.rid = s.rid;
		a.bricks = _bricks_for(s.bounds, s.voxel_size);
		a.lattice = a.bricks * int(BRICK_CELLS) + Vector3i(1, 1, 1);
		a.page_offset = pages.size();
		uint32_t count = uint32_t(a.bricks.x) * uint32_t(a.bricks.y) * uint32_t(a.bricks.z);
		a.fits = slot_cursor + count <= atlas_slots;
		for (uint32_t j = 0; j < count; j++) {
			pages.push_back(a.fits ? slot_cursor + j : EMPTY_SLOT);
		}
		if (a.fits) {
			slot_cursor += count;
		} else if (!warned_atlas) {
			warned_atlas = true;
			WARN_PRINT(vformat("Garden media: the brick atlas is full (%d bricks), so some media are not drawn. Raise %s.", int(atlas_slots), GARDEN_MEDIA_SETTING("atlas_bricks")));
		}
		a.hot = _wants_heat(s);
		if (s.source == GardenMediaServer::SOURCE_SPLAT) {
			uint32_t points = uint32_t(a.lattice.x) * uint32_t(a.lattice.y) * uint32_t(a.lattice.z);
			uint32_t regions = a.hot ? 2u : 1u;
			if (uint64_t(accum_cursor) + uint64_t(points) * regions <= uint64_t(accum_capacity)) {
				a.accum_offset = accum_cursor;
				if (a.hot) {
					a.heat_offset = accum_cursor + points;
				}
				accum_cursor += points * regions;
			} else if (!warned_splat) {
				warned_splat = true;
				WARN_PRINT(vformat("Garden media: the splat accumulator is full (%d points). Raise %s.", int(accum_capacity), GARDEN_MEDIA_SETTING("splat_capacity")));
			}
		}
		allocation_index.insert(s.rid, i);
		allocations.push_back(a);
	}
	accum_used = accum_cursor;
	lamp_stamps_dirty = true;
	if (_ensure_buffer(page_buffer, page_capacity, pages.size(), 4u, "Garden Media Pages") && pages.size() > 0) {
		RD::get_singleton()->buffer_update(page_buffer, 0, pages.size() * 4u, pages.ptr());
	}
	layout_valid = true;
}

void MediaRendererRD::_upload_instances() {
	LocalVector<InstanceGPU> gpu;
	gpu.resize(snapshots.size());
	double time = RSG::rasterizer->get_total_time();
	for (uint32_t i = 0; i < snapshots.size(); i++) {
		const GardenMediaServer::Snapshot &s = snapshots[i];
		const Allocation &a = allocations[i];
		InstanceGPU g = {};
		_store_rows(s.transform, g.local_to_world);
		g.origin_voxel[0] = float(s.bounds.position.x);
		g.origin_voxel[1] = float(s.bounds.position.y);
		g.origin_voxel[2] = float(s.bounds.position.z);
		g.origin_voxel[3] = s.voxel_size;
		g.size_step[0] = float(s.bounds.size.x);
		g.size_step[1] = float(s.bounds.size.y);
		g.size_step[2] = float(s.bounds.size.z);
		g.size_step[3] = settings.step_scale;
		g.shape[0] = s.density;
		g.shape[1] = s.edge_softness;
		g.shape[2] = s.noise_frequency;
		g.shape[3] = s.noise_amount;
		Vector3 anchor = s.bounds.position - s.transform.affine_inverse().origin;
		Vector3 offset = anchor - s.noise_offset - s.noise_scroll * time;
		g.noise_offset[0] = float(offset.x);
		g.noise_offset[1] = float(offset.y);
		g.noise_offset[2] = float(offset.z);
		g.noise_offset[3] = s.temperature * 0.001f;
		g.bricks[0] = uint32_t(a.bricks.x);
		g.bricks[1] = uint32_t(a.bricks.y);
		g.bricks[2] = uint32_t(a.bricks.z);
		g.bricks[3] = a.page_offset;
		g.lattice[0] = uint32_t(a.lattice.x);
		g.lattice[1] = uint32_t(a.lattice.y);
		g.lattice[2] = uint32_t(a.lattice.z);
		g.lattice[3] = a.accum_offset;
		g.info[0] = uint32_t(s.source);
		g.info[1] = a.heat_offset;
		memcpy(&g.info[2], &s.noise_contrast, sizeof(float));
		memcpy(&g.info[3], &s.noise_stretch, sizeof(float));
		g.detail[0] = s.detail_amount;
		g.detail[1] = s.detail_frequency;
		g.detail[2] = s.detail_contrast;
		g.detail[3] = s.detail_stretch;
		Vector3 detail_offset = anchor - s.noise_offset - s.detail_scroll * time;
		g.detail_offset[0] = float(detail_offset.x);
		g.detail_offset[1] = float(detail_offset.y);
		g.detail_offset[2] = float(detail_offset.z);
		g.detail_offset[3] = s.detail_core;
		g.medium = s.medium.to_gpu();
		gpu[i] = g;
	}
	if (_ensure_buffer(instance_buffer, instance_capacity, gpu.size(), sizeof(InstanceGPU), "Garden Media Instances") && gpu.size() > 0) {
		RD::get_singleton()->buffer_update(instance_buffer, 0, gpu.size() * sizeof(InstanceGPU), gpu.ptr());
	}
}

void MediaRendererRD::_resolve() {
	RenderingDevice *rd = RD::get_singleton();
	LocalVector<uint32_t> jobs;
	for (uint32_t i = 0; i < allocations.size(); i++) {
		const Allocation &a = allocations[i];
		if (!a.fits) {
			continue;
		}
		uint32_t count = uint32_t(a.bricks.x) * uint32_t(a.bricks.y) * uint32_t(a.bricks.z);
		for (uint32_t j = 0; j < count; j++) {
			jobs.push_back(i);
			jobs.push_back(j);
		}
	}
	uint32_t job_count = jobs.size() / 2u;
	if (job_count == 0) {
		_clear_splats();
		return;
	}
	if (!_ensure_buffer(job_buffer, job_capacity, job_count, 8u, "Garden Media Resolve Jobs")) {
		return;
	}
	rd->buffer_update(job_buffer, 0, job_count * 8u, jobs.ptr());

	LocalVector<RD::Uniform> uniforms;
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, instance_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, page_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, accum_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, job_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, occupancy_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 5, atlas));

	ResolvePush push = {};
	push.atlas_bricks[0] = uint32_t(atlas_bricks.x);
	push.atlas_bricks[1] = uint32_t(atlas_bricks.y);
	push.atlas_bricks[2] = uint32_t(atlas_bricks.z);
	push.atlas_bricks[3] = job_count;

	RID shader = resolve_shader->version_get_shader(resolve_version, 0);
	RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, resolve_pipeline.get_rid());
	rd->compute_list_bind_uniform_set(list, UniformSetCacheRD::get_singleton()->get_cache_vec(shader, 0, uniforms), 0);
	rd->compute_list_set_push_constant(list, &push, sizeof(ResolvePush));
	const uint32_t groups_x = MIN(job_count, 65535u);
	const uint32_t groups_y = (job_count + 65534u) / 65535u;
	rd->compute_list_dispatch(list, groups_x, groups_y, 1);
	rd->compute_list_end();

	_clear_splats();
}

void MediaRendererRD::_clear_splats() {
	if (accum_buffer.is_valid() && accum_used > 0) {
		RD::get_singleton()->buffer_clear(accum_buffer, 0, accum_used * 4u);
	}
	splats_pending = false;
}

void MediaRendererRD::_refresh(uint64_t p_frame) {
	GardenMediaServer *server = GardenMediaServer::get_singleton();
	_read_settings();
	snapshot_frame = p_frame;
	if (!settings.enabled || server == nullptr) {
		snapshots.clear();
		return;
	}
	uint32_t version = server->snapshot(snapshots);
	bool relayout = !layout_valid || version != layout_version || allocations.size() != snapshots.size();
	for (uint32_t i = 0; i < snapshots.size() && !relayout; i++) {
		relayout = allocations[i].rid != snapshots[i].rid || allocations[i].hot != _wants_heat(snapshots[i]);
	}
	if (relayout) {
		layout_version = version;
		_layout();
		if (accum_buffer.is_valid()) {
			RD::get_singleton()->buffer_clear(accum_buffer, 0, accum_capacity * 4u);
		}
		splats_pending = false;
	}
}

bool MediaRendererRD::begin_splats() {
	if (GardenMediaServer::get_singleton() == nullptr || !_ensure_device()) {
		return false;
	}
	if (splats_pending) {
		_clear_splats();
	}
	_refresh(RSG::rasterizer->get_frame_number() + 1);
	if (!settings.enabled || snapshots.is_empty() || !accum_buffer.is_valid() || accum_used == 0) {
		return false;
	}
	splats_pending = true;
	return true;
}

bool MediaRendererRD::get_splat_target(RID p_instance, RendererRD::MediaSplatTarget &r_target) const {
	const uint32_t *index = allocation_index.getptr(p_instance);
	if (index == nullptr || *index >= allocations.size() || *index >= snapshots.size()) {
		return false;
	}
	const Allocation &a = allocations[*index];
	if (a.accum_offset == NO_ACCUM) {
		return false;
	}
	const GardenMediaServer::Snapshot &s = snapshots[*index];
	r_target.accum_buffer = accum_buffer;
	r_target.accum_offset = a.accum_offset;
	r_target.heat_offset = a.heat_offset;
	r_target.lattice = a.lattice;
	Transform3D local_to_lattice;
	local_to_lattice.basis.scale(Vector3(1.0f, 1.0f, 1.0f) / s.voxel_size);
	local_to_lattice.origin = -s.bounds.position / s.voxel_size;
	r_target.world_to_lattice = local_to_lattice * s.transform.affine_inverse();
	r_target.splat_scale = SPLAT_SCALE;
	return true;
}

void MediaRendererRD::render(const RendererRD::MediaFrameView &p_view) {
	GardenMediaServer *server = GardenMediaServer::get_singleton();
	if (server == nullptr || p_view.color.is_null() || p_view.depth.is_null()) {
		return;
	}
	if (!_ensure_device()) {
		return;
	}
	RenderingDevice *rd = RD::get_singleton();
	RENDER_TIMESTAMP("Garden Media");

	if (resolved_frame != p_view.frame) {
		if (snapshot_frame != p_view.frame) {
			if (splats_pending) {
				_clear_splats();
			}
			_refresh(p_view.frame);
		}
		if (!settings.enabled) {
			return;
		}
		if (snapshots.is_empty()) {
			resolved_frame = p_view.frame;
			return;
		}
		_upload_instances();
		RD::get_singleton()->draw_command_begin_label("Garden Media Resolve");
		_resolve();
		RD::get_singleton()->draw_command_end_label();
		resolved_frame = p_view.frame;
	}
	if (snapshots.is_empty()) {
		return;
	}

	Transform3D world_to_view = p_view.camera.affine_inverse();
	LocalVector<ViewCandidate> candidates;
	for (uint32_t i = 0; i < snapshots.size(); i++) {
		if (!allocations[i].fits) {
			continue;
		}
		const GardenMediaServer::Snapshot &s = snapshots[i];
		Transform3D box_to_view = world_to_view * s.transform * Transform3D(Basis(), s.bounds.position);
		AABB box_view = box_to_view.xform(AABB(Vector3(), s.bounds.size));
		if (box_view.position.z > 0.0f) {
			continue;
		}
		Vector3 nearest = Vector3().clamp(box_view.position, box_view.get_end());
		candidates.push_back({ nearest.length_squared(), i, box_to_view });
	}
	candidates.sort();
	LocalVector<ViewInstanceGPU> view_instances;
	Vector<Plane> frustum = p_view.projection.get_projection_planes(Transform3D());
	uint32_t max_bricks = 0;
	for (uint32_t k = 0; k < candidates.size() && view_instances.size() < settings.max_view_instances; k++) {
		uint32_t i = candidates[k].index;
		max_bricks = MAX(max_bricks, uint32_t(allocations[i].bricks.x) * uint32_t(allocations[i].bricks.y) * uint32_t(allocations[i].bricks.z));
		const GardenMediaServer::Snapshot &s = snapshots[i];
		const Transform3D &box_to_view = candidates[k].box_to_view;
		ViewInstanceGPU v = {};
		_store_rows(box_to_view.affine_inverse(), v.view_to_box);
		Transform3D box_to_relative = Transform3D(Basis(), -p_view.camera.origin) * s.transform * Transform3D(Basis(), s.bounds.position);
		_store_rows(box_to_relative, v.box_to_relative);
		v.extent[0] = float(s.bounds.size.x);
		v.extent[1] = float(s.bounds.size.y);
		v.extent[2] = float(s.bounds.size.z);
		v.extent[3] = float(i);
		AABB box_view = box_to_view.xform(AABB(Vector3(), s.bounds.size));
		bool in_frustum = true;
		for (int plane = Projection::PLANE_LEFT; in_frustum && plane <= Projection::PLANE_BOTTOM && plane < frustum.size(); plane++) {
			in_frustum = !frustum[plane].is_point_over(box_view.get_support(-frustum[plane].normal));
		}
		v.flags[0] = in_frustum ? VIEW_IN_FRUSTUM : 0u;
		Vector3 bound_centre = box_view.get_center();
		v.bound[0] = float(bound_centre.x);
		v.bound[1] = float(bound_centre.y);
		v.bound[2] = float(bound_centre.z);
		v.bound[3] = float(box_view.size.length() * 0.5 * 1.001 + 0.001);
		view_instances.push_back(v);
	}
	server->report_drawn(view_instances.size(), p_view.frame);
	if (view_instances.is_empty()) {
		return;
	}
	uint32_t visible = view_instances.size();
	if (!_ensure_buffer(view_buffer, view_capacity, visible, sizeof(ViewInstanceGPU), "Garden Media View Instances")) {
		return;
	}
	rd->buffer_update(view_buffer, 0, visible * sizeof(ViewInstanceGPU), view_instances.ptr());
	if (!_ensure_buffer(ambient_buffer, ambient_capacity, visible * AMBIENT_POINTS, 16u, "Garden Media Ambient")) {
		return;
	}
	bool ms_grid = settings.multi_scatter_grid;
	uint32_t ms_n = settings.multi_scatter_grid_cells;
	if (!_ensure_buffer(ms_grid_buffer, ms_grid_capacity, ms_grid ? 2u * visible * ms_n * ms_n * ms_n : 1u, 16u, "Garden Media Scatter Grid")) {
		return;
	}
	if (!_ensure_buffer(lamp_tau_buffer, lamp_tau_capacity, ms_grid ? visible * ms_n * ms_n * ms_n * TAU_SLOTS : 1u, 8u, "Garden Media Lamp Transmittance")) {
		return;
	}

	ParamsGPU params = {};
	_store_projection(p_view.projection.inverse(), params.inv_projection);
	_store_projection(Projection(p_view.camera), params.view_to_world);
	params.pixel_size[0] = 1.0f / float(MAX(p_view.size.x, 1));
	params.pixel_size[1] = 1.0f / float(MAX(p_view.size.y, 1));
	params.screen_size[0] = uint32_t(p_view.size.x);
	params.screen_size[1] = uint32_t(p_view.size.y);
	params.atlas_bricks[0] = uint32_t(atlas_bricks.x);
	params.atlas_bricks[1] = uint32_t(atlas_bricks.y);
	params.atlas_bricks[2] = uint32_t(atlas_bricks.z);
	params.atlas_bricks[3] = visible;
	params.atlas_inv_size[0] = 1.0f / float(atlas_bricks.x * int(BRICK_SAMPLES));
	params.atlas_inv_size[1] = 1.0f / float(atlas_bricks.y * int(BRICK_SAMPLES));
	params.atlas_inv_size[2] = 1.0f / float(atlas_bricks.z * int(BRICK_SAMPLES));
	params.atlas_inv_size[3] = settings.transmittance_cutoff;
	uint32_t cluster_size = MAX(p_view.cluster_size, 1u);
	uint32_t cluster_screen_width = Math::division_round_up(uint32_t(p_view.size.x), cluster_size);
	uint32_t cluster_screen_height = Math::division_round_up(uint32_t(p_view.size.y), cluster_size);
	params.cluster_shift = Math::get_shift_from_power_of_2(cluster_size);
	params.cluster_width = cluster_screen_width;
	params.max_cluster_element_count_div_32 = p_view.cluster_max_elements / 32u;
	params.cluster_type_size = cluster_screen_width * cluster_screen_height * (params.max_cluster_element_count_div_32 + 32u);
	params.z_near = p_view.z_near;
	params.z_far = p_view.z_far;
	params.frame = uint32_t(p_view.frame & 0xFFFFFFFFu);
	params.flags = (p_view.use_fog ? FLAG_FOG : 0) | (p_view.use_depth_fog ? FLAG_DEPTH_FOG : 0) | (p_view.volumetric_fog_enabled && p_view.volumetric_fog.is_valid() ? FLAG_VOLUMETRIC_FOG : 0) | (p_view.aerial_perspective_enabled && p_view.aerial_perspective.is_valid() ? FLAG_AERIAL : 0);
	params.vol_fog_inv_length = p_view.volumetric_fog_inv_length;
	params.vol_fog_detail_spread = p_view.volumetric_fog_detail_spread;
	params.aerial_inv_distance = p_view.aerial_perspective_inv_distance;
	params.aerial_exposure = p_view.aerial_perspective_exposure;
	params.fog_light_color[0] = float(p_view.fog_light_color.x);
	params.fog_light_color[1] = float(p_view.fog_light_color.y);
	params.fog_light_color[2] = float(p_view.fog_light_color.z);
	params.fog_light_color[3] = p_view.fog_density;
	params.fog_height = p_view.fog_height;
	params.fog_height_density = p_view.fog_height_density;
	params.fog_depth_curve = p_view.fog_depth_curve;
	params.fog_depth_begin = p_view.fog_depth_begin;
	params.fog_depth_end = p_view.fog_depth_end;
	params.emissive_exposure = p_view.emissive_exposure_normalization;
	params.display_exposure = p_view.display_exposure;
	params.step_scale = settings.step_scale;
	params.shadow_steps = float(settings.shadow_steps);
	params.ambient_flat[0] = float(p_view.ambient_light.x);
	params.ambient_flat[1] = float(p_view.ambient_light.y);
	params.ambient_flat[2] = float(p_view.ambient_light.z);
	params.ambient_flat[3] = settings.ambient_scale;
	params.camera_world[0] = float(p_view.camera.origin.x);
	params.camera_world[1] = float(p_view.camera.origin.y);
	params.camera_world[2] = float(p_view.camera.origin.z);
	params.max_steps = settings.max_steps;
	bool sun = settings.sun_scale > 0.0f && p_view.directional_light_buffer.is_valid() && p_view.directional_light_count > 0;
	params.directional_light_count = sun ? MIN(p_view.directional_light_count, RendererRD::LightStorage::get_singleton()->get_max_directional_lights()) : 0u;
	params.sun_scale = settings.sun_scale;
	params.area_scale = settings.area_scale;
	params.multi_scatter[0] = float(settings.multi_scatter_octaves);
	params.ms_grid = ms_grid ? (ms_n | (settings.multi_scatter_grid_iterations << 8)) : 0u;
	params.multi_scatter[1] = settings.multi_scatter_contribution;
	params.multi_scatter[2] = settings.multi_scatter_occlusion;
	params.multi_scatter[3] = settings.multi_scatter_eccentricity;
	bool sky_ambient = p_view.ambient_sky_mix > 0.0f;
	params.ambient_sky[0] = sky_ambient ? p_view.ambient_sky_mix : 0.0f;
	params.ambient_sky[1] = p_view.ambient_sky_energy;
	params.ambient_sky[2] = p_view.sky_border.x;
	params.ambient_sky[3] = p_view.sky_border.y;
	_store_rows(Transform3D(p_view.world_to_sky, Vector3()), params.sky_basis);
	RendererRD::RayScene *ray_scene = RendererRD::RayScene::get_singleton();
	bool lamp_rays = settings.lamp_rays > 0 && p_view.lamp_buffer.is_valid() && p_view.lamp_exclude_buffer.is_valid() && p_view.omni_count + p_view.spot_count > 0 && ray_scene != nullptr && ray_scene->is_ready();
	bool lamp_hardware = lamp_rays && ray_scene->uses_hardware();
	if (lamp_rays) {
		lamp_rays = _ensure_lamp_rays(lamp_hardware);
	}
	params.lamp_rays = lamp_rays ? settings.lamp_rays : 0u;
	params.lamp_ray_samples = settings.lamp_ray_samples;
	params.lamp_ray_budget = settings.lamp_ray_budget;
	params.lamp_ray_refresh = settings.lamp_ray_refresh;
	params.lamp_ray_bias = settings.lamp_ray_bias;
	params.omni_count = p_view.omni_count;
	params.spot_count = p_view.spot_count;
	RID low_light;
	RID low_transmittance;
	uint32_t downscale = settings.march_downscale;
	Size2i low_size(Math::division_round_up(uint32_t(p_view.size.x), downscale), Math::division_round_up(uint32_t(p_view.size.y), downscale));
	if (downscale > 1u && p_view.render_buffers.is_valid()) {
		Ref<RenderSceneBuffersRD> rb = p_view.render_buffers;
		const StringName context = SNAME("garden_media");
		const StringName light_name = SNAME("march_low_light");
		const StringName transmittance_name = SNAME("march_low_transmittance");
		if (rb->has_texture(context, light_name)) {
			RD::TextureFormat format = rb->get_texture_format(context, light_name);
			if (int(format.width) != low_size.x || int(format.height) != low_size.y) {
				rb->clear_context(context);
			}
		}
		if (!rb->has_texture(context, light_name)) {
			rb->create_texture(context, light_name, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, low_size, 1);
			rb->create_texture(context, transmittance_name, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, low_size, 1);
		}
		if (rb->has_texture(context, light_name) && rb->has_texture(context, transmittance_name)) {
			low_light = rb->get_texture(context, light_name);
			low_transmittance = rb->get_texture(context, transmittance_name);
		}
	}
	bool march_low = low_light.is_valid() && low_transmittance.is_valid();
	params.march_low[0] = march_low ? uint32_t(low_size.x) : 0u;
	params.march_low[1] = march_low ? uint32_t(low_size.y) : 0u;
	params.march_low[2] = march_low ? downscale : 1u;
	params.march_low[3] = march_low ? downscale / 2u : 0u;
	params.march_depth_sharpness = settings.march_depth_sharpness;
	params.march_edge_similarity = settings.march_edge_similarity;
	params.lamp_cull = settings.lamp_cull;
	params.lamp_min_radius = settings.lamp_min_radius;
	params.lamp_segment_nodes = settings.lamp_segment_integral ? settings.lamp_segment_phase_nodes : 0u;
	uint32_t reactive_q = (reactive_supported && p_view.reactive.is_valid()) ? uint32_t(Math::round(settings.reactive_strength * 255.0f)) : 0u;
	params.detail_config = settings.detail_samples | (settings.detail_octaves << 8u) | (reactive_q << 16u);
	uint32_t reactive_key = p_view.reactive_state | (reactive_supported ? 32u : 0u) | (p_view.reactive.is_valid() ? 64u : 0u) | (reactive_q << 8u);
	if (reactive_key != reactive_logged) {
		reactive_logged = reactive_key;
		print_line(vformat("MEDIA_REACTIVE taa=%d upscaling=%d texture=%d storage=%d single_sample=%d supported=%d bound=%d q=%d", p_view.reactive_state & 1u, (p_view.reactive_state >> 1u) & 1u, (p_view.reactive_state >> 2u) & 1u, (p_view.reactive_state >> 3u) & 1u, (p_view.reactive_state >> 4u) & 1u, reactive_supported ? 1 : 0, p_view.reactive.is_valid() ? 1 : 0, reactive_q));
	}
	params.surfel_range = settings.surfel_ambient ? settings.surfel_ambient_range : 0.0f;
	rd->buffer_update(params_buffer, 0, sizeof(ParamsGPU), &params);

	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();
	RendererRD::MaterialStorage *material_storage = RendererRD::MaterialStorage::get_singleton();
	RID linear = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID nearest = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID white_3d = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE);

	LocalVector<RD::Uniform> uniforms;
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 0, p_view.color));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_view.depth));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 2, nearest));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, atlas));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, linear));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, instance_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, view_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, page_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, occupancy_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, p_view.cluster_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 10, p_view.omni_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 11, p_view.spot_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 12, p_view.shadow_atlas.is_valid() ? p_view.shadow_atlas : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 13, params_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 14, (params.flags & FLAG_VOLUMETRIC_FOG) ? p_view.volumetric_fog : white_3d));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 15, (params.flags & FLAG_AERIAL) ? p_view.aerial_perspective : white_3d));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 16, p_view.water_fog_mask.is_valid() ? p_view.water_fog_mask : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 17, ambient_buffer));
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 18, p_view.directional_light_buffer.is_valid() ? p_view.directional_light_buffer : light_storage->get_directional_light_buffer()));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 19, p_view.directional_shadow_atlas.is_valid() ? p_view.directional_shadow_atlas : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK)));
	RD::Uniform cloud_shadows(RD::UNIFORM_TYPE_TEXTURE, 20, Vector<RID>());
	const RID *cloud_textures = light_storage->get_directional_cloud_shadow_textures();
	for (uint32_t i = 0; i < RendererSceneRender::MAX_DIRECTIONAL_LIGHTS; i++) {
		cloud_shadows.append_id(cloud_textures[i].is_valid() ? cloud_textures[i] : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE));
	}
	uniforms.push_back(cloud_shadows);
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 21, material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_ENABLED)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 22, blackbody_buffer));
	RID sky_black = texture_storage->texture_rd_get_default(sky_octmap_array ? RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK : RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 23, sky_ambient && p_view.sky_radiance.is_valid() ? p_view.sky_radiance : sky_black));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 24, material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 25, p_view.area_buffer.is_valid() ? p_view.area_buffer : light_storage->get_area_light_buffer()));
	RID area_atlas = texture_storage->area_light_atlas_get_texture();
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 26, area_atlas.is_valid() ? area_atlas : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 27, lamp_pick_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 28, lamp_stamp_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 29, p_view.display_exposure_texture.is_valid() ? p_view.display_exposure_texture : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 35, lamp_vis[0]));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 36, lamp_vis[1]));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 37, ms_grid_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 38, lamp_tau_buffer));
	if (march_low) {
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 39, low_light));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 40, low_transmittance));
	}
	if (reactive_supported) {
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 41, reactive_q > 0u ? p_view.reactive : reactive_dummy));
	}

	Ref<RendererRD::DDGI::Volume> ddgi;
	if (p_view.render_buffers.is_valid() && p_view.render_buffers->has_custom_data(RB_SCOPE_DDGI)) {
		ddgi = p_view.render_buffers->get_custom_data(RB_SCOPE_DDGI);
	}
	bool use_ddgi = ddgi.is_valid() && ddgi->irradiance.is_valid() && ddgi->distance.is_valid() && ddgi->probe_data.is_valid() && ddgi->ubo.is_valid();
	MarchVariant ambient_variant = use_ddgi ? MARCH_VARIANT_AMBIENT_DDGI : MARCH_VARIANT_AMBIENT_FLAT;
	Ref<RendererRD::SurfelGI::SurfelVolume> surfel_volume;
	RendererSceneRenderRD *scene_rd = RendererSceneRenderRD::get_singleton();
	bool gi_live = scene_rd != nullptr && !scene_rd->get_gi_hold() && scene_rd->get_debug_draw_mode() != RSE::VIEWPORT_DEBUG_DRAW_UNSHADED;
	if (use_ddgi && settings.surfel_ambient && gi_live && p_view.render_buffers->has_custom_data(RB_SCOPE_SURFELS)) {
		surfel_volume = p_view.render_buffers->get_custom_data(RB_SCOPE_SURFELS);
	}
	bool use_surfels = surfel_volume.is_valid() && surfel_volume->ubo.is_valid() && surfel_volume->surfels.is_valid() && surfel_volume->bucket_offsets.is_valid() && surfel_volume->cells.is_valid() && _ensure_surfel_ambient();

	UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
	auto dispatch_march = [&](Span<char> p_label, MarchVariant p_variant, uint32_t p_groups_y = 1u) {
		rd->draw_command_begin_label(p_label);
		RD::ComputeListID march_list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(march_list, march_pipelines[p_variant].get_rid());
		rd->compute_list_bind_uniform_set(march_list, cache->get_cache_vec(march_shader->version_get_shader(march_version, p_variant), 0, uniforms), 0);
		rd->compute_list_dispatch(march_list, visible, p_groups_y, 1);
		rd->compute_list_end();
		rd->draw_command_end_label();
	};
	if (lamp_rays || ms_grid) {
		dispatch_march("Garden Media Lamp Pick", MARCH_VARIANT_LAMP_PICK);
	}

	if (lamp_rays) {
		if (lamp_stamps_dirty) {
			rd->buffer_clear(lamp_stamp_buffer, 0, atlas_slots * LAMP_SLOTS * 4u);
			lamp_stamps_dirty = false;
		}
		if (lamp_budget_frame != p_view.frame) {
			rd->buffer_clear(lamp_budget_buffer, 0, 16u);
			lamp_budget_frame = p_view.frame;
		}
		int variant = lamp_hardware ? 1 : 0;
		LocalVector<RD::Uniform> ray_uniforms;
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, instance_buffer));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, view_buffer));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, page_buffer));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, occupancy_buffer));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 10, p_view.omni_buffer));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 11, p_view.spot_buffer));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 13, params_buffer));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 27, lamp_pick_buffer));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 28, lamp_stamp_buffer));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 30, lamp_budget_buffer));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 31, lamp_vis[0]));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 32, lamp_vis[1]));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 33, p_view.lamp_buffer));
		ray_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 34, p_view.lamp_exclude_buffer));
		LocalVector<RD::Uniform> scene_uniforms;
		ray_scene->append_uniforms(scene_uniforms);
		RID ray_shader = lamp_ray_shaders[variant]->version_get_shader(lamp_ray_versions[variant], 0);
		RD::get_singleton()->draw_command_begin_label("Garden Media Lamp Rays");
		RD::ComputeListID ray_list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(ray_list, lamp_ray_pipelines[variant].get_rid());
		rd->compute_list_bind_uniform_set(ray_list, cache->get_cache_vec(ray_shader, 0, ray_uniforms), 0);
		rd->compute_list_bind_uniform_set(ray_list, cache->get_cache_vec(ray_shader, 1, scene_uniforms), 1);
		rd->compute_list_dispatch(ray_list, CLAMP(max_bricks, 1u, 65535u), visible, 1);
		rd->compute_list_end();
		RD::get_singleton()->draw_command_end_label();
	}

	if (ms_grid && settings.multi_scatter_grid_split) {
		dispatch_march("Garden Media Multiple Scattering Cells", MARCH_VARIANT_MULTISCATTER_INIT, Math::division_round_up(ms_n * ms_n * ms_n, MS_INIT_THREADS));
		dispatch_march("Garden Media Multiple Scattering Solve", MARCH_VARIANT_MULTISCATTER_SOLVE);
	} else if (ms_grid) {
		dispatch_march("Garden Media Multiple Scattering", MARCH_VARIANT_MULTISCATTER);
	}

	RD::get_singleton()->draw_command_begin_label("Garden Media Ambient");
	RID ambient_shader = use_surfels ? surfel_ambient_shader->version_get_shader(surfel_ambient_version, 0) : march_shader->version_get_shader(march_version, ambient_variant);
	RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, use_surfels ? surfel_ambient_pipeline.get_rid() : march_pipelines[ambient_variant].get_rid());
	rd->compute_list_bind_uniform_set(list, UniformSetCacheRD::get_singleton()->get_cache_vec(ambient_shader, 0, uniforms), 0);
	if (use_ddgi) {
		LocalVector<RD::Uniform> ddgi_uniforms = ddgi->gather_uniforms();
		ddgi_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, linear));
		rd->compute_list_bind_uniform_set(list, UniformSetCacheRD::get_singleton()->get_cache_vec(ambient_shader, 1, ddgi_uniforms), 1);
	}
	if (use_surfels) {
		LocalVector<RD::Uniform> surfel_uniforms;
		surfel_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, surfel_volume->ubo));
		surfel_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, surfel_volume->surfels));
		surfel_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, surfel_volume->bucket_offsets));
		surfel_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, surfel_volume->cells));
		rd->compute_list_bind_uniform_set(list, UniformSetCacheRD::get_singleton()->get_cache_vec(ambient_shader, 2, surfel_uniforms), 2);
	}
	rd->compute_list_dispatch(list, visible, 1, 1);
	rd->compute_list_end();
	RD::get_singleton()->draw_command_end_label();

	auto dispatch_screen = [&](Span<char> p_label, MarchVariant p_variant, Size2i p_size) {
		rd->draw_command_begin_label(p_label);
		RD::ComputeListID screen_list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(screen_list, march_pipelines[p_variant].get_rid());
		rd->compute_list_bind_uniform_set(screen_list, cache->get_cache_vec(march_shader->version_get_shader(march_version, p_variant), 0, uniforms), 0);
		rd->compute_list_dispatch(screen_list, Math::division_round_up(uint32_t(p_size.x), 8u), Math::division_round_up(uint32_t(p_size.y), 8u), 1);
		rd->compute_list_end();
		rd->draw_command_end_label();
	};
	if (march_low) {
		dispatch_screen("Garden Media March", MARCH_VARIANT_MARCH_LOW, low_size);
		dispatch_screen("Garden Media Upsample", MARCH_VARIANT_UPSAMPLE, p_view.size);
	} else {
		dispatch_screen("Garden Media March", MARCH_VARIANT_MARCH, p_view.size);
	}
}

void MediaRendererRD::free_device_resources() {
	RenderingDevice *rd = RD::get_singleton();
	if (rd != nullptr) {
		RID *owned[] = { &atlas, &instance_buffer, &view_buffer, &page_buffer, &occupancy_buffer, &accum_buffer, &job_buffer, &ambient_buffer, &params_buffer, &blackbody_buffer, &lamp_pick_buffer, &lamp_stamp_buffer, &lamp_budget_buffer, &lamp_vis[0], &lamp_vis[1], &ms_grid_buffer, &lamp_tau_buffer, &reactive_dummy };
		for (RID *rid : owned) {
			if (rid->is_valid()) {
				rd->free_rid(*rid);
				*rid = RID();
			}
		}
	}
	resolve_pipeline.free();
	for (int i = 0; i < MARCH_VARIANT_MAX; i++) {
		march_pipelines[i].free();
	}
	for (int i = 0; i < 2; i++) {
		lamp_ray_pipelines[i].free();
		if (lamp_ray_shaders[i]) {
			if (lamp_ray_versions[i].is_valid()) {
				lamp_ray_shaders[i]->version_free(lamp_ray_versions[i]);
				lamp_ray_versions[i] = RID();
			}
			memdelete(lamp_ray_shaders[i]);
			lamp_ray_shaders[i] = nullptr;
		}
		lamp_ray_tried[i] = false;
		lamp_ray_valid[i] = false;
	}
	surfel_ambient_pipeline.free();
	if (surfel_ambient_shader) {
		if (surfel_ambient_version.is_valid()) {
			surfel_ambient_shader->version_free(surfel_ambient_version);
			surfel_ambient_version = RID();
		}
		memdelete(surfel_ambient_shader);
		surfel_ambient_shader = nullptr;
	}
	surfel_ambient_tried = false;
	surfel_ambient_valid = false;
	if (resolve_shader) {
		if (resolve_version.is_valid()) {
			resolve_shader->version_free(resolve_version);
			resolve_version = RID();
		}
		memdelete(resolve_shader);
		resolve_shader = nullptr;
	}
	if (march_shader) {
		if (march_version.is_valid()) {
			march_shader->version_free(march_version);
			march_version = RID();
		}
		memdelete(march_shader);
		march_shader = nullptr;
	}
	instance_capacity = 0;
	view_capacity = 0;
	page_capacity = 0;
	job_capacity = 0;
	ambient_capacity = 0;
	ms_grid_capacity = 0;
	lamp_tau_capacity = 0;
	accum_capacity = 0;
	layout_valid = false;
	lamp_budget_frame = UINT64_MAX;
	device_tried = false;
	device_ok = false;
}

MediaRendererRD::~MediaRendererRD() {
	if (device_ok || device_tried) {
		free_device_resources();
	}
}
