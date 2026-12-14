/**************************************************************************/
/*  baker_gpu_backend.cpp                                                 */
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

#include "baker_gpu_backend.h"

#include "baker_cpu_mip.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"

#include <algorithm>
#include <cstring>

#ifdef RD_ENABLED
#include "shaders/bc1_bc3_encode.glsl.gen.h"
#include "shaders/bc7_mode6_mode1.glsl.gen.h"
#include "shaders/bc_rdo_tile_match.glsl.gen.h"
#include "shaders/bc_rgtc_encode.glsl.gen.h"
#include "shaders/fft_1d_radix2.glsl.gen.h"
#include "shaders/mip_alpha_coverage.glsl.gen.h"
#include "shaders/mip_assemble.glsl.gen.h"
#include "shaders/mip_dilate_rgb.glsl.gen.h"
#include "shaders/mip_downsample.glsl.gen.h"
#include "shaders/mip_finalize.glsl.gen.h"
#include "shaders/mip_specular_aa.glsl.gen.h"
#include "shaders/nh_clip_encode.glsl.gen.h"
#include "shaders/nh_poisson_spectral.glsl.gen.h"
#include "shaders/nh_slope_downsample.glsl.gen.h"

#include "servers/rendering/rendering_context_driver.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_device_binds.h"
#include "servers/rendering/rendering_server.h"

#ifdef VULKAN_ENABLED
#include "drivers/vulkan/rendering_context_driver_vulkan.h"
#endif
#endif // RD_ENABLED

