/**************************************************************************/
/*  pt_denoiser_nrd.cpp                                                   */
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

#include "pt_denoiser_nrd.h"

#include "GardenCore/rendering/pt_denoiser/shaders/pt_nrd_pack.glsl.gen.h"

#include "core/io/file_access.h"
#include "core/math/projection.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

#include <cstring>

using namespace RendererRD;

static constexpr NrdAbi::Identifier NRD_REBLUR_ID = 0;

static Projection _nrd_from_col_major(const float p_m[16]) {
	Projection p;
	for (int c = 0; c < 4; c++) {
		p.columns[c] = Vector4(p_m[c * 4 + 0], p_m[c * 4 + 1], p_m[c * 4 + 2], p_m[c * 4 + 3]);
	}
	return p;
}

static void _nrd_store_col_major(const Projection &p_proj, float r_out[16]) {
	for (int c = 0; c < 4; c++) {
		for (int r = 0; r < 4; r++) {
			r_out[c * 4 + r] = float(p_proj.columns[c][r]);
		}
	}
}

static void _free_rd_rid(RD *p_rd, RID &r_rid) {
	if (r_rid.is_valid()) {
		p_rd->free_rid(r_rid);
		r_rid = RID();
	}
}

static RID _create_rw_tex(RD *p_rd, int p_w, int p_h, RD::DataFormat p_fmt) {
	RD::TextureFormat tf;
	tf.texture_type = RD::TEXTURE_TYPE_2D;
	tf.format = p_fmt;
	tf.width = MAX(1, p_w);
	tf.height = MAX(1, p_h);
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	return p_rd->texture_create(tf, RD::TextureView());
}

static bool _is_nrd_abi_compatible(const NrdAbi::LibraryDesc *p_desc) {
	if (p_desc == nullptr) {
		return false;
	}
	const bool compatible = p_desc->versionMajor == 4 && p_desc->versionMinor == 18 &&
			p_desc->normalEncoding == NrdAbi::NormalEncoding::R10_G10_B10_A2_UNORM &&
			p_desc->roughnessEncoding == NrdAbi::RoughnessEncoding::LINEAR;
	if (!compatible) {
		print_line(vformat("PT_DENOISER_NRD fail step=abi version=%d.%d normal_encoding=%d roughness_encoding=%d",
				int(p_desc->versionMajor), int(p_desc->versionMinor), int(p_desc->normalEncoding), int(p_desc->roughnessEncoding)));
	}
	return compatible;
}

PtDenoiser::ExternalBackendHook PtDenoiserNrd::create_hook(PtDenoiser *p_owner) {
	PtDenoiserNrd *impl = memnew(PtDenoiserNrd(p_owner));
	PtDenoiser::ExternalBackendHook hook;
	hook.dispatch = &_hook_dispatch;
	hook.release = &_hook_release;
	hook.user_data = impl;
	return hook;
}

PtDenoiser::ExternalBackendHook RendererRD::pt_denoiser_create_nrd_hook(PtDenoiser *p_owner) {
	return PtDenoiserNrd::create_hook(p_owner);
}

bool PtDenoiserNrd::_hook_dispatch(const PtDenoiser::FrameInputs &p_inputs, const PtDenoiser::Config &p_config, void *p_user_data) {
	PtDenoiserNrd *impl = static_cast<PtDenoiserNrd *>(p_user_data);
	return impl ? impl->dispatch(p_inputs, p_config) : false;
}

void PtDenoiserNrd::_hook_release(void *p_user_data) {
	PtDenoiserNrd *impl = static_cast<PtDenoiserNrd *>(p_user_data);
	if (impl) {
		impl->release();
		memdelete(impl);
	}
}

