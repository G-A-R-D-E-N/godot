/**************************************************************************/
/*  render_forward_clustered.h                                            */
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

#include "GardenCore/rendering/garden_render_hooks.h"
#include "GardenCore/rendering/gi_stack/directional_shadow_static_cache.h"

#include "core/templates/paged_allocator.h"
#include "servers/rendering/multi_uma_buffer.h"
#include "servers/rendering/renderer_alpha_sort.h"
#include "servers/rendering/renderer_rd/cluster_builder_rd.h"
#include "servers/rendering/renderer_rd/effects/fsr2.h"
#include "servers/rendering/renderer_rd/effects/motion_vectors_store.h"
#include "servers/rendering/renderer_rd/effects/ss_effects.h"
#include "servers/rendering/renderer_rd/effects/taa.h"
#include "servers/rendering/renderer_rd/forward_clustered/render_forward_clustered_fastpath.h"
#include "servers/rendering/renderer_rd/forward_clustered/scene_shader_forward_clustered.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/shaders/forward_clustered/best_fit_normal.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/forward_clustered/integrate_dfg.glsl.gen.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_bin_order.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_pass.h"

#include "modules/modules_enabled.gen.h"

#ifdef MODULE_GARDENCORE_ENABLED
#include "GardenCore/rendering/gi_stack/direct_shadows.h"
#include "GardenCore/rendering/pt_denoiser/pt_denoiser.h"
#include "GardenCore/rendering/pt_denoiser/pt_integrator.h"
#include "GardenCore/rendering/pt_denoiser/pt_signals.h"
#endif

#ifdef METAL_ENABLED
#include "servers/rendering/renderer_rd/effects/metal_fx.h"
#endif

namespace RendererRD {
class MeshStorage;
}

#define RB_SCOPE_FORWARD_CLUSTERED SNAME("forward_clustered")

#define RB_TEX_FADE_LAYER SNAME("fade_layer")
#define RB_TEX_SPECULAR SNAME("specular")
#define RB_TEX_SPECULAR_MSAA SNAME("specular_msaa")
#define RB_TEX_SSS_RADIUS SNAME("sss_radius")
#define RB_TEX_SSS_RADIUS_MSAA SNAME("sss_radius_msaa")
#define RB_TEX_NORMAL_ROUGHNESS SNAME("normal_roughness")
#define RB_TEX_NORMAL_ROUGHNESS_MSAA SNAME("normal_roughness_msaa")
#define RB_TEX_VOXEL_GI SNAME("voxel_gi")
#define RB_TEX_VOXEL_GI_MSAA SNAME("voxel_gi_msaa")

namespace RendererSceneRenderImplementation {

class RenderForwardClustered : public RendererSceneRenderRD {
	friend SceneShaderForwardClustered;

	enum {
		SCENE_UNIFORM_SET = 0,
		RENDER_PASS_UNIFORM_SET = 1,
		TRANSFORMS_UNIFORM_SET = 2,
		MATERIAL_UNIFORM_SET = 3,
	};

	enum {
		SDFGI_MAX_CASCADES = 8,
		MAX_VOXEL_GI_INSTANCESS = 8,
		MAX_LIGHTMAPS = 8,
		MAX_VOXEL_GI_INSTANCESS_PER_INSTANCE = 2,
		INSTANCE_DATA_BUFFER_MIN_SIZE = 4096
	};

	enum RenderListType {
		RENDER_LIST_OPAQUE, //used for opaque objects
		RENDER_LIST_MOTION, //used for opaque objects with motion
		RENDER_LIST_FADE,
		RENDER_LIST_ALPHA, //used for transparent objects
		RENDER_LIST_SECONDARY, //used for shadows and other objects
		RENDER_LIST_MAX
	};

	/* Scene Shader */

	SceneShaderForwardClustered scene_shader;

public:
	/* Framebuffer */

	class RenderBufferDataForwardClustered : public RenderBufferCustomDataRD {
		GDCLASS(RenderBufferDataForwardClustered, RenderBufferCustomDataRD)

	private:
		RenderSceneBuffersRD *render_buffers = nullptr;
		RendererRD::FSR2Context *fsr2_context = nullptr;
#ifdef METAL_MFXTEMPORAL_ENABLED
		RendererRD::MFXTemporalContext *mfx_temporal_context = nullptr;
#endif

	public:
		ClusterBuilderRD *cluster_builder = nullptr;

		struct SSEffectsData {
			Projection ssil_last_frame_projections[RendererSceneRender::MAX_RENDER_VIEWS];
			Transform3D ssil_last_frame_transform;
			Transform3D ssil_last_frame_camera;

			Projection ssr_last_frame_projections[RendererSceneRender::MAX_RENDER_VIEWS];
			Transform3D ssr_last_frame_transform;

			Projection ssgi_last_frame_projections[RendererSceneRender::MAX_RENDER_VIEWS];
			Transform3D ssgi_last_frame_transform;
			float ssgi_last_frame_intensity = 1.0f;
			bool ssgi_history = false;
			bool ssil_active = false;
			bool ssgi_active = false;
			bool ssr_active = false;

			RendererRD::SSEffects::SSILRenderBuffers ssil;
			RendererRD::SSEffects::SSGIRenderBuffers ssgi;
			RendererRD::SSEffects::SSAORenderBuffers ssao;
			RendererRD::SSEffects::GTAORenderBuffers gtao;
			RendererRD::SSEffects::CORTAORenderBuffers cortao;
			RendererRD::SSEffects::SSRRenderBuffers ssr;
			RendererRD::SSEffects::SSCSRenderBuffers sscs;
		} ss_effects_data;

		enum DepthFrameBufferType {
			DEPTH_FB,
			DEPTH_FB_ROUGHNESS,
			DEPTH_FB_ROUGHNESS_VOXELGI,
			DEPTH_FB_ROUGHNESS_PT_SIGNALS
		};

		RID render_sdfgi_uniform_set;

		struct VariantWait {
			uint64_t waited_msec = 0;
			uint64_t last_msec = 0;
			uint64_t next_check_msec = 0;
			bool over = false;
			bool covers_all_surfaces = false;
		};
		VariantWait sss_radius_wait;
		VariantWait separate_specular_wait;

		struct ClusterContext {
			RD::FramebufferFormatID depth_format = RD::INVALID_ID;
			RD::FramebufferFormatID color_format = RD::INVALID_ID;
			SceneShaderForwardClustered::ShaderSpecialization specialization = {};
			uint64_t specialization_changes = 0;
			uint32_t color_pass_flags = 0;
			bool depth_fits = false;
			uint64_t version = 0;

			bool operator==(const ClusterContext &p_other) const {
				return depth_format == p_other.depth_format && color_format == p_other.color_format && specialization.packed_0 == p_other.specialization.packed_0 && specialization.packed_1 == p_other.specialization.packed_1 && specialization.packed_2 == p_other.specialization.packed_2 && specialization_changes == p_other.specialization_changes && color_pass_flags == p_other.color_pass_flags && depth_fits == p_other.depth_fits;
			}
		} cluster_context;

		struct ClusterChange {
			enum Mode {
				MODE_NONE,
				MODE_OWN_LIGHTING,
				MODE_NORMAL_SHADER,
			};
			Mode mode = MODE_NONE;
			uint64_t mode_wait_msec = 0;
			uint64_t lighting_wait_msec = 0;
			uint32_t least_wait_msec = 0;
			uint32_t materials_checked = 0;
			uint32_t surfaces_found_waiting = 0;
			uint32_t surfaces_waiting = 0;
			bool materials_ready = true;
			bool ready = false;
			SceneShaderForwardClustered::ShaderSpecialization lighting = {};
		} cluster_change;

		void ensure_specular();
		void ensure_sss_radius();
		bool has_specular() const { return render_buffers->has_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_SPECULAR); }
		RID get_specular() const { return render_buffers->get_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_SPECULAR); }
		RID get_specular(uint32_t p_layer) { return render_buffers->get_texture_slice(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_SPECULAR, p_layer, 0); }
		RID get_specular_msaa(uint32_t p_layer) { return render_buffers->get_texture_slice(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_SPECULAR_MSAA, p_layer, 0); }
		RID get_sss_radius(uint32_t p_layer) { return render_buffers->get_texture_slice(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_SSS_RADIUS, p_layer, 0); }
		RID get_sss_radius_msaa(uint32_t p_layer) { return render_buffers->get_texture_slice(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_SSS_RADIUS_MSAA, p_layer, 0); }

		void ensure_normal_roughness_texture();
		bool has_normal_roughness() const { return render_buffers->has_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_NORMAL_ROUGHNESS); }
		RID get_normal_roughness() const { return render_buffers->get_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_NORMAL_ROUGHNESS); }
		RID get_normal_roughness(uint32_t p_layer) { return render_buffers->get_texture_slice(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_NORMAL_ROUGHNESS, p_layer, 0); }
		RID get_normal_roughness_msaa() const { return render_buffers->get_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_NORMAL_ROUGHNESS_MSAA); }
		RID get_normal_roughness_msaa(uint32_t p_layer) { return render_buffers->get_texture_slice(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_NORMAL_ROUGHNESS_MSAA, p_layer, 0); }

		void ensure_voxelgi();
		bool has_voxelgi() const { return render_buffers->has_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_VOXEL_GI); }
		RID get_voxelgi() const { return render_buffers->get_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_VOXEL_GI); }
		RID get_voxelgi(uint32_t p_layer) { return render_buffers->get_texture_slice(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_VOXEL_GI, p_layer, 0); }
		RID get_voxelgi_msaa(uint32_t p_layer) { return render_buffers->get_texture_slice(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_VOXEL_GI_MSAA, p_layer, 0); }

		void ensure_fsr2(RendererRD::FSR2Effect *p_effect);
		RendererRD::FSR2Context *get_fsr2_context() const { return fsr2_context; }

#ifdef MODULE_GARDENCORE_ENABLED
		RendererRD::PtSignals pt_signals;
		RendererRD::PtDenoiser pt_denoiser;
		RendererRD::PtIntegrator pt_integrator;
		RendererRD::PtSignals &get_pt_signals() { return pt_signals; }
		const RendererRD::PtSignals &get_pt_signals() const { return pt_signals; }
		RendererRD::PtIntegrator &get_pt_integrator() { return pt_integrator; }
		const RendererRD::PtIntegrator &get_pt_integrator() const { return pt_integrator; }
#endif