namespace GardenBaker {

namespace {

bool is_cpu_forced_by_env_or_settings() {
	if (OS::get_singleton() && OS::get_singleton()->get_environment("GARDEN_BAKER_CPU") == "1") {
		return true;
	}
	if (ProjectSettings::get_singleton() &&
			ProjectSettings::get_singleton()->has_setting("garden/baker/force_cpu") &&
			bool(ProjectSettings::get_singleton()->get_setting("garden/baker/force_cpu"))) {
		return true;
	}
	return false;
}

void append_bytes_gpu(Vector<uint8_t> &r_dst, const Vector<uint8_t> &p_src) {
	if (p_src.is_empty()) {
		return;
	}
	const int old_sz = r_dst.size();
	r_dst.resize(old_sz + p_src.size());
	std::memcpy(r_dst.ptrw() + old_sz, p_src.ptr(), static_cast<size_t>(p_src.size()));
}

} // namespace

BakerGpuBackend::~BakerGpuBackend() {
	shutdown();
}

void BakerGpuBackend::set_vram_budget_mb(int p_budget_mb) {
	MutexLock lock(gpu_mutex);
	vram_budget_mb = std::max(128, std::min(1920, p_budget_mb));
	cpu_fallback.set_vram_budget_mb(vram_budget_mb);
}

String BakerGpuBackend::get_backend_name() const {
	MutexLock lock(gpu_mutex);
	if (!initialized) {
		return "Vulkan Compute (Unavailable)";
	}
	return device_name.is_empty() ? String("Vulkan Compute") : ("Vulkan Compute (" + device_name + ")");
}

bool BakerGpuBackend::compile_shader(BakerShaderId p_id, const char *p_glsl_source, const char *p_label) {
#ifdef RD_ENABLED
	Ref<RDShaderFile> shader_file;
	shader_file.instantiate();
	const Error err = shader_file->parse_versions_from_text(p_glsl_source);
	if (err != OK) {
		shader_file->print_errors(p_label);
		return false;
	}
	RID shader_rid = rd->shader_create_from_spirv(shader_file->get_spirv_stages());
	if (shader_rid.is_null()) {
		return false;
	}
	RID pipe_rid = rd->compute_pipeline_create(shader_rid);
	if (pipe_rid.is_null()) {
		rd->free_rid(shader_rid);
		return false;
	}
	pipelines[p_id].shader = shader_rid;
	pipelines[p_id].pipeline = pipe_rid;
	return true;
#else
	(void)p_id;
	(void)p_glsl_source;
	(void)p_label;
	return false;
#endif
}

bool BakerGpuBackend::compile_all_shaders() {
#ifdef RD_ENABLED
	return compile_shader(SHADER_MIP_ASSEMBLE, mip_assemble_shader_glsl, "garden_baker_mip_assemble") &&
			compile_shader(SHADER_MIP_DOWNSAMPLE, mip_downsample_shader_glsl, "garden_baker_mip_downsample") &&
			compile_shader(SHADER_MIP_DILATE_RGB, mip_dilate_rgb_shader_glsl, "garden_baker_mip_dilate_rgb") &&
			compile_shader(SHADER_MIP_ALPHA_COVERAGE, mip_alpha_coverage_shader_glsl, "garden_baker_mip_alpha_coverage") &&
			compile_shader(SHADER_MIP_SPECULAR_AA, mip_specular_aa_shader_glsl, "garden_baker_mip_specular_aa") &&
			compile_shader(SHADER_MIP_FINALIZE, mip_finalize_shader_glsl, "garden_baker_mip_finalize") &&
			compile_shader(SHADER_NH_SLOPE_DOWNSAMPLE, nh_slope_downsample_shader_glsl, "garden_baker_nh_slope") &&
			compile_shader(SHADER_FFT_1D_RADIX2, fft_1d_radix2_shader_glsl, "garden_baker_fft_1d") &&
			compile_shader(SHADER_NH_POISSON_SPECTRAL, nh_poisson_spectral_shader_glsl, "garden_baker_nh_poisson") &&
			compile_shader(SHADER_NH_CLIP_ENCODE, nh_clip_encode_shader_glsl, "garden_baker_nh_clip") &&
			compile_shader(SHADER_BC1_BC3_ENCODE, bc1_bc3_encode_shader_glsl, "garden_baker_bc1_bc3") &&
			compile_shader(SHADER_BC_RGTC_ENCODE, bc_rgtc_encode_shader_glsl, "garden_baker_bc_rgtc") &&
			compile_shader(SHADER_BC7_MODE6_MODE1, bc7_mode6_mode1_shader_glsl, "garden_baker_bc7") &&
			compile_shader(SHADER_BC_RDO_TILE_MATCH, bc_rdo_tile_match_shader_glsl, "garden_baker_bc_rdo");
#else
	return false;
#endif
}

void BakerGpuBackend::release_resources() {
#ifdef RD_ENABLED
	if (rd != nullptr) {
		for (int i = 0; i < SHADER_MAX; i++) {
			if (pipelines[i].pipeline.is_valid()) {
				rd->free_rid(pipelines[i].pipeline);
				pipelines[i].pipeline = RID();
			}
			if (pipelines[i].shader.is_valid()) {
				rd->free_rid(pipelines[i].shader);
				pipelines[i].shader = RID();
			}
		}
		memdelete(rd);
		rd = nullptr;
	}
	if (rcd != nullptr) {
		memdelete(rcd);
		rcd = nullptr;
	}
#endif
	initialized = false;
	device_name = String();
}

bool BakerGpuBackend::initialize() {
	MutexLock lock(gpu_mutex);
	if (initialized) {
		return true;
	}
	if (is_cpu_forced_by_env_or_settings()) {
		return false;
	}

#ifdef RD_ENABLED
	if (RenderingServer::get_singleton() != nullptr) {
		rd = RenderingServer::get_singleton()->create_local_rendering_device();
	}

#ifdef VULKAN_ENABLED
	if (rd == nullptr) {
		rcd = memnew(RenderingContextDriverVulkan);
		rd = memnew(RenderingDevice);
		Error err = rcd->initialize();
		if (err == OK) {
			err = rd->initialize(rcd);
		}
		if (err != OK) {
			memdelete(rd);
			memdelete(rcd);
			rd = nullptr;
			rcd = nullptr;
		}
	}
#endif // VULKAN_ENABLED

	if (rd == nullptr) {
		return false;
	}

	if (!compile_all_shaders()) {
		release_resources();
		return false;
	}

	device_name = rd->get_device_name();
	initialized = true;
	return true;
#else
	return false;
#endif // RD_ENABLED
}

void BakerGpuBackend::shutdown() {
	MutexLock lock(gpu_mutex);
	release_resources();
}

bool BakerGpuBackend::encode_mip_gpu(const uint8_t *p_rgba8, int p_w, int p_h, BakeFormat p_format, float p_rdo_lambda, Vector<uint8_t> &r_out) {
#ifdef RD_ENABLED
	if (!initialized || rd == nullptr || p_w <= 0 || p_h <= 0) {
		return false;
	}

	BakerShaderId shader_id = SHADER_MAX;
	if (p_format == FORMAT_BC1 || p_format == FORMAT_BC2 || p_format == FORMAT_BC3) {
		shader_id = SHADER_BC1_BC3_ENCODE;
	} else if (p_format == FORMAT_BC4 || p_format == FORMAT_BC5) {
		shader_id = SHADER_BC_RGTC_ENCODE;
	} else if (p_format == FORMAT_BC7) {
		shader_id = SHADER_BC7_MODE6_MODE1;
	} else {
		return false;
	}

	const uint32_t src_bytes = static_cast<uint32_t>(p_w) * static_cast<uint32_t>(p_h) * 4u;
	const uint32_t dst_bytes = format_mip_byte_size(p_w, p_h, p_format);
	const uint64_t budget_bytes = static_cast<uint64_t>(vram_budget_mb) * 1024ull * 1024ull;
	if (static_cast<uint64_t>(src_bytes) + static_cast<uint64_t>(dst_bytes) * 2ull > budget_bytes) {
		return false;
	}

	RID src_buf = rd->storage_buffer_create(src_bytes, Span<uint8_t>(p_rgba8, src_bytes));
	RID dst_buf = rd->storage_buffer_create(dst_bytes);
	if (src_buf.is_null() || dst_buf.is_null()) {
		if (src_buf.is_valid()) {
			rd->free_rid(src_buf);
		}
		if (dst_buf.is_valid()) {
			rd->free_rid(dst_buf);
		}
		return false;
	}

	Vector<RenderingDevice::Uniform> uniforms;
	{
		RenderingDevice::Uniform u0;
		u0.uniform_type = RenderingDevice::UNIFORM_TYPE_STORAGE_BUFFER;
		u0.binding = 0;
		u0.append_id(src_buf);
		uniforms.push_back(u0);

		RenderingDevice::Uniform u1;
		u1.uniform_type = RenderingDevice::UNIFORM_TYPE_STORAGE_BUFFER;
		u1.binding = 1;
		u1.append_id(dst_buf);
		uniforms.push_back(u1);
	}
	RID uset = rd->uniform_set_create(uniforms, pipelines[shader_id].shader, 0);
	if (uset.is_null()) {
		rd->free_rid(dst_buf);
		rd->free_rid(src_buf);
		return false;
	}

	BcEncodePushConstants pc;
	pc.width = static_cast<uint32_t>(p_w);
	pc.height = static_cast<uint32_t>(p_h);
	pc.blocks_x = (pc.width + 3u) / 4u;
	pc.blocks_y = (pc.height + 3u) / 4u;
	pc.format = static_cast<uint32_t>(p_format);
	pc.rdo_lambda = p_rdo_lambda;

	RID final_buf = dst_buf;
	RID rdo_buf;
	RID rdo_uset;
	const bool run_rdo = (p_format == FORMAT_BC7 && p_rdo_lambda > 0.0f);
	if (run_rdo) {
		rdo_buf = rd->storage_buffer_create(dst_bytes);
		if (rdo_buf.is_null()) {
			rd->free_rid(uset);
			rd->free_rid(dst_buf);
			rd->free_rid(src_buf);
			return false;
		}
		Vector<RenderingDevice::Uniform> rdo_uniforms;
		RenderingDevice::Uniform ru0;
		ru0.uniform_type = RenderingDevice::UNIFORM_TYPE_STORAGE_BUFFER;
		ru0.binding = 0;
		ru0.append_id(dst_buf);
		rdo_uniforms.push_back(ru0);

		RenderingDevice::Uniform ru1;
		ru1.uniform_type = RenderingDevice::UNIFORM_TYPE_STORAGE_BUFFER;
		ru1.binding = 1;
		ru1.append_id(rdo_buf);
		rdo_uniforms.push_back(ru1);

		rdo_uset = rd->uniform_set_create(rdo_uniforms, pipelines[SHADER_BC_RDO_TILE_MATCH].shader, 0);
		if (rdo_uset.is_null()) {
			rd->free_rid(rdo_buf);
			rd->free_rid(uset);
			rd->free_rid(dst_buf);
			rd->free_rid(src_buf);
			return false;
		}
		final_buf = rdo_buf;
	}

	RenderingDevice::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, pipelines[shader_id].pipeline);
	rd->compute_list_bind_uniform_set(cl, uset, 0);
	rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
	rd->compute_list_dispatch(cl, (pc.blocks_x + 7u) / 8u, (pc.blocks_y + 7u) / 8u, 1u);