RD::DataFormat PtDenoiserNrd::map_nrd_format(NrdAbi::Format p_format) {
	switch (p_format) {
		case NrdAbi::Format::R8_UNORM:
			return RD::DATA_FORMAT_R8_UNORM;
		case NrdAbi::Format::R8_UINT:
			return RD::DATA_FORMAT_R8_UINT;
		case NrdAbi::Format::RG8_UNORM:
			return RD::DATA_FORMAT_R8G8_UNORM;
		case NrdAbi::Format::RGBA8_UNORM:
			return RD::DATA_FORMAT_R8G8B8A8_UNORM;
		case NrdAbi::Format::R16_UNORM:
			return RD::DATA_FORMAT_R16_UNORM;
		case NrdAbi::Format::R16_UINT:
			return RD::DATA_FORMAT_R16_UINT;
		case NrdAbi::Format::R16_SFLOAT:
			return RD::DATA_FORMAT_R16_SFLOAT;
		case NrdAbi::Format::RG16_UNORM:
			return RD::DATA_FORMAT_R16G16_UNORM;
		case NrdAbi::Format::RG16_UINT:
			return RD::DATA_FORMAT_R16G16_UINT;
		case NrdAbi::Format::RG16_SFLOAT:
			return RD::DATA_FORMAT_R16G16_SFLOAT;
		case NrdAbi::Format::RGBA16_UNORM:
			return RD::DATA_FORMAT_R16G16B16A16_UNORM;
		case NrdAbi::Format::RGBA16_UINT:
			return RD::DATA_FORMAT_R16G16B16A16_UINT;
		case NrdAbi::Format::RGBA16_SFLOAT:
			return RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		case NrdAbi::Format::R32_UINT:
			return RD::DATA_FORMAT_R32_UINT;
		case NrdAbi::Format::R32_SFLOAT:
			return RD::DATA_FORMAT_R32_SFLOAT;
		case NrdAbi::Format::RG32_UINT:
			return RD::DATA_FORMAT_R32G32_UINT;
		case NrdAbi::Format::RG32_SFLOAT:
			return RD::DATA_FORMAT_R32G32_SFLOAT;
		case NrdAbi::Format::RGBA32_UINT:
			return RD::DATA_FORMAT_R32G32B32A32_UINT;
		case NrdAbi::Format::RGBA32_SFLOAT:
			return RD::DATA_FORMAT_R32G32B32A32_SFLOAT;
		case NrdAbi::Format::R10_G10_B10_A2_UNORM:
			return RD::DATA_FORMAT_A2B10G10R10_UNORM_PACK32;
		case NrdAbi::Format::R11_G11_B10_UFLOAT:
			return RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32;
		default:
			// Unknown pool format: refuse rather than bind a mismatched texture.
			return RD::DATA_FORMAT_MAX;
	}
}

PtDenoiserNrd::PtDenoiserNrd(PtDenoiser *p_owner) :
		owner(p_owner) {
}

PtDenoiserNrd::~PtDenoiserNrd() {
	release();
}

bool PtDenoiserNrd::_load_library() {
	if (dll_handle != nullptr) {
		return true;
	}
	if (load_attempted) {
		return false;
	}
	load_attempted = true;

	OS *os = OS::get_singleton();
	Vector<String> candidates;
	const String env_dir = os->get_environment("GARDEN_NRD_SDK_DIR");
	if (!env_dir.is_empty()) {
		candidates.push_back(env_dir.path_join("NRD.dll"));
		candidates.push_back(env_dir.path_join("_Bin").path_join("NRD.dll"));
	}
	const String exe_dir = os->get_executable_path().get_base_dir();
	if (!exe_dir.is_empty()) {
		candidates.push_back(exe_dir.path_join("NRD.dll"));
	}

	// Only trusted absolute locations: never fall back to a bare name, which
	// would let the loader pick up NRD.dll from the working (project) directory.
	for (const String &path : candidates) {
		if (!path.is_absolute_path() || !FileAccess::exists(path)) {
			continue;
		}
		if (os->open_dynamic_library(path, dll_handle) != OK || dll_handle == nullptr) {
			dll_handle = nullptr;
			continue;
		}
		if (_resolve_symbols() && _is_nrd_abi_compatible(fn_get_library_desc())) {
			return true;
		}
		os->close_dynamic_library(dll_handle);
		dll_handle = nullptr;
	}
	return false;
}

