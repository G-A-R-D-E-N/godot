/**************************************************************************/
/*  ss_effects.cpp                                                        */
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

#include "ss_effects.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/effects/copy_effects.h"
#include "servers/rendering/renderer_rd/effects/ss_effects_hiz.h"

#include "modules/modules_enabled.gen.h"

#ifdef MODULE_GARDENCORE_ENABLED
#include "GardenCore/rendering/gi_stack/ddgi.h"
#endif
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"

#include <thirdparty/cortao/cortao_occluder_lut_16.h>

using namespace RendererRD;

SSEffects *SSEffects::singleton = nullptr;

static _FORCE_INLINE_ void store_camera(const Projection &p_mtx, float *p_array) {
	for (int i = 0; i < 4; i++) {
		for (int j = 0; j < 4; j++) {
			p_array[i * 4 + j] = p_mtx.columns[i][j];
		}
	}
}

SSEffects::SSEffects() {
	singleton = this;

	// Initialize depth buffer for screen space effects
	{
		Vector<String> downsampler_modes;
		downsampler_modes.push_back("\n");
		downsampler_modes.push_back("\n#define USE_HALF_SIZE\n");
		downsampler_modes.push_back("\n#define GENERATE_MIPS\n");
		downsampler_modes.push_back("\n#define GENERATE_MIPS\n#define USE_HALF_SIZE\n");
		downsampler_modes.push_back("\n#define USE_HALF_BUFFERS\n");
		downsampler_modes.push_back("\n#define USE_HALF_BUFFERS\n#define USE_HALF_SIZE\n");
		downsampler_modes.push_back("\n#define GENERATE_MIPS\n#define GENERATE_FULL_MIPS");

		ss_effects.downsample_shader.initialize(downsampler_modes);

		ss_effects.downsample_shader_version = ss_effects.downsample_shader.version_create();

		for (int i = 0; i < SS_EFFECTS_MAX; i++) {
			ss_effects.pipelines[i].create_compute_pipeline(ss_effects.downsample_shader.version_get_shader(ss_effects.downsample_shader_version, i));
		}

		ss_effects.gather_constants_buffer = RD::get_singleton()->uniform_buffer_create(sizeof(SSEffectsGatherConstants));
		SSEffectsGatherConstants gather_constants;

		const int sub_pass_count = 5;
		for (int pass = 0; pass < 4; pass++) {
			for (int subPass = 0; subPass < sub_pass_count; subPass++) {
				int a = pass;

				int spmap[5]{ 0, 1, 4, 3, 2 };
				int b = spmap[subPass];

				float ca, sa;
				float angle0 = (float(a) + float(b) / float(sub_pass_count)) * Math::PI * 0.5f;

				ca = Math::cos(angle0);
				sa = Math::sin(angle0);

				float scale = 1.0f + (a - 1.5f + (b - (sub_pass_count - 1.0f) * 0.5f) / float(sub_pass_count)) * 0.07f;

				gather_constants.rotation_matrices[pass * 20 + subPass * 4 + 0] = scale * ca;
				gather_constants.rotation_matrices[pass * 20 + subPass * 4 + 1] = scale * -sa;
				gather_constants.rotation_matrices[pass * 20 + subPass * 4 + 2] = -scale * sa;
				gather_constants.rotation_matrices[pass * 20 + subPass * 4 + 3] = -scale * ca;
			}
		}

		RD::get_singleton()->buffer_update(ss_effects.gather_constants_buffer, 0, sizeof(SSEffectsGatherConstants), &gather_constants);
	}

	// Initialize Screen Space Indirect Lighting (SSIL)
	ssil_set_quality(RSE::EnvironmentSSILQuality(int(GLOBAL_GET("rendering/environment/ssil/quality"))), GLOBAL_GET("rendering/environment/ssil/half_size"), GLOBAL_GET("rendering/environment/ssil/adaptive_target"), GLOBAL_GET("rendering/environment/ssil/blur_passes"), GLOBAL_GET("rendering/environment/ssil/fadeout_from"), GLOBAL_GET("rendering/environment/ssil/fadeout_to"));

	{
		Vector<String> ssil_modes;
		ssil_modes.push_back("\n");
		ssil_modes.push_back("\n#define SSIL_BASE\n");
		ssil_modes.push_back("\n#define ADAPTIVE\n");
		ssil_modes.push_back("\n#define VALIDATE_SOURCE\n");
		ssil_modes.push_back("\n#define SSIL_BASE\n#define VALIDATE_SOURCE\n");
		ssil_modes.push_back("\n#define ADAPTIVE\n#define VALIDATE_SOURCE\n");

		ssil.gather_shader.initialize(ssil_modes);

		ssil.gather_shader_version = ssil.gather_shader.version_create();

		for (int i = SSIL_GATHER; i <= SSIL_GATHER_ADAPTIVE; i++) {
			ssil.pipelines[i].create_compute_pipeline(ssil.gather_shader.version_get_shader(ssil.gather_shader_version, i));
			ssil.pipelines[SSIL_GATHER_VALIDATE + i].create_compute_pipeline(ssil.gather_shader.version_get_shader(ssil.gather_shader_version, SSIL_VALIDATE_VARIANT + i));
		}
		ssil.projection_uniform_buffer = RD::get_singleton()->uniform_buffer_create(sizeof(SSILProjectionUniforms));
	}

	{
		Vector<String> ssil_modes;
		ssil_modes.push_back("\n#define GENERATE_MAP\n");
		ssil_modes.push_back("\n#define PROCESS_MAPA\n");
		ssil_modes.push_back("\n#define PROCESS_MAPB\n");

		ssil.importance_map_shader.initialize(ssil_modes);

		ssil.importance_map_shader_version = ssil.importance_map_shader.version_create();

		for (int i = SSIL_GENERATE_IMPORTANCE_MAP; i <= SSIL_PROCESS_IMPORTANCE_MAPB; i++) {
			ssil.pipelines[i].create_compute_pipeline(ssil.importance_map_shader.version_get_shader(ssil.importance_map_shader_version, i - SSIL_GENERATE_IMPORTANCE_MAP));
		}
		ssil.importance_map_load_counter = RD::get_singleton()->storage_buffer_create(sizeof(uint32_t));
		int zero[1] = { 0 };
		RD::get_singleton()->buffer_update(ssil.importance_map_load_counter, 0, sizeof(uint32_t), &zero);
		RD::get_singleton()->set_resource_name(ssil.importance_map_load_counter, "Importance Map Load Counter");

		Vector<RD::Uniform> uniforms;
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.binding = 0;
			u.append_id(ssil.importance_map_load_counter);
			uniforms.push_back(u);
		}
		ssil.counter_uniform_set = RD::get_singleton()->uniform_set_create(uniforms, ssil.importance_map_shader.version_get_shader(ssil.importance_map_shader_version, 2), 2);
		RD::get_singleton()->set_resource_name(ssil.counter_uniform_set, "Load Counter Uniform Set");
	}

	{
		Vector<String> ssil_modes;
		ssil_modes.push_back("\n#define MODE_NON_SMART\n");
		ssil_modes.push_back("\n#define MODE_SMART\n");
		ssil_modes.push_back("\n#define MODE_WIDE\n");

		ssil.blur_shader.initialize(ssil_modes);

		ssil.blur_shader_version = ssil.blur_shader.version_create();
		for (int i = SSIL_BLUR_PASS; i <= SSIL_BLUR_PASS_WIDE; i++) {
			ssil.pipelines[i].create_compute_pipeline(ssil.blur_shader.version_get_shader(ssil.blur_shader_version, i - SSIL_BLUR_PASS));
		}
	}

	{
		Vector<String> ssil_modes;
		ssil_modes.push_back("\n#define MODE_NON_SMART\n");
		ssil_modes.push_back("\n#define MODE_SMART\n");
		ssil_modes.push_back("\n#define MODE_HALF\n");

		ssil.interleave_shader.initialize(ssil_modes);

		ssil.interleave_shader_version = ssil.interleave_shader.version_create();
		for (int i = SSIL_INTERLEAVE; i <= SSIL_INTERLEAVE_HALF; i++) {
			ssil.pipelines[i].create_compute_pipeline(ssil.interleave_shader.version_get_shader(ssil.interleave_shader_version, i - SSIL_INTERLEAVE));
		}
	}

	// Initialize Screen Space Ambient Occlusion (SSAO)
	ssao_set_quality(RSE::EnvironmentAOQuality(int(GLOBAL_GET("rendering/environment/assao/quality"))), GLOBAL_GET("rendering/environment/assao/half_size"), GLOBAL_GET("rendering/environment/assao/adaptive_target"), GLOBAL_GET("rendering/environment/assao/blur_passes"), GLOBAL_GET("rendering/environment/assao/fadeout_from"), GLOBAL_GET("rendering/environment/assao/fadeout_to"));

	{
		RD::SamplerState sampler;
		sampler.mag_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler.min_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler.mip_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler.repeat_u = RD::SAMPLER_REPEAT_MODE_MIRRORED_REPEAT;
		sampler.repeat_v = RD::SAMPLER_REPEAT_MODE_MIRRORED_REPEAT;
		sampler.repeat_w = RD::SAMPLER_REPEAT_MODE_MIRRORED_REPEAT;
		sampler.max_lod = 4;

		uint32_t pipeline = 0;
		{
			Vector<String> ssao_modes;

			ssao_modes.push_back("\n");
			ssao_modes.push_back("\n#define SSAO_BASE\n");
			ssao_modes.push_back("\n#define ADAPTIVE\n");

			ssao.gather_shader.initialize(ssao_modes);

			ssao.gather_shader_version = ssao.gather_shader.version_create();

			for (int i = 0; i <= SSAO_GATHER_ADAPTIVE; i++) {
				ssao.pipelines[pipeline].create_compute_pipeline(ssao.gather_shader.version_get_shader(ssao.gather_shader_version, i));
				pipeline++;
			}
		}

		{
			Vector<String> ssao_modes;
			ssao_modes.push_back("\n#define GENERATE_MAP\n");
			ssao_modes.push_back("\n#define PROCESS_MAPA\n");
			ssao_modes.push_back("\n#define PROCESS_MAPB\n");

			ssao.importance_map_shader.initialize(ssao_modes);

			ssao.importance_map_shader_version = ssao.importance_map_shader.version_create();

			for (int i = SSAO_GENERATE_IMPORTANCE_MAP; i <= SSAO_PROCESS_IMPORTANCE_MAPB; i++) {
				ssao.pipelines[pipeline].create_compute_pipeline(ssao.importance_map_shader.version_get_shader(ssao.importance_map_shader_version, i - SSAO_GENERATE_IMPORTANCE_MAP));

				pipeline++;
			}

			ssao.importance_map_load_counter = RD::get_singleton()->storage_buffer_create(sizeof(uint32_t));
			int zero[1] = { 0 };
			RD::get_singleton()->buffer_update(ssao.importance_map_load_counter, 0, sizeof(uint32_t), &zero);
			RD::get_singleton()->set_resource_name(ssao.importance_map_load_counter, "Importance Map Load Counter");

			Vector<RD::Uniform> uniforms;
			{
				RD::Uniform u;
				u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
				u.binding = 0;
				u.append_id(ssao.importance_map_load_counter);
				uniforms.push_back(u);
			}
			ssao.counter_uniform_set = RD::get_singleton()->uniform_set_create(uniforms, ssao.importance_map_shader.version_get_shader(ssao.importance_map_shader_version, 2), 2);
			RD::get_singleton()->set_resource_name(ssao.counter_uniform_set, "Load Counter Uniform Set");
		}

		{
			Vector<String> ssao_modes;
			ssao_modes.push_back("\n#define MODE_NON_SMART\n");
			ssao_modes.push_back("\n#define MODE_SMART\n");
			ssao_modes.push_back("\n#define MODE_WIDE\n");

			ssao.blur_shader.initialize(ssao_modes);

			ssao.blur_shader_version = ssao.blur_shader.version_create();

			for (int i = SSAO_BLUR_PASS; i <= SSAO_BLUR_PASS_WIDE; i++) {
				ssao.pipelines[pipeline].create_compute_pipeline(ssao.blur_shader.version_get_shader(ssao.blur_shader_version, i - SSAO_BLUR_PASS));

				pipeline++;
			}
		}

		{
			Vector<String> ssao_modes;
			ssao_modes.push_back("\n#define MODE_NON_SMART\n");
			ssao_modes.push_back("\n#define MODE_SMART\n");
			ssao_modes.push_back("\n#define MODE_HALF\n");

			ssao.interleave_shader.initialize(ssao_modes);

			ssao.interleave_shader_version = ssao.interleave_shader.version_create();
			for (int i = SSAO_INTERLEAVE; i <= SSAO_INTERLEAVE_HALF; i++) {
				ssao.pipelines[pipeline].create_compute_pipeline(ssao.interleave_shader.version_get_shader(ssao.interleave_shader_version, i - SSAO_INTERLEAVE));
				pipeline++;
			}
		}

		ERR_FAIL_COND(pipeline != SSAO_MAX);

		ss_effects.mirror_sampler = RD::get_singleton()->sampler_create(sampler);
	}

	{
		Vector<String> gtao_modes;
		gtao_modes.push_back("\n#define MODE_PREFILTER\n");
		gtao_modes.push_back("\n#define MODE_PREFILTER\n#define HALF_SIZE\n");
		gtao_modes.push_back("\n#define MODE_MAIN\n");
		gtao_modes.push_back("\n#define MODE_MAIN\n#define XE_GTAO_COMPUTE_BENT_NORMALS\n");
		gtao_modes.push_back("\n#define MODE_DENOISE\n");
		gtao_modes.push_back("\n#define MODE_DENOISE\n#define XE_GTAO_COMPUTE_BENT_NORMALS\n");
		gtao_modes.push_back("\n#define MODE_DENOISE\n#define MODE_DENOISE_RESOLVE\n");
		gtao_modes.push_back("\n#define MODE_RESOLVE\n#define HALF_SIZE\n");
		gtao_modes.push_back("\n#define MODE_DENOISE\n#define MODE_DENOISE_RESOLVE\n#define XE_GTAO_COMPUTE_BENT_NORMALS\n");
		gtao_modes.push_back("\n#define MODE_RESOLVE\n#define HALF_SIZE\n#define XE_GTAO_COMPUTE_BENT_NORMALS\n");
		gtao_modes.push_back("\n#define MODE_PREFILTER\n#define DEPTH_NORMALS\n");
		gtao_modes.push_back("\n#define MODE_PREFILTER\n#define HALF_SIZE\n#define DEPTH_NORMALS\n");
		gtao_modes.push_back("\n#define MODE_MAIN\n#define DEPTH_NORMALS\n");
		gtao_modes.push_back("\n#define MODE_RESOLVE\n#define HALF_SIZE\n#define DEPTH_NORMALS\n");

		gtao.shader.initialize(gtao_modes);
		gtao.shader_version = gtao.shader.version_create();
		for (int i = 0; i < GTAO_MAX; i++) {
			gtao.pipelines[i].create_compute_pipeline(gtao.shader.version_get_shader(gtao.shader_version, i));
		}

		RD::SamplerState sampler;
		sampler.mag_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler.min_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler.mip_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		sampler.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		sampler.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		sampler.max_lod = 4;
		gtao.point_sampler = RD::get_singleton()->sampler_create(sampler);
	}

	{
		Vector<String> cortao_prepass_modes;
		cortao_prepass_modes.push_back("\n");
		cortao.prepass_shader.initialize(cortao_prepass_modes);
		cortao.prepass_shader_version = cortao.prepass_shader.version_create();
		cortao.prepass_pipeline.create_compute_pipeline(cortao.prepass_shader.version_get_shader(cortao.prepass_shader_version, 0));

		Vector<String> cortao_main_modes;
		cortao_main_modes.push_back("\n#define CORTAO_SAMPLE_COUNT 8\n");
		cortao_main_modes.push_back("\n#define CORTAO_SAMPLE_COUNT 12\n");
		cortao_main_modes.push_back("\n#define CORTAO_SAMPLE_COUNT 16\n");
		cortao_main_modes.push_back("\n#define CORTAO_SAMPLE_COUNT 24\n");
		cortao.main_shader.initialize(cortao_main_modes);
		cortao.main_shader_version = cortao.main_shader.version_create();
		for (int i = 0; i < CORTAO_MAIN_MAX; i++) {
			cortao.main_pipelines[i].create_compute_pipeline(cortao.main_shader.version_get_shader(cortao.main_shader_version, i));
		}

		Vector<String> cortao_filter_modes;
		cortao_filter_modes.push_back("\n#define CORTAO_LARGE_FILTER 0\n#define CORTAO_FILTER_SYMMETRY 0\n");
		cortao_filter_modes.push_back("\n#define CORTAO_LARGE_FILTER 0\n#define CORTAO_FILTER_SYMMETRY 1\n");
		cortao_filter_modes.push_back("\n#define CORTAO_LARGE_FILTER 1\n#define CORTAO_FILTER_SYMMETRY 0\n");
		cortao_filter_modes.push_back("\n#define CORTAO_LARGE_FILTER 1\n#define CORTAO_FILTER_SYMMETRY 1\n");
		cortao.filter_shader.initialize(cortao_filter_modes);
		cortao.filter_shader_version = cortao.filter_shader.version_create();
		for (int i = 0; i < CORTAO_FILTER_MAX; i++) {
			cortao.filter_pipelines[i].create_compute_pipeline(cortao.filter_shader.version_get_shader(cortao.filter_shader_version, i));
		}

		RD::SamplerState sampler;
		sampler.mag_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler.min_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler.mip_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_BORDER;
		sampler.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_BORDER;
		sampler.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_BORDER;
		sampler.border_color = RD::SAMPLER_BORDER_COLOR_INT_TRANSPARENT_BLACK;
		cortao.border_uint_sampler = RD::get_singleton()->sampler_create(sampler);

		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R16_UINT;
		tf.texture_type = RD::TEXTURE_TYPE_3D;
		tf.width = cortao_occluder_lut_16_size[0];
		tf.height = cortao_occluder_lut_16_size[1];
		tf.depth = cortao_occluder_lut_16_size[2];
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;
		Vector<uint8_t> table;
		table.resize(sizeof(cortao_occluder_lut_16));
		memcpy(table.ptrw(), cortao_occluder_lut_16, sizeof(cortao_occluder_lut_16));
		cortao.occluder_table = RD::get_singleton()->texture_create(tf, RD::TextureView(), Vector<Vector<uint8_t>>({ table }));
		RD::get_singleton()->set_resource_name(cortao.occluder_table, "CORTAO occluder table");
	}

	// Screen Space Reflections
	ssr_half_size = GLOBAL_GET("rendering/environment/screen_space_reflection/half_size");

	{
		{
			Vector<String> ssr_downsample_modes;
			ssr_downsample_modes.push_back("\n"); // SCREEN_SPACE_REFLECTION_DOWNSAMPLE_DEFAULT
			ssr_downsample_modes.push_back("\n#define MODE_ODD_WIDTH\n"); // SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_WIDTH
			ssr_downsample_modes.push_back("\n#define MODE_ODD_HEIGHT\n"); // SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_HEIGHT
			ssr_downsample_modes.push_back("\n#define MODE_ODD_WIDTH\n#define MODE_ODD_HEIGHT\n"); // SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_WIDTH_AND_HEIGHT
			ssr_downsample_modes.push_back("\n#define MODE_NORMAL_ONLY\n");
			ssr_downsample_modes.push_back("\n#define MODE_NORMAL_ONLY\n#define MODE_ODD_WIDTH\n");
			ssr_downsample_modes.push_back("\n#define MODE_NORMAL_ONLY\n#define MODE_ODD_HEIGHT\n");
			ssr_downsample_modes.push_back("\n#define MODE_NORMAL_ONLY\n#define MODE_ODD_WIDTH\n#define MODE_ODD_HEIGHT\n");
			ssr_downsample_modes.push_back("\n#define MODE_MINMAX\n");
			ssr_downsample_modes.push_back("\n#define MODE_MINMAX\n#define MODE_ODD_WIDTH\n");
			ssr_downsample_modes.push_back("\n#define MODE_MINMAX\n#define MODE_ODD_HEIGHT\n");
			ssr_downsample_modes.push_back("\n#define MODE_MINMAX\n#define MODE_ODD_WIDTH\n#define MODE_ODD_HEIGHT\n");

			ssr.downsample_shader.initialize(ssr_downsample_modes);
			ssr.downsample_shader_version = ssr.downsample_shader.version_create();

			for (uint32_t i = 0; i < SCREEN_SPACE_REFLECTION_DOWNSAMPLE_MAX; i++) {
				ssr.downsample_pipelines[i].create_compute_pipeline(ssr.downsample_shader.version_get_shader(ssr.downsample_shader_version, i));
			}
		}

		{
			Vector<String> ssr_hiz_modes;
			ssr_hiz_modes.push_back("\n"); // SCREEN_SPACE_REFLECTION_HIZ_DEFAULT
			ssr_hiz_modes.push_back("\n#define MODE_ODD_WIDTH\n"); // SCREEN_SPACE_REFLECTION_HIZ_ODD_WIDTH
			ssr_hiz_modes.push_back("\n#define MODE_ODD_HEIGHT\n"); // SCREEN_SPACE_REFLECTION_HIZ_ODD_HEIGHT
			ssr_hiz_modes.push_back("\n#define MODE_ODD_WIDTH\n#define MODE_ODD_HEIGHT\n"); // SCREEN_SPACE_REFLECTION_HIZ_ODD_WIDTH_AND_HEIGHT
			ssr_hiz_modes.push_back("\n#define MODE_DUAL\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n#define MODE_COPY\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n#define MODE_ODD_WIDTH\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n#define MODE_ODD_HEIGHT\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n#define MODE_ODD_WIDTH\n#define MODE_ODD_HEIGHT\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n#define MODE_DUAL\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n#define MODE_TAIL\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n#define MODE_TAIL\n#define MODE_TILES\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n#define MODE_FROM_DEPTH\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n#define MODE_FROM_DEPTH\n#define MODE_ODD_WIDTH\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n#define MODE_FROM_DEPTH\n#define MODE_ODD_HEIGHT\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n#define MODE_FROM_DEPTH\n#define MODE_ODD_WIDTH\n#define MODE_ODD_HEIGHT\n");
			ssr_hiz_modes.push_back("\n#define MODE_MINMAX\n#define MODE_FROM_DEPTH\n#define MODE_DUAL\n");

			ssr.hiz_shader.initialize(ssr_hiz_modes);
			ssr.hiz_shader_version = ssr.hiz_shader.version_create();

			for (uint32_t i = 0; i < SCREEN_SPACE_REFLECTION_HIZ_MAX; i++) {
				ssr.hiz_pipelines[i].create_compute_pipeline(ssr.hiz_shader.version_get_shader(ssr.hiz_shader_version, i));
			}
		}

		{
			Vector<String> ssr_modes;
			ssr_modes.push_back("\n");
			ssr_modes.push_back("\n#define VALIDATE_SOURCE\n");

			ssr.ssr_shader.initialize(ssr_modes);
			ssr.ssr_shader_version = ssr.ssr_shader.version_create();

			ssr.ssr_pipeline.create_compute_pipeline(ssr.ssr_shader.version_get_shader(ssr.ssr_shader_version, 0));
			ssr.ssr_validate_pipeline.create_compute_pipeline(ssr.ssr_shader.version_get_shader(ssr.ssr_shader_version, 1));
		}

		{
			Vector<String> ssr_filter_modes;
			ssr_filter_modes.push_back("\n");

			ssr.filter_shader.initialize(ssr_filter_modes);
			ssr.filter_shader_version = ssr.filter_shader.version_create();

			ssr.filter_pipeline.create_compute_pipeline(ssr.filter_shader.version_get_shader(ssr.filter_shader_version, 0));
		}

		{
			Vector<String> ssr_resolve_modes;
			ssr_resolve_modes.push_back("\n");

			ssr.resolve_shader.initialize(ssr_resolve_modes);
			ssr.resolve_shader_version = ssr.resolve_shader.version_create();

			ssr.resolve_pipeline.create_compute_pipeline(ssr.resolve_shader.version_get_shader(ssr.resolve_shader_version, 0));
		}

		{
			Vector<String> stochastic_modes;
			stochastic_modes.push_back("\n#define MODE_TRACE\n");
			stochastic_modes.push_back("\n#define MODE_RESOLVE\n");
			stochastic_modes.push_back("\n#define MODE_RESOLVE\n#define WRITE_HIT_DISTANCE\n");
			stochastic_modes.push_back("\n");

			ssr.stochastic_shader.initialize(stochastic_modes);
			ssr.stochastic_shader_version = ssr.stochastic_shader.version_create();

			for (uint32_t i = 0; i < SCREEN_SPACE_REFLECTION_STOCHASTIC_MAX; i++) {
				ssr.stochastic_pipelines[i].create_compute_pipeline(ssr.stochastic_shader.version_get_shader(ssr.stochastic_shader_version, i));
			}
		}
	}

	{
		Vector<String> ssgi_modes;
		ssgi_modes.push_back("\n#define MODE_TRACE\n");
		ssgi_modes.push_back("\n#define MODE_RESOLVE\n");
		ssgi_modes.push_back("\n");
		ssgi_modes.push_back("\n#define MODE_FAST\n");
		ssgi_modes.push_back("\n#define MODE_TRACE\n#define USE_DDGI\n");

		ssgi.shader.initialize(ssgi_modes);
		ssgi.shader_version = ssgi.shader.version_create();

		for (uint32_t i = 0; i < SCREEN_SPACE_GI_MAX; i++) {
			ssgi.pipelines[i].create_compute_pipeline(ssgi.shader.version_get_shader(ssgi.shader_version, i));
		}
	}

	// Screen Space Shadows
	{
		RD::SamplerState sampler_state;
		sampler_state.mag_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler_state.min_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler_state.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_BORDER;
		sampler_state.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_BORDER;
		sampler_state.border_color = RD::SAMPLER_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK; // = 0.0
		RID border_sampler = RD::get_singleton()->sampler_create(sampler_state);

		{
			Vector<String> sscs_modes;
			sscs_modes.push_back("\n#define READ_COUNT 2\n");
			sscs_modes.push_back("\n#define READ_COUNT 3\n");
			sscs_modes.push_back("\n#define READ_COUNT 4\n");
			sscs.sscs_shader.initialize(sscs_modes);
			sscs.sscs_shader_version = sscs.sscs_shader.version_create();

			for (uint32_t i = 0; i < SCREEN_SPACE_CONTACT_SHADOWS_MAX; i++) {
				sscs.sscs_pipelines[i].create_compute_pipeline(sscs.sscs_shader.version_get_shader(sscs.sscs_shader_version, i));
			}

			sscs.border_sampler = border_sampler;
		}

		{
			Vector<String> combine_modes;
			combine_modes.push_back("\n");
			combine_modes.push_back("\n#define MODE_UPSAMPLE\n");
			sscs.combine_shader.initialize(combine_modes);
			sscs.combine_shader_version = sscs.combine_shader.version_create();
			sscs.combine_pipeline.create_compute_pipeline(sscs.combine_shader.version_get_shader(sscs.combine_shader_version, 0));
			sscs.upsample_pipeline.create_compute_pipeline(sscs.combine_shader.version_get_shader(sscs.combine_shader_version, 1));
		}
	}

	// Subsurface scattering
	sss_quality = RSE::SubSurfaceScatteringQuality(int(GLOBAL_GET("rendering/environment/subsurface_scattering/subsurface_scattering_quality")));
	sss_scale = GLOBAL_GET("rendering/environment/subsurface_scattering/subsurface_scattering_scale");
	sss_depth_scale = GLOBAL_GET("rendering/environment/subsurface_scattering/subsurface_scattering_depth_scale");

	{
		Vector<String> sss_modes;
		sss_modes.push_back("\n#define USE_11_SAMPLES\n");
		sss_modes.push_back("\n#define USE_17_SAMPLES\n");
		sss_modes.push_back("\n#define USE_25_SAMPLES\n");
		sss_modes.push_back("\n#define USE_11_SAMPLES\n#define USE_TILES\n");
		sss_modes.push_back("\n#define USE_17_SAMPLES\n#define USE_TILES\n");
		sss_modes.push_back("\n#define USE_25_SAMPLES\n#define USE_TILES\n");

		sss.shader.initialize(sss_modes);

		sss.shader_version = sss.shader.version_create();

		for (int i = 0; i < SUBSURFACE_SCATTERING_MODE_MAX; i++) {
			sss.pipelines[i].create_compute_pipeline(sss.shader.version_get_shader(sss.shader_version, i));
		}

		Vector<String> tiles_modes;
		tiles_modes.push_back("");
		tiles_modes.push_back("\n#define WITH_SPECULAR\n");
		sss.tiles_shader.initialize(tiles_modes);
		sss.tiles_shader_version = sss.tiles_shader.version_create();
		if (GLOBAL_GET("rendering/environment/subsurface_scattering/only_touched_tiles")) {
			_sss_create_tile_pipelines();
		}
	}
	_register_hiz_callback(true);
}