#ifdef METAL_MFXTEMPORAL_ENABLED
		bool ensure_mfx_temporal(RendererRD::MFXTemporalEffect *p_effect);
		RendererRD::MFXTemporalContext *get_mfx_temporal_context() const { return mfx_temporal_context; }
#endif

		RID get_color_only_fb();
		RID get_fade_layer_fb();
		RID get_color_pass_fb(uint32_t p_color_pass_flags, uint32_t *r_color_attachments = nullptr);
		RID get_depth_fb(DepthFrameBufferType p_type = DEPTH_FB);
		RID get_specular_only_fb();
		RID get_velocity_only_fb();

		virtual void configure(RenderSceneBuffersRD *p_render_buffers) override;
		virtual void free_data() override;

		static RD::DataFormat get_specular_format();
		static uint32_t get_specular_usage_bits(bool p_resolve, bool p_msaa, bool p_storage);
		static RD::DataFormat get_normal_roughness_format();
		static uint32_t get_normal_roughness_usage_bits(bool p_resolve, bool p_msaa, bool p_storage);
		static RD::DataFormat get_voxelgi_format();
		static uint32_t get_voxelgi_usage_bits(bool p_resolve, bool p_msaa, bool p_storage);
	};

private:
	virtual void setup_render_buffer_data(Ref<RenderSceneBuffersRD> p_render_buffers) override;

	RID render_base_uniform_set;
	RID default_sky_sh_buffer;
#ifndef MODULE_GARDENCORE_ENABLED
	RID default_direct_resampled_texture;
#endif

	uint64_t lightmap_texture_array_version = 0xFFFFFFFF;

	void _update_render_base_uniform_set();
#ifdef MODULE_GARDENCORE_ENABLED
	static bool _is_path_tracing_compiled_in_background();
	bool _warm_up_path_tracing(const Ref<RenderBufferDataForwardClustered> &p_rb_data, bool p_signals, bool p_path_tracing);
	void _update_pt_signals(const RenderDataRD *p_render_data, bool p_using_ssr, bool p_has_pt_gbuffer);
	void _fill_pt_sky_inputs(const RenderDataRD *p_render_data, RendererRD::PtIntegrator::FrameInputs &r_inputs);
	void _render_path_tracing(const RenderDataRD *p_render_data);