bool PtDenoiserNrd::_resolve_symbols() {
	OS *os = OS::get_singleton();
	auto load_sym = [&](const char *p_name, auto &r_fn) -> bool {
		void *sym = nullptr;
		if (os->get_dynamic_library_symbol_handle(dll_handle, p_name, sym, true) != OK || sym == nullptr) {
			return false;
		}
		r_fn = reinterpret_cast<std::remove_reference_t<decltype(r_fn)>>(sym);
		return true;
	};
	return load_sym("GetLibraryDesc", fn_get_library_desc) &&
			load_sym("CreateInstance", fn_create_instance) &&
			load_sym("DestroyInstance", fn_destroy_instance) &&
			load_sym("GetInstanceDesc", fn_get_instance_desc) &&
			load_sym("SetCommonSettings", fn_set_common_settings) &&
			load_sym("SetDenoiserSettings", fn_set_denoiser_settings) &&
			load_sym("GetComputeDispatches", fn_get_compute_dispatches);
}

void PtDenoiserNrd::_release_instance(RD *p_rd) {
	nrd_ready = false;
	if (p_rd != nullptr) {
		for (CompiledPipeline &cp : pipelines) {
			_free_rd_rid(p_rd, cp.pipeline);
			_free_rd_rid(p_rd, cp.shader);
		}
		pipelines.clear();
		_free_rd_rid(p_rd, nrd_ubo);
		_free_rd_rid(p_rd, sampler_nearest);
		_free_rd_rid(p_rd, sampler_linear);
	}
	if (nrd_instance != nullptr && fn_destroy_instance != nullptr) {
		fn_destroy_instance(*nrd_instance);
		nrd_instance = nullptr;
	}
}

bool PtDenoiserNrd::_create_nrd_instance(RD *p_rd) {
	if (nrd_ready) {
		return true;
	}
	const NrdAbi::LibraryDesc *ld = fn_get_library_desc();
	if (ld == nullptr) {
		return false;
	}
	lib_desc = *ld;

	NrdAbi::DenoiserDesc den = { NRD_REBLUR_ID, NrdAbi::Denoiser::REBLUR_DIFFUSE_SPECULAR };
	NrdAbi::InstanceCreationDesc ci = {};
	ci.denoisers = &den;
	ci.denoisersNum = 1;
	if (fn_create_instance(ci, nrd_instance) != NrdAbi::Result::SUCCESS || nrd_instance == nullptr) {
		return false;
	}
	const NrdAbi::InstanceDesc *id = fn_get_instance_desc(*nrd_instance);
	if (id == nullptr || id->pipelinesNum == 0) {
		_release_instance(p_rd);
		return false;
	}
	inst_desc = *id;

	const uint32_t cb_size = MAX(inst_desc.constantBufferMaxDataSize, 256u);
	nrd_ubo = p_rd->uniform_buffer_create(cb_size);
	RD::SamplerState s_near;
	s_near.mag_filter = RD::SAMPLER_FILTER_NEAREST;
	s_near.min_filter = RD::SAMPLER_FILTER_NEAREST;
	sampler_nearest = p_rd->sampler_create(s_near);
	RD::SamplerState s_lin;
	s_lin.mag_filter = RD::SAMPLER_FILTER_LINEAR;
	s_lin.min_filter = RD::SAMPLER_FILTER_LINEAR;
	sampler_linear = p_rd->sampler_create(s_lin);
	if (!nrd_ubo.is_valid() || !sampler_nearest.is_valid() || !sampler_linear.is_valid() || !_compile_nrd_pipelines(p_rd)) {
		_release_instance(p_rd);
		return false;
	}
	nrd_ready = true;
	return true;
}