void SSEffects::allocate_last_frame_buffer(Ref<RenderSceneBuffersRD> p_render_buffers, bool p_use_ssil, bool p_use_ssr) {
	Size2i last_frame_size = p_render_buffers->get_internal_size();
	uint32_t mipmaps = 1;
	uint32_t view_count = p_render_buffers->get_view_count();

	const bool half_last_frame = (!p_use_ssil || ssil_half_size) && (!p_use_ssr || ssr_half_size);
	if (half_last_frame) {
		last_frame_size /= 2;
	}

	if (p_use_ssil) {
		mipmaps = half_last_frame ? 5 : 6;
	}

	bool should_create = true;
	bool has_texture = p_render_buffers->has_texture(RB_SCOPE_SSLF, RB_LAST_FRAME);

	if (has_texture) {
		RID last_frame_texture = p_render_buffers->get_texture(RB_SCOPE_SSLF, RB_LAST_FRAME);
		RD::TextureFormat texture_format = RD::get_singleton()->texture_get_format(last_frame_texture);
		should_create = texture_format.width != (uint32_t)last_frame_size.width || texture_format.height != (uint32_t)last_frame_size.height || texture_format.mipmaps != mipmaps || texture_format.array_layers != view_count;
	}

	if (should_create) {
		if (has_texture) {
			p_render_buffers->clear_context(RB_SCOPE_SSLF);
		}

		RID last_frame_texture = p_render_buffers->create_texture(RB_SCOPE_SSLF, RB_LAST_FRAME, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT, RD::TEXTURE_SAMPLES_1, last_frame_size, view_count, mipmaps);
		RD::get_singleton()->texture_clear(last_frame_texture, Color(0, 0, 0, 0), 0, mipmaps, 0, view_count);
	}
}

void SSEffects::copy_internal_texture_to_last_frame(Ref<RenderSceneBuffersRD> p_render_buffers, CopyEffects &p_copy_effects) {
	uint32_t mipmaps = p_render_buffers->get_texture_format(RB_SCOPE_SSLF, RB_LAST_FRAME).mipmaps;
	for (uint32_t v = 0; v < p_render_buffers->get_view_count(); v++) {
		for (uint32_t m = 0; m < mipmaps; m++) {
			RID source;
			if (m == 0) {
				source = p_render_buffers->get_internal_texture(v);
			} else {
				source = p_render_buffers->get_texture_slice(RB_SCOPE_SSLF, RB_LAST_FRAME, v, m - 1);
			}

			RID dest = p_render_buffers->get_texture_slice(RB_SCOPE_SSLF, RB_LAST_FRAME, v, m);

			Size2i source_size = RD::get_singleton()->texture_size(source);
			Size2i dest_size = RD::get_singleton()->texture_size(dest);

			if (m == 0 && source_size == dest_size) {
				p_copy_effects.copy_to_rect(source, dest, Rect2i(Vector2i(), source_size), false, false, false, false, false, true);
			} else {
				p_copy_effects.make_mipmap(source, dest, dest_size);
			}
		}
	}
}

static void _allocate_lighting_source(Ref<RenderSceneBuffersRD> p_render_buffers, const StringName &p_context, bool p_needed, uint32_t p_mipmaps) {
	if (p_render_buffers->has_texture(p_context, RB_SOURCE) && (!p_needed || p_render_buffers->get_texture_format(p_context, RB_SOURCE).mipmaps != p_mipmaps)) {
		p_render_buffers->clear_context(p_context);
	}
	if (p_needed && !p_render_buffers->has_texture(p_context, RB_SOURCE)) {
		RID source = p_render_buffers->create_texture(p_context, RB_SOURCE, SSEffects::LIGHTING_SOURCE_FORMAT, SSEffects::LIGHTING_SOURCE_USAGE_BITS, RD::TEXTURE_SAMPLES_1, Size2i(), 0, p_mipmaps);
		RD::get_singleton()->texture_clear(source, Color(0, 0, 0, 0), 0, p_mipmaps, 0, p_render_buffers->get_view_count());
	}
}

void SSEffects::allocate_lighting_sources(Ref<RenderSceneBuffersRD> p_render_buffers, bool p_bounce, bool p_reflection) {
	_allocate_lighting_source(p_render_buffers, RB_SCOPE_BOUNCE_SOURCE, p_bounce, 6);
	_allocate_lighting_source(p_render_buffers, RB_SCOPE_REFLECTION_SOURCE, p_reflection, ssr_half_size ? 2 : 1);
	if ((p_bounce || p_reflection) && p_render_buffers->has_texture(RB_SCOPE_SSLF, RB_LAST_FRAME)) {
		p_render_buffers->clear_context(RB_SCOPE_SSLF);
	}
}

void SSEffects::clear_lighting_sources(Ref<RenderSceneBuffersRD> p_render_buffers) {
	const StringName contexts[2] = { RB_SCOPE_BOUNCE_SOURCE, RB_SCOPE_REFLECTION_SOURCE };
	for (const StringName &context : contexts) {
		if (p_render_buffers->has_texture(context, RB_SOURCE)) {
			RD::get_singleton()->texture_clear(p_render_buffers->get_texture(context, RB_SOURCE), Color(0, 0, 0, 0), 0, 1, 0, p_render_buffers->get_view_count());
		}
	}
}

void SSEffects::build_lighting_source_mipmaps(Ref<RenderSceneBuffersRD> p_render_buffers, CopyEffects &p_copy_effects) {
	const StringName contexts[2] = { RB_SCOPE_BOUNCE_SOURCE, RB_SCOPE_REFLECTION_SOURCE };
	for (const StringName &context : contexts) {
		if (!p_render_buffers->has_texture(context, RB_SOURCE)) {
			continue;
		}
		uint32_t mipmaps = p_render_buffers->get_texture_format(context, RB_SOURCE).mipmaps;
		for (uint32_t v = 0; v < p_render_buffers->get_view_count(); v++) {
			for (uint32_t m = 1; m < mipmaps; m++) {
				RID source = p_render_buffers->get_texture_slice(context, RB_SOURCE, v, m - 1);
				RID dest = p_render_buffers->get_texture_slice(context, RB_SOURCE, v, m);
				p_copy_effects.make_mipmap(source, dest, RD::get_singleton()->texture_size(dest));
			}
		}
	}
}

SSEffects::~SSEffects() {
	_register_hiz_callback(false);
	{
		// Cleanup SS Reflections
		for (int i = 0; i < SCREEN_SPACE_REFLECTION_DOWNSAMPLE_MAX; i++) {
			ssr.downsample_pipelines[i].free();
		}
		for (int i = 0; i < SCREEN_SPACE_REFLECTION_HIZ_MAX; i++) {
			ssr.hiz_pipelines[i].free();
		}
		ssr.ssr_pipeline.free();
		ssr.ssr_validate_pipeline.free();
		ssr.filter_pipeline.free();
		ssr.resolve_pipeline.free();
		for (int i = 0; i < SCREEN_SPACE_REFLECTION_STOCHASTIC_MAX; i++) {
			ssr.stochastic_pipelines[i].free();
		}

		ssr.downsample_shader.version_free(ssr.downsample_shader_version);
		ssr.hiz_shader.version_free(ssr.hiz_shader_version);
		ssr.ssr_shader.version_free(ssr.ssr_shader_version);
		ssr.filter_shader.version_free(ssr.filter_shader_version);
		ssr.resolve_shader.version_free(ssr.resolve_shader_version);
		ssr.stochastic_shader.version_free(ssr.stochastic_shader_version);

		if (ssr.ubo.is_valid()) {
			RD::get_singleton()->free_rid(ssr.ubo);
		}
	}

	{
		for (int i = 0; i < SCREEN_SPACE_GI_MAX; i++) {
			ssgi.pipelines[i].free();
		}
		ssgi.shader.version_free(ssgi.shader_version);
		if (ssgi.ubo.is_valid()) {
			RD::get_singleton()->free_rid(ssgi.ubo);
		}
	}

	{
		for (int i = 0; i < SCREEN_SPACE_CONTACT_SHADOWS_MAX; i++) {
			sscs.sscs_pipelines[i].free();
		}
		sscs.sscs_shader.version_free(sscs.sscs_shader_version);
		sscs.combine_pipeline.free();
		sscs.upsample_pipeline.free();
		sscs.combine_shader.version_free(sscs.combine_shader_version);

		RD::get_singleton()->free_rid(sscs.border_sampler);
	}

	{
		// Cleanup SS downsampler
		for (int i = 0; i < SS_EFFECTS_MAX; i++) {
			ss_effects.pipelines[i].free();
		}

		ss_effects.downsample_shader.version_free(ss_effects.downsample_shader_version);

		RD::get_singleton()->free_rid(ss_effects.mirror_sampler);
		RD::get_singleton()->free_rid(ss_effects.gather_constants_buffer);
	}

	{
		// Cleanup SSIL
		for (int i = 0; i < SSIL_MAX; i++) {
			ssil.pipelines[i].free();
		}

		ssil.blur_shader.version_free(ssil.blur_shader_version);
		ssil.gather_shader.version_free(ssil.gather_shader_version);
		ssil.interleave_shader.version_free(ssil.interleave_shader_version);
		ssil.importance_map_shader.version_free(ssil.importance_map_shader_version);

		RD::get_singleton()->free_rid(ssil.importance_map_load_counter);
		RD::get_singleton()->free_rid(ssil.projection_uniform_buffer);
	}

	{
		// Cleanup SSAO
		for (int i = 0; i < SSAO_MAX; i++) {
			ssao.pipelines[i].free();
		}

		ssao.blur_shader.version_free(ssao.blur_shader_version);
		ssao.gather_shader.version_free(ssao.gather_shader_version);
		ssao.interleave_shader.version_free(ssao.interleave_shader_version);
		ssao.importance_map_shader.version_free(ssao.importance_map_shader_version);

		RD::get_singleton()->free_rid(ssao.importance_map_load_counter);
	}

	{
		for (int i = 0; i < GTAO_MAX; i++) {
			gtao.pipelines[i].free();
		}
		gtao.shader.version_free(gtao.shader_version);
		RD::get_singleton()->free_rid(gtao.point_sampler);
	}

	{
		cortao.prepass_pipeline.free();
		for (int i = 0; i < CORTAO_MAIN_MAX; i++) {
			cortao.main_pipelines[i].free();
		}
		for (int i = 0; i < CORTAO_FILTER_MAX; i++) {
			cortao.filter_pipelines[i].free();
		}
		cortao.prepass_shader.version_free(cortao.prepass_shader_version);
		cortao.main_shader.version_free(cortao.main_shader_version);
		cortao.filter_shader.version_free(cortao.filter_shader_version);
		RD::get_singleton()->free_rid(cortao.border_uint_sampler);
		RD::get_singleton()->free_rid(cortao.occluder_table);
	}

	{
		// Cleanup Subsurface scattering
		for (PipelineDeferredRD &pipeline : sss.pipelines) {
			pipeline.free();
		}
		for (PipelineDeferredRD &pipeline : sss.tiles_pipelines) {
			pipeline.free();
		}
		if (sss.tiles_buffer.is_valid()) {
			RD::get_singleton()->free_rid(sss.tiles_buffer);
			RD::get_singleton()->free_rid(sss.tiles_groups_buffer);
		}

		sss.tiles_shader.version_free(sss.tiles_shader_version);
		sss.shader.version_free(sss.shader_version);
	}

	singleton = nullptr;
}

/* SS Downsampler */

void SSEffects::downsample_depth(Ref<RenderSceneBuffersRD> p_render_buffers, uint32_t p_view, const Projection &p_projection) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	uint32_t view_count = p_render_buffers->get_view_count();
	Size2i full_screen_size = p_render_buffers->get_internal_size();
	Size2i size((full_screen_size.x + 1) / 2, (full_screen_size.y + 1) / 2);

	// Make sure our buffers exist, buffers are automatically cleared if view count or size changes.
	if (!p_render_buffers->has_texture(RB_SCOPE_SSDS, RB_LINEAR_DEPTH)) {
		p_render_buffers->create_texture(RB_SCOPE_SSDS, RB_LINEAR_DEPTH, RD::DATA_FORMAT_R16_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT, RD::TEXTURE_SAMPLES_1, size, view_count * 4, 5);
	}

	// Downsample and deinterleave the depth buffer for SSAO and SSIL
	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();

	int downsample_mode = SS_EFFECTS_DOWNSAMPLE;
	bool use_mips = ssao_quality > RSE::ENV_AO_QUALITY_MEDIUM || ssil_quality > RSE::ENV_SSIL_QUALITY_MEDIUM;

	if (ssao_quality == RSE::ENV_AO_QUALITY_VERY_LOW && ssil_quality == RSE::ENV_SSIL_QUALITY_VERY_LOW) {
		downsample_mode = SS_EFFECTS_DOWNSAMPLE_HALF;
	} else if (use_mips) {
		downsample_mode = SS_EFFECTS_DOWNSAMPLE_MIPMAP;
	}

	bool use_half_size = false;
	bool use_full_mips = false;

	if (ssao_half_size && ssil_half_size) {
		downsample_mode++;
		use_half_size = true;
	} else if (ssao_half_size != ssil_half_size) {
		if (use_mips) {
			downsample_mode = SS_EFFECTS_DOWNSAMPLE_FULL_MIPS;
			use_full_mips = true;
		} else {
			// Only need the first two mipmaps, but the cost to generate the next two is trivial
			// TODO investigate the benefit of a shader version to generate only 2 mips
			downsample_mode = SS_EFFECTS_DOWNSAMPLE_MIPMAP;
			use_mips = true;
		}
	}

	RID shader = ss_effects.downsample_shader.version_get_shader(ss_effects.downsample_shader_version, downsample_mode);
	int depth_index = use_half_size ? 1 : 0;

	RD::get_singleton()->draw_command_begin_label("Downsample Depth");

	RID downsample_uniform_set;
	if (use_mips) {
		// Grab our downsample uniform set from cache, these are automatically cleaned up if the depth textures are cleared.
		// This also ensures we can switch between left eye and right eye uniform sets without recreating the uniform twice a frame.
		thread_local LocalVector<RD::Uniform> u_depths;
		u_depths.clear();

		// Note, use_full_mips is true if either SSAO or SSIL uses half size, but the other full size and we're using mips.
		// That means we're filling all 5 levels.
		// In this scenario `depth_index` will be 0.
		for (int i = 0; i < (use_full_mips ? 4 : 3); i++) {
			RID depth_mipmap = p_render_buffers->get_texture_slice(RB_SCOPE_SSDS, RB_LINEAR_DEPTH, p_view * 4, depth_index + i + 1, 4, 1);

			RD::Uniform u_depth;
			u_depth.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u_depth.binding = i;
			u_depth.append_id(depth_mipmap);
			u_depths.push_back(u_depth);
		}

		// This before only used SS_EFFECTS_DOWNSAMPLE_MIPMAP or SS_EFFECTS_DOWNSAMPLE_FULL_MIPS
		downsample_uniform_set = uniform_set_cache->get_cache_vec(shader, 2, u_depths);
	}

	Projection correction;
	correction.set_depth_correction(false);
	Projection temp = correction * p_projection;

	float depth_linearize_mul = -temp.columns[3][2];
	float depth_linearize_add = temp.columns[2][2];
	if (depth_linearize_mul * depth_linearize_add < 0) {
		depth_linearize_add = -depth_linearize_add;
	}

	ss_effects.downsample_push_constant.orthogonal = p_projection.is_orthogonal();
	ss_effects.downsample_push_constant.z_near = depth_linearize_mul;
	ss_effects.downsample_push_constant.z_far = depth_linearize_add;
	if (ss_effects.downsample_push_constant.orthogonal) {
		ss_effects.downsample_push_constant.z_near = p_projection.get_z_near();
		ss_effects.downsample_push_constant.z_far = p_projection.get_z_far();
	}
	ss_effects.downsample_push_constant.pixel_size[0] = 1.0 / full_screen_size.x;
	ss_effects.downsample_push_constant.pixel_size[1] = 1.0 / full_screen_size.y;
	ss_effects.downsample_push_constant.radius_sq = 1.0;

	RID default_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	RID depth_texture = p_render_buffers->get_depth_texture(p_view);
	RID depth_mipmap = p_render_buffers->get_texture_slice(RB_SCOPE_SSDS, RB_LINEAR_DEPTH, p_view * 4, depth_index, 4, 1);

	RD::Uniform u_depth_buffer(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, depth_texture);
	RD::Uniform u_depth_mipmap(RD::UNIFORM_TYPE_IMAGE, 0, depth_mipmap);

	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ss_effects.pipelines[downsample_mode].get_rid());
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_depth_buffer), 0);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_depth_mipmap), 1);
	if (use_mips) {
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, downsample_uniform_set, 2);
	}
	RD::get_singleton()->compute_list_set_push_constant(compute_list, &ss_effects.downsample_push_constant, sizeof(SSEffectsDownsamplePushConstant));

	if (use_half_size) {
		size = Size2i(size.x >> 1, size.y >> 1).maxi(1);
	}

	RD::get_singleton()->compute_list_dispatch_threads(compute_list, size.x, size.y, 1);
	RD::get_singleton()->draw_command_end_label();
	RD::get_singleton()->compute_list_end();

	ss_effects.used_full_mips_last_frame = use_full_mips;
	ss_effects.used_half_size_last_frame = use_half_size;
	ss_effects.used_mips_last_frame = use_mips;
}

