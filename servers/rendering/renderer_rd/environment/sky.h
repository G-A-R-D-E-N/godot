/**************************************************************************/
/*  sky.h                                                                 */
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

#pragma once

#include "GardenCore/rendering/gi_stack/shaders/sky_sh.glsl.gen.h"

#include "core/templates/rid_owner.h"
#include "servers/rendering/renderer_rd/pipeline_cache_rd.h"
#include "servers/rendering/renderer_rd/pipeline_deferred_rd.h"
#include "servers/rendering/renderer_rd/shaders/environment/sky.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/sky_half_depth.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/sky_half_resolve.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/sky_quarter_depth.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_scene_render.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server_types.h"
#include "servers/rendering/shader_compiler.h"

// Forward declare RendererSceneRenderRD so we can pass it into some of our methods, these classes are pretty tightly bound
class RendererSceneRenderRD;
class RenderDataRD;
class RenderSceneBuffersRD;

namespace RendererRD {

class SkyRD {
public:
	enum SkySet {
		SKY_SET_UNIFORMS,
		SKY_SET_MATERIAL,
		SKY_SET_TEXTURES,
		SKY_SET_FOG,
	};

	enum SkyDirtyReason {
		RADIANCE_MISSING = 1,
		TIME = 2,
		POSITION = 4,
		FOG = 8,
		MATERIAL = 16,
		LIGHTS = 32,
		SIZE_OR_MODE = 64,
		REQUESTED = 128,
	};

	const int SAMPLERS_BINDING_FIRST_INDEX = 4;

	// Skys need less info from Directional Lights than the normal shaders
	struct SkyDirectionalLightData {
		float direction[3];
		float energy;
		float color[3];
		float size;
		uint32_t enabled;
		uint32_t pad[3];
		float cloud_shadow[4];
	};

private:
	RD::DataFormat texture_format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;

	enum SkyTextureSetVersion {
		SKY_TEXTURE_SET_BACKGROUND,
		SKY_TEXTURE_SET_HALF_RES,
		SKY_TEXTURE_SET_QUARTER_RES,
		SKY_TEXTURE_SET_OCTMAP,
		SKY_TEXTURE_SET_OCTMAP_HALF_RES,
		SKY_TEXTURE_SET_OCTMAP_QUARTER_RES,
		SKY_TEXTURE_SET_MAX
	};

	enum SkyVersion {
		SKY_VERSION_BACKGROUND,
		SKY_VERSION_HALF_RES,
		SKY_VERSION_QUARTER_RES,
		SKY_VERSION_OCTMAP,
		SKY_VERSION_OCTMAP_HALF_RES,
		SKY_VERSION_OCTMAP_QUARTER_RES,

		SKY_VERSION_BACKGROUND_MULTIVIEW,
		SKY_VERSION_HALF_RES_MULTIVIEW,
		SKY_VERSION_QUARTER_RES_MULTIVIEW,

		SKY_VERSION_MAX
	};

	struct SkyPushConstant {
		float orientation[12]; // 48 - 48
		float projection[4]; // 16 - 64
		float position[3]; // 12 - 76
		float time; // 4 - 80
		float border_size[2]; // 8 - 88
		float luminance_multiplier; // 4 - 92
		float brightness_multiplier; // 4 - 96
		// 128 is the max size of a push constant. We can replace "pad" but we can't add any more.
	};

	struct SkyShaderData : public RendererRD::MaterialStorage::ShaderData {
		bool valid = false;
		RID version;

		PipelineCacheRD pipelines[SKY_VERSION_MAX];
		Vector<ShaderCompiler::GeneratedCode::Texture> texture_uniforms;

		Vector<uint32_t> ubo_offsets;
		uint32_t ubo_size = 0;

		String code;

		bool uses_time = false;
		bool uses_position = false;
		bool uses_half_res = false;
		bool uses_quarter_res = false;
		bool uses_light = false;

		virtual void set_code(const String &p_Code);
		virtual void finish_code() override;
		virtual bool is_animated() const;
		virtual bool casts_shadows() const;
		virtual RenderingServerTypes::ShaderNativeSourceCode get_native_source_code() const;
		virtual Pair<ShaderRD *, RID> get_native_shader_and_version() const;