#endif
	void _render_back_depth_pass(const RenderDataRD *p_render_data, bool p_reverse_cull, bool p_is_multiview, RID p_radiance_texture, const RendererRD::MaterialStorage::Samplers &p_samplers, uint32_t p_uniform_buffer_index, const SceneShaderForwardClustered::ShaderSpecialization &p_base_specialization, bool p_leave_out_unready);
	RID _setup_sdfgi_render_pass_uniform_set(RID p_albedo_texture, RID p_emission_texture, RID p_emission_aniso_texture, RID p_geom_facing_texture, const RendererRD::MaterialStorage::Samplers &p_samplers, uint32_t p_uniform_buffer_index);
	RID _setup_render_pass_uniform_set(RenderListType p_render_list, const RenderDataRD *p_render_data, bool p_is_multiview, RID p_radiance_texture, const RendererRD::MaterialStorage::Samplers &p_samplers, uint32_t p_uniform_buffer_index, bool p_use_directional_shadow_atlas = false, bool p_bind_back_depth = true, const RenderDataRD *p_exposure_data = nullptr);

	struct BestFitNormal {
		BestFitNormalShaderRD shader;
		RID shader_version;
		RID pipeline;
		RID texture;
	} best_fit_normal;

	struct IntegrateDFG {
		IntegrateDfgShaderRD shader;
		RID shader_version;
		RID pipeline;
		RID texture;
	} dfg_lut;

	struct LTC {
		RID lut1_texture;
		RID lut2_texture;
	} ltc;

	enum PassMode {
		PASS_MODE_COLOR,
		PASS_MODE_SHADOW,
		PASS_MODE_SHADOW_DP,
		PASS_MODE_DEPTH,
		PASS_MODE_DEPTH_NORMAL_ROUGHNESS,
		PASS_MODE_DEPTH_NORMAL_ROUGHNESS_VOXEL_GI,
		PASS_MODE_DEPTH_NORMAL_ROUGHNESS_PT_SIGNALS,
		PASS_MODE_DEPTH_MATERIAL,
		PASS_MODE_SDF,
		PASS_MODE_BACK_DEPTH,
		PASS_MODE_MAX
	};

	enum ShadowFade {
		SHADOW_FADE_NONE,
		SHADOW_FADE_INSTANCE,
		SHADOW_FADE_FULL,
	};

	enum ColorPassFlags {
		COLOR_PASS_FLAG_TRANSPARENT = 1 << 0,
		COLOR_PASS_FLAG_SEPARATE_SPECULAR = 1 << 1,
		COLOR_PASS_FLAG_MULTIVIEW = 1 << 2,
		COLOR_PASS_FLAG_MOTION_VECTORS = 1 << 3,
		COLOR_PASS_FLAG_BOUNCE_SOURCE = 1 << 4,
		COLOR_PASS_FLAG_REFLECTION_SOURCE = 1 << 5,
		COLOR_PASS_FLAG_SSS_RADIUS = 1 << 6,
	};

	struct GeometryInstanceSurfaceDataCache;
	struct RenderElementInfo;
	struct PreparedList;

	struct RenderListParameters {
		GeometryInstanceSurfaceDataCache **elements = nullptr;
		RenderElementInfo *element_info = nullptr;
		int element_count = 0;
		bool reverse_cull = false;
		PassMode pass_mode = PASS_MODE_COLOR;
		uint32_t color_pass_flags = 0;
		bool no_gi = false;
		uint32_t view_count = 1;
		RID render_pass_uniform_set;
		bool force_wireframe = false;
		Vector2 uv_offset;
		float lod_distance_multiplier = 0.0;
		float screen_mesh_lod_threshold = 0.0;
		RD::FramebufferFormatID framebuffer_format = 0;
		uint32_t element_offset = 0;
		bool use_directional_soft_shadow = false;
		SceneShaderForwardClustered::ShaderSpecialization base_specialization = {};
		bool use_material_feedback = false;
		bool indirect_pass2_only = false;
		bool leave_out_unready = false;
		bool read_only_vertex_cache = false;
		PreparedList *prepared = nullptr;

		RenderListParameters(GeometryInstanceSurfaceDataCache **p_elements, RenderElementInfo *p_element_info, int p_element_count, bool p_reverse_cull, PassMode p_pass_mode, uint32_t p_color_pass_flags, bool p_no_gi, bool p_use_directional_soft_shadows, RID p_render_pass_uniform_set, bool p_force_wireframe = false, const Vector2 &p_uv_offset = Vector2(), float p_lod_distance_multiplier = 0.0, float p_screen_mesh_lod_threshold = 0.0, uint32_t p_view_count = 1, uint32_t p_element_offset = 0, SceneShaderForwardClustered::ShaderSpecialization p_base_specialization = {}, bool p_use_material_feedback = false) {
			elements = p_elements;
			element_info = p_element_info;
			element_count = p_element_count;
			reverse_cull = p_reverse_cull;
			pass_mode = p_pass_mode;
			color_pass_flags = p_color_pass_flags;
			no_gi = p_no_gi;
			view_count = p_view_count;
			render_pass_uniform_set = p_render_pass_uniform_set;
			force_wireframe = p_force_wireframe;
			uv_offset = p_uv_offset;
			lod_distance_multiplier = p_lod_distance_multiplier;
			screen_mesh_lod_threshold = p_screen_mesh_lod_threshold;
			element_offset = p_element_offset;
			use_directional_soft_shadow = p_use_directional_soft_shadows;
			base_specialization = p_base_specialization;
			use_material_feedback = p_use_material_feedback;
		}
	};

	struct LightmapData {
		float normal_xform_and_specular_intensity[12];
		float texture_size[2];
		float exposure_normalization;
		uint32_t flags;
	};

	struct LightmapCaptureData {
		float sh[9 * 4];
	};

	// When changing any of these enums, remember to change the corresponding enums in the shader files as well.
	enum {
		INSTANCE_DATA_FLAG_FADE_BLENDED = 1 << 1,
		INSTANCE_DATA_FLAG_MULTIMESH_INDIRECT = 1 << 2,
		INSTANCE_DATA_FLAGS_DYNAMIC = 1 << 3,
		INSTANCE_DATA_FLAGS_NON_UNIFORM_SCALE = 1 << 4,
		INSTANCE_DATA_FLAG_USE_GI_BUFFERS = 1 << 5,
		INSTANCE_DATA_FLAG_USE_SDFGI = 1 << 6,
		INSTANCE_DATA_FLAG_USE_LIGHTMAP_CAPTURE = 1 << 7,
		INSTANCE_DATA_FLAG_USE_LIGHTMAP = 1 << 8,
		INSTANCE_DATA_FLAG_USE_SH_LIGHTMAP = 1 << 9,
		INSTANCE_DATA_FLAG_USE_VOXEL_GI = 1 << 10,
		INSTANCE_DATA_FLAG_PARTICLES = 1 << 11,
		INSTANCE_DATA_FLAG_MULTIMESH = 1 << 12,
		INSTANCE_DATA_FLAG_MULTIMESH_FORMAT_2D = 1 << 13,
		INSTANCE_DATA_FLAG_MULTIMESH_HAS_COLOR = 1 << 14,
		INSTANCE_DATA_FLAG_MULTIMESH_HAS_CUSTOM_DATA = 1 << 15,
		INSTANCE_DATA_FLAGS_PARTICLE_TRAIL_SHIFT = 16,
		INSTANCE_DATA_FLAGS_PARTICLE_TRAIL_MASK = 0xFF,
		INSTANCE_DATA_FLAGS_FADE_SHIFT = 24,
		INSTANCE_DATA_FLAGS_FADE_MASK = 0xFFUL << INSTANCE_DATA_FLAGS_FADE_SHIFT
	};

	// When changing any of these enums, remember to change the corresponding enums in the shader files as well.
	enum {
		SCREEN_SPACE_EFFECTS_FLAGS_USE_SSAO = (1 << 0),
		SCREEN_SPACE_EFFECTS_FLAGS_USE_SSIL = (1 << 1),
		SCREEN_SPACE_EFFECTS_FLAGS_USE_SSR = (1 << 2),
		SCREEN_SPACE_EFFECTS_FLAGS_RESOLVE_SSR = (1 << 3),
		SCREEN_SPACE_EFFECTS_FLAGS_USE_SSCS = (1 << 4),
		SCREEN_SPACE_EFFECTS_FLAGS_USE_BENT_NORMALS = (1 << 5),
		SCREEN_SPACE_EFFECTS_FLAGS_STOCHASTIC_SSR = (1 << 6),
		SCREEN_SPACE_EFFECTS_FLAGS_LIGHTING_SOURCES = (1 << 7),
		SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_SKY = (1 << 8),
		SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_GI_FILL = (1 << 9),
		SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_PROBES = (1 << 10),
		SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_SSR = (1 << 11),
		SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_SPECULAR_OCCLUSION = (1 << 12),
		SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_SHIFT = 8,
		SCREEN_SPACE_EFFECTS_FLAGS_UNIFIED_LOOKUP = (1 << 13),
		SCREEN_SPACE_EFFECTS_FLAGS_HORIZON_GEOMETRIC = (1 << 14),
		SCREEN_SPACE_EFFECTS_FLAGS_COAT_MATCH = (1 << 15),
		SCREEN_SPACE_EFFECTS_FLAGS_BLEND_FILL_SKIP = (1 << 16),
		SCREEN_SPACE_EFFECTS_FLAGS_TRANSPARENT_PASS = (1 << 17),
		SCREEN_SPACE_EFFECTS_FLAGS_TRANSPARENT_SSR = (1 << 18),
		SCREEN_SPACE_EFFECTS_FLAGS_HAS_OMNI_LIGHTS = (1 << 19),
		SCREEN_SPACE_EFFECTS_FLAGS_HAS_SPOT_LIGHTS = (1 << 20),
		SCREEN_SPACE_EFFECTS_FLAGS_HAS_DECALS = (1 << 21),
		SCREEN_SPACE_EFFECTS_FLAGS_HAS_REFLECTION_PROBES = (1 << 22),
	};

	struct SceneState {
		// This struct is loaded into Set 1 - Binding 1, populated at start of rendering a frame, must match with shader code
		enum ShadingFlags {
			SHADING_FLAGS_SKIP_UNLIT_SURFACES = 1 << 0,
			SHADING_FLAGS_NO_WATER_FOG_MASK = 1 << 1,
			SHADING_FLAGS_BLEND_ONLY_EXISTING_SPLITS = 1 << 2,
			SHADING_FLAGS_CLEAR_ALPHA_SHIFT = 16,
		};

		struct UBO {
			uint32_t cluster_shift;
			uint32_t cluster_width;
			uint32_t cluster_type_size;
			uint32_t max_cluster_element_count_div_32;
			uint32_t ss_effects_flags;
			float ssao_light_affect;
			float ssao_ao_affect;
			float ss_exposure;
			float sdf_to_bounds[16];
			int32_t sdf_offset[3];
			uint32_t shading_flags;
			int32_t sdf_size[3];
			uint32_t gi_upscale_for_msaa;
			uint32_t volumetric_fog_enabled;
			float volumetric_fog_inv_length;
			float volumetric_fog_detail_spread;
			uint32_t aerial_perspective_enabled;

			float aerial_perspective_inv_distance;
			float aerial_perspective_exposure;
			float display_exposure;
			float aerial_perspective_slices;
		};

		struct PushConstantUbershader {
			SceneShaderForwardClustered::ShaderSpecialization specialization;
			SceneShaderForwardClustered::UbershaderConstants constants;
		};

		struct PushConstant {
			uint32_t base_index; //
			uint32_t uv_offset; //packed
			uint32_t multimesh_motion_vectors_current_offset;
			uint32_t multimesh_motion_vectors_previous_offset;
			PushConstantUbershader ubershader;
		};

		struct InstanceData {
			float transform[12];
			float compressed_aabb_position[4];
			float compressed_aabb_size[3];
			uint32_t material_feedback_index;
			float uv_scale[4];
			uint32_t flags;
			uint32_t instance_uniforms_ofs; //base offset in global buffer for instance variables
			uint32_t gi_offset; //GI information when using lightmapping (VCT or lightmap index)
			uint32_t layer_mask;
			float prev_transform[12];
			float lightmap_uv_scale[4];
#ifdef REAL_T_IS_DOUBLE
			float model_precision[4];
			float prev_model_precision[4];
#endif

			// These setters allow us to copy the data over with operation when using floats.
			inline void set_lightmap_uv_scale(const Rect2 &p_rect) {
#ifdef REAL_T_IS_DOUBLE
				lightmap_uv_scale[0] = p_rect.position.x;
				lightmap_uv_scale[1] = p_rect.position.y;
				lightmap_uv_scale[2] = p_rect.size.x;
				lightmap_uv_scale[3] = p_rect.size.y;
#else
				Rect2 *rect = reinterpret_cast<Rect2 *>(lightmap_uv_scale);
				*rect = p_rect;
#endif
			}

			inline void set_compressed_aabb(const AABB &p_aabb) {
#ifdef REAL_T_IS_DOUBLE
				compressed_aabb_position[0] = p_aabb.position.x;
				compressed_aabb_position[1] = p_aabb.position.y;
				compressed_aabb_position[2] = p_aabb.position.z;

				compressed_aabb_size[0] = p_aabb.size.x;
				compressed_aabb_size[1] = p_aabb.size.y;
				compressed_aabb_size[2] = p_aabb.size.z;
#else
				Vector3 *compressed_aabb_position_vec3 = reinterpret_cast<Vector3 *>(compressed_aabb_position);
				Vector3 *compressed_aabb_size_vec3 = reinterpret_cast<Vector3 *>(compressed_aabb_size);
				*compressed_aabb_position_vec3 = p_aabb.position;
				*compressed_aabb_size_vec3 = p_aabb.size;
#endif
			}

			inline void set_uv_scale(const Vector4 &p_uv_scale) {
#ifdef REAL_T_IS_DOUBLE
				uv_scale[0] = p_uv_scale.x;
				uv_scale[1] = p_uv_scale.y;
				uv_scale[2] = p_uv_scale.z;
				uv_scale[3] = p_uv_scale.w;
#else
				Vector4 *uv_scale_vec4 = reinterpret_cast<Vector4 *>(uv_scale);
				*uv_scale_vec4 = p_uv_scale;
#endif
			}
		};

		static_assert(std::is_trivially_destructible_v<InstanceData>);
		static_assert(std::is_trivially_constructible_v<InstanceData>);

		UBO ubo;

		LocalVector<RID> uniform_buffers;
		LocalVector<RID> implementation_uniform_buffers;
		uint32_t used_uniform_buffer_count = 0;

		LightmapData lightmaps[MAX_LIGHTMAPS];
		RID lightmap_ids[MAX_LIGHTMAPS];
		bool lightmap_has_sh[MAX_LIGHTMAPS];
		bool lightmap_has_specular[MAX_LIGHTMAPS];
		uint32_t lightmaps_used = 0;
		uint32_t max_lightmaps;
		RID lightmap_buffer;

		MultiUmaBuffer<1u> instance_buffer[RENDER_LIST_MAX] = { MultiUmaBuffer<1u>("RENDER_LIST_OPAQUE"), MultiUmaBuffer<1u>("RENDER_LIST_MOTION"), MultiUmaBuffer<1u>("RENDER_LIST_FADE"), MultiUmaBuffer<1u>("RENDER_LIST_ALPHA"), MultiUmaBuffer<1u>("RENDER_LIST_SECONDARY") };
		InstanceData *curr_gpu_ptr[RENDER_LIST_MAX] = {};
		LocalVector<InstanceData> kept_instance_data;
		LocalVector<InstanceData> secondary_instance_mirror;

		LightmapCaptureData *lightmap_captures = nullptr;
		uint32_t max_lightmap_captures;
		RID lightmap_capture_buffer;

		RID voxelgi_ids[MAX_VOXEL_GI_INSTANCESS];
		uint32_t voxelgis_used = 0;

		bool used_screen_texture = false;
		bool used_normal_texture = false;
		bool used_depth_texture = false;
		bool used_back_depth_texture = false;
		bool transparent_ssr = false;
		bool used_sss = false;
		bool used_sss_radius = false;
		uint32_t skin_from = UINT32_MAX;
		uint32_t motion_skin_from = UINT32_MAX;
		bool opaque_list_restored = false;
		bool used_lightmap = false;
		bool used_opaque_stencil = false;
		bool motion_from_depth = false;

		struct ShadowPass {
			uint32_t element_from;
			uint32_t element_count;
			PassMode pass_mode;

			RID rp_uniform_set;
			float lod_distance_multiplier;
			float screen_mesh_lod_threshold;

			RID framebuffer;
			RID copy_from_tex;
			RID copy_to_tex;
			Rect2i rect;
			Rect2i viewport;
			uint64_t copy_tiles;
			bool copy_together;
			KeptShadowTiles kept_tiles;
			bool copies_one_zone;
			bool clear_depth;
			bool flip_cull;

			uint32_t uniform_buffer_index;
			int32_t visbuf_round = -1;
		};

		LocalVector<ShadowPass> shadow_passes;
		ShadowStaticCacheOverride shadow_cache_override;

		static bool fits_instance_buffers();
		bool upload_kept_instance_data(RenderListType p_render_list, uint32_t p_element_count);
		void grow_instance_buffer(RenderListType p_render_list, uint32_t p_req_element_count, bool p_append);
	} scene_state;

	static RenderForwardClustered *singleton;

	bool dithered_instance_fade = false;
	bool blends_fades = false;

	uint32_t _setup_environment(const RenderDataRD *p_render_data, bool p_no_fog, const Size2i &p_screen_size, const Size2 &p_viewport_size, const Color &p_default_bg_color, bool p_opaque_render_buffers = false, bool p_apply_alpha_multiplier = false, bool p_pancake_shadows = false);
	void _setup_voxelgis(const PagedArray<RID> &p_voxelgis);
	void _setup_lightmaps(const RenderDataRD *p_render_data, const PagedArray<RID> &p_lightmaps, const Transform3D &p_cam_transform);

	struct RenderElementInfo {
		enum { MAX_REPEATS = (1 << 20) - 1 };
		union {
			struct {
				uint32_t lod_index : 8;
				uint32_t uses_softshadow : 1;
				uint32_t uses_projector : 1;
				uint32_t uses_forward_gi : 1;
				uint32_t uses_lightmap : 1;

				// This value is not part of the sort key as there are no more available bits.
				uint32_t uses_lightmap_specular : 1;
				uint32_t uses_dithered_fade : 1;
			};
			uint32_t value;
		};
		uint32_t repeat;
	};

	static_assert(std::is_trivially_destructible_v<RenderElementInfo>);
	static_assert(std::is_trivially_constructible_v<RenderElementInfo>);

	template <PassMode p_pass_mode, uint32_t p_color_pass_flags = 0>
	_FORCE_INLINE_ void _render_list_template(RenderingDevice::DrawListID p_draw_list, RenderingDevice::FramebufferFormatID p_framebuffer_Format, RenderListParameters *p_params, uint32_t p_from_element, uint32_t p_to_element);
	void _render_list(RenderingDevice::DrawListID p_draw_list, RenderingDevice::FramebufferFormatID p_framebuffer_Format, RenderListParameters *p_params, uint32_t p_from_element, uint32_t p_to_element);
	void _render_list_with_draw_list(RenderListParameters *p_params, RID p_framebuffer, BitField<RD::DrawFlags> p_draw_flags = RD::DRAW_DEFAULT_ALL, const Vector<Color> &p_clear_color_values = Vector<Color>(), float p_clear_depth_value = 0.0, uint32_t p_clear_stencil_value = 0, const Rect2 &p_region = Rect2(), const Rect2i &p_viewport = Rect2i());

	bool _fill_instance_data(RenderListType p_render_list, int *p_render_info = nullptr, uint32_t p_offset = 0, int32_t p_max_elements = -1, bool p_update_buffer = true, bool p_shadow_merge = false);
	struct InstanceSurfaceBounds {
		const void *surface = nullptr;
		AABB aabb = AABB(Vector3(0.0, 0.0, 0.0), Vector3(1.0, 1.0, 1.0));
		Vector4 uv_scale;
	};
	struct InstanceWriteJob {
		GeometryInstanceSurfaceDataCache *const *surfaces = nullptr;
		SceneState::InstanceData *destination = nullptr;
		uint32_t count = 0;
		bool read_ahead = false;
		LocalVector<uint32_t> feedback_indices;
	};
	InstanceWriteJob instance_write_job;

	struct PreparedList {
		static constexpr uint32_t CHUNK_ELEMENTS = 128;
		static constexpr uint32_t MAX_CHUNKS = 128;
		static constexpr uint32_t PUSH_SIZE = sizeof(RD::FastDrawItem::push_data);
		enum ChunkState : uint32_t {
			CHUNK_FREE,
			CHUNK_WORKER,
			CHUNK_READY,
			CHUNK_TAKEN,
		};
		struct Chunk {
			std::atomic<uint32_t> state = { CHUNK_FREE };
			uint32_t from = 0;
			uint32_t to = 0;
			uint32_t count = 0;
			uint32_t slow_count = 0;
			bool uses_time = false;
			uint8_t slow[CHUNK_ELEMENTS] = {};
			RD::FastDrawEncoding encoding;
		};
		struct Params {
			PassMode pass_mode = PASS_MODE_MAX;
			uint32_t color_pass_flags = 0;
			uint32_t view_count = 0;
			RD::FramebufferFormatID framebuffer_format = 0;
			uint32_t element_offset = 0;
			SceneShaderForwardClustered::ShaderSpecialization base_specialization = {};
			bool reverse_cull = false;
			bool force_wireframe = false;
			bool use_directional_soft_shadow = false;
			bool use_material_feedback = false;

			bool operator==(const Params &p_other) const {
				return pass_mode == p_other.pass_mode && color_pass_flags == p_other.color_pass_flags && view_count == p_other.view_count && framebuffer_format == p_other.framebuffer_format && element_offset == p_other.element_offset &&
						base_specialization.packed_0 == p_other.base_specialization.packed_0 && base_specialization.packed_1 == p_other.base_specialization.packed_1 && base_specialization.packed_2 == p_other.base_specialization.packed_2 &&
						reverse_cull == p_other.reverse_cull && force_wireframe == p_other.force_wireframe && use_directional_soft_shadow == p_other.use_directional_soft_shadow && use_material_feedback == p_other.use_material_feedback;
			}
		};
		struct PipelineRef {
			uint64_t shader_generation = 0;
			uint32_t hash = 0;

			bool operator==(const PipelineRef &p_other) const {
				return shader_generation == p_other.shader_generation && hash == p_other.hash;
			}
		};
		struct PipelineRefHasher {
			static uint32_t hash(const PipelineRef &p_ref) {
				return hash_fmix32(hash_murmur3_one_64(p_ref.shader_generation, p_ref.hash));
			}
		};
		struct Learned {
			PipelineRef ref;
			RID pipeline;
		};

		GeometryInstanceSurfaceDataCache *const *elements = nullptr;
		const RenderElementInfo *element_info = nullptr;
		uint32_t element_count = 0;
		uint32_t chunk_count = 0;
		uint32_t indirect_generation = 0;
		uint64_t frame_number = 0;
		bool multimesh_motion_vectors = false;
		bool emulate_point_size = false;
		bool encode = false;
		bool encode_without_materials = false;
		std::atomic<bool> cancelled = { false };
		Params params;
		Params last_params;
		Chunk chunks[MAX_CHUNKS];
		LocalVector<RD::FastDrawItem> items;
		HashMap<PipelineRef, RID, PipelineRefHasher> pipelines;
		LocalVector<Learned> learned;
		uint64_t specialization_changes = 0;
		uint64_t instance_count_changes = 0;
		uint64_t multimesh_offset_changes = 0;

		void learn(uint64_t p_shader_generation, uint32_t p_hash, RID p_pipeline) {
			learned.push_back({ { p_shader_generation, p_hash }, p_pipeline });
		}
	};
	enum PreparedPass {
		PREPARED_PASS_DEPTH,
		PREPARED_PASS_COLOR,
		PREPARED_PASS_ALPHA,
		PREPARED_PASS_MAX,
	};
	PreparedList prepared_lists[PREPARED_PASS_MAX];
	static constexpr uint32_t MAX_PREPARED_TASKS = 4;
	WorkerThreadPool::TaskID prepared_tasks[MAX_PREPARED_TASKS] = {};
	uint32_t prepared_task_count = 0;
	std::atomic<uint32_t> prepared_list_active_workers = { 0 };
	uint64_t instance_count_changes = 0;
	void _start_prepared_lists();
	void _move_skin_to_end(bool p_move_in_motion_list, bool p_only_mark = false);
	void _finish_prepared_lists(bool p_cancel);
	static void _run_prepared_lists(void *p_self);
	static void _prepare_chunk(PreparedList &p_list, uint32_t p_chunk);
	static bool _prepare_element(const PreparedList &p_list, uint32_t p_element, RendererForwardClusteredFastPath::PipelineLookupCache<SceneShaderForwardClustered::ShaderData, SceneShaderForwardClustered::ShaderSpecialization, RSE::PrimitiveType, RD::PolygonCullMode, RD::VertexFormatID> &r_last, SceneShaderForwardClustered::ShaderData *&r_last_shader, RID &r_last_pipeline, bool &r_uses_time, RD::FastDrawItem &r_item);
	bool _render_prepared_list(RD::DrawListID p_draw_list, RD::FramebufferFormatID p_framebuffer_format, RenderListParameters *p_params);
	static void _store_instance_data(const GeometryInstanceSurfaceDataCache *p_surface, uint32_t p_feedback_index, InstanceSurfaceBounds &r_bounds, SceneState::InstanceData &r_data);
	static void _run_instance_write_job(void *p_job);
	static void _read_ahead_instance(GeometryInstanceSurfaceDataCache *const *p_surfaces, uint32_t p_index, uint32_t p_count, bool p_whole);
	void _fill_render_list(RenderListType p_render_list, const RenderDataRD *p_render_data, PassMode p_pass_mode, bool p_using_sdfgi = false, bool p_using_opaque_gi = false, bool p_using_motion_pass = false, bool p_append = false, ShadowFade p_shadow_fade = SHADOW_FADE_NONE);

	HashMap<Size2i, RID> sdfgi_framebuffer_size_cache;

	struct GeometryInstanceData;
	class GeometryInstanceForwardClustered;

	struct ClusterRow {
		uint32_t row = UINT32_MAX;
		uint32_t transform_version = 0;
		uint32_t flags = 0;
		uint32_t gi_offset = 0;
		uint32_t layer_mask = 0;
		uint32_t uniforms_offset = 0;
		uint32_t feedback_index = 0;
	};

	struct GeometryInstanceLightmapSH {
		Color sh[9];
	};

	// Cached data for drawing surfaces
	struct GeometryInstanceSurfaceDataCache {
		enum {
			FLAG_PASS_DEPTH = 1,
			FLAG_PASS_OPAQUE = 2,
			FLAG_PASS_ALPHA = 4,
			FLAG_PASS_SHADOW = 8,
			FLAG_USES_SHARED_SHADOW_MATERIAL = 128,
			FLAG_USES_SUBSURFACE_SCATTERING = 2048,
			FLAG_USES_SCREEN_TEXTURE = 4096,
			FLAG_USES_DEPTH_TEXTURE = 8192,
			FLAG_USES_NORMAL_TEXTURE = 16384,
			FLAG_USES_DOUBLE_SIDED_SHADOWS = 32768,
			FLAG_USES_PARTICLE_TRAILS = 65536,
			FLAG_USES_MOTION_VECTOR = 131072,
			FLAG_USES_STENCIL = 262144,
			FLAG_USES_BACK_DEPTH_TEXTURE = 524288,
			FLAG_USES_SSS_RADIUS = 1048576,
			FLAG_USES_TEMPORAL_REACTIVE = 2097152,
		};

		union {
			struct {
				uint64_t sort_key1;
				uint64_t sort_key2;
			};
			struct {
				// Needs to be grouped together to be used in RenderElementInfo, as the value is masked directly.
				uint64_t lod_index : 8;
				uint64_t uses_softshadow : 1;
				uint64_t uses_projector : 1;
				uint64_t uses_forward_gi : 1;
				uint64_t uses_lightmap : 1;
				// "uses_lightmap_specular" is excluded as there are no more available bits.

				// Sorted based on optimal order for respecting priority and reducing the amount of rebinding of shaders, materials,
				// and geometry. This current order was found to be the most optimal in large projects. If you wish to measure
				// differences, refer to RenderingDeviceGraph and the methods available to print statistics for draw lists.
				uint64_t depth_layer : 4;
				uint64_t surface_index : 8;
				uint64_t geometry_id : 32;
				uint64_t material_id_hi : 8;

				uint64_t material_id_lo : 24;
				uint64_t shader_id : 32;
				uint64_t priority : 8;
			};
		} sort;

		RSE::PrimitiveType primitive = RSE::PRIMITIVE_MAX;
		uint32_t flags = 0;
		uint32_t surface_index = 0;
		bool uses_lightmap_specular = false;
		bool drawn_in_passes = false;
		bool motion_pipelines_ready = false;
		bool in_cluster_list = false;
		bool drawn_with_skin = false;
		bool ready_with_skin = false;
		uint8_t edge_fade = 255;
		float edge_size = 0.0f;
		uint32_t kept_bin = UINT32_MAX;
		uint8_t surface_format_hash = 0;
		uint32_t color_pass_inclusion_mask = 0;
		uint32_t sorted_position = UINT32_MAX;
		uint64_t color_left_out_frame = 0;

		struct FastVertexCache {
			const void *surface = nullptr;
			uint64_t input_mask = UINT64_MAX;
			RID vertex_array_rd;
			RD::VertexFormatID vertex_format = -1;
			uint8_t flags = 0;
		};
		mutable FastVertexCache fast_va[3];

		RID index_array_lod0;
		RID index_array_shadow_lod0;
		mutable std::atomic<uint32_t> indirect_gen = { 0 };
		mutable uint8_t indirect_flags = 0;

		void *surface = nullptr;
		RID material_uniform_set;
		SceneShaderForwardClustered::ShaderData *shader = nullptr;
		SceneShaderForwardClustered::MaterialData *material = nullptr;

		void *surface_shadow = nullptr;
		RID material_uniform_set_shadow;
		SceneShaderForwardClustered::ShaderData *shader_shadow = nullptr;

		GeometryInstanceSurfaceDataCache *next = nullptr;
		GeometryInstanceForwardClustered *owner = nullptr;
		ClusterRow cluster_row;
		SelfList<GeometryInstanceSurfaceDataCache> compilation_dirty_element;
		uint32_t pipelines_retry_turn = 0;
		SelfList<GeometryInstanceSurfaceDataCache> compilation_all_element;

		GeometryInstanceSurfaceDataCache() :
				compilation_dirty_element(this), compilation_all_element(this) {}
	};

	class GeometryInstanceForwardClustered : public RenderGeometryInstanceBase {
	public:
		// lightmap
		RID lightmap_instance;
		Rect2 lightmap_uv_scale;
		uint32_t lightmap_slice_index;
		GeometryInstanceLightmapSH *lightmap_sh = nullptr;

		//used during rendering

		uint32_t gi_offset_cache = 0;
		bool dithered_fade_cache = false;
		bool store_transform_cache = true;
		RID transforms_uniform_set;
		uint32_t instance_count = 0;
		uint32_t trail_steps = 1;
		bool can_sdfgi = false;
		bool using_projectors = false;
		bool using_softshadows = false;

		//used during setup
		uint64_t prev_transform_change_frame = 0xFFFFFFFF;
		enum TransformStatus {
			NONE,
			MOVED,
			TELEPORTED,
		} transform_status = TransformStatus::MOVED;
		Transform3D prev_transform;
		RID voxel_gi_instances[MAX_VOXEL_GI_INSTANCESS_PER_INSTANCE];
		GeometryInstanceSurfaceDataCache *surface_caches = nullptr;
		SelfList<GeometryInstanceForwardClustered> dirty_list_element;
		RendererRD::VisbufPass::Placements visbuf_placements;
		RendererRD::VisbufPass::KeptBatches kept_batches;
		RID instance;
		uint32_t kept_index = UINT32_MAX;
		uint32_t kept_surfaces = 0;
		uint64_t kept_primitives = 0;
		bool skipped_in_cull = false;
		bool cluster_list_refused = false;
		uint32_t transform_version = 0;
		bool pipelines_ready = false;

		GeometryInstanceForwardClustered() :
				dirty_list_element(this) {}

		virtual void _mark_dirty() override;
		virtual void set_instance(RID p_instance) override { instance = p_instance; }
		virtual void leave_cluster_list() override;
		virtual bool are_pipelines_ready() override;

		virtual void set_transform(const Transform3D &p_transform, const AABB &p_aabb, const AABB &p_transformed_aabb) override;
		virtual void reset_motion_vectors() override;
		virtual void set_use_lightmap(RID p_lightmap_instance, const Rect2 &p_lightmap_uv_scale, int p_lightmap_slice_index) override;
		virtual void set_lightmap_capture(const Color *p_sh9) override;

		virtual void clear_light_instances() override {}
		virtual void pair_light_instance(const RID p_light_instance, RSE::LightType light_type, uint32_t placement_idx) override {}
		virtual void pair_reflection_probe_instances(const RID *p_reflection_probe_instances, uint32_t p_reflection_probe_instance_count) override {}
		virtual void pair_decal_instances(const RID *p_decal_instances, uint32_t p_decal_instance_count) override {}
		virtual void pair_voxel_gi_instances(const RID *p_voxel_gi_instances, uint32_t p_voxel_gi_instance_count) override;

		virtual void set_softshadow_projector_pairing(bool p_softshadow, bool p_projector) override;
		virtual void set_surface_materials(const Vector<RID> &p_materials) override;
		bool has_surface_materials(const Vector<RID> &p_materials) const;
		bool wants_sdfgi() const;
	};

	// These are not used in the Forward+ path, it has different light clustering tech.
	virtual uint32_t get_max_lights_total() override { return 0; }
	virtual uint32_t get_max_lights_per_mesh() override { return 0; }

	static void _geometry_instance_dependency_changed(Dependency::DependencyChangedNotification p_notification, DependencyTracker *p_tracker);
	static void _geometry_instance_dependency_deleted(const RID &p_dependency, DependencyTracker *p_tracker);

	SelfList<GeometryInstanceForwardClustered>::List geometry_instance_dirty_list;
	SelfList<GeometryInstanceSurfaceDataCache>::List geometry_surface_compilation_dirty_list;
	SelfList<GeometryInstanceSurfaceDataCache>::List geometry_surface_compilation_all_list;
	SelfList<GeometryInstanceSurfaceDataCache>::List geometry_surface_compilation_retry_list;
	uint64_t geometry_surface_retry_generation = 0;
	uint32_t geometry_surface_retry_turn = 0;
	uint64_t retry_budget_usec = 0;
	static constexpr uint64_t NEW_VARIANT_RETRY_BUDGET_USEC = 1000;
	static constexpr uint64_t MOTION_RETRY_BUDGET_USEC = 250;
	bool motion_pipelines_came_later = false;

	PagedAllocator<GeometryInstanceForwardClustered> geometry_instance_alloc;
	PagedAllocator<GeometryInstanceSurfaceDataCache> geometry_instance_surface_alloc;
	PagedAllocator<GeometryInstanceLightmapSH> geometry_instance_lightmap_sh;

	struct SurfacePipelineData {
		void *mesh_surface = nullptr;
		void *mesh_surface_shadow = nullptr;
		SceneShaderForwardClustered::ShaderData *shader = nullptr;
		SceneShaderForwardClustered::ShaderData *shader_shadow = nullptr;
		bool instanced = false;
		bool uses_opaque = false;
		bool uses_transparent = false;
		bool uses_depth = false;
		bool uses_back_depth = false;
		bool can_use_lightmap = false;
		bool uses_separate_specular = false;
	};

	struct GlobalPipelineData {
		union {
			uint32_t key;

			struct {
				uint32_t texture_samples : 3;
				uint32_t use_reflection_probes : 1;
				uint32_t use_separate_specular : 1;
				uint32_t use_motion_vectors : 1;
				uint32_t use_normal_and_roughness : 1;
				uint32_t use_lightmaps : 1;
				uint32_t use_voxelgi : 1;
				uint32_t use_sdfgi : 1;
				uint32_t use_multiview : 1;
				uint32_t use_16_bit_shadows : 1;
				uint32_t use_32_bit_shadows : 1;
				uint32_t use_shadow_cubemaps : 1;
				uint32_t use_shadow_dual_paraboloid : 1;
				uint32_t used_source_combos : 6;
				uint32_t use_sss_radius : 1;
				uint32_t use_pt_signals : 1;
				uint32_t use_color_without_motion : 1;
				uint32_t use_separate_specular_for_all : 1;
			};
		};
	};

	GlobalPipelineData global_pipeline_data_compiled = {};
	GlobalPipelineData global_pipeline_data_required = {};
	GlobalPipelineData global_pipeline_data_remembered = {};

	static constexpr uint64_t LONGEST_VARIANT_WAIT_MSEC = 30000;
	static constexpr uint64_t LONGEST_VARIANT_WAIT_STEP_MSEC = 1000;
	static constexpr uint64_t VARIANT_CHECK_INTERVAL_MSEC = 33;
	static bool _is_variant_wait_running(const RenderBufferDataForwardClustered::VariantWait &p_wait);
	bool _are_opaque_variants_ready(RenderBufferDataForwardClustered::VariantWait &r_wait, bool p_requested, const char *p_name);

	bool remember_pipeline_features = false;
	String pipeline_features_stored;
	uint64_t first_view_msec = 0;
	static constexpr uint64_t MSEC_BEFORE_FEATURES_ARE_FORGOTTEN = 600000;
	static constexpr const char *PIPELINE_FEATURES_FORMAT = "features-1";
	static uint32_t _get_rememberable_pipeline_features();
	GlobalPipelineData _get_wanted_pipeline_data() const;
	void _load_remembered_pipeline_features();
	void _store_pipeline_features(bool p_forget_unused);

	struct SurfacePipelineCacheKey {
		uint64_t global_key = 0;
		uint64_t shader_gen = 0;
		uint64_t specialization_changes = 0;
		uint64_t shadow_shader_gen = 0;
		uint64_t surface_format = 0;
		uint64_t shadow_surface_format = 0;
		uint32_t env_flags = 0;
		uint32_t surface_flags = 0;

		bool operator==(const SurfacePipelineCacheKey &p_other) const {
			return global_key == p_other.global_key &&
					shader_gen == p_other.shader_gen &&
					specialization_changes == p_other.specialization_changes &&
					shadow_shader_gen == p_other.shadow_shader_gen &&
					surface_format == p_other.surface_format &&
					shadow_surface_format == p_other.shadow_surface_format &&
					env_flags == p_other.env_flags &&
					surface_flags == p_other.surface_flags;
		}

		static uint32_t hash(const SurfacePipelineCacheKey &p_key) {
			uint32_t h = hash_murmur3_one_64(p_key.global_key);
			h = hash_murmur3_one_64(p_key.shader_gen, h);
			h = hash_murmur3_one_64(p_key.specialization_changes, h);
			h = hash_murmur3_one_64(p_key.shadow_shader_gen, h);
			h = hash_murmur3_one_64(p_key.surface_format, h);
			h = hash_murmur3_one_64(p_key.shadow_surface_format, h);
			h = hash_murmur3_one_32(p_key.env_flags, h);
			h = hash_murmur3_one_32(p_key.surface_flags, h);
			return hash_fmix32(h);
		}
	};

	BinaryMutex surface_pipeline_cache_mutex;
	HashSet<SurfacePipelineCacheKey, SurfacePipelineCacheKey> compiled_surface_pipeline_cache;
	HashMap<SurfacePipelineCacheKey, bool, SurfacePipelineCacheKey> pending_surface_pipeline_cache;
	bool motion_pipelines_come_later = false;
	uint64_t main_pass_motion_frame = 0;
	static constexpr uint64_t MAIN_PASS_MOTION_FRAMES = 60;
	bool _do_motion_pipelines_come_later() const;
	uint64_t next_pipelines_check_msec = 0;
	static constexpr uint64_t PIPELINES_CHECK_INTERVAL_MSEC = 200;

	typedef Pair<SceneShaderForwardClustered::ShaderData *, SceneShaderForwardClustered::ShaderData::PipelineKey> ShaderPipelinePair;

	void _update_global_pipeline_data_requirements_from_project();
	void _update_global_pipeline_data_requirements_from_light_storage();
	void _geometry_instance_add_surface_with_material(GeometryInstanceForwardClustered *ginstance, uint32_t p_surface, SceneShaderForwardClustered::MaterialData *p_material, uint32_t p_material_id, uint32_t p_shader_id, RID p_mesh);
	void _geometry_instance_add_surface_with_material_chain(GeometryInstanceForwardClustered *ginstance, uint32_t p_surface, SceneShaderForwardClustered::MaterialData *p_material, RID p_mat_src, RID p_mesh);
	void _geometry_instance_add_surface(GeometryInstanceForwardClustered *ginstance, uint32_t p_surface, RID p_material, RID p_mesh);
	void _geometry_instance_update(RenderGeometryInstance *p_geometry_instance);
	bool _mesh_compile_pipeline_for_surface(SceneShaderForwardClustered::ShaderData *p_shader, void *p_mesh_surface, bool p_ubershader, bool p_instanced_surface, RSE::PipelineSource p_source, SceneShaderForwardClustered::ShaderData::PipelineKey &r_pipeline_key, Vector<ShaderPipelinePair> *r_pipeline_pairs = nullptr, bool p_high_priority = true);
	bool _mesh_compile_pipelines_for_surface(const SurfacePipelineData &p_surface, const GlobalPipelineData &p_global, RSE::PipelineSource p_source, Vector<ShaderPipelinePair> *r_pipeline_pairs = nullptr, bool *r_motion_ready = nullptr);
	bool _mesh_generate_all_pipelines_for_surface_cache(GeometryInstanceSurfaceDataCache *p_surface_cache, const GlobalPipelineData &p_global, bool *r_motion_ready = nullptr);
	bool _update_surface_pipelines(GeometryInstanceSurfaceDataCache *p_surface_cache, const GlobalPipelineData &p_global);
	void _update_dirty_geometry_instances();
	void _update_dirty_geometry_pipelines();
	void _update_or_retry_surface_pipelines(GeometryInstanceSurfaceDataCache *p_surface_cache, const GlobalPipelineData &p_global);
	bool _is_pipeline_retry_waiting() const;

	struct MeshPipelineRequest {
		RID mesh;
		RID material;
	};
	static constexpr uint32_t MAX_MATERIAL_PASSES = 16;
	Mutex mesh_pipeline_requests_mutex;
	LocalVector<MeshPipelineRequest> mesh_pipeline_requests;
	bool _start_mesh_surface_pipelines(RID p_mesh, uint32_t p_surface, RID p_material);
	bool _start_mesh_pipelines(RID p_mesh, RID p_material);
	void _retry_mesh_pipeline_requests();

	// Global data about the scene that can be used to pre-allocate resources without relying on culling.
	struct GlobalSurfaceData {
		bool screen_texture_used = false;
		bool normal_texture_used = false;
		bool depth_texture_used = false;
		bool sss_used = false;
	} global_surface_data;

	/* Render List */

	struct RenderList {
		LocalVector<GeometryInstanceSurfaceDataCache *> elements;
		LocalVector<RenderElementInfo> element_info;
		LocalVector<RendererForwardClusteredFastPath::FlatSortEntry<GeometryInstanceSurfaceDataCache>> sort_scratch;
		LocalVector<RendererForwardClusteredFastPath::FlatShadowEntry<GeometryInstanceSurfaceDataCache>> shadow_sort_scratch;

		void clear() {
			elements.clear();
			element_info.clear();
		}

		void sort_by_key(bool p_depth_last = false) {
			RendererForwardClusteredFastPath::sort_by_key_flat(elements.ptr(), elements.size(), sort_scratch, p_depth_last);
		}

		RendererForwardClusteredFastPath::LastOrder last_order;

		void sort_by_key_from_last_order(bool p_depth_last);

		void sort_by_key_range(uint32_t p_from, uint32_t p_size) {
			RendererForwardClusteredFastPath::sort_by_key_flat(elements.ptr() + p_from, p_size, sort_scratch);
		}

		void sort_by_shadow_key_range(uint32_t p_from, uint32_t p_size) {
			constexpr uint32_t BASE_FLAGS_MASK = INSTANCE_DATA_FLAG_MULTIMESH | INSTANCE_DATA_FLAG_MULTIMESH_FORMAT_2D | INSTANCE_DATA_FLAG_MULTIMESH_HAS_COLOR | INSTANCE_DATA_FLAG_MULTIMESH_HAS_CUSTOM_DATA | INSTANCE_DATA_FLAG_PARTICLES | INSTANCE_DATA_FLAG_MULTIMESH_INDIRECT;
			RendererForwardClusteredFastPath::sort_by_shadow_key_flat<GeometryInstanceSurfaceDataCache, GeometryInstanceSurfaceDataCache::FLAG_USES_DOUBLE_SIDED_SHADOWS, BASE_FLAGS_MASK>(elements.ptr() + p_from, p_size, shadow_sort_scratch);
		}

		struct SortByDepth {
			_FORCE_INLINE_ bool operator()(const GeometryInstanceSurfaceDataCache *A, const GeometryInstanceSurfaceDataCache *B) const {
				return (A->owner->depth < B->owner->depth);
			}
		};

		void sort_by_depth() { //used for shadows

			SortArray<GeometryInstanceSurfaceDataCache *, SortByDepth> sorter;
			sorter.sort(elements.ptr(), elements.size());
		}

		void sort_by_reverse_depth_and_priority() { //used for alpha

			SortArray<GeometryInstanceSurfaceDataCache *, SortByReverseDepthAndPriority<GeometryInstanceSurfaceDataCache>> sorter;
			sorter.sort(elements.ptr(), elements.size());
		}

		_FORCE_INLINE_ void add_element(GeometryInstanceSurfaceDataCache *p_element) {
			elements.push_back(p_element);
		}
	};

	RenderList render_list[RENDER_LIST_MAX];

	struct FillPart {
		enum {
			USES_LIGHTMAP = 1 << 0,
			USES_SSS = 1 << 1,
			USES_SSS_RADIUS = 1 << 2,
			USES_SCREEN_TEXTURE = 1 << 3,
			USES_NORMAL_TEXTURE = 1 << 4,
			USES_DEPTH_TEXTURE = 1 << 5,
			USES_BACK_DEPTH_TEXTURE = 1 << 6,
			USES_OPAQUE_STENCIL = 1 << 7,
		};
		struct Turn {
			GeometryInstanceForwardClustered *instance = nullptr;
			uint32_t surfaces_before[RENDER_LIST_MAX] = {};
		};
		LocalVector<GeometryInstanceSurfaceDataCache *> surfaces[RENDER_LIST_MAX];
		LocalVector<Turn> turns;
		uint32_t used = 0;
		uint64_t primitives = 0;

		void clear();
		void wait_for_turn(GeometryInstanceForwardClustered *p_instance);
		void move_to(RenderList *p_lists, uint32_t *r_taken, const uint32_t *p_until) const;
	};
	static constexpr uint32_t MAX_FILL_PARTS = 16;
	static constexpr uint32_t MIN_INSTANCES_PER_FILL_PART = 96;
	FillPart fill_parts[MAX_FILL_PARTS];
	static uint32_t _get_fill_part_count(uint32_t p_instances);
	bool _can_try_clusters(const GeometryInstanceSurfaceDataCache *p_surf) const;

	virtual void _update_shader_quality_settings() override;

	/* Effects */

	RendererRD::TAA *taa = nullptr;
	RendererRD::FSR2Effect *fsr2_effect = nullptr;
	RendererRD::SSEffects *ss_effects = nullptr;