/* SSIL */

void SSEffects::ssil_set_quality(RSE::EnvironmentSSILQuality p_quality, bool p_half_size, float p_adaptive_target, int p_blur_passes, float p_fadeout_from, float p_fadeout_to) {
	ssil_quality = p_quality;
	ssil_half_size = p_half_size;
	ssil_adaptive_target = p_adaptive_target;
	ssil_blur_passes = p_blur_passes;
	ssil_fadeout_from = p_fadeout_from;
	ssil_fadeout_to = p_fadeout_to;
}

void SSEffects::gather_ssil(RD::ComputeListID p_compute_list, const RID *p_ssil_slices, const RID *p_edges_slices, const SSILSettings &p_settings, bool p_adaptive_base_pass, RID p_gather_uniform_set, RID p_importance_map_uniform_set, RID p_projection_uniform_set) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);

	RD::get_singleton()->compute_list_bind_uniform_set(p_compute_list, p_gather_uniform_set, 0);
	if ((ssil_quality == RSE::ENV_SSIL_QUALITY_ULTRA) && !p_adaptive_base_pass) {
		RD::get_singleton()->compute_list_bind_uniform_set(p_compute_list, p_importance_map_uniform_set, 1);
	}
	RD::get_singleton()->compute_list_bind_uniform_set(p_compute_list, p_projection_uniform_set, 3);

	RID shader = ssil.gather_shader.version_get_shader(ssil.gather_shader_version, p_settings.depth_ndc.y != 0.0f ? SSIL_VALIDATE_VARIANT : 0);

	for (int i = 0; i < 4; i++) {
		if ((ssil_quality == RSE::ENV_SSIL_QUALITY_VERY_LOW) && ((i == 1) || (i == 2))) {
			continue;
		}

		RD::Uniform u_ssil_slice(RD::UNIFORM_TYPE_IMAGE, 0, p_ssil_slices[i]);
		RD::Uniform u_edges_slice(RD::UNIFORM_TYPE_IMAGE, 1, p_edges_slices[i]);

		ssil.gather_push_constant.pass_coord_offset[0] = i % 2;
		ssil.gather_push_constant.pass_coord_offset[1] = i / 2;
		ssil.gather_push_constant.pass_uv_offset[0] = ((i % 2) - 0.0) / p_settings.full_screen_size.x;
		ssil.gather_push_constant.pass_uv_offset[1] = ((i / 2) - 0.0) / p_settings.full_screen_size.y;
		ssil.gather_push_constant.pass = i;
		RD::get_singleton()->compute_list_bind_uniform_set(p_compute_list, uniform_set_cache->get_cache(shader, 2, u_ssil_slice, u_edges_slice), 2);
		RD::get_singleton()->compute_list_set_push_constant(p_compute_list, &ssil.gather_push_constant, sizeof(SSILGatherPushConstant));

		Size2i size;
		// Calculate size same way as we created the buffer
		if (ssil_half_size) {
			size.x = (p_settings.full_screen_size.x + 3) / 4;
			size.y = (p_settings.full_screen_size.y + 3) / 4;
		} else {
			size.x = (p_settings.full_screen_size.x + 1) / 2;
			size.y = (p_settings.full_screen_size.y + 1) / 2;
		}

		RD::get_singleton()->compute_list_dispatch_threads(p_compute_list, size.x, size.y, 1);
	}
	RD::get_singleton()->compute_list_add_barrier(p_compute_list);
}

void SSEffects::ssil_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, SSILRenderBuffers &p_ssil_buffers, const SSILSettings &p_settings) {
	if (p_ssil_buffers.half_size != ssil_half_size) {
		p_render_buffers->clear_context(RB_SCOPE_SSIL);
	}

	p_ssil_buffers.half_size = ssil_half_size;
	if (p_ssil_buffers.half_size) {
		p_ssil_buffers.buffer_width = (p_settings.full_screen_size.x + 3) / 4;
		p_ssil_buffers.buffer_height = (p_settings.full_screen_size.y + 3) / 4;
		p_ssil_buffers.half_buffer_width = (p_settings.full_screen_size.x + 7) / 8;
		p_ssil_buffers.half_buffer_height = (p_settings.full_screen_size.y + 7) / 8;
	} else {
		p_ssil_buffers.buffer_width = (p_settings.full_screen_size.x + 1) / 2;
		p_ssil_buffers.buffer_height = (p_settings.full_screen_size.y + 1) / 2;
		p_ssil_buffers.half_buffer_width = (p_settings.full_screen_size.x + 3) / 4;
		p_ssil_buffers.half_buffer_height = (p_settings.full_screen_size.y + 3) / 4;
	}

	uint32_t view_count = p_render_buffers->get_view_count();
	Size2i full_size = Size2i(p_ssil_buffers.buffer_width, p_ssil_buffers.buffer_height);
	Size2i half_size = Size2i(p_ssil_buffers.half_buffer_width, p_ssil_buffers.half_buffer_height);

	// We create our intermediate and final results as render buffers.
	// These are automatically cached and cleaned up when our viewport resizes
	// or when our viewport gets destroyed.

	if (!p_render_buffers->has_texture(RB_SCOPE_SSIL, RB_FINAL)) { // We don't strictly have to check if it exists but we only want to clear it when we create it...
		RID final = p_render_buffers->create_texture(RB_SCOPE_SSIL, RB_FINAL, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT);
		RD::get_singleton()->texture_clear(final, Color(0, 0, 0, 0), 0, 1, 0, view_count);
	}

	// As we're not clearing these, and render buffers will return the cached texture if it already exists,
	// we don't first check has_texture here

	p_render_buffers->create_texture(RB_SCOPE_SSIL, RB_DEINTERLEAVED, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, full_size, 4 * view_count);
	p_render_buffers->create_texture(RB_SCOPE_SSIL, RB_DEINTERLEAVED_PONG, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, full_size, 4 * view_count);
	p_render_buffers->create_texture(RB_SCOPE_SSIL, RB_EDGES, RD::DATA_FORMAT_R8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, full_size, 4 * view_count);
	p_render_buffers->create_texture(RB_SCOPE_SSIL, RB_IMPORTANCE_MAP, RD::DATA_FORMAT_R8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, half_size);
	p_render_buffers->create_texture(RB_SCOPE_SSIL, RB_IMPORTANCE_PONG, RD::DATA_FORMAT_R8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, half_size);
}

void SSEffects::screen_space_indirect_lighting(Ref<RenderSceneBuffersRD> p_render_buffers, SSILRenderBuffers &p_ssil_buffers, uint32_t p_view, RID p_normal_buffer, const Projection &p_projection, const Projection &p_last_projection, const SSILSettings &p_settings) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	RD::get_singleton()->draw_command_begin_label("Process Screen-Space Indirect Lighting");

	// Obtain our (cached) buffer slices for the view we are rendering.
	const bool bounce_source = p_render_buffers->has_texture(RB_SCOPE_BOUNCE_SOURCE, RB_SOURCE);
	const StringName last_frame_scope = bounce_source ? RB_SCOPE_BOUNCE_SOURCE : RB_SCOPE_SSLF;
	const StringName last_frame_name = bounce_source ? RB_SOURCE : RB_LAST_FRAME;
	const uint32_t last_frame_mipmaps = MIN(6u, p_render_buffers->get_texture_format(last_frame_scope, last_frame_name).mipmaps);
	RID last_frame = p_render_buffers->get_texture_slice(last_frame_scope, last_frame_name, p_view, 0, 1, last_frame_mipmaps);
	RID deinterleaved = p_render_buffers->get_texture_slice(RB_SCOPE_SSIL, RB_DEINTERLEAVED, p_view * 4, 0, 4, 1);
	RID deinterleaved_pong = p_render_buffers->get_texture_slice(RB_SCOPE_SSIL, RB_DEINTERLEAVED_PONG, 4 * p_view, 0, 4, 1);
	RID edges = p_render_buffers->get_texture_slice(RB_SCOPE_SSIL, RB_EDGES, 4 * p_view, 0, 4, 1);
	RID importance_map = p_render_buffers->get_texture_slice(RB_SCOPE_SSIL, RB_IMPORTANCE_MAP, p_view, 0);
	RID importance_pong = p_render_buffers->get_texture_slice(RB_SCOPE_SSIL, RB_IMPORTANCE_PONG, p_view, 0);

	RID deinterleaved_slices[4];
	RID deinterleaved_pong_slices[4];
	RID edges_slices[4];
	for (uint32_t i = 0; i < 4; i++) {
		deinterleaved_slices[i] = p_render_buffers->get_texture_slice(RB_SCOPE_SSIL, RB_DEINTERLEAVED, p_view * 4 + i, 0);
		deinterleaved_pong_slices[i] = p_render_buffers->get_texture_slice(RB_SCOPE_SSIL, RB_DEINTERLEAVED_PONG, p_view * 4 + i, 0);
		edges_slices[i] = p_render_buffers->get_texture_slice(RB_SCOPE_SSIL, RB_EDGES, p_view * 4 + i, 0);
	}

	//Store projection info before starting the compute list
	SSILProjectionUniforms projection_uniforms;
	store_camera(p_last_projection, projection_uniforms.inv_last_frame_projection_matrix);

	RD::get_singleton()->buffer_update(ssil.projection_uniform_buffer, 0, sizeof(SSILProjectionUniforms), &projection_uniforms);

	memset(&ssil.gather_push_constant, 0, sizeof(SSILGatherPushConstant));

	const bool validate = p_settings.depth_ndc.y != 0.0f;
	const int variant = validate ? SSIL_VALIDATE_VARIANT : 0;
	const int validate_pipeline = validate ? int(SSIL_GATHER_VALIDATE) : 0;
	RID shader = ssil.gather_shader.version_get_shader(ssil.gather_shader_version, variant + SSIL_GATHER);
	RID default_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID default_mipmap_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	{
		RD::get_singleton()->draw_command_begin_label("Gather Samples");
		ssil.gather_push_constant.screen_size[0] = p_settings.full_screen_size.x;
		ssil.gather_push_constant.screen_size[1] = p_settings.full_screen_size.y;

		ssil.gather_push_constant.half_screen_pixel_size[0] = 2.0 / p_settings.full_screen_size.x;
		ssil.gather_push_constant.half_screen_pixel_size[1] = 2.0 / p_settings.full_screen_size.y;
		if (ssil_half_size) {
			ssil.gather_push_constant.half_screen_pixel_size[0] *= 2.0;
			ssil.gather_push_constant.half_screen_pixel_size[1] *= 2.0;
		}
		ssil.gather_push_constant.half_screen_pixel_size_x025[0] = ssil.gather_push_constant.half_screen_pixel_size[0] * 0.75;
		ssil.gather_push_constant.half_screen_pixel_size_x025[1] = ssil.gather_push_constant.half_screen_pixel_size[1] * 0.75;
		float tan_half_fov_x = 1.0 / p_projection.columns[0][0];
		float tan_half_fov_y = 1.0 / p_projection.columns[1][1];
		ssil.gather_push_constant.NDC_to_view_mul[0] = tan_half_fov_x * 2.0;
		ssil.gather_push_constant.NDC_to_view_mul[1] = tan_half_fov_y * -2.0;
		ssil.gather_push_constant.NDC_to_view_add[0] = tan_half_fov_x * -1.0;
		ssil.gather_push_constant.NDC_to_view_add[1] = tan_half_fov_y;
		ssil.gather_push_constant.z_near = p_projection.get_z_near();
		ssil.gather_push_constant.z_far = p_projection.get_z_far();
		ssil.gather_push_constant.is_orthogonal = p_projection.is_orthogonal();

		float ssil_radius = MAX(p_settings.radius, 1e-4f);
		ssil.gather_push_constant.radius = ssil_radius;
		float radius_near_limit = (ssil_radius * 1.2f);
		if (ssil_quality <= RSE::ENV_SSIL_QUALITY_LOW) {
			radius_near_limit *= 1.50f;

			if (ssil_quality == RSE::ENV_SSIL_QUALITY_VERY_LOW) {
				ssil.gather_push_constant.radius *= 0.8f;
			}
		}
		radius_near_limit /= tan_half_fov_y;
		ssil.gather_push_constant.intensity = p_settings.intensity * Math::PI;
		float ssil_fade_range = ssil_fadeout_to - ssil_fadeout_from;
		if (Math::is_zero_approx(ssil_fade_range)) {
			ssil.gather_push_constant.fade_out_mul = 0.0f;
			ssil.gather_push_constant.fade_out_add = 1.0f;
		} else {
			ssil.gather_push_constant.fade_out_mul = -1.0f / ssil_fade_range;
			ssil.gather_push_constant.fade_out_add = ssil_fadeout_from / ssil_fade_range + 1.0f;
		}
		ssil.gather_push_constant.inv_radius_near_limit = 1.0f / radius_near_limit;
		ssil.gather_push_constant.neg_inv_radius = -1.0 / ssil.gather_push_constant.radius;
		ssil.gather_push_constant.normal_rejection_amount = p_settings.normal_rejection;

		ssil.gather_push_constant.load_counter_avg_div = 9.0 / float((p_ssil_buffers.half_buffer_width) * (p_ssil_buffers.half_buffer_height) * 255);
		ssil.gather_push_constant.adaptive_sample_limit = ssil_adaptive_target;

		ssil.gather_push_constant.quality = MAX(0, ssil_quality - 1);
		ssil.gather_push_constant.size_multiplier = ssil_half_size ? 2 : 1;
		ssil.gather_push_constant.exposure = p_settings.exposure;
		ssil.gather_push_constant.depth_ndc[0] = p_settings.depth_ndc.x;
		ssil.gather_push_constant.depth_ndc[1] = p_settings.depth_ndc.y;

		// We are using our uniform cache so our uniform sets are automatically freed when our textures are freed.
		// It also ensures that we're reusing the right cached entry in a multiview situation without us having to
		// remember each instance of the uniform set.

		RID projection_uniform_set;
		{
			RD::Uniform u_last_frame;
			u_last_frame.uniform_type = RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE;
			u_last_frame.binding = 0;
			u_last_frame.append_id(default_mipmap_sampler);
			u_last_frame.append_id(last_frame);

			RD::Uniform u_projection;
			u_projection.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
			u_projection.binding = 1;
			u_projection.append_id(ssil.projection_uniform_buffer);

			RD::Uniform u_exposure(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, default_sampler, p_settings.exposure_texture);

			if (validate) {
				const StringName previous_name = p_render_buffers->has_texture(RB_SCOPE_SSDS, RB_LINEAR_DEPTH_PREVIOUS) ? RB_LINEAR_DEPTH_PREVIOUS : RB_LINEAR_DEPTH;
				RID previous_depth_view = p_render_buffers->get_texture_slice(RB_SCOPE_SSDS, previous_name, p_view * 4, ssil_half_size ? 1 : 0, 4, 4);
				RD::Uniform u_previous_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, ss_effects.mirror_sampler, previous_depth_view);
				projection_uniform_set = uniform_set_cache->get_cache(shader, 3, u_last_frame, u_projection, u_exposure, u_previous_depth);
			} else {
				projection_uniform_set = uniform_set_cache->get_cache(shader, 3, u_last_frame, u_projection, u_exposure);
			}
		}

		RID gather_uniform_set;
		{
			RID depth_texture_view = p_render_buffers->get_texture_slice(RB_SCOPE_SSDS, RB_LINEAR_DEPTH, p_view * 4, ssil_half_size ? 1 : 0, 4, 4);

			RD::Uniform u_depth_texture_view;
			u_depth_texture_view.uniform_type = RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE;
			u_depth_texture_view.binding = 0;
			u_depth_texture_view.append_id(ss_effects.mirror_sampler);
			u_depth_texture_view.append_id(depth_texture_view);

			RD::Uniform u_normal_buffer;
			u_normal_buffer.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u_normal_buffer.binding = 1;
			u_normal_buffer.append_id(p_normal_buffer);

			RD::Uniform u_gather_constants_buffer;
			u_gather_constants_buffer.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
			u_gather_constants_buffer.binding = 2;
			u_gather_constants_buffer.append_id(ss_effects.gather_constants_buffer);

			gather_uniform_set = uniform_set_cache->get_cache(shader, 0, u_depth_texture_view, u_normal_buffer, u_gather_constants_buffer);
		}

		RID importance_map_uniform_set;
		{
			RD::Uniform u_pong;
			u_pong.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u_pong.binding = 0;
			u_pong.append_id(deinterleaved_pong);

			RD::Uniform u_importance_map;
			u_importance_map.uniform_type = RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE;
			u_importance_map.binding = 1;
			u_importance_map.append_id(default_sampler);
			u_importance_map.append_id(importance_map);

			RD::Uniform u_load_counter;
			u_load_counter.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u_load_counter.binding = 2;
			u_load_counter.append_id(ssil.importance_map_load_counter);

			RID shader_adaptive = ssil.gather_shader.version_get_shader(ssil.gather_shader_version, variant + SSIL_GATHER_ADAPTIVE);
			importance_map_uniform_set = uniform_set_cache->get_cache(shader_adaptive, 1, u_pong, u_importance_map, u_load_counter);
		}

		if (ssil_quality == RSE::ENV_SSIL_QUALITY_ULTRA) {
			RD::get_singleton()->draw_command_begin_label("Generate Importance Map");
			ssil.importance_map_push_constant.half_screen_pixel_size[0] = 1.0 / p_ssil_buffers.buffer_width;
			ssil.importance_map_push_constant.half_screen_pixel_size[1] = 1.0 / p_ssil_buffers.buffer_height;
			ssil.importance_map_push_constant.intensity = p_settings.intensity * Math::PI;

			//base pass
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssil.pipelines[validate_pipeline + SSIL_GATHER_BASE].get_rid());
			gather_ssil(compute_list, deinterleaved_pong_slices, edges_slices, p_settings, true, gather_uniform_set, importance_map_uniform_set, projection_uniform_set);

			//generate importance map
			RID gen_imp_shader = ssil.importance_map_shader.version_get_shader(ssil.importance_map_shader_version, 0);
			RD::Uniform u_ssil_pong_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, deinterleaved_pong);
			RD::Uniform u_importance_map(RD::UNIFORM_TYPE_IMAGE, 0, importance_map);

			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssil.pipelines[SSIL_GENERATE_IMPORTANCE_MAP].get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(gen_imp_shader, 0, u_ssil_pong_with_sampler), 0);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(gen_imp_shader, 1, u_importance_map), 1);
			RD::get_singleton()->compute_list_set_push_constant(compute_list, &ssil.importance_map_push_constant, sizeof(SSILImportanceMapPushConstant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_ssil_buffers.half_buffer_width, p_ssil_buffers.half_buffer_height, 1);
			RD::get_singleton()->compute_list_end();
			compute_list = RD::get_singleton()->compute_list_begin();

			// process Importance Map A
			RID proc_imp_shader_a = ssil.importance_map_shader.version_get_shader(ssil.importance_map_shader_version, 1);
			RD::Uniform u_importance_map_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, importance_map);
			RD::Uniform u_importance_map_pong(RD::UNIFORM_TYPE_IMAGE, 0, importance_pong);

			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssil.pipelines[SSIL_PROCESS_IMPORTANCE_MAPA].get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(proc_imp_shader_a, 0, u_importance_map_with_sampler), 0);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(proc_imp_shader_a, 1, u_importance_map_pong), 1);
			RD::get_singleton()->compute_list_set_push_constant(compute_list, &ssil.importance_map_push_constant, sizeof(SSILImportanceMapPushConstant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_ssil_buffers.half_buffer_width, p_ssil_buffers.half_buffer_height, 1);
			RD::get_singleton()->compute_list_end();
			compute_list = RD::get_singleton()->compute_list_begin();

			// process Importance Map B
			RID proc_imp_shader_b = ssil.importance_map_shader.version_get_shader(ssil.importance_map_shader_version, 2);
			RD::Uniform u_importance_map_pong_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, importance_pong);

			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssil.pipelines[SSIL_PROCESS_IMPORTANCE_MAPB].get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(proc_imp_shader_b, 0, u_importance_map_pong_with_sampler), 0);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(proc_imp_shader_b, 1, u_importance_map), 1);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, ssil.counter_uniform_set, 2);
			RD::get_singleton()->compute_list_set_push_constant(compute_list, &ssil.importance_map_push_constant, sizeof(SSILImportanceMapPushConstant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_ssil_buffers.half_buffer_width, p_ssil_buffers.half_buffer_height, 1);
			RD::get_singleton()->compute_list_end();
			compute_list = RD::get_singleton()->compute_list_begin();

			RD::get_singleton()->draw_command_end_label(); // Importance Map

			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssil.pipelines[validate_pipeline + SSIL_GATHER_ADAPTIVE].get_rid());
		} else {
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssil.pipelines[validate_pipeline + SSIL_GATHER].get_rid());
		}

		gather_ssil(compute_list, deinterleaved_slices, edges_slices, p_settings, false, gather_uniform_set, importance_map_uniform_set, projection_uniform_set);
		RD::get_singleton()->draw_command_end_label(); //Gather
	}

	{
		RD::get_singleton()->draw_command_begin_label("Edge Aware Blur");
		ssil.blur_push_constant.edge_sharpness = 1.0 - p_settings.sharpness;
		ssil.blur_push_constant.half_screen_pixel_size[0] = 1.0 / p_ssil_buffers.buffer_width;
		ssil.blur_push_constant.half_screen_pixel_size[1] = 1.0 / p_ssil_buffers.buffer_height;

		int blur_passes = ssil_quality > RSE::ENV_SSIL_QUALITY_VERY_LOW ? ssil_blur_passes : 1;

		shader = ssil.blur_shader.version_get_shader(ssil.blur_shader_version, 0);

		for (int pass = 0; pass < blur_passes; pass++) {
			int blur_pipeline = SSIL_BLUR_PASS;
			if (ssil_quality > RSE::ENV_SSIL_QUALITY_VERY_LOW) {
				blur_pipeline = SSIL_BLUR_PASS_SMART;
				if (pass < blur_passes - 2) {
					blur_pipeline = SSIL_BLUR_PASS_WIDE;
				}
			}

			RID blur_shader = ssil.blur_shader.version_get_shader(ssil.blur_shader_version, blur_pipeline - SSIL_BLUR_PASS);

			for (int i = 0; i < 4; i++) {
				if ((ssil_quality == RSE::ENV_SSIL_QUALITY_VERY_LOW) && ((i == 1) || (i == 2))) {
					continue;
				}

				RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssil.pipelines[blur_pipeline].get_rid());
				if (pass % 2 == 0) {
					if (ssil_quality == RSE::ENV_SSIL_QUALITY_VERY_LOW) {
						RD::Uniform u_ssil_slice(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, deinterleaved_slices[i]);
						RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 0, u_ssil_slice), 0);
					} else {
						RD::Uniform u_ssil_slice(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, ss_effects.mirror_sampler, deinterleaved_slices[i]);
						RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 0, u_ssil_slice), 0);
					}

					RD::Uniform u_ssil_pong_slice(RD::UNIFORM_TYPE_IMAGE, 0, deinterleaved_pong_slices[i]);
					RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 1, u_ssil_pong_slice), 1);
				} else {
					if (ssil_quality == RSE::ENV_SSIL_QUALITY_VERY_LOW) {
						RD::Uniform u_ssil_pong_slice(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, deinterleaved_pong_slices[i]);
						RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 0, u_ssil_pong_slice), 0);
					} else {
						RD::Uniform u_ssil_pong_slice(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, ss_effects.mirror_sampler, deinterleaved_pong_slices[i]);
						RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 0, u_ssil_pong_slice), 0);
					}

					RD::Uniform u_ssil_slice(RD::UNIFORM_TYPE_IMAGE, 0, deinterleaved_slices[i]);
					RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 1, u_ssil_slice), 1);
				}

				RD::Uniform u_edges_slice(RD::UNIFORM_TYPE_IMAGE, 0, edges_slices[i]);
				RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 2, u_edges_slice), 2);

				RD::get_singleton()->compute_list_set_push_constant(compute_list, &ssil.blur_push_constant, sizeof(SSILBlurPushConstant));

				// Use the size of the actual buffer we're processing here or we won't cover the entire image.
				int x_groups = p_ssil_buffers.buffer_width;
				int y_groups = p_ssil_buffers.buffer_height;

				RD::get_singleton()->compute_list_dispatch_threads(compute_list, x_groups, y_groups, 1);
			}

			RD::get_singleton()->compute_list_end();
			compute_list = RD::get_singleton()->compute_list_begin();
		}

		RD::get_singleton()->draw_command_end_label(); // Blur
	}

	{
		RD::get_singleton()->draw_command_begin_label("Interleave Buffers");
		ssil.interleave_push_constant.inv_sharpness = 1.0 - p_settings.sharpness;
		ssil.interleave_push_constant.pixel_size[0] = 1.0 / p_settings.full_screen_size.x;
		ssil.interleave_push_constant.pixel_size[1] = 1.0 / p_settings.full_screen_size.y;
		ssil.interleave_push_constant.size_modifier = uint32_t(ssil_half_size ? 4 : 2);

		int interleave_pipeline = SSIL_INTERLEAVE_HALF;
		if (ssil_quality == RSE::ENV_SSIL_QUALITY_LOW) {
			interleave_pipeline = SSIL_INTERLEAVE;
		} else if (ssil_quality >= RSE::ENV_SSIL_QUALITY_MEDIUM) {
			interleave_pipeline = SSIL_INTERLEAVE_SMART;
		}

		shader = ssil.interleave_shader.version_get_shader(ssil.interleave_shader_version, 0);

		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssil.pipelines[interleave_pipeline].get_rid());

		RID final = p_render_buffers->get_texture_slice(RB_SCOPE_SSIL, RB_FINAL, p_view, 0);
		RD::Uniform u_destination(RD::UNIFORM_TYPE_IMAGE, 0, final);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_destination), 0);

		if (ssil_quality > RSE::ENV_SSIL_QUALITY_VERY_LOW && ssil_blur_passes % 2 == 0) {
			RD::Uniform u_ssil(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, deinterleaved);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_ssil), 1);
		} else {
			RD::Uniform u_ssil_pong(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, deinterleaved_pong);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_ssil_pong), 1);
		}

		RD::Uniform u_edges(RD::UNIFORM_TYPE_IMAGE, 0, edges);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 2, u_edges), 2);

		RD::get_singleton()->compute_list_set_push_constant(compute_list, &ssil.interleave_push_constant, sizeof(SSILInterleavePushConstant));

		RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_settings.full_screen_size.x, p_settings.full_screen_size.y, 1);
		RD::get_singleton()->draw_command_end_label(); // Interleave
	}

	RD::get_singleton()->draw_command_end_label(); // SSIL

	RD::get_singleton()->compute_list_end();

	int zero[1] = { 0 };
	RD::get_singleton()->buffer_update(ssil.importance_map_load_counter, 0, sizeof(uint32_t), &zero);
}