static void _scan_nrd_spirv_set1_samplers(const void *p_bytecode, uint64_t p_size, uint32_t p_cb_space, uint32_t p_s0, uint32_t p_s1, bool &r_uses_s0, bool &r_uses_s1) {
	r_uses_s0 = false;
	r_uses_s1 = false;
	if (p_bytecode == nullptr || p_size < 20) {
		return;
	}
	const uint32_t *w = reinterpret_cast<const uint32_t *>(p_bytecode);
	const uint32_t nw = uint32_t(p_size / 4);
	HashMap<uint32_t, uint32_t> id_set;
	HashMap<uint32_t, uint32_t> id_bind;
	for (uint32_t i = 5; i < nw;) {
		const uint32_t op = w[i] & 0xFFFFu;
		const uint32_t wc = w[i] >> 16;
		if (wc == 0 || i + wc > nw) {
			break;
		}
		if (op == 71u && wc >= 4u) {
			if (w[i + 2] == 34u) {
				id_set[w[i + 1]] = w[i + 3];
			} else if (w[i + 2] == 33u) {
				id_bind[w[i + 1]] = w[i + 3];
			}
		}
		i += wc;
	}
	for (const KeyValue<uint32_t, uint32_t> &kv : id_bind) {
		const uint32_t *sp = id_set.getptr(kv.key);
		if (sp != nullptr && *sp == p_cb_space) {
			if (kv.value == p_s0) {
				r_uses_s0 = true;
			} else if (kv.value == p_s1) {
				r_uses_s1 = true;
			}
		}
	}
}

bool PtDenoiserNrd::_compile_nrd_pipelines(RD *p_rd) {
	pipelines.resize(inst_desc.pipelinesNum);
	for (uint32_t i = 0; i < inst_desc.pipelinesNum; i++) {
		const NrdAbi::PipelineDesc &pd = inst_desc.pipelines[i];
		if (pd.computeShaderSPIRV.bytecode == nullptr || pd.computeShaderSPIRV.size == 0) {
			print_line(vformat("PT_DENOISER_NRD fail step=spirv_empty pipeline=%d", int(i)));
			return false;
		}
		RD::ShaderStageSPIRVData stage;
		stage.shader_stage = RD::SHADER_STAGE_COMPUTE;
		stage.spirv.resize(pd.computeShaderSPIRV.size);
		memcpy(stage.spirv.ptrw(), pd.computeShaderSPIRV.bytecode, pd.computeShaderSPIRV.size);
		Vector<RD::ShaderStageSPIRVData> stages;
		stages.push_back(stage);
		Vector<uint8_t> bin = p_rd->shader_compile_binary_from_spirv(stages, vformat("NRD_CS_%d", i));
		if (bin.is_empty()) {
			print_line(vformat("PT_DENOISER_NRD fail step=compile_binary pipeline=%d", int(i)));
			return false;
		}
		RID sh = p_rd->shader_create_from_bytecode(bin);
		if (sh.is_null()) {
			print_line(vformat("PT_DENOISER_NRD fail step=shader_create pipeline=%d", int(i)));
			return false;
		}
		RID pipe = p_rd->compute_pipeline_create(sh);
		if (pipe.is_null()) {
			p_rd->free_rid(sh);
			print_line(vformat("PT_DENOISER_NRD fail step=pipeline_create pipeline=%d", int(i)));
			return false;
		}
		bool uses_s0 = false;
		bool uses_s1 = false;
		_scan_nrd_spirv_set1_samplers(pd.computeShaderSPIRV.bytecode, pd.computeShaderSPIRV.size,
				inst_desc.constantBufferAndSamplersSpaceIndex,
				lib_desc.spirvBindingOffsets.samplerOffset + 0,
				lib_desc.spirvBindingOffsets.samplerOffset + 1,
				uses_s0, uses_s1);
		pipelines[i] = { sh, pipe, pd.hasConstantData, uses_s0, uses_s1 };
	}
	return true;
}

bool PtDenoiserNrd::_ensure_pack_pipeline(RD *p_rd) {
	if (pack_shader == nullptr) {
		Vector<String> modes;
		modes.push_back("");
		pack_shader = memnew(PtNrdPackShaderRD);
		pack_shader->initialize(modes);
		pack_version = pack_shader->version_create();
	}
	if (!pack_pipeline.is_valid()) {
		pack_pipeline = p_rd->compute_pipeline_create(pack_shader->version_get_shader(pack_version, 0));
	}
	if (!pack_ubo.is_valid()) {
		pack_ubo = p_rd->uniform_buffer_create(sizeof(PackParamsUbo));
	}
	return pack_pipeline.is_valid() && pack_ubo.is_valid();
}