#ifdef MODULE_GARDENCORE_ENABLED
	RendererRD::DirectShadows *direct_shadows = nullptr;
#endif
	RID direct_shadow_slots;
	RID direct_shadow_factors;
	RID direct_resampled;
	RID direct_emitter_samples;

#ifdef METAL_MFXTEMPORAL_ENABLED
	RendererRD::MFXTemporalEffect *mfx_temporal_effect = nullptr;
#endif
	RendererRD::MotionVectorsStore *motion_vectors_store = nullptr;

	/* Cluster builder */

	ClusterBuilderSharedDataRD cluster_builder_shared;
	ClusterBuilderRD *current_cluster_builder = nullptr;

	/* SDFGI */
	void _update_sdfgi(RenderDataRD *p_render_data);

	/* Volumetric fog */
	RID shadow_sampler;

	void _update_volumetric_fog(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_environment, RID p_camera_attributes, const Projection &p_cam_projection, const Transform3D &p_cam_transform, const Transform3D &p_prev_cam_inv_transform, RID p_shadow_atlas, int p_directional_light_count, bool p_use_directional_shadows, int p_positional_light_count, int p_voxel_gi_count, const PagedArray<RID> &p_fog_volumes);

	/* Render shadows */

	void _render_shadow_pass(RID p_light, RID p_shadow_atlas, int p_pass, const PagedArray<RenderGeometryInstance *> &p_instances, float p_lod_distance_multiplier = 0, float p_screen_mesh_lod_threshold = 0.0, bool p_open_pass = true, bool p_close_pass = true, bool p_clear_region = true, RenderingServerTypes::RenderInfo *p_render_info = nullptr, const Size2i &p_viewport_size = Size2i(1, 1), const Transform3D &p_main_cam_transform = Transform3D(), float p_range_scale = 1.0f);
	void _render_shadow_begin();
	void _limit_shadow_pass_to_tiles(SceneState::ShadowPass &r_shadow_pass) const;
	uint64_t _get_shadow_caster_tiles(const PagedArray<RenderGeometryInstance *> &p_casters, const Projection &p_camera, const Transform3D &p_to_light) const;
	void _update_live_shadow_tiles(const RenderShadowData &p_shadow, bool p_adopted);
	bool _live_shadow_zone_rests(const RenderShadowData &p_shadow) const;
	void _draw_shadow_pass(SceneState::ShadowPass &r_shadow_pass);
	void _render_shadow_append(RID p_framebuffer, const PagedArray<RenderGeometryInstance *> &p_instances, const Projection &p_projection, const Transform3D &p_transform, float p_zfar, float p_bias, float p_normal_bias, bool p_reverse_cull_face, bool p_use_dp, bool p_use_dp_flip, bool p_use_pancake, float p_lod_distance_multiplier = 0.0, float p_screen_mesh_lod_threshold = 0.0, const Rect2i &p_rect = Rect2i(), bool p_flip_y = false, bool p_clear_region = true, bool p_begin = true, bool p_end = true, RenderingServerTypes::RenderInfo *p_render_info = nullptr, const Size2i &p_viewport_size = Size2i(1, 1), const Transform3D &p_main_cam_transform = Transform3D(), ShadowFade p_shadow_fade = SHADOW_FADE_NONE, float p_range_scale = 1.0f);
	void _render_shadow_process();
	void _render_shadow_end();

	/* Render Scene */
	int _ssao_backend(const Projection &p_projection) const;
	bool _ssao_needs_normals(const Projection &p_projection) const;
	RID _get_aerial_perspective_texture(RID p_environment) const;
	void _process_ssao(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_environment, const RID *p_normal_buffers, const Projection *p_projections, float p_taa_frame_count);
	float _get_screen_space_exposure(const RenderDataRD *p_render_data, RID &r_exposure_texture);
	float _get_display_exposure(const RenderDataRD *p_render_data, RID &r_luminance_texture);
	void _process_ssil(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_environment, const RID *p_normal_buffers, const Projection *p_projections, const Transform3D &p_transform, float p_exposure, RID p_exposure_texture);
	void _process_ssr(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_environment, const RID *p_normal_slices, const Projection *p_projections, const Vector3 *p_eye_offsets, const Transform3D &p_transform, float p_exposure, RID p_exposure_texture, bool p_use_gi);
	void _process_ssgi(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_environment, const RID *p_normal_slices, const Projection *p_projections, const Vector3 *p_eye_offsets, const Transform3D &p_transform, float p_exposure, RID p_exposure_texture);
	RID _get_ss_indirect_output(Ref<RenderSceneBuffersRD> p_render_buffers, const Ref<RenderBufferDataForwardClustered> &p_rb_data, int p_view = -1) const;
	void _select_local_contact_shadows(RenderDataRD *p_render_data);
	void _process_sscs(Ref<RenderSceneBuffersRD> p_render_buffers, const Projection *p_projections, const Transform3D &p_transform, const LocalVector<int> &p_contact_shadows, const LocalVector<RID> &p_local_contact_shadows, const RenderShadowData *p_render_shadows, float p_taa_frame_count);
	void _copy_framebuffer_to_ss_effects(Ref<RenderSceneBuffersRD> p_render_buffers, bool p_use_ssil, bool p_use_ssr);
	void _pre_opaque_render(RenderDataRD *p_render_data, bool p_use_ssao, bool p_use_ssil, bool p_use_ssgi, bool p_use_ssr, bool p_use_sscs, bool p_use_gi, const RID *p_normal_roughness_slices, const RID *p_voxel_gi_buffer_slices, bool p_use_direct_lights);
	bool _is_sss_below_half_pixel(const GeometryInstanceForwardClustered *p_instance, const RenderDataRD *p_render_data) const;
	bool _process_sss(Ref<RenderSceneBuffersRD> p_render_buffers, const Projection &p_camera, uint32_t p_taa_frame, bool p_sss_radius_written, bool p_skin_drawn_apart);

	/* Debug */
	void _debug_draw_cluster(Ref<RenderSceneBuffersRD> p_render_buffers);