void SSEffects::ssil_store_previous_depth(Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (!p_render_buffers->has_texture(RB_SCOPE_SSDS, RB_LINEAR_DEPTH)) {
		return;
	}
	const RD::TextureFormat format = p_render_buffers->get_texture_format(RB_SCOPE_SSDS, RB_LINEAR_DEPTH);
	if (!p_render_buffers->has_texture(RB_SCOPE_SSDS, RB_LINEAR_DEPTH_PREVIOUS)) {
		p_render_buffers->create_texture(RB_SCOPE_SSDS, RB_LINEAR_DEPTH_PREVIOUS, format.format, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT, RD::TEXTURE_SAMPLES_1, Size2i(format.width, format.height), format.array_layers, format.mipmaps);
	}
	RID source = p_render_buffers->get_texture(RB_SCOPE_SSDS, RB_LINEAR_DEPTH);
	RID destination = p_render_buffers->get_texture(RB_SCOPE_SSDS, RB_LINEAR_DEPTH_PREVIOUS);
	for (uint32_t m = 0; m < format.mipmaps; m++) {
		Vector3 size(MAX(1u, format.width >> m), MAX(1u, format.height >> m), 1);
		for (uint32_t layer = 0; layer < format.array_layers; layer++) {
			RD::get_singleton()->texture_copy(source, destination, Vector3(), Vector3(), size, m, m, layer, layer);
		}
	}
}

/* SSAO */

void SSEffects::ssao_set_quality(RSE::EnvironmentAOQuality p_quality, bool p_half_size, float p_adaptive_target, int p_blur_passes, float p_fadeout_from, float p_fadeout_to) {
	ssao_quality = p_quality;
	ssao_half_size = p_half_size;
	ssao_adaptive_target = p_adaptive_target;
	ssao_blur_passes = p_blur_passes;
	ssao_fadeout_from = p_fadeout_from;
	ssao_fadeout_to = p_fadeout_to;
}

void SSEffects::gather_ssao(RD::ComputeListID p_compute_list, const RID *p_ao_slices, const SSAOSettings &p_settings, bool p_adaptive_base_pass, RID p_gather_uniform_set, RID p_importance_map_uniform_set) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);

	RD::get_singleton()->compute_list_bind_uniform_set(p_compute_list, p_gather_uniform_set, 0);
	if ((ssao_quality == RSE::ENV_AO_QUALITY_ULTRA) && !p_adaptive_base_pass) {
		RD::get_singleton()->compute_list_bind_uniform_set(p_compute_list, p_importance_map_uniform_set, 1);
	}

	RID shader = ssao.gather_shader.version_get_shader(ssao.gather_shader_version, 1); //

	for (int i = 0; i < 4; i++) {
		if ((ssao_quality == RSE::ENV_AO_QUALITY_VERY_LOW) && ((i == 1) || (i == 2))) {
			continue;
		}

		RD::Uniform u_ao_slice(RD::UNIFORM_TYPE_IMAGE, 0, p_ao_slices[i]);

		ssao.gather_push_constant.pass_coord_offset[0] = i % 2;
		ssao.gather_push_constant.pass_coord_offset[1] = i / 2;
		ssao.gather_push_constant.pass_uv_offset[0] = ((i % 2) - 0.0) / p_settings.full_screen_size.x;
		ssao.gather_push_constant.pass_uv_offset[1] = ((i / 2) - 0.0) / p_settings.full_screen_size.y;
		ssao.gather_push_constant.pass = i;
		RD::get_singleton()->compute_list_bind_uniform_set(p_compute_list, uniform_set_cache->get_cache(shader, 2, u_ao_slice), 2);
		RD::get_singleton()->compute_list_set_push_constant(p_compute_list, &ssao.gather_push_constant, sizeof(SSAOGatherPushConstant));

		Size2i size;
		// Make sure we use the same size as with which our buffer was created
		if (ssao_half_size) {
			size.x = (p_settings.full_screen_size.x + 3) / 4;
			size.y = (p_settings.full_screen_size.y + 3) / 4;
		} else {
			size.x = (p_settings.full_screen_size.x + 1) / 2;
			size.y = (p_settings.full_screen_size.y + 1) / 2;
		}

		RD::get_singleton()->compute_list_dispatch_threads(p_compute_list, size.x, size.y, 1);
	}
	RD::get_singleton()->compute_list_add_barrier(p_compute_list);
}

void SSEffects::ssao_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, SSAORenderBuffers &p_ssao_buffers, const SSAOSettings &p_settings) {
	if (p_ssao_buffers.half_size != ssao_half_size) {
		p_render_buffers->clear_context(RB_SCOPE_SSAO);
	}

	p_ssao_buffers.half_size = ssao_half_size;
	if (ssao_half_size) {
		p_ssao_buffers.buffer_width = (p_settings.full_screen_size.x + 3) / 4;
		p_ssao_buffers.buffer_height = (p_settings.full_screen_size.y + 3) / 4;
		p_ssao_buffers.half_buffer_width = (p_settings.full_screen_size.x + 7) / 8;
		p_ssao_buffers.half_buffer_height = (p_settings.full_screen_size.y + 7) / 8;
	} else {
		p_ssao_buffers.buffer_width = (p_settings.full_screen_size.x + 1) / 2;
		p_ssao_buffers.buffer_height = (p_settings.full_screen_size.y + 1) / 2;
		p_ssao_buffers.half_buffer_width = (p_settings.full_screen_size.x + 3) / 4;
		p_ssao_buffers.half_buffer_height = (p_settings.full_screen_size.y + 3) / 4;
	}

	uint32_t view_count = p_render_buffers->get_view_count();
	Size2i full_size = Size2i(p_ssao_buffers.buffer_width, p_ssao_buffers.buffer_height);
	Size2i half_size = Size2i(p_ssao_buffers.half_buffer_width, p_ssao_buffers.half_buffer_height);

	// As we're not clearing these, and render buffers will return the cached texture if it already exists,
	// we don't first check has_texture here

	p_render_buffers->create_texture(RB_SCOPE_SSAO, RB_DEINTERLEAVED, RD::DATA_FORMAT_R8G8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, full_size, 4 * view_count);
	p_render_buffers->create_texture(RB_SCOPE_SSAO, RB_DEINTERLEAVED_PONG, RD::DATA_FORMAT_R8G8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, full_size, 4 * view_count);
	p_render_buffers->create_texture(RB_SCOPE_SSAO, RB_IMPORTANCE_MAP, RD::DATA_FORMAT_R8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, half_size);
	p_render_buffers->create_texture(RB_SCOPE_SSAO, RB_IMPORTANCE_PONG, RD::DATA_FORMAT_R8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, half_size);
	p_render_buffers->create_texture(RB_SCOPE_SSAO, RB_FINAL, RD::DATA_FORMAT_R8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1);
}

void SSEffects::generate_ssao(Ref<RenderSceneBuffersRD> p_render_buffers, SSAORenderBuffers &p_ssao_buffers, uint32_t p_view, RID p_normal_buffer, const Projection &p_projection, const SSAOSettings &p_settings) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	// Obtain our (cached) buffer slices for the view we are rendering.
	RID ao_deinterleaved = p_render_buffers->get_texture_slice(RB_SCOPE_SSAO, RB_DEINTERLEAVED, p_view * 4, 0, 4, 1);
	RID ao_pong = p_render_buffers->get_texture_slice(RB_SCOPE_SSAO, RB_DEINTERLEAVED_PONG, p_view * 4, 0, 4, 1);
	RID importance_map = p_render_buffers->get_texture_slice(RB_SCOPE_SSAO, RB_IMPORTANCE_MAP, p_view, 0);
	RID importance_pong = p_render_buffers->get_texture_slice(RB_SCOPE_SSAO, RB_IMPORTANCE_PONG, p_view, 0);
	RID ao_final = p_render_buffers->get_texture_slice(RB_SCOPE_SSAO, RB_FINAL, p_view, 0);

	RID ao_deinterleaved_slices[4];
	RID ao_pong_slices[4];
	for (uint32_t i = 0; i < 4; i++) {
		ao_deinterleaved_slices[i] = p_render_buffers->get_texture_slice(RB_SCOPE_SSAO, RB_DEINTERLEAVED, p_view * 4 + i, 0);
		ao_pong_slices[i] = p_render_buffers->get_texture_slice(RB_SCOPE_SSAO, RB_DEINTERLEAVED_PONG, p_view * 4 + i, 0);
	}

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	memset(&ssao.gather_push_constant, 0, sizeof(SSAOGatherPushConstant));
	/* FIRST PASS */

	RID shader = ssao.gather_shader.version_get_shader(ssao.gather_shader_version, SSAO_GATHER);
	RID default_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	RD::get_singleton()->draw_command_begin_label("Process Screen-Space Ambient Occlusion");
	/* SECOND PASS */
	// Sample SSAO
	{
		RD::get_singleton()->draw_command_begin_label("Gather Samples");
		ssao.gather_push_constant.screen_size[0] = p_settings.full_screen_size.x;
		ssao.gather_push_constant.screen_size[1] = p_settings.full_screen_size.y;

		ssao.gather_push_constant.half_screen_pixel_size[0] = 2.0 / p_settings.full_screen_size.x;
		ssao.gather_push_constant.half_screen_pixel_size[1] = 2.0 / p_settings.full_screen_size.y;
		if (ssao_half_size) {
			ssao.gather_push_constant.half_screen_pixel_size[0] *= 2.0;
			ssao.gather_push_constant.half_screen_pixel_size[1] *= 2.0;
		}
		ssao.gather_push_constant.half_screen_pixel_size_x025[0] = ssao.gather_push_constant.half_screen_pixel_size[0] * 0.75;
		ssao.gather_push_constant.half_screen_pixel_size_x025[1] = ssao.gather_push_constant.half_screen_pixel_size[1] * 0.75;
		float tan_half_fov_x = 1.0 / p_projection.columns[0][0];
		float tan_half_fov_y = 1.0 / p_projection.columns[1][1];
		ssao.gather_push_constant.NDC_to_view_mul[0] = tan_half_fov_x * 2.0;
		ssao.gather_push_constant.NDC_to_view_mul[1] = tan_half_fov_y * -2.0;
		ssao.gather_push_constant.NDC_to_view_add[0] = tan_half_fov_x * -1.0;
		ssao.gather_push_constant.NDC_to_view_add[1] = tan_half_fov_y;
		ssao.gather_push_constant.is_orthogonal = p_projection.is_orthogonal();

		float ssao_radius = MAX(p_settings.radius, 1e-4f);
		ssao.gather_push_constant.radius = ssao_radius;
		float radius_near_limit = (ssao_radius * 1.2f);
		if (ssao_quality <= RSE::ENV_AO_QUALITY_LOW) {
			radius_near_limit *= 1.50f;

			if (ssao_quality == RSE::ENV_AO_QUALITY_VERY_LOW) {
				ssao.gather_push_constant.radius *= 0.8f;
			}
		}
		radius_near_limit /= tan_half_fov_y;
		ssao.gather_push_constant.intensity = p_settings.intensity;
		ssao.gather_push_constant.shadow_power = p_settings.power;
		ssao.gather_push_constant.shadow_clamp = 0.98;
		float ssao_fade_range = ssao_fadeout_to - ssao_fadeout_from;
		if (Math::is_zero_approx(ssao_fade_range)) {
			ssao.gather_push_constant.fade_out_mul = 0.0f;
			ssao.gather_push_constant.fade_out_add = 1.0f;
		} else {
			ssao.gather_push_constant.fade_out_mul = -1.0f / ssao_fade_range;
			ssao.gather_push_constant.fade_out_add = ssao_fadeout_from / ssao_fade_range + 1.0f;
		}
		ssao.gather_push_constant.horizon_angle_threshold = p_settings.horizon;
		ssao.gather_push_constant.inv_radius_near_limit = 1.0f / radius_near_limit;
		ssao.gather_push_constant.neg_inv_radius = -1.0 / ssao.gather_push_constant.radius;

		ssao.gather_push_constant.load_counter_avg_div = 9.0 / float((p_ssao_buffers.half_buffer_width) * (p_ssao_buffers.half_buffer_height) * 255);
		ssao.gather_push_constant.adaptive_sample_limit = ssao_adaptive_target;

		ssao.gather_push_constant.detail_intensity = p_settings.detail;
		ssao.gather_push_constant.quality = MAX(0, ssao_quality - 1);
		ssao.gather_push_constant.size_multiplier = ssao_half_size ? 2 : 1;

		// We are using our uniform cache so our uniform sets are automatically freed when our textures are freed.
		// It also ensures that we're reusing the right cached entry in a multiview situation without us having to
		// remember each instance of the uniform set.
		RID gather_uniform_set;
		{
			RID depth_texture_view = p_render_buffers->get_texture_slice(RB_SCOPE_SSDS, RB_LINEAR_DEPTH, p_view * 4, ssao_half_size ? 1 : 0, 4, 4);

			RD::Uniform u_depth_texture_view;
			u_depth_texture_view.uniform_type = RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE;
			u_depth_texture_view.binding = 0;
			u_depth_texture_view.append_id(ss_effects.mirror_sampler);
			u_depth_texture_view.append_id(depth_texture_view);

			RD::Uniform u_normal_buffer;
			u_normal_buffer.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u_normal_buffer.binding = 1;
			u_normal_buffer.append_id(p_normal_buffer);

			RD::Uniform u_gather_constants_buffer;
			u_gather_constants_buffer.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
			u_gather_constants_buffer.binding = 2;
			u_gather_constants_buffer.append_id(ss_effects.gather_constants_buffer);

			gather_uniform_set = uniform_set_cache->get_cache(shader, 0, u_depth_texture_view, u_normal_buffer, u_gather_constants_buffer);
		}

		RID importance_map_uniform_set;
		{
			RD::Uniform u_pong;
			u_pong.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u_pong.binding = 0;
			u_pong.append_id(ao_pong);

			RD::Uniform u_importance_map;
			u_importance_map.uniform_type = RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE;
			u_importance_map.binding = 1;
			u_importance_map.append_id(default_sampler);
			u_importance_map.append_id(importance_map);

			RD::Uniform u_load_counter;
			u_load_counter.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u_load_counter.binding = 2;
			u_load_counter.append_id(ssao.importance_map_load_counter);

			RID shader_adaptive = ssao.gather_shader.version_get_shader(ssao.gather_shader_version, SSAO_GATHER_ADAPTIVE);
			importance_map_uniform_set = uniform_set_cache->get_cache(shader_adaptive, 1, u_pong, u_importance_map, u_load_counter);
		}

		if (ssao_quality == RSE::ENV_AO_QUALITY_ULTRA) {
			RD::get_singleton()->draw_command_begin_label("Generate Importance Map");
			ssao.importance_map_push_constant.half_screen_pixel_size[0] = 1.0 / p_ssao_buffers.buffer_width;
			ssao.importance_map_push_constant.half_screen_pixel_size[1] = 1.0 / p_ssao_buffers.buffer_height;
			ssao.importance_map_push_constant.intensity = p_settings.intensity;
			ssao.importance_map_push_constant.power = p_settings.power;

			//base pass
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssao.pipelines[SSAO_GATHER_BASE].get_rid());
			gather_ssao(compute_list, ao_pong_slices, p_settings, true, gather_uniform_set, RID());

			//generate importance map
			RID gen_imp_shader = ssao.importance_map_shader.version_get_shader(ssao.importance_map_shader_version, 0);
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssao.pipelines[SSAO_GENERATE_IMPORTANCE_MAP].get_rid());

			RD::Uniform u_ao_pong_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, ao_pong);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(gen_imp_shader, 0, u_ao_pong_with_sampler), 0);

			RD::Uniform u_importance_map(RD::UNIFORM_TYPE_IMAGE, 0, importance_map);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(gen_imp_shader, 1, u_importance_map), 1);

			RD::get_singleton()->compute_list_set_push_constant(compute_list, &ssao.importance_map_push_constant, sizeof(SSAOImportanceMapPushConstant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_ssao_buffers.half_buffer_width, p_ssao_buffers.half_buffer_height, 1);
			RD::get_singleton()->compute_list_end();
			compute_list = RD::get_singleton()->compute_list_begin();

			//process importance map A
			RID proc_imp_shader_a = ssao.importance_map_shader.version_get_shader(ssao.importance_map_shader_version, 1);
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssao.pipelines[SSAO_PROCESS_IMPORTANCE_MAPA].get_rid());

			RD::Uniform u_importance_map_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, importance_map);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(proc_imp_shader_a, 0, u_importance_map_with_sampler), 0);

			RD::Uniform u_importance_map_pong(RD::UNIFORM_TYPE_IMAGE, 0, importance_pong);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(proc_imp_shader_a, 1, u_importance_map_pong), 1);

			RD::get_singleton()->compute_list_set_push_constant(compute_list, &ssao.importance_map_push_constant, sizeof(SSAOImportanceMapPushConstant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_ssao_buffers.half_buffer_width, p_ssao_buffers.half_buffer_height, 1);
			RD::get_singleton()->compute_list_end();
			compute_list = RD::get_singleton()->compute_list_begin();

			//process Importance Map B
			RID proc_imp_shader_b = ssao.importance_map_shader.version_get_shader(ssao.importance_map_shader_version, 2);
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssao.pipelines[SSAO_PROCESS_IMPORTANCE_MAPB].get_rid());

			RD::Uniform u_importance_map_pong_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, importance_pong);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(proc_imp_shader_b, 0, u_importance_map_pong_with_sampler), 0);

			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(proc_imp_shader_b, 1, u_importance_map), 1);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, ssao.counter_uniform_set, 2);
			RD::get_singleton()->compute_list_set_push_constant(compute_list, &ssao.importance_map_push_constant, sizeof(SSAOImportanceMapPushConstant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_ssao_buffers.half_buffer_width, p_ssao_buffers.half_buffer_height, 1);
			RD::get_singleton()->compute_list_end();
			compute_list = RD::get_singleton()->compute_list_begin();

			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssao.pipelines[SSAO_GATHER_ADAPTIVE].get_rid());
			RD::get_singleton()->draw_command_end_label(); // Importance Map
		} else {
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssao.pipelines[SSAO_GATHER].get_rid());
		}

		gather_ssao(compute_list, ao_deinterleaved_slices, p_settings, false, gather_uniform_set, importance_map_uniform_set);
		RD::get_singleton()->draw_command_end_label(); // Gather SSAO
	}

	//	/* THIRD PASS */
	//	// Blur
	//
	{
		RD::get_singleton()->draw_command_begin_label("Edge-Aware Blur");
		ssao.blur_push_constant.edge_sharpness = 1.0 - p_settings.sharpness;
		ssao.blur_push_constant.half_screen_pixel_size[0] = 1.0 / p_ssao_buffers.buffer_width;
		ssao.blur_push_constant.half_screen_pixel_size[1] = 1.0 / p_ssao_buffers.buffer_height;

		int blur_passes = ssao_quality > RSE::ENV_AO_QUALITY_VERY_LOW ? ssao_blur_passes : 1;

		shader = ssao.blur_shader.version_get_shader(ssao.blur_shader_version, 0);

		for (int pass = 0; pass < blur_passes; pass++) {
			int blur_pipeline = SSAO_BLUR_PASS;
			if (ssao_quality > RSE::ENV_AO_QUALITY_VERY_LOW) {
				if (pass < blur_passes - 2) {
					blur_pipeline = SSAO_BLUR_PASS_WIDE;
				} else {
					blur_pipeline = SSAO_BLUR_PASS_SMART;
				}
			}

			for (int i = 0; i < 4; i++) {
				if ((ssao_quality == RSE::ENV_AO_QUALITY_VERY_LOW) && ((i == 1) || (i == 2))) {
					continue;
				}

				RID blur_shader = ssao.blur_shader.version_get_shader(ssao.blur_shader_version, blur_pipeline - SSAO_BLUR_PASS);
				RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssao.pipelines[blur_pipeline].get_rid());
				if (pass % 2 == 0) {
					if (ssao_quality == RSE::ENV_AO_QUALITY_VERY_LOW) {
						RD::Uniform u_ao_slices_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, ao_deinterleaved_slices[i]);
						RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 0, u_ao_slices_with_sampler), 0);
					} else {
						RD::Uniform u_ao_slices_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, ss_effects.mirror_sampler, ao_deinterleaved_slices[i]);
						RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 0, u_ao_slices_with_sampler), 0);
					}

					RD::Uniform u_ao_pong_slices(RD::UNIFORM_TYPE_IMAGE, 0, ao_pong_slices[i]);
					RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 1, u_ao_pong_slices), 1);
				} else {
					if (ssao_quality == RSE::ENV_AO_QUALITY_VERY_LOW) {
						RD::Uniform u_ao_pong_slices_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, ao_pong_slices[i]);
						RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 0, u_ao_pong_slices_with_sampler), 0);
					} else {
						RD::Uniform u_ao_pong_slices_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, ss_effects.mirror_sampler, ao_pong_slices[i]);
						RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 0, u_ao_pong_slices_with_sampler), 0);
					}

					RD::Uniform u_ao_slices(RD::UNIFORM_TYPE_IMAGE, 0, ao_deinterleaved_slices[i]);
					RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(blur_shader, 1, u_ao_slices), 1);
				}
				RD::get_singleton()->compute_list_set_push_constant(compute_list, &ssao.blur_push_constant, sizeof(SSAOBlurPushConstant));

				RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_ssao_buffers.buffer_width, p_ssao_buffers.buffer_height, 1);
			}

			RD::get_singleton()->compute_list_end();
			compute_list = RD::get_singleton()->compute_list_begin();
		}
		RD::get_singleton()->draw_command_end_label(); // Blur
	}

	/* FOURTH PASS */
	// Interleave buffers
	// back to full size
	{
		RD::get_singleton()->draw_command_begin_label("Interleave Buffers");
		ssao.interleave_push_constant.inv_sharpness = 1.0 - p_settings.sharpness;
		ssao.interleave_push_constant.pixel_size[0] = 1.0 / p_settings.full_screen_size.x;
		ssao.interleave_push_constant.pixel_size[1] = 1.0 / p_settings.full_screen_size.y;
		ssao.interleave_push_constant.size_modifier = uint32_t(ssao_half_size ? 4 : 2);

		shader = ssao.interleave_shader.version_get_shader(ssao.interleave_shader_version, 0);

		int interleave_pipeline = SSAO_INTERLEAVE_HALF;
		if (ssao_quality == RSE::ENV_AO_QUALITY_LOW) {
			interleave_pipeline = SSAO_INTERLEAVE;
		} else if (ssao_quality >= RSE::ENV_AO_QUALITY_MEDIUM) {
			interleave_pipeline = SSAO_INTERLEAVE_SMART;
		}

		RID interleave_shader = ssao.interleave_shader.version_get_shader(ssao.interleave_shader_version, interleave_pipeline - SSAO_INTERLEAVE);
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssao.pipelines[interleave_pipeline].get_rid());

		RD::Uniform u_upscale_buffer(RD::UNIFORM_TYPE_IMAGE, 0, ao_final);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(interleave_shader, 0, u_upscale_buffer), 0);

		if (ssao_quality > RSE::ENV_AO_QUALITY_VERY_LOW && ssao_blur_passes % 2 == 0) {
			RD::Uniform u_ao(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, ao_deinterleaved);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(interleave_shader, 1, u_ao), 1);
		} else {
			RD::Uniform u_ao(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, ao_pong);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(interleave_shader, 1, u_ao), 1);
		}

		RD::get_singleton()->compute_list_set_push_constant(compute_list, &ssao.interleave_push_constant, sizeof(SSAOInterleavePushConstant));

		RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_settings.full_screen_size.x, p_settings.full_screen_size.y, 1);
		RD::get_singleton()->draw_command_end_label(); // Interleave
	}
	RD::get_singleton()->draw_command_end_label(); //SSAO
	RD::get_singleton()->compute_list_end();

	int zero[1] = { 0 };
	RD::get_singleton()->buffer_update(ssao.importance_map_load_counter, 0, sizeof(uint32_t), &zero);
}