bool PtDenoiserNrd::_ensure_initialized(RD *p_rd) {
	if (!_load_library()) {
		return false;
	}
	if (!_create_nrd_instance(p_rd)) {
		return false;
	}
	return _ensure_pack_pipeline(p_rd);
}

void PtDenoiserNrd::_release_textures(RD *p_rd) {
	_free_rd_rid(p_rd, in_diff);
	_free_rd_rid(p_rd, in_spec);
	_free_rd_rid(p_rd, in_nr);
	_free_rd_rid(p_rd, in_viewz);
	_free_rd_rid(p_rd, in_mv);
	_free_rd_rid(p_rd, out_diff);
	_free_rd_rid(p_rd, out_spec);
	for (RID &r : permanent_pool) {
		_free_rd_rid(p_rd, r);
	}
	for (RID &r : transient_pool) {
		_free_rd_rid(p_rd, r);
	}
	permanent_pool.clear();
	transient_pool.clear();
	allocated_size = Size2i();
}

static RID _create_pool_tex(RD *p_rd, int p_w, int p_h, NrdAbi::Format p_fmt) {
	const RD::DataFormat fmt = PtDenoiserNrd::map_nrd_format(p_fmt);
	if (fmt == RD::DATA_FORMAT_MAX) {
		print_line(vformat("PT_DENOISER_NRD fail step=pool_format format=%d", int(p_fmt)));
		return RID();
	}
	return _create_rw_tex(p_rd, p_w, p_h, fmt);
}

bool PtDenoiserNrd::_sync_textures(RD *p_rd, const Size2i &p_size) {
	if (allocated_size == p_size && in_diff.is_valid()) {
		return true;
	}
	_release_textures(p_rd);
	in_diff = _create_rw_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_R16G16B16A16_SFLOAT);
	in_spec = _create_rw_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_R16G16B16A16_SFLOAT);
	in_nr = _create_rw_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_A2B10G10R10_UNORM_PACK32);
	in_viewz = _create_rw_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_R32_SFLOAT);
	in_mv = _create_rw_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_R16G16_SFLOAT);
	out_diff = _create_rw_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_R16G16B16A16_SFLOAT);
	out_spec = _create_rw_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_R16G16B16A16_SFLOAT);

	permanent_pool.resize(inst_desc.permanentPoolSize);
	for (uint32_t i = 0; i < inst_desc.permanentPoolSize; i++) {
		const uint16_t d = MAX<uint16_t>(1, inst_desc.permanentPool[i].downsampleFactor);
		permanent_pool[i] = _create_pool_tex(p_rd, (p_size.x + d - 1) / d, (p_size.y + d - 1) / d, inst_desc.permanentPool[i].format);
	}
	transient_pool.resize(inst_desc.transientPoolSize);
	for (uint32_t i = 0; i < inst_desc.transientPoolSize; i++) {
		const uint16_t d = MAX<uint16_t>(1, inst_desc.transientPool[i].downsampleFactor);
		transient_pool[i] = _create_pool_tex(p_rd, (p_size.x + d - 1) / d, (p_size.y + d - 1) / d, inst_desc.transientPool[i].format);
	}
	bool complete = in_diff.is_valid() && in_spec.is_valid() && in_nr.is_valid() && in_viewz.is_valid() &&
			in_mv.is_valid() && out_diff.is_valid() && out_spec.is_valid();
	for (const RID &r : permanent_pool) {
		complete = complete && r.is_valid();
	}
	for (const RID &r : transient_pool) {
		complete = complete && r.is_valid();
	}
	if (!complete) {
		_release_textures(p_rd);
		return false;
	}
	allocated_size = p_size;
	clear_history = true;
	return true;
}