protected:
	/* setup */

	virtual RID _render_buffers_get_normal_texture(Ref<RenderSceneBuffersRD> p_render_buffers) override;
	virtual RID _render_buffers_get_velocity_texture(Ref<RenderSceneBuffersRD> p_render_buffers) override;

	virtual void environment_set_ao_quality(RSE::EnvironmentAOQuality p_quality, bool p_half_size, float p_adaptive_target, int p_blur_passes, float p_fadeout_from, float p_fadeout_to) override;
	virtual void environment_set_ssil_quality(RSE::EnvironmentSSILQuality p_quality, bool p_half_size, float p_adaptive_target, int p_blur_passes, float p_fadeout_from, float p_fadeout_to) override;
	virtual void environment_set_ssr_half_size(bool p_half_size) override;
	virtual void environment_set_ssr_roughness_quality(RSE::EnvironmentSSRRoughnessQuality p_quality) override;

	virtual void sub_surface_scattering_set_quality(RSE::SubSurfaceScatteringQuality p_quality) override;
	virtual void sub_surface_scattering_set_scale(float p_scale, float p_depth_scale) override;

	/* Rendering */

	virtual void _render_scene(RenderDataRD *p_render_data, const Color &p_default_bg_color) override;
	struct Pass2PrepassContext {
		RenderDataRD *render_data = nullptr;
		Ref<RenderSceneBuffersRD> rb;
		Ref<RenderBufferDataForwardClustered> rb_data;
		PassMode depth_pass_mode = PASS_MODE_DEPTH;
		RID depth_framebuffer;
		RendererRD::MaterialStorage::Samplers samplers;
		uint32_t uniform_buffer_index = 0;
		bool reverse_cull = false;
		bool is_multiview = false;
		bool use_msaa = false;
		bool using_voxelgi = false;
		bool using_unified_hiz = false;
		int samples = 1;
		SceneShaderForwardClustered::ShaderSpecialization base_spec;
		bool leave_out_unready = false;
	};
	enum class IndirectDrawSlot : uint8_t { PASS1,
		PASS2,
		SHADOW };
	void _emit_indirect_draw(RD::DrawListID p_draw_list, bool p_indexed, void *p_mesh_surface, IndirectDrawSlot p_slot) const;
	bool _try_emit_indirect_draw(RD::DrawListID p_draw_list, bool p_indexed, void *p_mesh_surface, bool p_shadow_pass, bool p_pass2_only, bool p_color_pass) const;
	bool _has_indirect_opaque_surfaces(PassMode p_depth_pass_mode, bool p_pass2_only) const;
	bool _should_build_unified_hiz(RenderDataRD *p_render_data, bool p_using_ssr, bool p_using_ssgi, PassMode p_depth_pass_mode);
	bool _is_half_hiz_enough(RenderDataRD *p_render_data, bool p_using_ssr, bool p_using_ssil, PassMode p_depth_pass_mode);
	void _resolve_depth_prepass_msaa(const Pass2PrepassContext &p_ctx, bool p_finish_depth);
	void _run_pass2_depth_prepass(const Pass2PrepassContext &p_ctx);
	void _finalize_unified_hiz(RenderDataRD *p_render_data, bool p_depth_pre_pass, bool p_using_unified_hiz, bool p_resolved_depth);
	LocalVector<GeometryInstanceSurfaceDataCache *> visbuf_submitted_surfaces;
	LocalVector<GeometryInstanceSurfaceDataCache *> visbuf_shadow_surfaces;
	bool visbuf_shadow_open = false;

	using ClusterContext = RenderBufferDataForwardClustered::ClusterContext;

	enum ClusterDrawMode {
		CLUSTERS_OFF,
		CLUSTERS_RESOLVE,
		CLUSTERS_NORMAL_SHADER,
	};

	struct ClusterDraw {
		static constexpr uint32_t MOST_WAITING_SURFACES = 1500u;
		struct Bin {
			SceneShaderForwardClustered::ShaderData *shader = nullptr;
			RID uniform_set;
			uint32_t feedback_index = UINT32_MAX;
			bool has_feedback = false;
			SceneShaderForwardClustered::MaterialData *material = nullptr;
			uint32_t kept_surfaces = 0;
			RendererRD::VisbufBinBoxes kept_boxes;
			bool is_submitted = false;
			uint32_t kept_feedback_index = UINT32_MAX;
			bool is_renumbered = false;
		};
		struct Upload {
			uint32_t from;
			uint32_t count;
		};
		ClusterDrawMode mode = CLUSTERS_RESOLVE;
		bool changes_mode = false;
		bool lighting_known = false;
		uint64_t list = 0;
		ClusterContext *context = nullptr;
		SceneShaderForwardClustered::ShaderSpecialization next_specialization = {};
		LocalVector<Bin> bins;
		LocalVector<uint32_t> free_bins;
		RendererRD::VisbufBinOrder order;
		LocalVector<uint64_t> drawn;
		uint64_t ready_context = 0;
		RendererRD::VisbufRangeList rows;
		LocalVector<Upload> uploads;
		LocalVector<SceneState::InstanceData> upload_data;
		RID rows_buffer;
		uint32_t rows_capacity = 0;
		uint32_t skipped_bins = 0;
		uint32_t waiting_surfaces = 0;
		bool gives_mirror = false;
	} cluster_draw;

	struct ClusterList {
		LocalVector<GeometryInstanceForwardClustered *> instances;
		LocalVector<GeometryInstanceForwardClustered *> missed_in_cull;
		LocalVector<uint32_t> changed_materials;
		ObjectID render_buffers;
		RID scenario;
		uint32_t visible_layers = 0;
		uint32_t features = 0;
		uint64_t last_frame = 0;
		uint64_t emptied_frame = 0;
		uint64_t pixels = 0;
		uint32_t surfaces = 0;
		uint64_t primitives = 0;
		bool in_view = false;
		bool culled_without = false;
		bool lacks_shaders = false;
	} cluster_list;

	virtual bool begin_cluster_list(const Ref<RenderSceneBuffers> &p_render_buffers, RID p_scenario, uint32_t p_visible_layers, RID p_reflection_probe) override;
	bool _use_cluster_list(bool p_can_keep, uint32_t p_features);
	void _drop_unkept_bins();
	void _use_cluster_bin(uint32_t p_bin);
	void _use_kept_bins();
	void _skip_bins_out_of_view(const RenderSceneDataRD *p_scene_data);
	void _keep_in_cluster_list(GeometryInstanceForwardClustered *p_inst, uint32_t p_first_surface, uint32_t p_first_batch, uint64_t p_primitives);
	void _leave_cluster_list(GeometryInstanceForwardClustered *p_inst);
	void _empty_cluster_list();
	void _draw_cluster_list_as_nodes();
	bool _has_cluster_surfaces() const { return !visbuf_submitted_surfaces.is_empty() || RendererRD::VisbufPass::draws_kept_batches(); }

	static uint32_t _get_cluster_pipeline_flags(uint32_t p_color_pass_flags);
	static void _set_cluster_context(ClusterContext &r_context, ClusterContext p_new);
	static bool _mesh_fits_cluster_draw(const SceneShaderForwardClustered::ShaderData *p_shader, uint64_t p_format, RID p_multimesh);
	static uint32_t _get_cluster_material_id(const SceneShaderForwardClustered::ShaderData *p_shader, const SceneShaderForwardClustered::MaterialData *p_material);
	static bool _clusters_want_motion_from_depth(const Ref<RenderSceneBuffersRD> &p_rb);
	void _begin_cluster_draw(const RenderDataRD *p_render_data, RenderBufferDataForwardClustered *p_rb_data, uint32_t p_color_pass_flags);
	static bool _change_cluster_mode(RenderBufferDataForwardClustered::ClusterChange &r_change, bool p_normal_shader, bool p_at_once);
	void _prepare_cluster_mode(RenderBufferDataForwardClustered::ClusterChange &r_change);
	void _change_cluster_lighting(RenderBufferDataForwardClustered::ClusterChange &r_change);
	void _leave_normal_shader_mode(RenderBufferDataForwardClustered::ClusterChange &r_change);
	static RID _get_cluster_color_pipeline(SceneShaderForwardClustered::ShaderData *p_shader, bool p_material_feedback, const ClusterContext &p_context, const SceneShaderForwardClustered::ShaderSpecialization &p_specialization, bool &r_is_waiting);
	bool _prepare_cluster_pipelines(SceneShaderForwardClustered::ShaderData *p_shader, bool p_material_feedback);
	uint32_t _get_cluster_bin(const GeometryInstanceSurfaceDataCache *p_surf);
	uint32_t _update_cluster_row(GeometryInstanceSurfaceDataCache *p_surf, uint32_t p_feedback_index);
	void _release_cluster_row(GeometryInstanceSurfaceDataCache *p_surf);
	bool _flush_cluster_rows();
	bool _can_draw_clusters(RenderBufferDataForwardClustered *p_rb_data, RID p_depth_framebuffer, PassMode p_depth_pass_mode, uint32_t p_color_pass_flags);
	bool _draw_clusters(RID p_framebuffer, BitField<RD::DrawFlags> p_draw_flags, const Vector<Color> &p_clear, RID p_render_pass_uniform_set, const Rect2 &p_region, bool p_color);
	void _draw_clusters_in_color(RenderBufferDataForwardClustered *p_rb_data, RID p_framebuffer, BitField<RD::DrawFlags> &r_draw_flags, const Vector<Color> &p_clear, RID p_render_pass_uniform_set, const Rect2 &p_region, const SceneShaderForwardClustered::ShaderSpecialization &p_specialization);

	struct NormalDrawNotes {
		uint64_t printed_usec = 0;
		uint32_t shadow_lists = 0;
		uint32_t shadow_surfaces = 0;
		uint32_t frames = 0;
		uint32_t surfaces = 0;
		HashMap<String, uint32_t> reasons;
		HashMap<String, uint32_t> shaders;
	} normal_draw_notes;

	void _note_normal_draw(const GeometryInstanceForwardClustered *p_inst, const GeometryInstanceSurfaceDataCache *p_surf, bool p_instance_fits, bool p_flags_fit);
	SafeNumeric<uint64_t> last_color_left_out_frame;
	bool leaves_out_of_probe = false;
	static constexpr bool _was_left_out(uint64_t p_left_out_frame, uint64_t p_frame) { return p_left_out_frame > 0 && p_left_out_frame + 1 >= p_frame; }
	void _print_normal_draw_notes();
	bool _try_submit_visbuf_surface(GeometryInstanceForwardClustered *p_inst, GeometryInstanceSurfaceDataCache *p_surf, float p_fade_alpha, RendererRD::MeshStorage *p_mesh_storage, uint64_t p_visbuf_epoch);
	bool _try_submit_visbuf_shadow(GeometryInstanceForwardClustered *p_inst, GeometryInstanceSurfaceDataCache *p_surf, const RendererRD::MeshStorage *p_mesh_storage);
	int32_t _end_visbuf_shadow_round(const RenderSceneDataRD &p_light_view, const Size2i &p_size, bool p_flip_cull, bool p_use_pancake);
	void _restore_visbuf_surfaces_to_opaque_list();
	bool _prepare_depth_prepass_visbuf(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_rb, RID p_depth_fb, const Vector<Color> &p_clear, bool p_needs_pre_resolve, bool p_using_gi, bool p_visbuf_active, bool p_look_again_later = false, bool p_pyramid_without_copy = false);
	void _fill_own_light_inputs(const RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_rb, uint32_t p_uniform_buffer_index, bool p_normals_only, RendererRD::VisbufPass::OwnLightInputs &r_inputs);
	bool _clusters_can_give_mirror(const RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_rb) const;
	void _prepare_late_mirror(Ref<RenderSceneBuffersRD> p_rb, Ref<RenderBufferDataForwardClustered> p_rb_data);
	void _draw_late_mirror(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_rb, Ref<RenderBufferDataForwardClustered> p_rb_data);
	void _write_visbuf_normals(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_rb, Ref<RenderBufferDataForwardClustered> p_rb_data, uint32_t p_uniform_buffer_index, bool p_force = false);
	void _execute_visbuf_resolve(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_rb, Ref<RenderBufferDataForwardClustered> p_rb_data, uint32_t p_uniform_buffer_index, RID p_opaque_fb, BitField<RD::DrawFlags> &r_draw_flags, const Vector<Color> &p_clear, RID p_radiance_texture, bool p_separate_specular, bool p_using_motion_pass, bool p_clear_alpha);
	virtual void _render_buffers_debug_draw(const RenderDataRD *p_render_data) override;

	virtual void _render_material(const Transform3D &p_cam_transform, const Projection &p_cam_projection, bool p_cam_orthogonal, const PagedArray<RenderGeometryInstance *> &p_instances, RID p_framebuffer, const Rect2i &p_region, float p_exposure_normalization) override;
	virtual void _render_uv2(const PagedArray<RenderGeometryInstance *> &p_instances, RID p_framebuffer, const Rect2i &p_region) override;
	virtual void _render_sdfgi(Ref<RenderSceneBuffersRD> p_render_buffers, const Vector3i &p_from, const Vector3i &p_size, const AABB &p_bounds, const PagedArray<RenderGeometryInstance *> &p_instances, const RID &p_albedo_texture, const RID &p_emission_texture, const RID &p_emission_aniso_texture, const RID &p_geom_facing_texture, float p_exposure_normalization) override;
	virtual void _render_particle_collider_heightfield(RID p_fb, const Transform3D &p_cam_transform, const Projection &p_cam_projection, const PagedArray<RenderGeometryInstance *> &p_instances) override;