bool SSEffects::gtao_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, GTAORenderBuffers &p_gtao_buffers, const GTAOSettings &p_settings) {
	Size2i work_size = p_settings.full_screen_size;
	if (p_settings.half_size) {
		work_size = Size2i((work_size.x + 1) / 2, (work_size.y + 1) / 2);
	}

	if (MAX(work_size.x, work_size.y) < (1 << (GTAO_DEPTH_MIPMAPS - 1))) {
		if (p_render_buffers->has_texture(RB_SCOPE_GTAO, RB_GTAO_DEPTH)) {
			p_render_buffers->clear_context(RB_SCOPE_GTAO);
		}
		if (p_render_buffers->has_texture(RB_SCOPE_SSAO, RB_FINAL)) {
			p_render_buffers->clear_context(RB_SCOPE_SSAO);
		}
		p_gtao_buffers = GTAORenderBuffers();
		return false;
	}

	if (p_gtao_buffers.half_size != p_settings.half_size || p_gtao_buffers.bent_normals != p_settings.bent_normals || p_gtao_buffers.normals_from_depth != p_settings.normals_from_depth || p_gtao_buffers.work_size != work_size) {
		p_render_buffers->clear_context(RB_SCOPE_GTAO);
	}
	p_gtao_buffers.half_size = p_settings.half_size;
	p_gtao_buffers.bent_normals = p_settings.bent_normals;
	p_gtao_buffers.normals_from_depth = p_settings.normals_from_depth;
	p_gtao_buffers.work_size = work_size;

	if (p_render_buffers->has_texture(RB_SCOPE_SSAO, RB_DEINTERLEAVED)) {
		p_render_buffers->clear_context(RB_SCOPE_SSAO);
	}

	const uint32_t usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	p_render_buffers->create_texture(RB_SCOPE_GTAO, RB_GTAO_DEPTH, RD::DATA_FORMAT_R32_SFLOAT, usage_bits, RD::TEXTURE_SAMPLES_1, work_size, 0, GTAO_DEPTH_MIPMAPS);
	if (!p_settings.normals_from_depth || p_settings.bent_normals) {
		p_render_buffers->create_texture(RB_SCOPE_GTAO, RB_GTAO_NORMAL, RD::DATA_FORMAT_R32_UINT, usage_bits, RD::TEXTURE_SAMPLES_1, work_size);
	}
	p_render_buffers->create_texture(RB_SCOPE_GTAO, RB_GTAO_TERM, RD::DATA_FORMAT_R32_UINT, usage_bits, RD::TEXTURE_SAMPLES_1, work_size);
	p_render_buffers->create_texture(RB_SCOPE_GTAO, RB_GTAO_TERM_PONG, RD::DATA_FORMAT_R32_UINT, usage_bits, RD::TEXTURE_SAMPLES_1, work_size);
	p_render_buffers->create_texture(RB_SCOPE_GTAO, RB_EDGES, RD::DATA_FORMAT_R8_UNORM, usage_bits, RD::TEXTURE_SAMPLES_1, work_size);
	if (p_settings.bent_normals) {
		p_render_buffers->create_texture(RB_SCOPE_GTAO, RB_GTAO_BENT_NORMAL, RD::DATA_FORMAT_R8G8B8A8_UNORM, usage_bits, RD::TEXTURE_SAMPLES_1);
	}
	p_render_buffers->create_texture(RB_SCOPE_SSAO, RB_FINAL, RD::DATA_FORMAT_R8_UNORM, usage_bits, RD::TEXTURE_SAMPLES_1);
	return true;
}

void SSEffects::generate_gtao(Ref<RenderSceneBuffersRD> p_render_buffers, GTAORenderBuffers &p_gtao_buffers, uint32_t p_view, RID p_normal_buffer, const Projection &p_projection, const GTAOSettings &p_settings) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);

	const Size2i work_size = p_gtao_buffers.work_size;
	const Size2i full_size = p_settings.full_screen_size;
	const bool half_size = p_gtao_buffers.half_size;
	const bool bent_normals = p_gtao_buffers.bent_normals;
	const bool normals_from_depth = p_settings.normals_from_depth && !bent_normals;

	GTAOPushConstant push_constant;
	memset(&push_constant, 0, sizeof(GTAOPushConstant));
	push_constant.viewport_size[0] = work_size.x;
	push_constant.viewport_size[1] = work_size.y;
	push_constant.viewport_pixel_size[0] = 1.0f / work_size.x;
	push_constant.viewport_pixel_size[1] = 1.0f / work_size.y;

	Projection correction;
	correction.set_depth_correction(false);
	Projection temp = correction * p_projection;
	float depth_linearize_mul = -temp.columns[3][2];
	float depth_linearize_add = temp.columns[2][2];
	if (depth_linearize_mul * depth_linearize_add < 0) {
		depth_linearize_add = -depth_linearize_add;
	}
	push_constant.depth_unpack_consts[0] = depth_linearize_mul;
	push_constant.depth_unpack_consts[1] = depth_linearize_add;

	float tan_half_fov_x = 1.0f / p_projection.columns[0][0];
	float tan_half_fov_y = 1.0f / p_projection.columns[1][1];
	push_constant.camera_tan_half_fov[0] = tan_half_fov_x;
	push_constant.camera_tan_half_fov[1] = tan_half_fov_y;
	push_constant.ndc_to_view_mul[0] = tan_half_fov_x * 2.0f;
	push_constant.ndc_to_view_mul[1] = tan_half_fov_y * -2.0f;
	push_constant.ndc_to_view_add[0] = tan_half_fov_x * -1.0f;
	push_constant.ndc_to_view_add[1] = tan_half_fov_y;
	push_constant.ndc_to_view_mul_x_pixel_size[0] = push_constant.ndc_to_view_mul[0] * push_constant.viewport_pixel_size[0];
	push_constant.ndc_to_view_mul_x_pixel_size[1] = push_constant.ndc_to_view_mul[1] * push_constant.viewport_pixel_size[1];

	push_constant.effect_radius = p_settings.radius;
	push_constant.effect_falloff_range = 0.615f;
	push_constant.radius_multiplier = 1.457f;
	push_constant.thin_surface_relief = CLAMP(GLOBAL_GET_CACHED(float, "rendering/environment/gtao/thin_surface_relief"), 0.0f, 1.0f);
	push_constant.final_value_power = MAX(2.2f * (p_settings.power / 1.5f) * (p_settings.intensity / 2.0f), 0.01f);
	push_constant.denoise_blur_beta = p_settings.denoise_passes == 0 ? 1e4f : 1.2f;
	push_constant.sample_distribution_power = 2.0f;
	push_constant.thin_occluder_compensation = CLAMP(GLOBAL_GET_CACHED(float, "rendering/environment/gtao/thin_occluder_compensation"), 0.0f, 0.7f);
	push_constant.depth_mip_sampling_offset = 3.30f;
	push_constant.noise_index = p_settings.denoise_passes > 0 ? int32_t(p_settings.noise_index % 64) : 0;

	push_constant.slice_count = p_settings.slices;
	push_constant.steps_per_slice = p_settings.steps;
	push_constant.full_size[0] = full_size.x;
	push_constant.full_size[1] = full_size.y;
	push_constant.full_pixel_size[0] = 1.0f / full_size.x;
	push_constant.full_pixel_size[1] = 1.0f / full_size.y;

	RID depth_texture = p_render_buffers->get_depth_texture(p_view);
	RID working_depth = p_render_buffers->get_texture_slice(RB_SCOPE_GTAO, RB_GTAO_DEPTH, p_view, 0, 1, GTAO_DEPTH_MIPMAPS);
	RID working_normal = normals_from_depth ? RID() : p_render_buffers->get_texture_slice(RB_SCOPE_GTAO, RB_GTAO_NORMAL, p_view, 0);
	RID edges = p_render_buffers->get_texture_slice(RB_SCOPE_GTAO, RB_EDGES, p_view, 0);
	RID terms[2] = {
		p_render_buffers->get_texture_slice(RB_SCOPE_GTAO, RB_GTAO_TERM, p_view, 0),
		p_render_buffers->get_texture_slice(RB_SCOPE_GTAO, RB_GTAO_TERM_PONG, p_view, 0)
	};
	RID ao_final = p_render_buffers->get_texture_slice(RB_SCOPE_SSAO, RB_FINAL, p_view, 0);

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->draw_command_begin_label("Process GTAO");

	{
		const GTAOMode mode = normals_from_depth ? (half_size ? GTAO_PREFILTER_HALF_DEPTH_NORMALS : GTAO_PREFILTER_DEPTH_NORMALS) : (half_size ? GTAO_PREFILTER_HALF : GTAO_PREFILTER);
		RID shader = gtao.shader.version_get_shader(gtao.shader_version, mode);

		RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, gtao.point_sampler, depth_texture);
		RD::Uniform u_normal(RD::UNIFORM_TYPE_IMAGE, 1, p_normal_buffer);

		thread_local LocalVector<RD::Uniform> u_outputs;
		u_outputs.clear();
		for (uint32_t i = 0; i < GTAO_DEPTH_MIPMAPS; i++) {
			u_outputs.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, i, p_render_buffers->get_texture_slice(RB_SCOPE_GTAO, RB_GTAO_DEPTH, p_view, i)));
		}
		if (!normals_from_depth) {
			u_outputs.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 5, working_normal));
		}

		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, gtao.pipelines[mode].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, normals_from_depth ? uniform_set_cache->get_cache(shader, 0, u_depth) : uniform_set_cache->get_cache(shader, 0, u_depth, u_normal), 0);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache_vec(shader, 1, u_outputs), 1);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(GTAOPushConstant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, (work_size.x + 1) / 2, (work_size.y + 1) / 2, 1);
		RD::get_singleton()->compute_list_end();
		compute_list = RD::get_singleton()->compute_list_begin();
	}

	{
		const GTAOMode mode = bent_normals ? GTAO_MAIN_BENT : (normals_from_depth ? GTAO_MAIN_DEPTH_NORMALS : GTAO_MAIN);
		RID shader = gtao.shader.version_get_shader(gtao.shader_version, mode);

		RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, gtao.point_sampler, working_depth);
		RD::Uniform u_normal(RD::UNIFORM_TYPE_IMAGE, 1, working_normal);
		RD::Uniform u_term(RD::UNIFORM_TYPE_IMAGE, 0, terms[0]);
		RD::Uniform u_edges(RD::UNIFORM_TYPE_IMAGE, 1, edges);

		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, gtao.pipelines[mode].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, normals_from_depth ? uniform_set_cache->get_cache(shader, 0, u_depth) : uniform_set_cache->get_cache(shader, 0, u_depth, u_normal), 0);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_term, u_edges), 1);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(GTAOPushConstant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, work_size.x, work_size.y, 1);
		RD::get_singleton()->compute_list_end();
		compute_list = RD::get_singleton()->compute_list_begin();
	}

	const int denoise_passes = MAX(1, p_settings.denoise_passes);
	RID bent_normal = bent_normals ? p_render_buffers->get_texture_slice(RB_SCOPE_GTAO, RB_GTAO_BENT_NORMAL, p_view, 0) : RID();
	auto bind_final_outputs = [&](RID p_shader) {
		RD::Uniform u_ao(RD::UNIFORM_TYPE_IMAGE, 0, ao_final);
		RID set = bent_normals ? uniform_set_cache->get_cache(p_shader, 1, u_ao, RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 1, bent_normal)) : uniform_set_cache->get_cache(p_shader, 1, u_ao);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, set, 1);
	};
	{
		const GTAOMode denoise_mode = bent_normals ? GTAO_DENOISE_BENT : GTAO_DENOISE;
		RID denoise_shader = gtao.shader.version_get_shader(gtao.shader_version, denoise_mode);
		for (int i = 0; i < denoise_passes; i++) {
			const bool final_resolve = !half_size && i == denoise_passes - 1;
			const GTAOMode pass_mode = final_resolve ? (bent_normals ? GTAO_DENOISE_FINAL_BENT : GTAO_DENOISE_FINAL) : denoise_mode;
			RID shader = final_resolve ? gtao.shader.version_get_shader(gtao.shader_version, pass_mode) : denoise_shader;
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, gtao.pipelines[pass_mode].get_rid());
			RD::Uniform u_term(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, gtao.point_sampler, terms[i % 2]);
			RD::Uniform u_edges(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, gtao.point_sampler, edges);
			push_constant.final_apply = i == denoise_passes - 1;
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_term, u_edges), 0);
			if (final_resolve) {
				bind_final_outputs(shader);
			} else {
				RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 0, terms[(i + 1) % 2])), 1);
			}
			RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(GTAOPushConstant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, (work_size.x + 1) / 2, work_size.y, 1);
			if (!final_resolve) {
				RD::get_singleton()->compute_list_end();
				compute_list = RD::get_singleton()->compute_list_begin();
			}
		}
	}

	if (half_size) {
		const GTAOMode mode = bent_normals ? GTAO_RESOLVE_HALF_BENT : (normals_from_depth ? GTAO_RESOLVE_HALF_DEPTH_NORMALS : GTAO_RESOLVE_HALF);
		RID shader = gtao.shader.version_get_shader(gtao.shader_version, mode);
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, gtao.pipelines[mode].get_rid());
		RD::Uniform u_term(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, gtao.point_sampler, terms[denoise_passes % 2]);
		RD::Uniform u_working_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, gtao.point_sampler, working_depth);
		RD::Uniform u_source_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, gtao.point_sampler, depth_texture);
		RID inputs = normals_from_depth ? uniform_set_cache->get_cache(shader, 0, u_term, u_working_depth, u_source_depth) : uniform_set_cache->get_cache(shader, 0, u_term, u_working_depth, RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 2, working_normal), u_source_depth, RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 4, p_normal_buffer));
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, inputs, 0);
		bind_final_outputs(shader);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(GTAOPushConstant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, full_size.x, full_size.y, 1);
	}

	RD::get_singleton()->draw_command_end_label();
	RD::get_singleton()->compute_list_end();
}

bool SSEffects::cortao_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, CORTAORenderBuffers &p_cortao_buffers, const CORTAOSettings &p_settings) {
	const Size2i size = p_settings.full_screen_size;
	const int largest = MAX(size.x, size.y);
	if (largest < 16 || largest > 0xFFFF) {
		if (p_render_buffers->has_texture(RB_SCOPE_CORTAO, RB_CORTAO_PACKED)) {
			p_render_buffers->clear_context(RB_SCOPE_CORTAO);
		}
		if (p_render_buffers->has_texture(RB_SCOPE_SSAO, RB_FINAL)) {
			p_render_buffers->clear_context(RB_SCOPE_SSAO);
		}
		p_cortao_buffers = CORTAORenderBuffers();
		return false;
	}

	const uint32_t mipmaps = MIN(uint32_t(CORTAO_MAX_MIPMAPS), Math::nearest_shift(uint32_t(largest)));
	const bool filter = p_settings.filter > 0;

	if (p_cortao_buffers.size != size || p_cortao_buffers.mipmaps != mipmaps || p_cortao_buffers.filter != filter) {
		p_render_buffers->clear_context(RB_SCOPE_CORTAO);
	}
	p_cortao_buffers.size = size;
	p_cortao_buffers.mipmaps = mipmaps;
	p_cortao_buffers.filter = filter;

	if (p_render_buffers->has_texture(RB_SCOPE_SSAO, RB_DEINTERLEAVED)) {
		p_render_buffers->clear_context(RB_SCOPE_SSAO);
	}

	const uint32_t usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	p_render_buffers->create_texture(RB_SCOPE_CORTAO, RB_CORTAO_PACKED, RD::DATA_FORMAT_R32_UINT, usage_bits, RD::TEXTURE_SAMPLES_1, size, 0, mipmaps);
	if (filter) {
		p_render_buffers->create_texture(RB_SCOPE_CORTAO, RB_CORTAO_RAW, RD::DATA_FORMAT_R8_UNORM, usage_bits, RD::TEXTURE_SAMPLES_1, size);
	}
	p_render_buffers->create_texture(RB_SCOPE_SSAO, RB_FINAL, RD::DATA_FORMAT_R8_UNORM, usage_bits, RD::TEXTURE_SAMPLES_1);
	return true;
}