bool PtDenoiserNrd::_dispatch_pack(RD *p_rd, const PtDenoiser::FrameInputs &p_inputs) {
	PackParamsUbo ubo = {};
	ubo.inv_size[0] = 1.0f / float(p_inputs.size.x);
	ubo.inv_size[1] = 1.0f / float(p_inputs.size.y);
	ubo.width = uint32_t(p_inputs.size.x);
	ubo.height = uint32_t(p_inputs.size.y);
	ubo.z_near = MAX(p_inputs.camera_near, 1e-4f);
	// Keep valid camera planes as-is; only repair a degenerate interval.
	ubo.z_far = p_inputs.camera_far > ubo.z_near ? p_inputs.camera_far : ubo.z_near + 1.0f;
	if (p_inputs.matrices_valid) {
		// Reconstruct view Z and world normals from the camera the depth buffer
		// was rendered with, so orthographic cameras are handled correctly.
		const Projection v2c = _nrd_from_col_major(p_inputs.view_to_clip);
		const Projection inv_v2c = v2c.inverse();
		const Projection w2v = _nrd_from_col_major(p_inputs.world_to_view);
		const Projection v2w = w2v.inverse();
		_nrd_store_col_major(inv_v2c, ubo.inv_view_to_clip);
		_nrd_store_col_major(v2w, ubo.view_to_world);
		const Projection prev_v2c = _nrd_from_col_major(p_inputs.view_to_clip_prev);
		const Projection prev_w2v = _nrd_from_col_major(p_inputs.world_to_view_prev);
		_nrd_store_col_major(prev_v2c * prev_w2v * v2w * inv_v2c, ubo.clip_to_prev_clip);
		ubo.use_matrices = 1u;
	}
	const NrdAbi::ReblurHitDistanceParameters hit_dist;
	ubo.hit_dist_a = hit_dist.A;
	ubo.hit_dist_b = hit_dist.B;
	ubo.hit_dist_c = hit_dist.C;
	if (p_rd->buffer_update(pack_ubo, 0, sizeof(PackParamsUbo), &ubo) != OK) {
		return false;
	}

	UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
	const RID sh = pack_shader->version_get_shader(pack_version, 0);
	RID set = cache->get_cache(sh, 0,
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, pack_ubo),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, sampler_nearest),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_inputs.raw_diffuse),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_inputs.raw_specular),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_inputs.normal_roughness),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_inputs.depth),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, p_inputs.primary_mv),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 7, in_diff),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 8, in_spec),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, in_nr),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 10, in_viewz),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 11, in_mv));
	if (set.is_null()) {
		return false;
	}
	RD::ComputeListID list = p_rd->compute_list_begin();
	p_rd->compute_list_bind_compute_pipeline(list, pack_pipeline);
	p_rd->compute_list_bind_uniform_set(list, set, 0);
	p_rd->compute_list_dispatch(list, (ubo.width + 7) / 8, (ubo.height + 7) / 8, 1);
	p_rd->compute_list_end();
	return true;
}

RID PtDenoiserNrd::_resolve_resource(const NrdAbi::ResourceDesc &p_res) const {
	switch (p_res.type) {
		case NrdAbi::ResourceType::IN_MV:
			return in_mv;
		case NrdAbi::ResourceType::IN_NORMAL_ROUGHNESS:
			return in_nr;
		case NrdAbi::ResourceType::IN_VIEWZ:
			return in_viewz;
		case NrdAbi::ResourceType::IN_DIFF_RADIANCE_HITDIST:
			return in_diff;
		case NrdAbi::ResourceType::IN_SPEC_RADIANCE_HITDIST:
			return in_spec;
		case NrdAbi::ResourceType::OUT_DIFF_RADIANCE_HITDIST:
			return out_diff;
		case NrdAbi::ResourceType::OUT_SPEC_RADIANCE_HITDIST:
			return out_spec;
		case NrdAbi::ResourceType::PERMANENT_POOL:
			return p_res.indexInPool < permanent_pool.size() ? permanent_pool[p_res.indexInPool] : RID();
		case NrdAbi::ResourceType::TRANSIENT_POOL:
			return p_res.indexInPool < transient_pool.size() ? transient_pool[p_res.indexInPool] : RID();
		default:
			return RID();
	}
}