public:
	virtual PackedInt32Array mesh_surfaces_get_cluster_states(const TypedArray<RID> &p_meshes, const PackedInt32Array &p_surfaces, const TypedArray<RID> &p_materials) override;

	static RenderForwardClustered *get_singleton() { return singleton; }

	ClusterBuilderSharedDataRD *get_cluster_builder_shared() { return &cluster_builder_shared; }
	RendererRD::SSEffects *get_ss_effects() { return ss_effects; }

	/* callback from updating our lighting UBOs, used to populate cluster builder */
	virtual void setup_added_reflection_probe(const Transform3D &p_transform, const Vector3 &p_half_size) override;
	virtual void setup_added_light(const RSE::LightType p_type, const Transform3D &p_transform, float p_radius, float p_spot_aperture, const Vector2 &p_area_size) override;
	virtual void setup_added_decal(const Transform3D &p_transform, const Vector3 &p_half_size) override;

	virtual void base_uniforms_changed() override;

	/* SDFGI UPDATE */

	virtual void sdfgi_update(const Ref<RenderSceneBuffers> &p_render_buffers, RID p_environment, const Vector3 &p_world_position) override;
	virtual int sdfgi_get_pending_region_count(const Ref<RenderSceneBuffers> &p_render_buffers) const override;
	virtual AABB sdfgi_get_pending_region_bounds(const Ref<RenderSceneBuffers> &p_render_buffers, int p_region) const override;
	virtual uint32_t sdfgi_get_pending_region_cascade(const Ref<RenderSceneBuffers> &p_render_buffers, int p_region) const override;
	RID sdfgi_get_ubo() const { return gi.sdfgi_ubo; }

	/* GEOMETRY INSTANCE */

	virtual RenderGeometryInstance *geometry_instance_create(RID p_base) override;
	virtual void geometry_instance_free(RenderGeometryInstance *p_geometry_instance) override;

	virtual uint32_t geometry_instance_get_pair_mask() override;

	/* PIPELINES */

	virtual void mesh_generate_pipelines(RID p_mesh, bool p_background_compilation) override;
	virtual void mesh_request_pipelines(RID p_mesh, RID p_material) override;
	virtual void begin_pipelines_ready_checks() override;
	virtual uint32_t get_pipeline_compilations(RSE::PipelineSource p_source) override;

	/* SHADER LIBRARY */

	virtual void enable_features(BitField<FeatureBits> p_feature_bits) override;
	virtual String get_name() const override;
	virtual bool directional_shadow_static_cache_supported() const override { return true; }

	virtual bool free(RID p_rid) override;

	virtual void update() override;

	RenderForwardClustered();
	~RenderForwardClustered();
};
} // namespace RendererSceneRenderImplementation