void SSEffects::generate_cortao(Ref<RenderSceneBuffersRD> p_render_buffers, CORTAORenderBuffers &p_cortao_buffers, uint32_t p_view, RID p_normal_buffer, const Projection &p_projection, const CORTAOSettings &p_settings) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);

	const Size2i size = p_cortao_buffers.size;
	const uint32_t mipmaps = p_cortao_buffers.mipmaps;
	const bool filter = p_cortao_buffers.filter;
	const uint32_t packed_resolution = uint32_t(size.x) | (uint32_t(size.y) << 16u);
	const float final_power = MAX((p_settings.power / 1.5f) * (p_settings.intensity / 2.0f), 0.01f);

	Projection correction;
	correction.set_depth_correction(false);
	const Projection temp = correction * p_projection;
	const float depth_a = temp.columns[2][2];
	const float depth_b = temp.columns[3][2];
	ERR_FAIL_COND(Math::is_zero_approx(depth_b));

	CORTAOPrepassPushConstant prepass_push;
	memset(&prepass_push, 0, sizeof(CORTAOPrepassPushConstant));
	prepass_push.packed_resolution = packed_resolution;
	prepass_push.depth_scale = 1.0f / depth_b;
	prepass_push.depth_offset = depth_a / depth_b;
	prepass_push.random_seed = p_settings.random_seed;
	prepass_push.mip_count = mipmaps;

	const Projection inverse = p_projection.inverse();
	const float proj_x = p_projection.columns[0][0];
	const float proj_y = p_projection.columns[1][1];
	const float proj_offset_x = p_projection.columns[2][0];
	const float proj_offset_y = p_projection.columns[2][1];
	const float inv_x = inverse.columns[0][0];
	const float inv_y = inverse.columns[1][1];
	const float inv_offset_x = inverse.columns[3][0];
	const float inv_offset_y = inverse.columns[3][1];
	const float max_apparent_circle_radius = inv_y * p_settings.screen_radius * 2.0f;

	CORTAOMainPushConstant main_push;
	memset(&main_push, 0, sizeof(CORTAOMainPushConstant));
	main_push.packed_resolution = packed_resolution;
	main_push.random_seed = p_settings.random_seed;
	main_push.normal_bias = inv_x / float(size.x) * float(Math::SQRT2);
	main_push.radius = p_settings.radius;
	main_push.unproject_params[0] = 2.0f * inv_x;
	main_push.unproject_params[1] = -2.0f * inv_y;
	main_push.unproject_params[2] = -inv_x + inv_offset_x;
	main_push.unproject_params[3] = inv_y + inv_offset_y;
	main_push.projection_params[0] = 0.5f * proj_x;
	main_push.projection_params[1] = -0.5f * proj_y;
	main_push.projection_params[2] = -0.5f + 0.5f * proj_offset_x;
	main_push.projection_params[3] = -0.5f - 0.5f * proj_offset_y;
	main_push.max_apparent_circle_radius_coefficient = max_apparent_circle_radius / Math::sqrt(max_apparent_circle_radius * max_apparent_circle_radius + 1.0f);
	main_push.mip_bias = Math::log2(proj_y * float(size.y) * 0.5f) + p_settings.mip_bias;
	main_push.inverse_max_slope_compensation = 1.0f / MAX(p_settings.max_slope_compensation, 0.001f);
	main_push.backface_threshold = p_settings.backface_threshold;
	main_push.backface_boost = p_settings.backface_boost;
	main_push.final_power = final_power;
	main_push.apply_power = filter ? 0 : 1;

	CORTAOFilterPushConstant filter_push;
	memset(&filter_push, 0, sizeof(CORTAOFilterPushConstant));
	filter_push.packed_resolution = packed_resolution;
	filter_push.depth_sensitivity = p_settings.filter_depth_sensitivity;
	filter_push.normal_sensitivity = p_settings.filter_normal_sensitivity;
	filter_push.final_power = final_power;

	RID depth_texture = p_render_buffers->get_depth_texture(p_view);
	RID packed_mips = p_render_buffers->get_texture_slice(RB_SCOPE_CORTAO, RB_CORTAO_PACKED, p_view, 0, 1, mipmaps);
	RID packed_base = p_render_buffers->get_texture_slice(RB_SCOPE_CORTAO, RB_CORTAO_PACKED, p_view, 0);
	RID ao_final = p_render_buffers->get_texture_slice(RB_SCOPE_SSAO, RB_FINAL, p_view, 0);
	RID ao_raw = filter ? p_render_buffers->get_texture_slice(RB_SCOPE_CORTAO, RB_CORTAO_RAW, p_view, 0) : ao_final;

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->draw_command_begin_label("Process CORTAO");

	{
		RID shader = cortao.prepass_shader.version_get_shader(cortao.prepass_shader_version, 0);

		RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, gtao.point_sampler, depth_texture);
		RD::Uniform u_normal(RD::UNIFORM_TYPE_IMAGE, 1, p_normal_buffer);

		thread_local LocalVector<RD::Uniform> u_outputs;
		u_outputs.clear();
		for (uint32_t i = 0; i < CORTAO_MAX_MIPMAPS; i++) {
			u_outputs.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, i, p_render_buffers->get_texture_slice(RB_SCOPE_CORTAO, RB_CORTAO_PACKED, p_view, MIN(i, mipmaps - 1))));
		}

		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, cortao.prepass_pipeline.get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_depth, u_normal), 0);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache_vec(shader, 1, u_outputs), 1);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &prepass_push, sizeof(CORTAOPrepassPushConstant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, size.x, size.y, 1);
		RD::get_singleton()->compute_list_end();
		compute_list = RD::get_singleton()->compute_list_begin();
	}

	{
		const int mode = CLAMP(p_settings.quality, 0, int(CORTAO_MAIN_MAX) - 1);
		RID shader = cortao.main_shader.version_get_shader(cortao.main_shader_version, mode);

		RD::Uniform u_packed(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, cortao.border_uint_sampler, packed_mips);
		RD::Uniform u_normal(RD::UNIFORM_TYPE_IMAGE, 1, p_normal_buffer);
		RD::Uniform u_table(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, gtao.point_sampler, cortao.occluder_table);
		RD::Uniform u_output(RD::UNIFORM_TYPE_IMAGE, 0, ao_raw);

		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, cortao.main_pipelines[mode].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_packed, u_normal, u_table), 0);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_output), 1);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &main_push, sizeof(CORTAOMainPushConstant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, size.x, size.y, 1);
	}

	if (filter) {
		RD::get_singleton()->compute_list_end();
		compute_list = RD::get_singleton()->compute_list_begin();

		const int mode = (p_settings.filter >= 2 ? CORTAO_FILTER_LARGE : CORTAO_FILTER_SMALL) + (p_settings.filter_symmetry ? 1 : 0);
		RID shader = cortao.filter_shader.version_get_shader(cortao.filter_shader_version, mode);

		RD::Uniform u_packed(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, cortao.border_uint_sampler, packed_base);
		RD::Uniform u_ao(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, gtao.point_sampler, ao_raw);
		RD::Uniform u_output(RD::UNIFORM_TYPE_IMAGE, 0, ao_final);

		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, cortao.filter_pipelines[mode].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_packed, u_ao), 0);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_output), 1);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &filter_push, sizeof(CORTAOFilterPushConstant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, (size.x + 1) / 2, (size.y + 1) / 2, 1);
	}

	RD::get_singleton()->draw_command_end_label();
	RD::get_singleton()->compute_list_end();
}

/* Screen Space Reflection */

void SSEffects::ssr_set_half_size(bool p_half_size) {
	ssr_half_size = p_half_size;
}

RID SSEffects::ssr_get_output(Ref<RenderSceneBuffersRD> p_render_buffers, const SSRRenderBuffers &p_ssr_buffers) const {
	if (!p_ssr_buffers.output_valid) {
		return RID();
	}
	const StringName name = p_ssr_buffers.stochastic ? (p_ssr_buffers.history_index ? RB_SSR_OUTPUT_1 : RB_SSR_OUTPUT_0) : (p_ssr_buffers.half_size ? RB_FINAL : RB_SSR);
	return p_render_buffers->has_texture(RB_SCOPE_SSR, name) ? p_render_buffers->get_texture(RB_SCOPE_SSR, name) : RID();
}

void SSEffects::ssr_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, SSRRenderBuffers &p_ssr_buffers, const RD::DataFormat p_color_format) {
	const bool stochastic = GLOBAL_GET_CACHED(int, "rendering/environment/screen_space_reflection/backend") == 1;
	const uint32_t rays = CLAMP(GLOBAL_GET_CACHED(int, "rendering/environment/screen_space_reflection/stochastic/rays_per_pixel"), 1, 4);
	const bool unified_hiz = is_unified_hiz_enabled();
	if (p_ssr_buffers.half_size != ssr_half_size || p_ssr_buffers.stochastic != stochastic || p_ssr_buffers.rays != rays || p_ssr_buffers.unified_hiz != unified_hiz) {
		p_render_buffers->clear_context(RB_SCOPE_SSR);
	}
	p_ssr_buffers.stochastic = stochastic;
	p_ssr_buffers.rays = rays;
	p_ssr_buffers.unified_hiz = unified_hiz;

	Vector2i internal_size = p_render_buffers->get_internal_size();
	p_ssr_buffers.size = ssr_half_size ? Size2i(MAX(1, internal_size.width / 2), MAX(1, internal_size.height / 2)) : internal_size;

	p_ssr_buffers.mipmaps = _depth_pyramid_mipmaps(p_ssr_buffers.size);

	p_ssr_buffers.half_size = ssr_half_size;

	uint32_t view_count = p_render_buffers->get_view_count();

	if (!unified_hiz) {
		if (ssr_half_size) {
			p_render_buffers->create_texture(RB_SCOPE_SSR, RB_NORMAL_ROUGHNESS, RD::DATA_FORMAT_R8G8B8A8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, p_ssr_buffers.size, view_count);
		}
		p_render_buffers->create_texture(RB_SCOPE_SSR, RB_HIZ, RD::DATA_FORMAT_R32_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, p_ssr_buffers.size, view_count, p_ssr_buffers.mipmaps);
	}

	if (stochastic) {
		const Size2i ray_size(p_ssr_buffers.size.width * rays, p_ssr_buffers.size.height);
		p_render_buffers->create_texture(RB_SCOPE_SSR, RB_SSR_RAY_RADIANCE, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, ray_size, view_count);
		p_render_buffers->create_texture(RB_SCOPE_SSR, RB_SSR_RAY_HIT, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, ray_size, view_count);
		p_render_buffers->create_texture(RB_SCOPE_SSR, RB_SSR_RESOLVED, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, internal_size, view_count);
		p_render_buffers->create_texture(RB_SCOPE_SSR, RB_SSR_RESOLVED_INFO, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, internal_size, view_count);
		const StringName outputs[2] = { RB_SSR_OUTPUT_0, RB_SSR_OUTPUT_1 };
		const StringName lengths[2] = { RB_SSR_HISTORY_LENGTH_0, RB_SSR_HISTORY_LENGTH_1 };
		for (int i = 0; i < 2; i++) {
			if (!p_render_buffers->has_texture(RB_SCOPE_SSR, outputs[i])) {
				RID output = p_render_buffers->create_texture(RB_SCOPE_SSR, outputs[i], RD::DATA_FORMAT_R16G16B16A16_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT, RD::TEXTURE_SAMPLES_1, internal_size, view_count);
				RD::get_singleton()->texture_clear(output, Color(0, 0, 0, 0), 0, 1, 0, view_count);
				RID length = p_render_buffers->create_texture(RB_SCOPE_SSR, lengths[i], RD::DATA_FORMAT_R8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT, RD::TEXTURE_SAMPLES_1, internal_size, view_count);
				RD::get_singleton()->texture_clear(length, Color(0, 0, 0, 0), 0, 1, 0, view_count);
			}
		}
		return;
	}

	p_render_buffers->create_texture(RB_SCOPE_SSR, RB_SSR, p_color_format, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, p_ssr_buffers.size, view_count, p_ssr_buffers.mipmaps);
	p_render_buffers->create_texture(RB_SCOPE_SSR, RB_MIP_LEVEL, RD::DATA_FORMAT_R8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, p_ssr_buffers.size, view_count);

	if (ssr_half_size) {
		p_render_buffers->create_texture(RB_SCOPE_SSR, RB_FINAL, p_color_format, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, internal_size, view_count);
	}
}

uint32_t SSEffects::_depth_pyramid_mipmaps(const Size2i &p_size) {
	uint32_t cur_width = p_size.width;
	uint32_t cur_height = p_size.height;
	uint32_t mipmaps = 1;

	while (cur_width > 1 && cur_height > 1) {
		if (cur_width > 1) {
			cur_width /= 2;
		}
		if (cur_height > 1) {
			cur_height /= 2;
		}
		++mipmaps;
	}
	return mipmaps;
}

void SSEffects::_update_scene_data_ubo(RID &r_ubo, uint32_t p_view_count, const Projection *p_projections, const Projection *p_reprojections, const Vector3 *p_eye_offsets, const Projection *p_prev_projections, const Transform3D &p_cur_to_prev) {
	ScreenSpaceReflectionSceneData scene_data;

	if (r_ubo.is_null()) {
		r_ubo = RD::get_singleton()->uniform_buffer_create(sizeof(ScreenSpaceReflectionSceneData));
	}

	Projection correction;
	correction.set_depth_correction(true);

	for (uint32_t v = 0; v < p_view_count; v++) {
		Projection projection = correction * p_projections[v];

		store_camera(projection, scene_data.projection[v]);
		store_camera(projection.inverse(), scene_data.inv_projection[v]);
		store_camera(p_reprojections[v], scene_data.reprojection[v]);
		scene_data.eye_offset[v][0] = p_eye_offsets[v].x;
		scene_data.eye_offset[v][1] = p_eye_offsets[v].y;
		scene_data.eye_offset[v][2] = p_eye_offsets[v].z;
		scene_data.eye_offset[v][3] = 0.0f;
		store_camera(p_prev_projections ? p_prev_projections[v].inverse() : projection.inverse(), scene_data.prev_inv_projection[v]);
	}
	store_camera(Projection(p_cur_to_prev), scene_data.cur_to_prev);

	RD::get_singleton()->buffer_update(r_ubo, 0, sizeof(ScreenSpaceReflectionSceneData), &scene_data);
}

void SSEffects::screen_space_reflection(Ref<RenderSceneBuffersRD> p_render_buffers, SSRRenderBuffers &p_ssr_buffers, const RID *p_normal_roughness_slices, int p_max_steps, float p_fade_in, float p_fade_out, float p_tolerance, const Projection *p_projections, const Projection *p_reprojections, const Vector3 *p_eye_offsets, RendererRD::CopyEffects &p_copy_effects, float p_exposure, RID p_exposure_texture, const SSRTemporalData &p_temporal) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	uint32_t view_count = p_render_buffers->get_view_count();
	_update_scene_data_ubo(ssr.ubo, view_count, p_projections, p_reprojections, p_eye_offsets, p_temporal.prev_projections, p_temporal.cur_to_prev);

	RID linear_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	const DepthPyramidBinding hiz_binding = _build_depth_pyramid(p_render_buffers, RB_SCOPE_SSR, p_ssr_buffers.size, p_ssr_buffers.mipmaps, ssr_half_size, p_normal_roughness_slices, p_copy_effects, "SSR");
	if (hiz_binding.hiz_scope == StringName()) {
		p_ssr_buffers.output_valid = false;
		return;
	}
	p_ssr_buffers.output_valid = true;
	p_ssr_buffers.hiz_scope = hiz_binding.hiz_scope;
	p_ssr_buffers.normal_scope = hiz_binding.normal_scope;
	p_ssr_buffers.hiz_base_mip = hiz_binding.hiz_base_mip;

	if (p_ssr_buffers.stochastic) {
		screen_space_reflection_stochastic(p_render_buffers, p_ssr_buffers, p_normal_roughness_slices, p_max_steps, p_fade_in, p_fade_out, p_tolerance, p_projections, p_exposure, p_exposure_texture, p_temporal);
		return;
	}

	RENDER_TIMESTAMP("SSR Main");
	RD::get_singleton()->draw_command_begin_label("SSR Main");

	const bool validate_source = p_temporal.validate_source && p_render_buffers->has_texture(RB_SCOPE_REFLECTION_SOURCE, RB_SOURCE);
	RID ssr_shader = ssr.ssr_shader.version_get_shader(ssr.ssr_shader_version, validate_source ? 1 : 0);

	for (uint32_t v = 0; v < view_count; v++) {
		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();

		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, (validate_source ? ssr.ssr_validate_pipeline : ssr.ssr_pipeline).get_rid());

		ScreenSpaceReflectionPushConstant push_constant;
		push_constant.screen_size[0] = p_ssr_buffers.size.width;
		push_constant.screen_size[1] = p_ssr_buffers.size.height;
		push_constant.mipmaps = p_ssr_buffers.mipmaps;
		push_constant.num_steps = p_max_steps;
		push_constant.curve_fade_in = p_fade_in;
		push_constant.distance_fade = p_fade_out;
		push_constant.depth_tolerance = p_tolerance;
		push_constant.orthogonal = p_projections[v].is_orthogonal();
		push_constant.view_index = v;
		push_constant.exposure = p_exposure;

		RID last_frame_texture;
		if (p_render_buffers->has_texture(RB_SCOPE_REFLECTION_SOURCE, RB_SOURCE)) {
			last_frame_texture = p_render_buffers->get_texture_slice(RB_SCOPE_REFLECTION_SOURCE, RB_SOURCE, v, ssr_half_size ? 1 : 0);
		} else {
			last_frame_texture = p_render_buffers->get_texture_slice(RB_SCOPE_SSLF, RB_LAST_FRAME, v, 0);
			if (ssr_half_size && RD::get_singleton()->texture_size(last_frame_texture) != p_ssr_buffers.size) {
				// SSIL is likely also enabled. The texture we need is in the second mipmap in this case.
				last_frame_texture = p_render_buffers->get_texture_slice(RB_SCOPE_SSLF, RB_LAST_FRAME, v, 1);
			}
		}

		RID hiz_texture = p_render_buffers->get_texture_slice(hiz_binding.hiz_scope, RB_HIZ, v, hiz_binding.hiz_base_mip, 1, p_ssr_buffers.mipmaps);
		RID normal_roughness_texture = ssr_half_size ? p_render_buffers->get_texture_slice(hiz_binding.normal_scope, RB_NORMAL_ROUGHNESS, v, 0) : p_normal_roughness_slices[v];
		RID ssr_texture = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR, v, 0);
		RID mip_level_texture = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_MIP_LEVEL, v, 0);

		RD::Uniform u_last_frame(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, linear_sampler, last_frame_texture);
		RD::Uniform u_hiz(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, nearest_sampler, hiz_texture);
		RD::Uniform u_normal_roughness(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, nearest_sampler, normal_roughness_texture);
		RD::Uniform u_ssr(RD::UNIFORM_TYPE_IMAGE, 3, ssr_texture);
		RD::Uniform u_mip_level(RD::UNIFORM_TYPE_IMAGE, 4, mip_level_texture);
		RD::Uniform u_scene_data(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 5, ssr.ubo);
		RD::Uniform u_exposure(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, nearest_sampler, p_exposure_texture);
		if (validate_source) {
			RD::Uniform u_previous_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, nearest_sampler, p_render_buffers->get_texture_slice(RB_SCOPE_REFLECTION_SOURCE, RB_SOURCE, v, p_ssr_buffers.source_depth_mip));
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(ssr_shader, 0, u_last_frame, u_hiz, u_normal_roughness, u_ssr, u_mip_level, u_scene_data, u_exposure, u_previous_depth), 0);
		} else {
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(ssr_shader, 0, u_last_frame, u_hiz, u_normal_roughness, u_ssr, u_mip_level, u_scene_data, u_exposure), 0);
		}

		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_ssr_buffers.size.width, p_ssr_buffers.size.height, 1);

		RD::get_singleton()->compute_list_end();
	}

	RD::get_singleton()->draw_command_end_label();

	RENDER_TIMESTAMP("SSR Roughness Filter");
	RD::get_singleton()->draw_command_begin_label("SSR Roughness Filter");

	RID filter_shader = ssr.filter_shader.version_get_shader(ssr.filter_shader_version, 0);
	const float widest_blur = 0.5f * 1.25f * MAX(p_ssr_buffers.size.width, p_ssr_buffers.size.height) / 16.0f;
	const uint32_t filtered_mipmaps = MIN(uint32_t(p_ssr_buffers.mipmaps), uint32_t(Math::ceil(Math::log2(widest_blur + 1.0f))) + 1);

	for (uint32_t v = 0; v < view_count; v++) {
		for (uint32_t m = 1; m < filtered_mipmaps; m++) {
			ScreenSpaceReflectionFilterPushConstant push_constant;
			push_constant.screen_size[0] = MAX(1, p_ssr_buffers.size.width >> m);
			push_constant.screen_size[1] = MAX(1, p_ssr_buffers.size.height >> m);
			push_constant.mip_level = m;

			RID source = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR, v, m - 1);
			RID dest = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR, v, m);

			RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, linear_sampler, source);
			RD::Uniform u_dest(RD::UNIFORM_TYPE_IMAGE, 1, dest);

			RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();

			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssr.filter_pipeline.get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(filter_shader, 0, u_source, u_dest), 0);
			RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, push_constant.screen_size[0], push_constant.screen_size[1], 1);

			RD::get_singleton()->compute_list_end();
		}
	}

	RD::get_singleton()->draw_command_end_label();

	if (ssr_half_size) {
		RENDER_TIMESTAMP("SSR Resolve");
		RD::get_singleton()->draw_command_begin_label("SSR Resolve");

		RID resolve_shader = ssr.resolve_shader.version_get_shader(ssr.resolve_shader_version, 0);

		for (uint32_t v = 0; v < view_count; v++) {
			RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();

			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssr.resolve_pipeline.get_rid());

			Vector2i internal_size = p_render_buffers->get_internal_size();

			ScreenSpaceReflectionResolvePushConstant push_constant;
			push_constant.screen_size[0] = internal_size.x;
			push_constant.screen_size[1] = internal_size.y;
			push_constant.exposure = p_exposure;

			RID depth_texture = p_render_buffers->get_depth_texture(v);
			RID depth_half_texture = p_render_buffers->get_texture_slice(hiz_binding.hiz_scope, RB_HIZ, v, hiz_binding.hiz_base_mip);
			RID normal_roughness_half_texture = p_render_buffers->get_texture_slice(hiz_binding.normal_scope, RB_NORMAL_ROUGHNESS, v, 0);
			RID ssr_texture = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR, v, 0, 1, p_ssr_buffers.mipmaps);
			RID mip_level_texture = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_MIP_LEVEL, v, 0);
			RID output_texture = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_FINAL, v, 0);

			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, nearest_sampler, depth_texture);
			RD::Uniform u_normal_roughness(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, nearest_sampler, p_normal_roughness_slices[v]);
			RD::Uniform u_depth_half(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, nearest_sampler, depth_half_texture);
			RD::Uniform u_normal_roughness_half(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, nearest_sampler, normal_roughness_half_texture);
			RD::Uniform u_ssr(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, linear_sampler, ssr_texture);
			RD::Uniform u_mip_level(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, nearest_sampler, mip_level_texture);
			RD::Uniform u_output(RD::UNIFORM_TYPE_IMAGE, 6, output_texture);
			RD::Uniform u_exposure(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, nearest_sampler, p_exposure_texture);
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(resolve_shader, 0, u_depth, u_normal_roughness, u_depth_half, u_normal_roughness_half, u_ssr, u_mip_level, u_output, u_exposure), 0);

			RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, internal_size.width, internal_size.height, 1);

			RD::get_singleton()->compute_list_end();
		}

		RD::get_singleton()->draw_command_end_label();
	}
}