bool PtDenoiserNrd::_dispatch_nrd_pass(RD *p_rd, const NrdAbi::DispatchDesc &p_disp) {
	if (p_disp.pipelineIndex >= pipelines.size()) {
		return false;
	}
	const CompiledPipeline &cp = pipelines[p_disp.pipelineIndex];
	if (cp.has_constants && p_disp.constantBufferData != nullptr && p_disp.constantBufferDataSize > 0 && !p_disp.constantBufferDataMatchesPreviousDispatch) {
		if (p_rd->buffer_update(nrd_ubo, 0, p_disp.constantBufferDataSize, p_disp.constantBufferData) != OK) {
			return false;
		}
	}

	LocalVector<RD::Uniform> &res_uniforms = res_uniforms_scratch;
	res_uniforms.clear();
	uint32_t tex_idx = 0;
	uint32_t uav_idx = 0;
	for (uint32_t i = 0; i < p_disp.resourcesNum; i++) {
		const RID tex = _resolve_resource(p_disp.resources[i]);
		if (tex.is_null()) {
			return false;
		}
		if (p_disp.resources[i].descriptorType == NrdAbi::DescriptorType::TEXTURE) {
			res_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, lib_desc.spirvBindingOffsets.textureOffset + tex_idx++, tex));
		} else {
			res_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, lib_desc.spirvBindingOffsets.storageTextureAndBufferOffset + uav_idx++, tex));
		}
	}

	LocalVector<RD::Uniform> &cb_uniforms = cb_uniforms_scratch;
	cb_uniforms.clear();
	if (cp.uses_sampler0) {
		cb_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, lib_desc.spirvBindingOffsets.samplerOffset + 0, sampler_nearest));
	}
	if (cp.uses_sampler1) {
		cb_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, lib_desc.spirvBindingOffsets.samplerOffset + 1, sampler_linear));
	}
	if (cp.has_constants) {
		cb_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, lib_desc.spirvBindingOffsets.constantBufferOffset + inst_desc.constantBufferRegisterIndex, nrd_ubo));
	}

	UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
	const RID res_set = cache->get_cache_vec(cp.shader, inst_desc.resourcesSpaceIndex, res_uniforms);
	const RID cb_set = cache->get_cache_vec(cp.shader, inst_desc.constantBufferAndSamplersSpaceIndex, cb_uniforms);
	if (res_set.is_null() || cb_set.is_null()) {
		print_line(vformat("PT_DENOISER_NRD fail step=uniform_set pipeline=%d res_null=%d cb_null=%d res_cnt=%d cb_cnt=%d",
				int(p_disp.pipelineIndex), int(res_set.is_null()), int(cb_set.is_null()), int(res_uniforms.size()), int(cb_uniforms.size())));
		return false;
	}
	RD::ComputeListID list = p_rd->compute_list_begin();
	p_rd->compute_list_bind_compute_pipeline(list, cp.pipeline);
	p_rd->compute_list_bind_uniform_set(list, res_set, inst_desc.resourcesSpaceIndex);
	p_rd->compute_list_bind_uniform_set(list, cb_set, inst_desc.constantBufferAndSamplersSpaceIndex);
	p_rd->compute_list_dispatch(list, p_disp.gridWidth, p_disp.gridHeight, 1);
	p_rd->compute_list_end();
	return true;
}