		SkyShaderData() {}
		virtual bool has_unfinished_pipelines() const override {
			for (const PipelineCacheRD &pipeline : pipelines) {
				if (pipeline.has_unfinished_orders()) {
					return true;
				}
			}
			return false;
		}
		virtual ~SkyShaderData();
	};

	void _render_sky(RD::DrawListID p_list, float p_time, RID p_fb, PipelineCacheRD *p_pipeline, RID p_uniform_set, RID p_texture_set, const Projection &p_projection, const Basis &p_orientation, const Vector3 &p_position, float p_luminance_multiplier, float p_brightness_modifier, float p_border_size = 0.0, RID p_fog_override = RID());
	void _update_scene_uniform_set();

public:
	struct SkySceneState {
		struct UBO {
			float combined_reprojection[RendererSceneRender::MAX_RENDER_VIEWS][16]; // 2 x 64 - 128
			float view_inv_projections[RendererSceneRender::MAX_RENDER_VIEWS][16]; // 2 x 64 - 256
			float view_eye_offsets[RendererSceneRender::MAX_RENDER_VIEWS][4]; // 2 x 16 - 288

			uint32_t volumetric_fog_enabled; // 4 - 292
			float volumetric_fog_inv_length; // 4 - 296
			float volumetric_fog_detail_spread; // 4 - 300
			float volumetric_fog_sky_affect; // 4 - 304

			uint32_t fog_enabled; // 4 - 308
			float fog_sky_affect; // 4 - 312
			float fog_density; // 4 - 316
			float fog_sun_scatter; // 4 - 320

			float fog_light_color[3]; // 12 - 332
			float fog_aerial_perspective; // 4 - 336

			float z_far; // 4 - 340
			uint32_t directional_light_count; // 4 - 344
			uint32_t fog_use_legacy_blending; // 4 - 348
			uint32_t pad1; // 4 - 352
		};

		UBO ubo = {};
		UBO last_ubo = {};
		bool ubo_initialized = false;

		uint32_t view_count = 1;
		Transform3D cam_transform;
		Projection cam_projection;
		Projection cam_projection_unjittered;

		SkyDirectionalLightData *directional_lights = nullptr;
		SkyDirectionalLightData *last_frame_directional_lights = nullptr;
		uint32_t max_directional_lights;
		uint32_t last_frame_directional_light_count;
		RID directional_light_buffer;
		RID cloud_shadow_textures[RendererSceneRender::MAX_DIRECTIONAL_LIGHTS];
		RID uniform_set;
		RID uniform_buffer;
		RID fog_uniform_set;
		RID default_fog_uniform_set;

		RID fog_shader;
		RID fog_material;

		// These are lazily initialized, use "get_fog_only_texture_uniform_set" instead.
		RID fog_only_texture_uniform_set;
		RID fog_only_texture_multiview_uniform_set;

		RID get_fog_only_texture_uniform_set(RID p_default_shader_rd, bool p_is_multiview);
	} sky_scene_state;

	struct ReflectionData {
		struct Layer {
			struct Mipmap {
				RID framebuffer;
				RID view;
				Size2i size;
			};
			LocalVector<Mipmap> mipmaps;
		};

		struct DownsampleLayer {
			struct Mipmap {
				RID view;
				Size2i size;

				// Used only for the raster version.
				RID octmap_view;
				RID framebuffer;
			};
			LocalVector<Mipmap> mipmaps;
		};

		RID radiance_base_octmap;
		RID downsampled_radiance_octmap;
		DownsampleLayer downsampled_layer;
		RID coefficient_buffer;

		bool dirty = true;
		float uv_border_size = 0.0; // Border size in UV space.

		LocalVector<Layer> layers;

		void clear_reflection_data();
		void update_reflection_data(int p_size, int p_mipmaps, bool p_use_array, RID p_base_oct, int p_base_layer, bool p_low_quality, int p_roughness_layers, RD::DataFormat p_texture_format, float p_border_size);
		void create_reflection_fast_filter(bool p_use_arrays);
		void create_reflection_importance_sample(bool p_use_arrays, int p_base_layer, uint32_t p_sky_ggx_samples_quality);
		void update_reflection_mipmaps(int p_start, int p_end);
	};