void SSEffects::screen_space_reflection_stochastic(Ref<RenderSceneBuffersRD> p_render_buffers, SSRRenderBuffers &p_ssr_buffers, const RID *p_normal_roughness_slices, int p_max_steps, float p_fade_in, float p_fade_out, float p_tolerance, const Projection *p_projections, float p_exposure, RID p_exposure_texture, const SSRTemporalData &p_temporal) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	RID linear_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	const uint32_t view_count = p_render_buffers->get_view_count();
	const Size2i internal_size = p_render_buffers->get_internal_size();
	const int32_t rays = p_ssr_buffers.rays;
	const float roughness_cutoff = CLAMP(GLOBAL_GET_CACHED(float, "rendering/environment/screen_space_reflection/stochastic/roughness_cutoff"), 0.1f, 1.0f);
	const bool has_source = p_render_buffers->has_texture(RB_SCOPE_REFLECTION_SOURCE, RB_SOURCE);
	const StringName source_context = has_source ? RB_SCOPE_REFLECTION_SOURCE : RB_SCOPE_SSLF;
	const StringName source_name = has_source ? RB_SOURCE : RB_LAST_FRAME;
	const RD::TextureFormat source_format = p_render_buffers->get_texture_format(source_context, source_name);
	const bool temporal = has_source && GLOBAL_GET_CACHED(bool, "rendering/environment/screen_space_reflection/stochastic/temporal");
	const StringName hiz_scope = p_ssr_buffers.hiz_scope != StringName() ? p_ssr_buffers.hiz_scope : RB_SCOPE_SSR;
	const StringName normal_scope = p_ssr_buffers.normal_scope != StringName() ? p_ssr_buffers.normal_scope : hiz_scope;
	const uint32_t hiz_base_mip = p_ssr_buffers.hiz_base_mip;

	p_ssr_buffers.history_index ^= 1;
	const StringName output_name = p_ssr_buffers.history_index ? RB_SSR_OUTPUT_1 : RB_SSR_OUTPUT_0;
	const StringName history_name = p_ssr_buffers.history_index ? RB_SSR_OUTPUT_0 : RB_SSR_OUTPUT_1;
	const StringName length_name = p_ssr_buffers.history_index ? RB_SSR_HISTORY_LENGTH_1 : RB_SSR_HISTORY_LENGTH_0;
	const StringName previous_length_name = p_ssr_buffers.history_index ? RB_SSR_HISTORY_LENGTH_0 : RB_SSR_HISTORY_LENGTH_1;

	if (p_temporal.write_hit_distance && !p_render_buffers->has_texture(RB_SCOPE_SSR, RB_SSR_HIT_DISTANCE)) {
		p_render_buffers->create_texture(RB_SCOPE_SSR, RB_SSR_HIT_DISTANCE, RD::DATA_FORMAT_R16_SFLOAT, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, internal_size, view_count);
	}
	const bool write_hit_distance = p_temporal.write_hit_distance && p_render_buffers->has_texture(RB_SCOPE_SSR, RB_SSR_HIT_DISTANCE);

	RENDER_TIMESTAMP("SSR Stochastic Trace");
	RD::get_singleton()->draw_command_begin_label("SSR Stochastic Trace");

	RID trace_shader = ssr.stochastic_shader.version_get_shader(ssr.stochastic_shader_version, SCREEN_SPACE_REFLECTION_STOCHASTIC_TRACE);
	for (uint32_t v = 0; v < view_count; v++) {
		RID source_texture = p_render_buffers->get_texture_slice(source_context, source_name, v, 0, 1, source_format.mipmaps);
		RID hiz_texture = p_render_buffers->get_texture_slice(hiz_scope, RB_HIZ, v, hiz_base_mip, 1, p_ssr_buffers.mipmaps);
		RID normal_roughness_texture = ssr_half_size ? p_render_buffers->get_texture_slice(normal_scope, RB_NORMAL_ROUGHNESS, v, 0) : p_normal_roughness_slices[v];

		ScreenSpaceReflectionTracePushConstant push_constant;
		push_constant.screen_size[0] = p_ssr_buffers.size.width;
		push_constant.screen_size[1] = p_ssr_buffers.size.height;
		push_constant.mipmaps = p_ssr_buffers.mipmaps;
		push_constant.num_steps = p_max_steps;
		push_constant.distance_fade = p_fade_out;
		push_constant.curve_fade_in = p_fade_in;
		push_constant.depth_tolerance = p_tolerance;
		push_constant.orthogonal = p_projections[v].is_orthogonal();
		push_constant.view_index = v;
		push_constant.frame = p_temporal.frame;
		push_constant.rays = rays;
		push_constant.roughness_cutoff = roughness_cutoff;
		push_constant.validate_source = has_source && p_temporal.validate_source;
		push_constant.source_mip = (ssr_half_size && source_format.mipmaps > 1 && source_format.width > uint32_t(p_ssr_buffers.size.width)) ? 1.0f : 0.0f;
		push_constant.pad[0] = 0;
		push_constant.pad[1] = 0;

		RD::Uniform u_scene_data(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ssr.ubo);
		RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, linear_sampler, source_texture);
		RD::Uniform u_hiz(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, nearest_sampler, hiz_texture);
		RD::Uniform u_normal_roughness(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, nearest_sampler, normal_roughness_texture);
		RD::Uniform u_ray_radiance(RD::UNIFORM_TYPE_IMAGE, 4, p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR_RAY_RADIANCE, v, 0));
		RD::Uniform u_ray_hit(RD::UNIFORM_TYPE_IMAGE, 5, p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR_RAY_HIT, v, 0));

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssr.stochastic_pipelines[SCREEN_SPACE_REFLECTION_STOCHASTIC_TRACE].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(trace_shader, 0, u_scene_data, u_source, u_hiz, u_normal_roughness, u_ray_radiance, u_ray_hit), 0);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_ssr_buffers.size.width, p_ssr_buffers.size.height, 1);
		RD::get_singleton()->compute_list_end();
	}

	RD::get_singleton()->draw_command_end_label();

	if (ssr_fill) {
		for (uint32_t v = 0; v < view_count; v++) {
			SSRFillInputs fill_inputs;
			fill_inputs.scene_ubo = ssr.ubo;
			fill_inputs.hiz = p_render_buffers->get_texture_slice(hiz_scope, RB_HIZ, v, hiz_base_mip);
			fill_inputs.normal_roughness = ssr_half_size ? p_render_buffers->get_texture_slice(normal_scope, RB_NORMAL_ROUGHNESS, v, 0) : p_normal_roughness_slices[v];
			fill_inputs.ray_radiance = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR_RAY_RADIANCE, v, 0);
			fill_inputs.ray_hit = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR_RAY_HIT, v, 0);
			fill_inputs.trace_size = p_ssr_buffers.size;
			fill_inputs.rays = uint32_t(rays);
			fill_inputs.view = v;
			fill_inputs.roughness_cutoff = roughness_cutoff;
			ssr_fill->fill(fill_inputs);
		}
	}

	RENDER_TIMESTAMP("SSR Stochastic Resolve");
	RD::get_singleton()->draw_command_begin_label("SSR Stochastic Resolve");

	const ScreenSpaceReflectionStochasticMode resolve_mode = write_hit_distance ? SCREEN_SPACE_REFLECTION_STOCHASTIC_RESOLVE_HIT_DISTANCE : SCREEN_SPACE_REFLECTION_STOCHASTIC_RESOLVE;
	RID resolve_shader = ssr.stochastic_shader.version_get_shader(ssr.stochastic_shader_version, resolve_mode);
	RID temporal_shader = ssr.stochastic_shader.version_get_shader(ssr.stochastic_shader_version, SCREEN_SPACE_REFLECTION_STOCHASTIC_TEMPORAL);
	for (uint32_t v = 0; v < view_count; v++) {
		RID normal_roughness_trace = ssr_half_size ? p_render_buffers->get_texture_slice(normal_scope, RB_NORMAL_ROUGHNESS, v, 0) : p_normal_roughness_slices[v];
		RID resolved = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR_RESOLVED, v, 0);
		RID resolved_info = p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR_RESOLVED_INFO, v, 0);

		ScreenSpaceReflectionResolvePushConstantStochastic push_constant;
		push_constant.screen_size[0] = internal_size.width;
		push_constant.screen_size[1] = internal_size.height;
		push_constant.trace_size[0] = p_ssr_buffers.size.width;
		push_constant.trace_size[1] = p_ssr_buffers.size.height;
		push_constant.rays = rays;
		push_constant.frame = p_temporal.frame;
		push_constant.roughness_cutoff = roughness_cutoff;
		push_constant.temporal = temporal && !p_projections[v].is_orthogonal();
		push_constant.history_valid = p_temporal.history_valid;
		push_constant.orthogonal = p_projections[v].is_orthogonal();
		push_constant.view_index = v;
		push_constant.exposure = p_exposure;

		thread_local LocalVector<RD::Uniform> uniforms;
		uniforms.clear();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ssr.ubo));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, nearest_sampler, p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR_RAY_RADIANCE, v, 0)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, nearest_sampler, p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR_RAY_HIT, v, 0)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, nearest_sampler, p_render_buffers->get_texture_slice(hiz_scope, RB_HIZ, v, hiz_base_mip, 1, p_ssr_buffers.mipmaps)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, nearest_sampler, normal_roughness_trace));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, nearest_sampler, p_render_buffers->get_depth_texture(v)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, nearest_sampler, p_normal_roughness_slices[v]));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 7, resolved));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 8, resolved_info));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 9, nearest_sampler, p_exposure_texture));
		if (write_hit_distance) {
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 10, p_render_buffers->get_texture_slice(RB_SCOPE_SSR, RB_SSR_HIT_DISTANCE, v, 0)));
		}

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssr.stochastic_pipelines[resolve_mode].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache_vec(resolve_shader, 0, uniforms), 0);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, internal_size.width, internal_size.height, 1);
		RD::get_singleton()->compute_list_end();

		RENDER_TIMESTAMP("SSR Stochastic Temporal");
		uniforms.clear();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ssr.ubo));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, nearest_sampler, resolved));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, nearest_sampler, resolved_info));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, nearest_sampler, p_render_buffers->get_depth_texture(v)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, nearest_sampler, p_normal_roughness_slices[v]));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, linear_sampler, p_render_buffers->get_texture_slice(RB_SCOPE_SSR, history_name, v, 0)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, nearest_sampler, p_render_buffers->get_texture_slice(RB_SCOPE_SSR, previous_length_name, v, 0)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, nearest_sampler, p_render_buffers->get_texture_slice(source_context, source_name, v, 0)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 8, p_render_buffers->get_texture_slice(RB_SCOPE_SSR, output_name, v, 0)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, p_render_buffers->get_texture_slice(RB_SCOPE_SSR, length_name, v, 0)));

		compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssr.stochastic_pipelines[SCREEN_SPACE_REFLECTION_STOCHASTIC_TEMPORAL].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache_vec(temporal_shader, 0, uniforms), 0);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, internal_size.width, internal_size.height, 1);
		RD::get_singleton()->compute_list_end();
	}

	RD::get_singleton()->draw_command_end_label();
}

RID SSEffects::ssil_get_output(Ref<RenderSceneBuffersRD> p_render_buffers, const SSILRenderBuffers &p_ssil_buffers, int p_view) const {
	if (!p_render_buffers->has_texture(RB_SCOPE_SSIL, RB_FINAL)) {
		return RID();
	}
	return p_view < 0 ? p_render_buffers->get_texture(RB_SCOPE_SSIL, RB_FINAL) : p_render_buffers->get_texture_slice(RB_SCOPE_SSIL, RB_FINAL, p_view, 0);
}

RID SSEffects::ssgi_get_output(Ref<RenderSceneBuffersRD> p_render_buffers, const SSGIRenderBuffers &p_ssgi_buffers, int p_view) const {
	if (!p_ssgi_buffers.output_valid) {
		return RID();
	}
	const StringName name = p_ssgi_buffers.history_index ? RB_SSR_OUTPUT_1 : RB_SSR_OUTPUT_0;
	if (!p_render_buffers->has_texture(RB_SCOPE_SSGI, name)) {
		return RID();
	}
	return p_view < 0 ? p_render_buffers->get_texture(RB_SCOPE_SSGI, name) : p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, name, p_view, 0);
}

void SSEffects::ssgi_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, SSGIRenderBuffers &p_ssgi_buffers) {
	const bool half_size = GLOBAL_GET_CACHED(bool, "rendering/environment/ssgi/half_size");
	const uint32_t rays = CLAMP(GLOBAL_GET_CACHED(int, "rendering/environment/ssgi/rays_per_pixel"), 1, 4);
	const Size2i internal_size = p_render_buffers->get_internal_size();
	const Size2i trace_size = half_size ? Size2i(MAX(1, internal_size.width / 2), MAX(1, internal_size.height / 2)) : internal_size;

	const bool unified_hiz = is_unified_hiz_enabled();
	if (p_ssgi_buffers.half_size != half_size || p_ssgi_buffers.rays != rays || p_ssgi_buffers.trace_size != trace_size || p_ssgi_buffers.unified_hiz != unified_hiz) {
		p_render_buffers->clear_context(RB_SCOPE_SSGI);
	}
	p_ssgi_buffers.half_size = half_size;
	p_ssgi_buffers.unified_hiz = unified_hiz;
	p_ssgi_buffers.rays = rays;
	p_ssgi_buffers.trace_size = trace_size;
	p_ssgi_buffers.mipmaps = _depth_pyramid_mipmaps(trace_size);

	const uint32_t view_count = p_render_buffers->get_view_count();
	const uint32_t usage = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	if (!unified_hiz) {
		if (half_size) {
			p_render_buffers->create_texture(RB_SCOPE_SSGI, RB_NORMAL_ROUGHNESS, RD::DATA_FORMAT_R8G8B8A8_UNORM, usage, RD::TEXTURE_SAMPLES_1, trace_size, view_count);
		}
		p_render_buffers->create_texture(RB_SCOPE_SSGI, RB_HIZ, RD::DATA_FORMAT_R32_SFLOAT, usage, RD::TEXTURE_SAMPLES_1, trace_size, view_count, p_ssgi_buffers.mipmaps);
	}

	const Size2i ray_size(trace_size.width * rays, trace_size.height);
	p_render_buffers->create_texture(RB_SCOPE_SSGI, RB_SSR_RAY_RADIANCE, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, usage, RD::TEXTURE_SAMPLES_1, ray_size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_SSGI, RB_SSR_RAY_HIT, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, usage, RD::TEXTURE_SAMPLES_1, ray_size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_SSGI, RB_SSR_RESOLVED, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, usage, RD::TEXTURE_SAMPLES_1, internal_size, view_count);
	p_render_buffers->create_texture(RB_SCOPE_SSGI, RB_SSR_RESOLVED_INFO, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, usage, RD::TEXTURE_SAMPLES_1, internal_size, view_count);

	const StringName outputs[2] = { RB_SSR_OUTPUT_0, RB_SSR_OUTPUT_1 };
	const StringName lengths[2] = { RB_SSR_HISTORY_LENGTH_0, RB_SSR_HISTORY_LENGTH_1 };
	const StringName fasts[2] = { RB_SSGI_FAST_0, RB_SSGI_FAST_1 };
	for (int i = 0; i < 2; i++) {
		if (!p_render_buffers->has_texture(RB_SCOPE_SSGI, outputs[i])) {
			RID output = p_render_buffers->create_texture(RB_SCOPE_SSGI, outputs[i], RD::DATA_FORMAT_R16G16B16A16_SFLOAT, usage | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT, RD::TEXTURE_SAMPLES_1, internal_size, view_count);
			RD::get_singleton()->texture_clear(output, Color(0, 0, 0, 0), 0, 1, 0, view_count);
			RID length = p_render_buffers->create_texture(RB_SCOPE_SSGI, lengths[i], RD::DATA_FORMAT_R8_UNORM, usage | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT, RD::TEXTURE_SAMPLES_1, internal_size, view_count);
			RD::get_singleton()->texture_clear(length, Color(0, 0, 0, 0), 0, 1, 0, view_count);
			RID fast = p_render_buffers->create_texture(RB_SCOPE_SSGI, fasts[i], RD::DATA_FORMAT_R16G16B16A16_SFLOAT, usage | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT, RD::TEXTURE_SAMPLES_1, internal_size, view_count);
			RD::get_singleton()->texture_clear(fast, Color(0, 0, 0, 0), 0, 1, 0, view_count);
		}
	}
}

void SSEffects::screen_space_gi(Ref<RenderSceneBuffersRD> p_render_buffers, SSGIRenderBuffers &p_ssgi_buffers, const RID *p_normal_roughness_slices, RendererRD::CopyEffects &p_copy_effects, const SSGISettings &p_settings) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);
	ERR_FAIL_COND(!p_render_buffers->has_texture(RB_SCOPE_BOUNCE_SOURCE, RB_SOURCE));

	RID linear_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	const uint32_t view_count = p_render_buffers->get_view_count();
	const Size2i internal_size = p_render_buffers->get_internal_size();
	const Size2i trace_size = p_ssgi_buffers.trace_size;
	const int32_t rays = p_ssgi_buffers.rays;
	const bool half_size = p_ssgi_buffers.half_size;
	const RD::TextureFormat source_format = p_render_buffers->get_texture_format(RB_SCOPE_BOUNCE_SOURCE, RB_SOURCE);
	const bool temporal = GLOBAL_GET_CACHED(bool, "rendering/environment/ssgi/temporal") && p_settings.debug_mode == 0;
	const int32_t num_steps = CLAMP(GLOBAL_GET_CACHED(int, "rendering/environment/ssgi/max_steps"), 8, 256);
	const float thickness = MAX(GLOBAL_GET_CACHED(float, "rendering/environment/ssgi/thickness"), 0.01f);
	const float firefly_luminance = MAX(GLOBAL_GET_CACHED(float, "rendering/environment/ssgi/firefly_luminance"), 1.0f);
	const int32_t history_frames = CLAMP(GLOBAL_GET_CACHED(int, "rendering/environment/ssgi/history_frames"), 1, 255);

	_update_scene_data_ubo(ssgi.ubo, view_count, p_settings.projections, p_settings.reprojections, p_settings.eye_offsets, p_settings.prev_projections, p_settings.cur_to_prev);
	const DepthPyramidBinding hiz_binding = _build_depth_pyramid(p_render_buffers, RB_SCOPE_SSGI, trace_size, p_ssgi_buffers.mipmaps, half_size, p_normal_roughness_slices, p_copy_effects, "SSGI");
	if (hiz_binding.hiz_scope == StringName()) {
		p_ssgi_buffers.output_valid = false;
		return;
	}
	p_ssgi_buffers.output_valid = true;

	p_ssgi_buffers.history_index ^= 1;
	const StringName output_name = p_ssgi_buffers.history_index ? RB_SSR_OUTPUT_1 : RB_SSR_OUTPUT_0;
	const StringName history_name = p_ssgi_buffers.history_index ? RB_SSR_OUTPUT_0 : RB_SSR_OUTPUT_1;
	const StringName length_name = p_ssgi_buffers.history_index ? RB_SSR_HISTORY_LENGTH_1 : RB_SSR_HISTORY_LENGTH_0;
	const StringName previous_length_name = p_ssgi_buffers.history_index ? RB_SSR_HISTORY_LENGTH_0 : RB_SSR_HISTORY_LENGTH_1;
	const StringName fast_name = p_ssgi_buffers.history_index ? RB_SSGI_FAST_1 : RB_SSGI_FAST_0;
	const StringName previous_fast_name = p_ssgi_buffers.history_index ? RB_SSGI_FAST_0 : RB_SSGI_FAST_1;

	RENDER_TIMESTAMP("SSGI Trace");
	RD::get_singleton()->draw_command_begin_label("SSGI Trace");

#ifdef MODULE_GARDENCORE_ENABLED
	Ref<DDGI::Volume> ddgi_volume;
	if (p_render_buffers->has_custom_data(RB_SCOPE_DDGI)) {
		ddgi_volume = p_render_buffers->get_custom_data(RB_SCOPE_DDGI);
	}
	const ScreenSpaceGIMode trace_mode = ddgi_volume.is_valid() ? SCREEN_SPACE_GI_TRACE_DDGI : SCREEN_SPACE_GI_TRACE;
#else
	const ScreenSpaceGIMode trace_mode = SCREEN_SPACE_GI_TRACE;
#endif
	RID trace_shader = ssgi.shader.version_get_shader(ssgi.shader_version, trace_mode);
	for (uint32_t v = 0; v < view_count; v++) {
		RID source_texture = p_render_buffers->get_texture_slice(RB_SCOPE_BOUNCE_SOURCE, RB_SOURCE, v, 0, 1, source_format.mipmaps);
		RID hiz_texture = p_render_buffers->get_texture_slice(hiz_binding.hiz_scope, RB_HIZ, v, hiz_binding.hiz_base_mip, 1, p_ssgi_buffers.mipmaps);
		RID normal_roughness_texture = half_size ? p_render_buffers->get_texture_slice(hiz_binding.normal_scope, RB_NORMAL_ROUGHNESS, v, 0) : p_normal_roughness_slices[v];

		ScreenSpaceGITracePushConstant push_constant;
		push_constant.screen_size[0] = trace_size.width;
		push_constant.screen_size[1] = trace_size.height;
		push_constant.mipmaps = p_ssgi_buffers.mipmaps;
		push_constant.num_steps = num_steps;
		push_constant.max_distance = MAX(p_settings.max_distance, 0.01f);
		push_constant.thickness = thickness;
		push_constant.orthogonal = p_settings.projections[v].is_orthogonal();
		push_constant.view_index = v;
		push_constant.frame = p_settings.frame;
		push_constant.rays = rays;
		push_constant.validate_source = 1;
		push_constant.source_mip = (half_size && source_format.mipmaps > 1) ? 1.0f : 0.0f;
		MaterialStorage::store_transform_transposed_3x4(Transform3D(p_settings.view_to_world, Vector3()), push_constant.view_to_world);

		RD::Uniform u_scene_data(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ssgi.ubo);
		RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, linear_sampler, source_texture);
		RD::Uniform u_hiz(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, nearest_sampler, hiz_texture);
		RD::Uniform u_normal_roughness(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, nearest_sampler, normal_roughness_texture);
		RD::Uniform u_ray_radiance(RD::UNIFORM_TYPE_IMAGE, 4, p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, RB_SSR_RAY_RADIANCE, v, 0));
		RD::Uniform u_ray_hit(RD::UNIFORM_TYPE_IMAGE, 5, p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, RB_SSR_RAY_HIT, v, 0));

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssgi.pipelines[trace_mode].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(trace_shader, 0, u_scene_data, u_source, u_hiz, u_normal_roughness, u_ray_radiance, u_ray_hit), 0);
#ifdef MODULE_GARDENCORE_ENABLED
		if (ddgi_volume.is_valid()) {
			LocalVector<RD::Uniform> ddgi_uniforms = ddgi_volume->gather_uniforms();
			ddgi_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED)));
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache_vec(trace_shader, 1, ddgi_uniforms), 1);
		}