bool PtDenoiserNrd::dispatch(const PtDenoiser::FrameInputs &p_inputs, const PtDenoiser::Config &p_config) {
	RD *rd = RD::get_singleton();
	if (rd == nullptr || owner == nullptr || !_ensure_initialized(rd) || !_sync_textures(rd, p_inputs.size)) {
		restart_history = true;
		return false;
	}
	if (!_dispatch_pack(rd, p_inputs)) {
		restart_history = true;
		return false;
	}

	NrdAbi::CommonSettings common = {};
	memcpy(common.viewToClipMatrix, p_inputs.view_to_clip, sizeof(common.viewToClipMatrix));
	memcpy(common.viewToClipMatrixPrev, p_inputs.view_to_clip_prev, sizeof(common.viewToClipMatrixPrev));
	memcpy(common.worldToViewMatrix, p_inputs.world_to_view, sizeof(common.worldToViewMatrix));
	memcpy(common.worldToViewMatrixPrev, p_inputs.world_to_view_prev, sizeof(common.worldToViewMatrixPrev));
	common.cameraJitter[0] = p_inputs.camera_jitter[0];
	common.cameraJitter[1] = p_inputs.camera_jitter[1];
	common.cameraJitterPrev[0] = p_inputs.camera_jitter_prev[0];
	common.cameraJitterPrev[1] = p_inputs.camera_jitter_prev[1];
	common.resourceSize[0] = uint16_t(p_inputs.size.x);
	common.resourceSize[1] = uint16_t(p_inputs.size.y);
	common.resourceSizePrev[0] = uint16_t(p_inputs.size.x);
	common.resourceSizePrev[1] = uint16_t(p_inputs.size.y);
	common.rectSize[0] = uint16_t(p_inputs.size.x);
	common.rectSize[1] = uint16_t(p_inputs.size.y);
	common.rectSizePrev[0] = uint16_t(p_inputs.size.x);
	common.rectSizePrev[1] = uint16_t(p_inputs.size.y);
	common.frameIndex = p_inputs.frame_index ? p_inputs.frame_index : frame_counter;
	common.accumulationMode = (p_inputs.history_reset || restart_history) ? NrdAbi::AccumulationMode::RESTART : NrdAbi::AccumulationMode::CONTINUE;
	if (clear_history) {
		common.accumulationMode = NrdAbi::AccumulationMode::CLEAR_AND_RESTART;
	}
	restart_history = true; // Stays set if this frame fails partway, so partial history is discarded.
	if (fn_set_common_settings(*nrd_instance, common) != NrdAbi::Result::SUCCESS) {
		print_line("PT_DENOISER_NRD fail step=set_common_settings");
		return false;
	}

	NrdAbi::ReblurSettings reblur = {};
	reblur.maxAccumulatedFrameNum = CLAMP(uint32_t(p_config.max_accum_frames), 1u, 63u);
	if (fn_set_denoiser_settings(*nrd_instance, NRD_REBLUR_ID, &reblur) != NrdAbi::Result::SUCCESS) {
		print_line("PT_DENOISER_NRD fail step=set_denoiser_settings");
		return false;
	}

	const NrdAbi::Identifier ids[1] = { NRD_REBLUR_ID };
	const NrdAbi::DispatchDesc *descs = nullptr;
	uint32_t desc_count = 0;
	if (fn_get_compute_dispatches(*nrd_instance, ids, 1, descs, desc_count) != NrdAbi::Result::SUCCESS || descs == nullptr) {
		return false;
	}
	for (uint32_t i = 0; i < desc_count; i++) {
		if (!_dispatch_nrd_pass(rd, descs[i])) {
			return false;
		}
	}
	if (!owner->dispatch_remodulate_external(rd, p_inputs, p_config, out_diff, out_spec, true)) {
		return false;
	}
	restart_history = false;
	clear_history = false;
	frame_counter++;
	if (!banner_printed) {
		banner_printed = true;
		print_line(vformat("PT_DENOISER backend=NRD v%d.%d.%d mode=REBLUR_DIFFUSE_SPECULAR pipelines=%d dispatches=%d size=%dx%d",
				int(lib_desc.versionMajor), int(lib_desc.versionMinor), int(lib_desc.versionBuild),
				int(pipelines.size()), int(desc_count), p_inputs.size.x, p_inputs.size.y));
	}
	return true;
}

void PtDenoiserNrd::release() {
	RD *rd = RD::get_singleton();
	_release_instance(rd);
	if (rd != nullptr) {
		_release_textures(rd);
		_free_rd_rid(rd, pack_pipeline);
		if (pack_shader != nullptr) {
			if (pack_version.is_valid()) {
				pack_shader->version_free(pack_version);
				pack_version = RID();
			}
			memdelete(pack_shader);
			pack_shader = nullptr;
		}
		_free_rd_rid(rd, pack_ubo);
	}
	if (dll_handle != nullptr) {
		OS::get_singleton()->close_dynamic_library(dll_handle);
		dll_handle = nullptr;
	}
	load_attempted = false;
	banner_printed = false;
}