	/* Sky shader */

	struct SkyShader {
		SkyShaderRD shader;
		ShaderCompiler compiler;

		RID default_shader;
		RID default_material;
		RID default_shader_rd;
		RID default_multiview_shader_rd; // This is lazily initialized, use "get_default_shader_rd" instead.

		RID get_default_shader_rd(bool p_is_multiview = false);
	} sky_shader;

	struct SkyMaterialData : public RendererRD::MaterialStorage::MaterialData {
		SkyShaderData *shader_data = nullptr;
		RID uniform_set;
		uint64_t uniform_set_version = 0;

		virtual void set_render_priority(int p_priority) {}
		virtual void set_next_pass(RID p_pass) {}
		virtual bool update_parameters(const HashMap<StringName, Variant> &p_parameters, bool p_uniform_dirty, bool p_textures_dirty);
		virtual ~SkyMaterialData();
	};

private:
	SkyMaterialData *_get_sky_material_data(RID p_env);
	SkyMaterialData *_get_flat_color_sky_material_data(RID p_env);

public:
	struct Sky {
		static inline const int REAL_TIME_SIZE = 256;
		static inline const int REAL_TIME_ROUGHNESS_LAYERS = 7;

		RID radiance;
		RID working_radiance;
		RID radiance_first_layer_slice;
		RID quarter_res_pass;
		RID quarter_res_framebuffer;
		Size2i screen_size;

		RID uniform_set;

		RID material;
		RID uniform_buffer;

		int radiance_size = REAL_TIME_SIZE;
		float uv_border_size = 0.0; // Border size in UV space.

		RSE::SkyMode mode = RSE::SKY_MODE_AUTOMATIC;
		RSE::SkyMode internal_mode = RSE::SKY_MODE_INCREMENTAL; // When using SKY_MODE_AUTOMATIC, this is the mode used internally.

		ReflectionData reflection;
		bool dirty = false;
		int processing_layer = 0;
		Sky *dirty_list = nullptr;
		float baked_exposure = 1.0;
		float working_baked_exposure = 1.0;

		uint64_t stats_cycles_started = 0;
		uint64_t stats_layers_filtered = 0;
		uint64_t stats_cycles_completed = 0;
		uint32_t stats_pending_dirty_reasons = 0;
		uint32_t stats_last_dirty_reasons = 0;
		uint64_t stats_update_requests = 0;
		uint64_t stats_update_requests_latched = 0;

		RSE::SkyRadianceUpdatePolicy radiance_update_policy = RSE::SKY_RADIANCE_UPDATE_POLICY_AUTOMATIC;
		bool update_requested = false;
		bool force_cycle = false;
		bool cycle_running = false;
		bool forced_dirty = false;

		uint64_t radiance_generation = 0;
		uint64_t last_generation = 0;
		uint64_t stats_publishes = 0;
		bool publish_pending = false;
		uint64_t publish_frame = 0;
		int radiance_copy_layers = 1;
		int radiance_copy_mipmaps = 1;
		uint32_t radiance_copy_size = 0;
		LocalVector<uint64_t> working_layer_generations;
		LocalVector<uint64_t> published_layer_generations;

		bool sh_enabled = false;
		bool sh_requested = false;
		int sh_ambient_users = 0;
		bool sh_initial_pending = false;
		bool working_sh_ready = false;
		RID sh_buffer;
		RID working_sh_buffer;
		uint64_t sh_generation = 0;
		uint64_t working_sh_generation = 0;
		uint64_t stats_sh_dispatches = 0;

		// State to track when radiance octmap needs updating.
		SkyMaterialData *prev_material_data = nullptr;
		uint64_t prev_material_version = 0;
		LocalVector<SkyDirectionalLightData> prev_lights;
		Vector3 prev_position;
		Basis prev_orientation;
		float prev_time;
		float prev_fog_aerial_perspective = 0.0;
		Color prev_fog_light_color;
		float prev_fog_sun_scatter = 0.0;
		bool prev_fog_enabled = false;
		float prev_fog_density = 0.0;
		float prev_fog_sky_affect = 0.0;
		float prev_fog_light_energy = 0.0;