#endif
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, trace_size.width, trace_size.height, 1);
		RD::get_singleton()->compute_list_end();
	}

	RD::get_singleton()->draw_command_end_label();

	RENDER_TIMESTAMP("SSGI Resolve");
	RD::get_singleton()->draw_command_begin_label("SSGI Resolve");

	RID resolve_shader = ssgi.shader.version_get_shader(ssgi.shader_version, SCREEN_SPACE_GI_RESOLVE);
	RID temporal_shader = ssgi.shader.version_get_shader(ssgi.shader_version, SCREEN_SPACE_GI_TEMPORAL);
	for (uint32_t v = 0; v < view_count; v++) {
		RID normal_roughness_trace = half_size ? p_render_buffers->get_texture_slice(hiz_binding.normal_scope, RB_NORMAL_ROUGHNESS, v, 0) : p_normal_roughness_slices[v];
		RID resolved = p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, RB_SSR_RESOLVED, v, 0);
		RID resolved_info = p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, RB_SSR_RESOLVED_INFO, v, 0);

		ScreenSpaceGIResolvePushConstant push_constant;
		push_constant.screen_size[0] = internal_size.width;
		push_constant.screen_size[1] = internal_size.height;
		push_constant.trace_size[0] = trace_size.width;
		push_constant.trace_size[1] = trace_size.height;
		push_constant.rays = rays;
		push_constant.frame = p_settings.frame;
		push_constant.temporal = temporal;
		push_constant.history_valid = p_settings.history_valid;
		push_constant.orthogonal = p_settings.projections[v].is_orthogonal();
		push_constant.view_index = v;
		push_constant.exposure = p_settings.exposure;
		push_constant.firefly_luminance = firefly_luminance;
		push_constant.history_frames = history_frames;
		push_constant.debug_mode = p_settings.debug_mode;
		push_constant.intensity = p_settings.intensity;
		push_constant.pad = 0;

		thread_local LocalVector<RD::Uniform> uniforms;
		uniforms.clear();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ssgi.ubo));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, nearest_sampler, p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, RB_SSR_RAY_RADIANCE, v, 0)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, nearest_sampler, p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, RB_SSR_RAY_HIT, v, 0)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, nearest_sampler, p_render_buffers->get_texture_slice(hiz_binding.hiz_scope, RB_HIZ, v, hiz_binding.hiz_base_mip, 1, p_ssgi_buffers.mipmaps)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, nearest_sampler, normal_roughness_trace));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, nearest_sampler, p_render_buffers->get_depth_texture(v)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, nearest_sampler, p_normal_roughness_slices[v]));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 7, resolved));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 8, resolved_info));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 9, nearest_sampler, p_settings.exposure_texture));

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssgi.pipelines[SCREEN_SPACE_GI_RESOLVE].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache_vec(resolve_shader, 0, uniforms), 0);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, internal_size.width, internal_size.height, 1);
		RD::get_singleton()->compute_list_end();

		RID fast = p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, fast_name, v, 0);
		RID previous_length = p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, previous_length_name, v, 0);
		RID source_previous = p_render_buffers->get_texture_slice(RB_SCOPE_BOUNCE_SOURCE, RB_SOURCE, v, 0);
		if (temporal) {
			RENDER_TIMESTAMP("SSGI Fast History");
			uniforms.clear();
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ssgi.ubo));
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, nearest_sampler, resolved));
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, nearest_sampler, resolved_info));
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, nearest_sampler, p_render_buffers->get_depth_texture(v)));
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, nearest_sampler, p_normal_roughness_slices[v]));
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, linear_sampler, p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, previous_fast_name, v, 0)));
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, nearest_sampler, previous_length));
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, nearest_sampler, source_previous));
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 8, fast));

			RID fast_shader = ssgi.shader.version_get_shader(ssgi.shader_version, SCREEN_SPACE_GI_FAST);
			compute_list = RD::get_singleton()->compute_list_begin();
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssgi.pipelines[SCREEN_SPACE_GI_FAST].get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache_vec(fast_shader, 0, uniforms), 0);
			RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, internal_size.width, internal_size.height, 1);
			RD::get_singleton()->compute_list_end();
		}

		RENDER_TIMESTAMP("SSGI Temporal");
		uniforms.clear();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ssgi.ubo));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, nearest_sampler, resolved));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, nearest_sampler, resolved_info));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, nearest_sampler, p_render_buffers->get_depth_texture(v)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, nearest_sampler, p_normal_roughness_slices[v]));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, linear_sampler, p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, history_name, v, 0)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, nearest_sampler, previous_length));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, nearest_sampler, source_previous));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 8, p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, output_name, v, 0)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, p_render_buffers->get_texture_slice(RB_SCOPE_SSGI, length_name, v, 0)));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 10, nearest_sampler, fast));

		compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, ssgi.pipelines[SCREEN_SPACE_GI_TEMPORAL].get_rid());
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache_vec(temporal_shader, 0, uniforms), 0);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, internal_size.width, internal_size.height, 1);
		RD::get_singleton()->compute_list_end();
	}

	RD::get_singleton()->draw_command_end_label();
}

/* Screen Space Shadows */
void SSEffects::sscs_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, SSCSRenderBuffers &p_sscs_buffers, uint32_t p_contact_shadow_count) {
	if (p_sscs_buffers.light_count != p_contact_shadow_count) {
		p_render_buffers->clear_context(RB_SCOPE_SSCS);
	}

	p_sscs_buffers.size = p_render_buffers->get_internal_size();
	p_sscs_buffers.light_count = p_contact_shadow_count;

	uint32_t view_count = p_render_buffers->get_view_count();

	if (p_contact_shadow_count > 0) {
		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R8_UNORM;
		tf.width = p_sscs_buffers.size.width;
		tf.height = p_sscs_buffers.size.height;
		tf.array_layers = p_contact_shadow_count * view_count;
		tf.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;

		p_render_buffers->create_texture_from_format(RB_SCOPE_SSCS, RB_SSCS, tf);

		{
			RID sscs_texture = p_render_buffers->get_texture(RB_SCOPE_SSCS, RB_SSCS);
			RD::get_singleton()->texture_clear(sscs_texture, Color(1, 0, 0, 0.0), 0, 1, 0, view_count * p_sscs_buffers.light_count);
		}
	}
}

void SSEffects::screen_space_contact_shadows(Ref<RenderSceneBuffersRD> p_render_buffers, SSCSRenderBuffers &p_sscs_buffers, const SSCSSettings &p_settings, const Projection *p_projections, const Vector4 &p_light_vector, uint32_t p_light_index, float p_blur, float p_taa_frame_count) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	RD::get_singleton()->draw_command_begin_label("SSCS Main");

	uint32_t view_count = p_render_buffers->get_view_count();
	RID sscs_shader = sscs.sscs_shader.version_get_shader(sscs.sscs_shader_version, 0);
	const bool half_size = p_settings.half_size && p_sscs_buffers.size.width > 1 && p_sscs_buffers.size.height > 1;
	const Size2i trace_size = half_size ? Size2i(MAX(1, (p_sscs_buffers.size.width + 1) / 2), MAX(1, (p_sscs_buffers.size.height + 1) / 2)) : p_sscs_buffers.size;
	int quality_index = CLAMP(int(p_settings.quality), 0, int(std_size(sscs.sscs_pipelines)) - 1);
	if (half_size && quality_index > 0) {
		quality_index--;
	}
	RID half_texture;
	if (half_size) {
		const StringName half_name = SNAME("sscs_half");
		half_texture = p_render_buffers->create_texture(RB_SCOPE_SSCS, half_name, RD::DATA_FORMAT_R8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT, RD::TEXTURE_SAMPLES_1, trace_size, 1);
	}

	Projection correction;
	correction.set_depth_correction(true);

	for (uint32_t v = 0; v < view_count; v++) {
		// Calculate light coordinate in screen space
		Projection projection = correction * p_projections[v];
		Vector4 projected_light = projection.xform(p_light_vector);

		const int wave_size = 64;
		Vector4 light;
		Vector2i bound_start;
		Vector2i bound_end;
		if (Math::abs(projected_light.w) > 1e-6) {
			// Need precise XY pixel coordinates of the light
			light = Vector4(
					(projected_light.x / projected_light.w * 0.5f + 0.5f) * trace_size.width,
					(projected_light.y / projected_light.w * 0.5f + 0.5f) * trace_size.height,
					projected_light.z / projected_light.w,
					projected_light.w > 0 ? 1 : -1);
			bound_start = Vector2i(
					Math::floor(-light.x / wave_size) - 1,
					Math::floor(-light.y / wave_size) - 1);
			bound_end = Vector2i(
					Math::ceil((trace_size.width - light.x) / wave_size) + 2,
					Math::ceil((trace_size.height - light.y) / wave_size) + 2);
		} else {
			// Light rays are (or nearly) parallel lines in screen space. This is a special case and requires special handling in the SSCS shader as well.
			light = Vector4(
					projected_light.x * trace_size.width * 0.5,
					projected_light.y * trace_size.height * 0.5,
					projected_light.z,
					0);
			const float longest = MAX(Math::abs(light.x), Math::abs(light.y));
			if (longest == 0.0f) {
				continue;
			}
			light = light / longest;

			bound_start = Vector2i(
					light.x > 0 && light.x < Math::abs(light.y) ? -1 : 0,
					light.y > 0 && light.y < Math::abs(light.x) ? -1 : 0);
			bound_end = Vector2i(
					Math::ceil(trace_size.width / float(wave_size)) + (light.x < 0 ? 1 : 0),
					Math::ceil(trace_size.height / float(wave_size)) + (light.y < 0 ? 1 : 0));
		}

		Size2i bound_size = bound_end - bound_start;

		RID depth_buffer = p_render_buffers->get_depth_texture(v);
		uint32_t layer = p_light_index * view_count + v;
		RID sscs_texture = p_render_buffers->get_texture_slice(RB_SCOPE_SSCS, RB_SSCS, layer, 0);
		RID trace_target = half_size ? half_texture : sscs_texture;
		if (half_size) {
			RD::get_singleton()->texture_clear(half_texture, Color(1, 0, 0, 0.0), 0, 1, 0, 1);
		}

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, sscs.sscs_pipelines[quality_index].get_rid());

		ScreenSpaceContactShadowsPushConstant push_constant = {};
		push_constant.ray_confidence = p_settings.ray_confidence;
		push_constant.plane_rejection = p_settings.plane_rejection;
		push_constant.screen_size[0] = trace_size.width;
		push_constant.screen_size[1] = trace_size.height;
		push_constant.surface_thickness = p_settings.surface_thickness;
		push_constant.blur = p_blur;
		push_constant.taa_frame_count = p_taa_frame_count;
		push_constant.light_coordinates[0] = light.x;
		push_constant.light_coordinates[1] = light.y;
		push_constant.light_coordinates[2] = light.z;
		push_constant.light_coordinates[3] = light.w;
		push_constant.light_offset[0] = bound_start.x * wave_size;
		push_constant.light_offset[1] = bound_start.y * wave_size;

		RD::Uniform u_depth_buffer(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, sscs.border_sampler, depth_buffer);
		RD::Uniform u_sscs(RD::UNIFORM_TYPE_IMAGE, 1, trace_target);

		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(sscs_shader, 0, u_depth_buffer, u_sscs), 0);

		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
		RD::get_singleton()->compute_list_dispatch(compute_list, wave_size, bound_size.x, bound_size.y);
		RD::get_singleton()->compute_list_end();

		if (half_size) {
			RID upsample_shader = sscs.combine_shader.version_get_shader(sscs.combine_shader_version, 1);
			ScreenSpaceContactShadowsCombinePushConstant upsample_pc = {};
			upsample_pc.screen_size[0] = p_sscs_buffers.size.width;
			upsample_pc.screen_size[1] = p_sscs_buffers.size.height;
			upsample_pc.layer_count = uint32_t(trace_size.width);
			upsample_pc.layer_stride = uint32_t(trace_size.height);

			RD::Uniform u_half(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, sscs.border_sampler, half_texture);
			RD::Uniform u_depth_up(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, sscs.border_sampler, depth_buffer);
			RD::Uniform u_out(RD::UNIFORM_TYPE_IMAGE, 2, sscs_texture);

			RD::ComputeListID up_list = RD::get_singleton()->compute_list_begin();
			RD::get_singleton()->compute_list_bind_compute_pipeline(up_list, sscs.upsample_pipeline.get_rid());
			RD::get_singleton()->compute_list_bind_uniform_set(up_list, uniform_set_cache->get_cache(upsample_shader, 0, u_half, u_depth_up, u_out), 0);
			RD::get_singleton()->compute_list_set_push_constant(up_list, &upsample_pc, sizeof(upsample_pc));
			RD::get_singleton()->compute_list_dispatch_threads(up_list, p_sscs_buffers.size.width, p_sscs_buffers.size.height, 1);
			RD::get_singleton()->compute_list_end();
		}
	}

	RD::get_singleton()->draw_command_end_label();
}

RID SSEffects::sscs_combine_for_debug(Ref<RenderSceneBuffersRD> p_render_buffers, const SSCSRenderBuffers &p_sscs_buffers) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL_V(uniform_set_cache, RID());
	ERR_FAIL_COND_V(!p_render_buffers->has_texture(RB_SCOPE_SSCS, RB_SSCS), RID());

	RID combined = p_render_buffers->create_texture(RB_SCOPE_SSCS, RB_SSCS_COMBINED, RD::DATA_FORMAT_R8_UNORM, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT, RD::TEXTURE_SAMPLES_1, p_sscs_buffers.size, 1);

	ScreenSpaceContactShadowsCombinePushConstant push_constant;
	push_constant.screen_size[0] = p_sscs_buffers.size.width;
	push_constant.screen_size[1] = p_sscs_buffers.size.height;
	push_constant.layer_count = p_sscs_buffers.light_count;
	push_constant.layer_stride = p_render_buffers->get_view_count();

	RID shader = sscs.combine_shader.version_get_shader(sscs.combine_shader_version, 0);
	RD::Uniform u_shadows(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, sscs.border_sampler, p_render_buffers->get_texture(RB_SCOPE_SSCS, RB_SSCS));
	RD::Uniform u_combined(RD::UNIFORM_TYPE_IMAGE, 1, combined);

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, sscs.combine_pipeline.get_rid());
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_shadows, u_combined), 0);
	RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
	RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_sscs_buffers.size.width, p_sscs_buffers.size.height, 1);
	RD::get_singleton()->compute_list_end();

	return combined;
}

/* Subsurface scattering */

void SSEffects::sss_set_quality(RSE::SubSurfaceScatteringQuality p_quality) {
	sss_quality = p_quality;
}

RSE::SubSurfaceScatteringQuality SSEffects::sss_get_quality() const {
	return sss_quality;
}

void SSEffects::sss_set_scale(float p_scale, float p_depth_scale) {
	sss_scale = p_scale;
	sss_depth_scale = p_depth_scale;
}

void SSEffects::_sss_create_tile_pipelines() {
	if (sss.tiles_ready) {
		return;
	}
	sss.tiles_ready = true;
	for (int i = SUBSURFACE_SCATTERING_MODE_MAX; i < SUBSURFACE_SCATTERING_MODE_MAX * 2; i++) {
		sss.pipelines[i].create_compute_pipeline(sss.shader.version_get_shader(sss.shader_version, i));
	}
	for (int i = 0; i < 2; i++) {
		sss.tiles_pipelines[i].create_compute_pipeline(sss.tiles_shader.version_get_shader(sss.tiles_shader_version, i));
	}
}

void SSEffects::_sss_reset_tiles(const Size2i &p_tiles) {
	_sss_create_tile_pipelines();
	const uint32_t tile_count = uint32_t(p_tiles.x) * uint32_t(p_tiles.y);
	if (tile_count > sss.tiles_buffer_tiles) {
		if (sss.tiles_buffer.is_valid()) {
			RD::get_singleton()->free_rid(sss.tiles_buffer);
		}
		sss.tiles_buffer = RD::get_singleton()->storage_buffer_create((1 + tile_count) * sizeof(uint32_t));
		sss.tiles_buffer_tiles = tile_count;
	}
	const uint32_t no_groups[4] = { 0, 0, 1, 0 };
	if (sss.tiles_groups_buffer.is_null()) {
		sss.tiles_groups_buffer = RD::get_singleton()->storage_buffer_create(sizeof(no_groups), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	}
	RD::get_singleton()->buffer_update(sss.tiles_buffer, 0, sizeof(uint32_t), &no_groups[0]);
	RD::get_singleton()->buffer_update(sss.tiles_groups_buffer, 0, sizeof(no_groups), no_groups);
}

void SSEffects::sub_surface_scattering(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_diffuse, RID p_depth, RID p_radius, const Projection &p_camera, const Size2i &p_screen_size, uint32_t p_taa_frame, RID p_specular) {
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	RID default_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	const RID intermediate = p_render_buffers->get_work_texture(SNAME("rb_sss"), p_screen_size);

	Plane p = p_camera.xform4(Plane(1, 0, -1, 1));
	p.normal /= p.d;
	float unit_size = p.normal.x;

	const bool use_tiles = GLOBAL_GET_CACHED(bool, "rendering/environment/subsurface_scattering/only_touched_tiles");
	const bool add_specular = use_tiles && p_specular.is_valid();
	const Size2i tiles((p_screen_size.x + 7) / 8, (p_screen_size.y + 7) / 8);
	if (use_tiles) {
		_sss_reset_tiles(tiles);
		RD::get_singleton()->texture_clear(intermediate, Color(0, 0, 0, 0), 0, 1, 0, 1);
	}

	{ //scale color and depth to half
		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();

		if (use_tiles) {
			SubSurfaceScatteringTilesPushConstant tiles_push_constant = {};
			tiles_push_constant.screen_size[0] = p_screen_size.x;
			tiles_push_constant.screen_size[1] = p_screen_size.y;
			tiles_push_constant.row_groups = SSS_TILE_ROW_GROUPS;
			RID tiles_shader = sss.tiles_shader.version_get_shader(sss.tiles_shader_version, add_specular ? 1 : 0);
			RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, sss.tiles_pipelines[add_specular ? 1 : 0].get_rid());
			RD::Uniform u_tiles_diffuse(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, p_diffuse);
			if (add_specular) {
				RD::Uniform u_tiles_specular(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, default_sampler, p_specular);
				RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(tiles_shader, 0, u_tiles_diffuse, u_tiles_specular), 0);
			} else {
				RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(tiles_shader, 0, u_tiles_diffuse), 0);
			}
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(tiles_shader, 1, RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, sss.tiles_buffer), RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, sss.tiles_groups_buffer)), 1);
			RD::get_singleton()->compute_list_set_push_constant(compute_list, &tiles_push_constant, sizeof(SubSurfaceScatteringTilesPushConstant));
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, tiles.x, tiles.y, 1);
			RD::get_singleton()->compute_list_end();
			compute_list = RD::get_singleton()->compute_list_begin();
		}

		sss.push_constant.camera_z_far = p_camera.get_z_far();
		sss.push_constant.camera_z_near = p_camera.get_z_near();
		sss.push_constant.orthogonal = p_camera.is_orthogonal();
		sss.push_constant.unit_size = unit_size;
		sss.push_constant.screen_size[0] = p_screen_size.x;
		sss.push_constant.screen_size[1] = p_screen_size.y;
		sss.push_constant.vertical = false;
		sss.push_constant.scale = sss_scale;
		sss.push_constant.depth_scale = sss_depth_scale;
		sss.push_constant.unit_uv_x = float(0.5 * Math::abs(p_camera.columns[0][0]));
		sss.push_constant.unit_uv_y = float(0.5 * Math::abs(p_camera.columns[1][1]));
		sss.push_constant.frame = p_taa_frame;
		sss.push_constant.add_specular = false;

		const int mode = sss_quality - 1 + (use_tiles ? int(SUBSURFACE_SCATTERING_MODE_MAX) : 0);
		RID shader = sss.shader.version_get_shader(sss.shader_version, mode);
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, sss.pipelines[mode].get_rid());
		if (use_tiles) {
			RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 4, RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, sss.tiles_buffer), RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, default_sampler, add_specular ? p_specular : TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK))), 4);
		}

		RD::Uniform u_diffuse_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, p_diffuse);
		RD::Uniform u_diffuse(RD::UNIFORM_TYPE_IMAGE, 0, p_diffuse);
		RD::Uniform u_intermediate_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, intermediate);
		RD::Uniform u_intermediate(RD::UNIFORM_TYPE_IMAGE, 0, intermediate);
		RD::Uniform u_depth_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, p_depth);
		RD::Uniform u_radius_with_sampler(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, default_sampler, p_radius);

		// horizontal

		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_diffuse_with_sampler), 0);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_intermediate), 1);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 2, u_depth_with_sampler), 2);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 3, u_radius_with_sampler), 3);

		RD::get_singleton()->compute_list_set_push_constant(compute_list, &sss.push_constant, sizeof(SubSurfaceScatteringPushConstant));

		if (use_tiles) {
			RD::get_singleton()->compute_list_dispatch_indirect(compute_list, sss.tiles_groups_buffer, 0);
		} else {
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_screen_size.width, p_screen_size.height, 1);
		}

		RD::get_singleton()->compute_list_add_barrier(compute_list);

		// vertical

		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_intermediate_with_sampler), 0);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_diffuse), 1);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 2, u_depth_with_sampler), 2);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 3, u_radius_with_sampler), 3);

		sss.push_constant.vertical = true;
		sss.push_constant.add_specular = add_specular;
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &sss.push_constant, sizeof(SubSurfaceScatteringPushConstant));

		if (use_tiles) {
			RD::get_singleton()->compute_list_dispatch_indirect(compute_list, sss.tiles_groups_buffer, 0);
		} else {
			RD::get_singleton()->compute_list_dispatch_threads(compute_list, p_screen_size.width, p_screen_size.height, 1);
		}

		RD::get_singleton()->compute_list_end();
	}
}