	if (run_rdo) {
		rd->compute_list_add_barrier(cl);
		rd->compute_list_bind_compute_pipeline(cl, pipelines[SHADER_BC_RDO_TILE_MATCH].pipeline);
		rd->compute_list_bind_uniform_set(cl, rdo_uset, 0);
		rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
		rd->compute_list_dispatch(cl, (pc.blocks_x + 15u) / 16u, (pc.blocks_y + 7u) / 8u, 1u);
	}
	rd->compute_list_end();

	rd->submit();
	rd->sync();

	r_out = rd->buffer_get_data(final_buf);

	if (rdo_uset.is_valid()) {
		rd->free_rid(rdo_uset);
	}
	if (rdo_buf.is_valid()) {
		rd->free_rid(rdo_buf);
	}
	rd->free_rid(uset);
	rd->free_rid(dst_buf);
	rd->free_rid(src_buf);
	return r_out.size() == static_cast<int>(dst_bytes);
#else
	(void)p_rgba8;
	(void)p_w;
	(void)p_h;
	(void)p_format;
	(void)p_rdo_lambda;
	(void)r_out;
	return false;
#endif
}

bool BakerGpuBackend::run_pack_texture_gpu(const PackTextureJob &p_job, BakeJobResult &r_res) {
	if (p_job.format == FORMAT_RGBA8 || p_job.format == FORMAT_R16 || p_job.format == FORMAT_R32F) {
		return false;
	}
	MipLevelRGBAF mip0;
	assemble_pack_mip0(p_job, mip0);

	MipPyramid pyr;
	build_mip_pyramid(mip0, p_job.mip_flags, p_job.alpha_coverage_threshold, pyr);
	if ((p_job.mip_flags & MIP_FLAG_SPECULAR_AA) != 0 && !p_job.normal_for_roughness.is_empty()) {
		apply_toksvig_specular_aa(pyr, p_job.normal_for_roughness, p_job.normal_width, p_job.normal_height);
	}

	r_res.width = mip0.width;
	r_res.height = mip0.height;
	r_res.mip_count = pyr.levels.size();
	r_res.data.clear();

	for (int k = 0; k < pyr.levels.size(); k++) {
		Vector<uint8_t> rgba8;
		finalize_mip_to_rgba8(pyr.levels[k], p_job.mip_flags, rgba8);
		Vector<uint8_t> encoded;
		if (!encode_mip_gpu(rgba8.ptr(), pyr.levels[k].width, pyr.levels[k].height, p_job.format, p_job.rdo_lambda, encoded)) {
			return false;
		}
		append_bytes_gpu(r_res.data, encoded);
	}
	return true;
}