		void free_radiance();
		void free_sh_buffers();
		bool uses_working_radiance() const;
		void tag_layers(int p_first, int p_end);
		void commit_publication();
		void copy_working_to_radiance();
		void finish_cycle(uint64_t p_frame);
		bool publish_if_due(uint64_t p_frame);

		void free();
		void mark_reflection_dirty(uint32_t p_reasons);

		RID get_textures(SkyTextureSetVersion p_version, RID p_default_shader_rd, bool p_is_multiview, Ref<RenderSceneBuffersRD> p_render_buffers);
		bool set_radiance_size(int p_radiance_size);
		int get_radiance_size() const;
		bool set_mode(RSE::SkyMode p_mode);
		bool set_material(RID p_material);
		RID bake_panorama_texture(int p_roughness_layers, bool p_use_array, const Size2i &p_size);
		Ref<Image> bake_panorama(float p_energy, int p_roughness_layers, bool p_use_array, const Size2i &p_size);
		void bake_panorama_async(float p_energy, int p_roughness_layers, bool p_use_array, const Size2i &p_size, const Callable &p_callback);
	};

	struct SkySHPushConstant {
		float border_size;
		uint32_t size;
		uint32_t lod;
		uint32_t origin;
		uint32_t extent;
		uint32_t group_count;
		uint32_t generation_low;
		uint32_t generation_high;
	};

	struct SkySH {
		SkyShShaderRD shader;
		RID shader_version;
		PipelineDeferredRD tile_pipeline;
		PipelineDeferredRD reduce_pipeline;
		RID partial_buffer;
	} sky_sh;

	struct SkyHalfDepth {
		SkyHalfDepthShaderRD shader;
		RID shader_version;
		PipelineCacheRD pipeline;
	} sky_half_depth;

	struct SkyQuarterDepth {
		SkyQuarterDepthShaderRD shader;
		RID shader_version;
		PipelineCacheRD pipeline;
	} sky_quarter_depth;

	struct SkyHalfResolvePushConstant {
		float rel_rot[12];
		float cur_proj[4];
		float prev_proj[4];
		float inv_half_size[2];
		float inv_tile_size[2];
		uint32_t flags;
		float lum_ratio;
		uint32_t pad0;
		uint32_t pad1;
	};

	struct SkyHalfResolve {
		SkyHalfResolveShaderRD shader;
		RID shader_version;
		PipelineCacheRD pipeline;
	} sky_half_resolve;

	struct HalfResTemporalState {
		const RenderSceneBuffersRD *prev_rb = nullptr;
		RID prev_env;
		RID prev_history;
		RID prev_material_uniform_set;
		Size2i prev_size;
		Basis prev_orientation;
		Projection prev_projection;
		Vector3 prev_origin;
		double prev_time = 0.0;
		float prev_luminance_multiplier = 0.0f;
		uint32_t prev_dir_light_count = 0;
		Vector3 prev_dir0_dir;
		Vector3 prev_dir0_color;
		float prev_dir0_energy = 0.0f;
		uint32_t frame_index = 0;
	};

	static constexpr uint32_t MAX_HALF_RES_TEMPORAL_STATES = 16;
	HashMap<const RenderSceneBuffersRD *, HalfResTemporalState> half_res_temporal_states;

	static inline const uint32_t SH_BUFFER_SIZE = 160;
	static inline const uint32_t SH_SOURCE_MAX_SIZE = 320;
	static inline const uint32_t SH_TILE_WIDTH = 16;
	static inline const uint32_t SH_TILE_HEIGHT = 8;
	static inline const uint32_t SH_PARTIAL_STRIDE = 32;
	static inline const uint32_t SH_PARTIAL_MAX_GROUPS = (SH_SOURCE_MAX_SIZE / SH_TILE_WIDTH) * (SH_SOURCE_MAX_SIZE / SH_TILE_HEIGHT);

	struct SHSource {
		RID texture;
		uint32_t lod = 0;
		Size2i size;
	};

	uint32_t sky_ggx_samples_quality;
	bool sky_use_octmap_array;
	bool sky_was_drawn = false;
	bool is_probe_face = false;
	bool radiance_left_out = false;
	bool res_buffers_left_out = false;

