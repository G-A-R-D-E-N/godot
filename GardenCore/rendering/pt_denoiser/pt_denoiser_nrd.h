/**************************************************************************/
/*  pt_denoiser_nrd.h                                                     */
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

#include "GardenCore/rendering/pt_denoiser/pt_denoiser.h"
#include "GardenCore/rendering/pt_denoiser/pt_denoiser_nrd_abi.h"

#include "core/math/vector2i.h"
#include "core/templates/local_vector.h"
#include "servers/rendering/rendering_device.h"

class PtNrdPackShaderRD;

namespace RendererRD {

class PtDenoiserNrd {
public:
	static PtDenoiser::ExternalBackendHook create_hook(PtDenoiser *p_owner);
	static RD::DataFormat map_nrd_format(NrdAbi::Format p_format);

	explicit PtDenoiserNrd(PtDenoiser *p_owner);
	~PtDenoiserNrd();
	PtDenoiserNrd(const PtDenoiserNrd &) = delete;
	PtDenoiserNrd &operator=(const PtDenoiserNrd &) = delete;

	bool dispatch(const PtDenoiser::FrameInputs &p_inputs, const PtDenoiser::Config &p_config);
	void release();

private:
	struct PackParamsUbo {
		float inv_view_to_clip[16];
		float view_to_world[16];
		float clip_to_prev_clip[16];
		float inv_size[2];
		uint32_t width;
		uint32_t height;
		float z_near;
		float z_far;
		float hit_dist_a;
		float hit_dist_b;
		float hit_dist_c;
		uint32_t use_matrices;
		float pad0;
		float pad1;
	};

	static_assert(sizeof(PackParamsUbo) == 240);

	struct CompiledPipeline {
		RID shader;
		RID pipeline;
		bool has_constants = false;
		bool uses_sampler0 = false;
		bool uses_sampler1 = false;
	};

	PtDenoiser *owner = nullptr;
	void *dll_handle = nullptr;
	bool load_attempted = false;
	bool nrd_ready = false;
	bool banner_printed = false;

	NrdAbi::CreateInstanceFn fn_create_instance = nullptr;
	NrdAbi::DestroyInstanceFn fn_destroy_instance = nullptr;
	NrdAbi::GetLibraryDescFn fn_get_library_desc = nullptr;
	NrdAbi::GetInstanceDescFn fn_get_instance_desc = nullptr;
	NrdAbi::SetCommonSettingsFn fn_set_common_settings = nullptr;
	NrdAbi::SetDenoiserSettingsFn fn_set_denoiser_settings = nullptr;
	NrdAbi::GetComputeDispatchesFn fn_get_compute_dispatches = nullptr;

	NrdAbi::Instance *nrd_instance = nullptr;
	NrdAbi::LibraryDesc lib_desc = {};
	NrdAbi::InstanceDesc inst_desc = {};
	Size2i allocated_size;
	uint32_t frame_counter = 0;
	bool restart_history = false;
	bool clear_history = false;

	PtNrdPackShaderRD *pack_shader = nullptr;
	RID pack_version;
	RID pack_pipeline;
	RID pack_ubo;
	RID nrd_ubo;
	RID sampler_nearest;
	RID sampler_linear;
	RID in_diff;
	RID in_spec;
	RID in_nr;
	RID in_viewz;
	RID in_mv;
	RID out_diff;
	RID out_spec;
	LocalVector<RID> permanent_pool;
	LocalVector<RID> transient_pool;
	LocalVector<CompiledPipeline> pipelines;
	LocalVector<RD::Uniform> res_uniforms_scratch;
	LocalVector<RD::Uniform> cb_uniforms_scratch;

	bool _ensure_initialized(RD *p_rd);
	bool _load_library();
	bool _resolve_symbols();
	bool _create_nrd_instance(RD *p_rd);
	void _release_instance(RD *p_rd);
	bool _compile_nrd_pipelines(RD *p_rd);
	bool _ensure_pack_pipeline(RD *p_rd);
	bool _sync_textures(RD *p_rd, const Size2i &p_size);
	void _release_textures(RD *p_rd);
	bool _dispatch_pack(RD *p_rd, const PtDenoiser::FrameInputs &p_inputs);
	RID _resolve_resource(const NrdAbi::ResourceDesc &p_res) const;
	bool _dispatch_nrd_pass(RD *p_rd, const NrdAbi::DispatchDesc &p_disp);
	static bool _hook_dispatch(const PtDenoiser::FrameInputs &p_inputs, const PtDenoiser::Config &p_config, void *p_user_data);
	static void _hook_release(void *p_user_data);
};

} // namespace RendererRD