bool BakerGpuBackend::run_linear_mips_gpu(const LinearMipsTailJob &p_job, BakeJobResult &r_res) {
	if (p_job.format == FORMAT_RGBA8 || p_job.format == FORMAT_R16 || p_job.format == FORMAT_R32F) {
		return false;
	}
	Vector<Vector<uint8_t>> mips_rgba8;
	rebuild_linear_mips_tail_rgba8(p_job, mips_rgba8);

	r_res.width = std::max(1, p_job.width);
	r_res.height = std::max(1, p_job.height);
	r_res.mip_count = mips_rgba8.size();
	r_res.data.clear();

	int mw = r_res.width;
	int mh = r_res.height;
	for (int k = 0; k < mips_rgba8.size(); k++) {
		Vector<uint8_t> encoded;
		if (!encode_mip_gpu(mips_rgba8[k].ptr(), mw, mh, p_job.format, 0.0f, encoded)) {
			return false;
		}
		append_bytes_gpu(r_res.data, encoded);
		mw = std::max(1, mw >> 1);
		mh = std::max(1, mh >> 1);
	}
	return true;
}

Error BakerGpuBackend::execute_batch(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) {
	MutexLock lock(gpu_mutex);
	if (!initialized) {
		return cpu_fallback.execute_batch(p_jobs, r_results);
	}

	const int count = p_jobs.size();
	r_results.resize(count);
	for (int i = 0; i < count; i++) {
		const BakeJob &job = p_jobs[i];
		BakeJobResult &res = r_results.write[i];
		res.job_id = job.job_id;
		res.status = OK;

		bool handled = false;
		if (job.kind == JOB_PACK_TEXTURE) {
			handled = run_pack_texture_gpu(job.pack, res);
		} else if (job.kind == JOB_LINEAR_MIPS_TAIL) {
			handled = run_linear_mips_gpu(job.linear_mips, res);
		}
		if (!handled) {
			Vector<BakeJob> single;
			single.push_back(job);
			Vector<BakeJobResult> single_res;
			cpu_fallback.execute_batch(single, single_res);
			if (!single_res.is_empty()) {
				res = single_res[0];
			}
		}
	}
	return OK;
}

} // namespace GardenBaker