	Sky *dirty_sky_list = nullptr;
	mutable RID_Owner<Sky, true> sky_owner;
	int roughness_layers;

	RendererRD::MaterialStorage::ShaderData *_create_sky_shader_func();
	static RendererRD::MaterialStorage::ShaderData *_create_sky_shader_funcs();

	RendererRD::MaterialStorage::MaterialData *_create_sky_material_func(SkyShaderData *p_shader);
	static RendererRD::MaterialStorage::MaterialData *_create_sky_material_funcs(RendererRD::MaterialStorage::ShaderData *p_shader);

	SkyRD();
	void init();
	void set_texture_format(RD::DataFormat p_texture_format);
	~SkyRD();

	void setup_sky(const RenderDataRD *p_render_data, const Size2i p_screen_size);
	void publish_completed_cycles();
	void update_radiance_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_env, const Vector3 &p_global_pos, double p_time, float p_luminance_multiplier = 1.0, float p_brightness_multiplier = 1.0);
	void update_res_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_env, double p_time, float p_luminance_multiplier = 1.0, float p_brightness_multiplier = 1.0, bool p_depth_current = false);
	void draw_sky(RD::DrawListID p_draw_list, Ref<RenderSceneBuffersRD> p_render_buffers, RID p_env, RID p_fb, double p_time, float p_luminance_multiplier = 1.0, float p_brightness_multiplier = 1.0, RID p_water_fog_mask = RID());

	void invalidate_sky(Sky *p_sky, uint32_t p_reasons);
	void update_dirty_skys();
	void _create_radiance_textures(Sky *p_sky, RD::TextureFormat p_format);
	bool _may_leave_out_sky() const;
	bool _order_pipeline(SkyShaderData *p_shader_data, SkyVersion p_version, RID p_framebuffer, uint32_t p_render_pass = 0) const;
	void _set_sky_left_out() const;
	bool _publish_if_due(Sky *p_sky, uint64_t p_frame);
	void _sh_create_buffers(Sky *p_sky);
	void _sh_apply_enabled(Sky *p_sky);
	bool _sh_get_source(Sky *p_sky, bool p_working, SHSource &r_source) const;
	bool _sh_dispatch(Sky *p_sky, RID p_dest, uint64_t p_generation, bool p_working);
	void _sh_after_cycle(Sky *p_sky);
	void _sh_after_publication(Sky *p_sky);
	void _sh_compute_initial(Sky *p_sky);

	RID sky_get_material(RID p_sky) const;
	RID sky_get_radiance_texture_rd(RID p_sky) const;
	float sky_get_baked_exposure(RID p_sky) const;

	RID allocate_sky_rid();
	void initialize_sky_rid(RID p_rid);
	Sky *get_sky(RID p_sky) const;
	void free_sky(RID p_sky);
	void sky_set_radiance_size(RID p_sky, int p_radiance_size);
	int sky_get_radiance_size(RID p_sky) const;
	void sky_set_mode(RID p_sky, RSE::SkyMode p_mode);
	void sky_set_material(RID p_sky, RID p_material);
	Ref<Image> sky_bake_panorama(RID p_sky, float p_energy, bool p_bake_irradiance, const Size2i &p_size);
	void sky_bake_panorama_async(RID p_sky, float p_energy, bool p_bake_irradiance, const Size2i &p_size, const Callable &p_callback);
	float sky_get_uv_border_size(RID p_sky);
	Dictionary sky_get_update_stats(RID p_sky) const;
	int64_t sky_get_radiance_generation(RID p_sky) const;
	PackedInt64Array sky_debug_get_layer_generations(RID p_sky) const;
	void sky_set_radiance_update_policy(RID p_sky, RSE::SkyRadianceUpdatePolicy p_policy);
	void sky_request_radiance_update(RID p_sky);
	void sky_set_sh_enabled(RID p_sky, bool p_enabled);
	void sky_add_ambient_sh_users(RID p_sky, int p_delta);
	bool sky_is_sh_enabled(RID p_sky) const;
	RID sky_get_sh_buffer(RID p_sky) const;
	Dictionary sky_debug_get_sh(RID p_sky) const;
};

} // namespace RendererRD
