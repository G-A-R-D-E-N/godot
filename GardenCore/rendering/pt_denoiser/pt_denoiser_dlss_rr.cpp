/**************************************************************************/
/*  pt_denoiser_dlss_rr.cpp                                               */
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

#include "pt_denoiser_dlss_rr.h"

#include "GardenCore/rendering/pt_denoiser/shaders/pt_dlss_rr_pack.glsl.gen.h"

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/math/projection.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "core/templates/hash_set.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

#include <cstring>

using namespace RendererRD;

static constexpr uint32_t VK_LAYOUT_GENERAL = 1;
static constexpr uint32_t VK_LAYOUT_SHADER_READ_ONLY = 5;

static uint32_t _vk_usage_from_rd(uint32_t p_usage_bits) {
	uint32_t usage = 0;
	if (p_usage_bits & RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT) {
		usage |= 0x00000001u; // VK_IMAGE_USAGE_TRANSFER_SRC_BIT
	}
	if (p_usage_bits & (RD::TEXTURE_USAGE_CAN_COPY_TO_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT)) {
		usage |= 0x00000002u; // VK_IMAGE_USAGE_TRANSFER_DST_BIT
	}
	if (p_usage_bits & RD::TEXTURE_USAGE_SAMPLING_BIT) {
		usage |= 0x00000004u; // VK_IMAGE_USAGE_SAMPLED_BIT
	}
	if (p_usage_bits & RD::TEXTURE_USAGE_STORAGE_BIT) {
		usage |= 0x00000008u; // VK_IMAGE_USAGE_STORAGE_BIT
	}
	if (p_usage_bits & RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT) {
		usage |= 0x00000010u; // VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
	}
	if (p_usage_bits & (RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | RD::TEXTURE_USAGE_DEPTH_RESOLVE_ATTACHMENT_BIT)) {
		usage |= 0x00000020u; // VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
	}
	if (p_usage_bits & RD::TEXTURE_USAGE_INPUT_ATTACHMENT_BIT) {
		usage |= 0x00000080u; // VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT
	}
	return usage;
}

static void _free_sl_rid(RD *p_rd, RID &r_rid) {
	if (r_rid.is_valid()) {
		p_rd->free_rid(r_rid);
		r_rid = RID();
	}
}

static RID _create_sl_tex(RD *p_rd, int p_w, int p_h, RD::DataFormat p_fmt) {
	RD::TextureFormat tf;
	tf.texture_type = RD::TEXTURE_TYPE_2D;
	tf.format = p_fmt;
	tf.width = MAX(1, p_w);
	tf.height = MAX(1, p_h);
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	return p_rd->texture_create(tf, RD::TextureView());
}

static SlAbi::Float4x4 _col_major_to_sl(const float p_m[16]) {
	SlAbi::Float4x4 out;
	for (int r = 0; r < 4; r++) {
		out.row[r] = { p_m[r * 4 + 0], p_m[r * 4 + 1], p_m[r * 4 + 2], p_m[r * 4 + 3] };
	}
	return out;
}

static Projection _from_col_major(const float p_m[16]) {
	Projection p;
	for (int c = 0; c < 4; c++) {
		p.columns[c] = Vector4(p_m[c * 4 + 0], p_m[c * 4 + 1], p_m[c * 4 + 2], p_m[c * 4 + 3]);
	}
	return p;
}

static SlAbi::Float4x4 _proj_to_sl(const Projection &p_proj) {
	SlAbi::Float4x4 out;
	for (int r = 0; r < 4; r++) {
		out.row[r] = { float(p_proj.columns[r][0]), float(p_proj.columns[r][1]), float(p_proj.columns[r][2]), float(p_proj.columns[r][3]) };
	}
	return out;
}

static void _store_col_major(const Projection &p_proj, float r_out[16]) {
	for (int c = 0; c < 4; c++) {
		for (int r = 0; r < 4; r++) {
			r_out[c * 4 + r] = float(p_proj.columns[c][r]);
		}
	}
}

// Process-wide state is kept only for the shared Streamline runtime. Frame-local
// tag/evaluate failures are recorded per viewport so one bad viewport does not
// disable DLSS-RR for the others.
static bool s_sl_initialized = false, s_sl_device_bound = false, s_sl_init_failed = false, s_sl_shutting_down = false;
static void *s_sl_vk_dev = nullptr, *s_sl_dll_handle = nullptr;
static SlAbi::SlShutdownFn s_fn_sl_shutdown = nullptr;
static HashSet<uint32_t> s_failed_viewports;
static uint32_t s_next_viewport_id = 1;

// Streamline SDK sample IDs. Override them with NVIDIA-issued IDs through the
// project settings or environment before shipping.
static constexpr uint32_t SL_DEFAULT_APPLICATION_ID = 231313132u;
static constexpr const char *SL_DEFAULT_PROJECT_ID = "a0f57b54-1daf-4934-90ae-c4035c19df04";

static String _sl_setting(const char *p_env, const char *p_setting, const String &p_default) {
	if (OS *os = OS::get_singleton(); os != nullptr) {
		const String env = os->get_environment(p_env).strip_edges();
		if (!env.is_empty()) {
			return env;
		}
	}
	if (ProjectSettings *ps = ProjectSettings::get_singleton(); ps != nullptr) {
		const String value = String(ps->get_setting(p_setting, p_default)).strip_edges();
		if (!value.is_empty()) {
			return value;
		}
	}
	return p_default;
}

PtDenoiserDlssRr::PtDenoiserDlssRr() :
		viewport_id(s_next_viewport_id++) {
}

PtDenoiser::ExternalBackendHook PtDenoiserDlssRr::create_hook() {
	PtDenoiserDlssRr *impl = memnew(PtDenoiserDlssRr);
	PtDenoiser::ExternalBackendHook hook;
	hook.dispatch = &_hook_dispatch;
	hook.release = &_hook_release;
	hook.user_data = impl;
	return hook;
}

PtDenoiser::ExternalBackendHook RendererRD::pt_denoiser_create_dlss_rr_hook() {
	return PtDenoiserDlssRr::create_hook();
}

bool PtDenoiserDlssRr::_hook_dispatch(const PtDenoiser::FrameInputs &p_inputs, const PtDenoiser::Config &p_config, void *p_user_data) {
	PtDenoiserDlssRr *impl = static_cast<PtDenoiserDlssRr *>(p_user_data);
	return impl ? impl->dispatch(p_inputs, p_config) : false;
}

void PtDenoiserDlssRr::_hook_release(void *p_user_data) {
	PtDenoiserDlssRr *impl = static_cast<PtDenoiserDlssRr *>(p_user_data);
	if (impl) {
		impl->release();
		memdelete(impl);
	}
}

PtDenoiserDlssRr::~PtDenoiserDlssRr() {
	release();
}

bool PtDenoiserDlssRr::_load_library() {
	if (dll_handle != nullptr) {
		return true;
	}
	if (load_attempted) {
		return false;
	}
	load_attempted = true;

	if (s_sl_dll_handle != nullptr) {
		dll_handle = s_sl_dll_handle;
		return _resolve_symbols();
	}
	OS *os = OS::get_singleton();
	Vector<String> candidates;
	const String env_dir = os->get_environment("GARDEN_STREAMLINE_SDK_DIR");
	if (!env_dir.is_empty()) {
		candidates.push_back(env_dir.path_join("sl.interposer.dll"));
		candidates.push_back(env_dir.path_join("bin").path_join("x64").path_join("sl.interposer.dll"));
	}
	const String exe_dir = os->get_executable_path().get_base_dir();
	if (!exe_dir.is_empty()) {
		candidates.push_back(exe_dir.path_join("sl.interposer.dll"));
	}

	// Only trusted absolute locations; a bare name could load from the working directory.
	for (const String &path : candidates) {
		if (!path.is_absolute_path() || !FileAccess::exists(path)) {
			continue;
		}
		if (os->open_dynamic_library(path, dll_handle) == OK && dll_handle != nullptr) {
			plugin_dir = path.get_base_dir();
			break;
		}
		dll_handle = nullptr;
	}
	if (dll_handle == nullptr) {
		return false;
	}
	if (!_resolve_symbols()) {
		os->close_dynamic_library(dll_handle);
		dll_handle = nullptr;
		return false;
	}
	s_sl_dll_handle = dll_handle;
	s_fn_sl_shutdown = fn_sl_shutdown;
	return true;
}

bool PtDenoiserDlssRr::_resolve_symbols() {
	OS *os = OS::get_singleton();
	auto load_sym = [&](const char *p_name, auto &r_fn) -> bool {
		void *sym = nullptr;
		if (os->get_dynamic_library_symbol_handle(dll_handle, p_name, sym, true) != OK || sym == nullptr) {
			return false;
		}
		r_fn = reinterpret_cast<std::remove_reference_t<decltype(r_fn)>>(sym);
		return true;
	};
	return load_sym("slInit", fn_sl_init) &&
			load_sym("slShutdown", fn_sl_shutdown) &&
			load_sym("slSetVulkanInfo", fn_sl_set_vulkan_info) &&
			load_sym("slIsFeatureSupported", fn_sl_is_feature_supported) &&
			load_sym("slGetNewFrameToken", fn_sl_get_new_frame_token) &&
			load_sym("slSetConstants", fn_sl_set_constants) &&
			load_sym("slSetTagForFrame", fn_sl_set_tag_for_frame) &&
			load_sym("slEvaluateFeature", fn_sl_evaluate_feature) &&
			load_sym("slGetFeatureFunction", fn_sl_get_feature_function);
}

void PtDenoiserDlssRr::shutdown_process() {
	s_sl_shutting_down = true;
	if (s_sl_initialized && s_fn_sl_shutdown != nullptr) {
		if (RD *rd = RD::get_singleton(); rd != nullptr) {
			rd->flush_and_wait_idle();
		}
		s_fn_sl_shutdown();
	}
	s_sl_initialized = s_sl_device_bound = false;
	s_sl_vk_dev = nullptr;
	s_fn_sl_shutdown = nullptr;
	if (s_sl_dll_handle != nullptr && OS::get_singleton() != nullptr) {
		OS::get_singleton()->close_dynamic_library(s_sl_dll_handle);
		s_sl_dll_handle = nullptr;
	}
	s_failed_viewports.clear();
	s_sl_init_failed = s_sl_shutting_down = false;
}

struct SlEvalPayload {
	SlAbi::SlSetTagForFrameFn fn_set_tag = nullptr;
	SlAbi::SlEvaluateFeatureFn fn_evaluate = nullptr;
	SlAbi::SlHookVkPresentFn fn_hook_present = nullptr;
	SlAbi::SlHookVkAfterPresentFn fn_hook_after_present = nullptr;
	SlAbi::FrameToken *frame_token = nullptr;
	SlAbi::ViewportHandle viewport;
	SlAbi::Resource resources[9];
	SlAbi::ResourceTag tags[9];
	RDD::BufferID eval_ok_src_id;
	RDD::BufferID eval_status_id;
};

static void _sl_eval_driver_callback(RDD *p_driver, RDD::CommandBufferID p_cmd_buf, void *p_userdata) {
	SlEvalPayload *payload = static_cast<SlEvalPayload *>(p_userdata);
	if (payload == nullptr) {
		return;
	}
	void *vk_cmd = p_driver ? reinterpret_cast<void *>(p_driver->get_resource_native_handle(RDD::DRIVER_RESOURCE_COMMAND_BUFFER, p_cmd_buf)) : nullptr;
	if (vk_cmd == nullptr || s_sl_shutting_down || s_failed_viewports.has(payload->viewport.value)) {
		memdelete(payload);
		return;
	}
	for (int i = 0; i < 9; i++) {
		payload->tags[i].resource = &payload->resources[i];
	}
	const SlAbi::Result tag_res = payload->fn_set_tag(*payload->frame_token, payload->viewport, payload->tags, 9, vk_cmd);
	if (tag_res != SlAbi::RESULT_OK) {
		s_failed_viewports.insert(payload->viewport.value);
		print_line(vformat("PT_DENOISER_DLSS_RR fail step=slSetTagForFrame res=%d viewport=%d", int(tag_res), int(payload->viewport.value)));
		memdelete(payload);
		return;
	}
	const SlAbi::BaseStructure *eval_inputs[1] = { &payload->viewport };
	const SlAbi::Result eval_res = payload->fn_evaluate(SlAbi::FEATURE_DLSS_RR, *payload->frame_token, eval_inputs, 1, vk_cmd);
	if (eval_res != SlAbi::RESULT_OK && eval_res != SlAbi::WARN_OUT_OF_VRAM) {
		s_failed_viewports.insert(payload->viewport.value);
		print_line(vformat("PT_DENOISER_DLSS_RR fail step=slEvaluateFeature res=%d viewport=%d", int(eval_res), int(payload->viewport.value)));
	} else {
		if (eval_res == SlAbi::RESULT_OK && payload->eval_ok_src_id.id != 0 && payload->eval_status_id.id != 0) {
			RDD::BufferCopyRegion region;
			region.src_offset = 0;
			region.dst_offset = 0;
			region.size = sizeof(uint32_t);
			p_driver->command_copy_buffer(p_cmd_buf, payload->eval_ok_src_id, payload->eval_status_id, VectorView<RDD::BufferCopyRegion>(&region, 1));
		}
		if (payload->fn_hook_present != nullptr) {
			bool skip = false;
			payload->fn_hook_present(nullptr, nullptr, skip);
		}
		if (payload->fn_hook_after_present != nullptr) {
			payload->fn_hook_after_present();
		}
	}
	memdelete(payload);
}

static void _sl_log_callback(uint32_t p_type, const char *p_msg) {
	if (p_type >= 1u && p_msg != nullptr) {
		print_line(vformat("[SL %d] %s", int(p_type), String::utf8(p_msg).strip_edges()));
	}
}

bool PtDenoiserDlssRr::_init_streamline(RD *p_rd) {
	if (sl_device_bound) {
		return true;
	}
	if (s_sl_init_failed) {
		return false;
	}
	if (!_load_library()) {
		s_sl_init_failed = true;
		return false;
	}
	if (!s_sl_initialized) {
		Char16String dir_u16 = plugin_dir.utf16();
		const wchar_t *plugin_paths[1] = { reinterpret_cast<const wchar_t *>(dir_u16.get_data()) };
		const SlAbi::Feature features[1] = { SlAbi::FEATURE_DLSS_RR };
		SlAbi::Preferences prefs;
		prefs.logLevel = SlAbi::LogLevel::DEFAULT;
		prefs.logMessageCallback = reinterpret_cast<void *>(&_sl_log_callback);
		prefs.pathsToPlugins = plugin_dir.is_empty() ? nullptr : plugin_paths;
		prefs.numPathsToPlugins = plugin_dir.is_empty() ? 0u : 1u;
		prefs.featuresToLoad = features;
		prefs.numFeaturesToLoad = 1;
		prefs.applicationId = uint32_t(_sl_setting("GARDEN_STREAMLINE_APP_ID", "rendering/global_illumination/path_tracing/streamline_application_id", itos(SL_DEFAULT_APPLICATION_ID)).to_int());
		prefs.engine = SlAbi::EngineType::CUSTOM;
		prefs.engineVersion = "1.0.0";
		const CharString project_id = _sl_setting("GARDEN_STREAMLINE_PROJECT_ID", "rendering/global_illumination/path_tracing/streamline_project_id", SL_DEFAULT_PROJECT_ID).utf8();
		prefs.projectId = project_id.get_data();
		prefs.renderAPI = SlAbi::RenderAPI::VULKAN;
		if (fn_sl_init(prefs, SlAbi::SDK_VERSION_2_14_16) != SlAbi::RESULT_OK) {
			s_sl_init_failed = true;
			return false;
		}
		s_sl_initialized = true;
	}
	sl_initialized = true;

	void *vk_inst = reinterpret_cast<void *>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TOPMOST_OBJECT, RID(), 0));
	void *vk_phys = reinterpret_cast<void *>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_PHYSICAL_DEVICE, RID(), 0));
	void *vk_dev = reinterpret_cast<void *>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_LOGICAL_DEVICE, RID(), 0));
	const uint32_t q_fam = uint32_t(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_QUEUE_FAMILY, RID(), 0));
	if (vk_inst == nullptr || vk_phys == nullptr || vk_dev == nullptr) {
		s_sl_init_failed = true;
		return false;
	}

	SlAbi::AdapterInfo adapter;
	adapter.vkPhysicalDevice = vk_phys;
	if (fn_sl_is_feature_supported(SlAbi::FEATURE_DLSS_RR, adapter) != SlAbi::RESULT_OK) {
		s_sl_init_failed = true;
		return false;
	}

	if (!s_sl_device_bound || s_sl_vk_dev != vk_dev) {
		SlAbi::VulkanInfo vk_info;
		vk_info.instance = vk_inst;
		vk_info.physicalDevice = vk_phys;
		vk_info.device = vk_dev;
		vk_info.graphicsQueueFamily = vk_info.computeQueueFamily = q_fam;
		if (fn_sl_set_vulkan_info(vk_info) != SlAbi::RESULT_OK) {
			s_sl_init_failed = true;
			return false;
		}
		s_sl_device_bound = true;
		s_sl_vk_dev = vk_dev;
	}

	void *fn_ptr = nullptr;
	if (fn_sl_get_feature_function(SlAbi::FEATURE_DLSS_RR, "slDLSSDSetOptions", fn_ptr) != SlAbi::RESULT_OK || fn_ptr == nullptr) {
		s_sl_init_failed = true;
		return false;
	}
	fn_sl_dlssd_set_options = reinterpret_cast<SlAbi::SlDLSSDSetOptionsFn>(fn_ptr);
	void *present_ptr = nullptr;
	if (fn_sl_get_feature_function(SlAbi::FEATURE_COMMON, "slHookVkPresent", present_ptr) == SlAbi::RESULT_OK && present_ptr != nullptr) {
		fn_sl_hook_vk_present = reinterpret_cast<SlAbi::SlHookVkPresentFn>(present_ptr);
	}
	void *after_present_ptr = nullptr;
	if (fn_sl_get_feature_function(SlAbi::FEATURE_COMMON, "slHookVkAfterPresent", after_present_ptr) == SlAbi::RESULT_OK && after_present_ptr != nullptr) {
		fn_sl_hook_vk_after_present = reinterpret_cast<SlAbi::SlHookVkAfterPresentFn>(after_present_ptr);
	}
	void *free_ptr = nullptr;
	if (OS::get_singleton()->get_dynamic_library_symbol_handle(dll_handle, "slFreeResources", free_ptr, true) == OK && free_ptr != nullptr) {
		fn_sl_free_resources = reinterpret_cast<SlAbi::SlFreeResourcesFn>(free_ptr);
	}
	sl_device_bound = true;
	return true;
}

bool PtDenoiserDlssRr::_ensure_pack_pipeline(RD *p_rd) {
	if (pack_shader == nullptr) {
		Vector<String> modes;
		modes.push_back("");
		modes.push_back("\n#define MODE_ADD_EMISSION\n");
		pack_shader = memnew(PtDlssRrPackShaderRD);
		pack_shader->initialize(modes);
		pack_version = pack_shader->version_create();
	}
	if (!pack_pipeline.is_valid()) {
		pack_pipeline = p_rd->compute_pipeline_create(pack_shader->version_get_shader(pack_version, 0));
	}
	if (!add_emission_pipeline.is_valid()) {
		add_emission_pipeline = p_rd->compute_pipeline_create(pack_shader->version_get_shader(pack_version, 1));
	}
	if (!pack_ubo.is_valid()) {
		pack_ubo = p_rd->uniform_buffer_create(sizeof(PackParamsUbo));
	}
	if (!sampler_nearest.is_valid()) {
		RD::SamplerState s_near;
		s_near.mag_filter = RD::SAMPLER_FILTER_NEAREST;
		s_near.min_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler_nearest = p_rd->sampler_create(s_near);
	}
	if (!dummy_black.is_valid()) {
		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		tf.width = 1;
		tf.height = 1;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;
		Vector<uint8_t> zeros;
		zeros.resize_initialized(8);
		Vector<Vector<uint8_t>> data;
		data.push_back(zeros);
		dummy_black = p_rd->texture_create(tf, RD::TextureView(), data);
	}
	if (!eval_status_buf.is_valid()) {
		eval_status_buf = p_rd->storage_buffer_create(sizeof(uint32_t));
	}
	if (!eval_ok_src_buf.is_valid()) {
		Vector<uint8_t> one_bytes;
		one_bytes.resize(sizeof(uint32_t));
		const uint32_t one = 1u;
		memcpy(one_bytes.ptrw(), &one, sizeof(uint32_t));
		eval_ok_src_buf = p_rd->storage_buffer_create(sizeof(uint32_t), one_bytes);
	}
	return pack_pipeline.is_valid() && add_emission_pipeline.is_valid() && pack_ubo.is_valid() && sampler_nearest.is_valid() && dummy_black.is_valid() && eval_status_buf.is_valid() && eval_ok_src_buf.is_valid();
}

void PtDenoiserDlssRr::_release_textures(RD *p_rd) {
	_free_sl_rid(p_rd, in_color);
	_free_sl_rid(p_rd, in_normals);
	_free_sl_rid(p_rd, in_roughness);
	_free_sl_rid(p_rd, in_spec_hit_dist);
	_free_sl_rid(p_rd, in_mv);
	_free_sl_rid(p_rd, out_color);
	res_in_mv = SlAbi::Resource();
	res_in_color = SlAbi::Resource();
	res_in_normals = SlAbi::Resource();
	res_in_roughness = SlAbi::Resource();
	res_in_spec_hit_dist = SlAbi::Resource();
	allocated_size = Size2i();
}

bool PtDenoiserDlssRr::_sync_textures(RD *p_rd, const Size2i &p_size) {
	if (allocated_size == p_size && in_color.is_valid() && out_color.is_valid()) {
		return true;
	}
	_release_textures(p_rd);
	in_color = _create_sl_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_R16G16B16A16_SFLOAT);
	in_normals = _create_sl_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_R16G16B16A16_SFLOAT);
	in_roughness = _create_sl_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_R16_SFLOAT);
	in_spec_hit_dist = _create_sl_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_R16_SFLOAT);
	in_mv = _create_sl_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_R16G16_SFLOAT);
	out_color = _create_sl_tex(p_rd, p_size.x, p_size.y, RD::DATA_FORMAT_R16G16B16A16_SFLOAT);
	if (!in_color.is_valid() || !in_normals.is_valid() || !in_roughness.is_valid() || !in_spec_hit_dist.is_valid() || !in_mv.is_valid() || !out_color.is_valid()) {
		_release_textures(p_rd);
		return false;
	}
	res_in_mv = _make_vk_resource(p_rd, in_mv, p_size, VK_LAYOUT_GENERAL);
	res_in_color = _make_vk_resource(p_rd, in_color, p_size, VK_LAYOUT_GENERAL);
	res_in_normals = _make_vk_resource(p_rd, in_normals, p_size, VK_LAYOUT_GENERAL);
	res_in_roughness = _make_vk_resource(p_rd, in_roughness, p_size, VK_LAYOUT_GENERAL);
	res_in_spec_hit_dist = _make_vk_resource(p_rd, in_spec_hit_dist, p_size, VK_LAYOUT_GENERAL);
	allocated_size = p_size;
	return true;
}

bool PtDenoiserDlssRr::_dispatch_pack(RD *p_rd, const PtDenoiser::FrameInputs &p_inputs, const PtDenoiser::Config &p_config, const Projection &p_clip_to_prev) {
	PackParamsUbo ubo = {};
	if (p_inputs.matrices_valid) {
		_store_col_major(p_clip_to_prev, ubo.clip_to_prev_clip);
		ubo.use_matrices = 1u;
	}
	ubo.inv_size[0] = 1.0f / float(p_inputs.size.x);
	ubo.inv_size[1] = 1.0f / float(p_inputs.size.y);
	ubo.width = uint32_t(p_inputs.size.x);
	ubo.height = uint32_t(p_inputs.size.y);
	ubo.has_emission = p_inputs.emission.is_valid() ? 1u : 0u;
	ubo.max_radiance = p_config.max_radiance;
	ubo.additive = p_inputs.unified_direct ? 0u : 1u;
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
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_inputs.diffuse_albedo),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_inputs.specular_f0_rough),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, p_inputs.normal_roughness),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, p_inputs.depth),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 8, p_inputs.primary_mv),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, in_color),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 10, in_normals),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 11, in_roughness),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 12, in_spec_hit_dist),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 13, out_color),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 14, in_mv));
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

RID PtDenoiserDlssRr::_prepare_add_emission_set(const PtDenoiser::FrameInputs &p_inputs) {
	if (!add_emission_pipeline.is_valid()) {
		return RID();
	}
	UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
	const RID sh = pack_shader->version_get_shader(pack_version, 1);
	return cache->get_cache(sh, 0,
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, pack_ubo),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, sampler_nearest),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_inputs.emission.is_valid() ? p_inputs.emission : dummy_black),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 3, p_inputs.output_hdr),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, out_color),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_inputs.depth),
			RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, eval_status_buf));
}

void PtDenoiserDlssRr::_dispatch_add_emission(RD *p_rd, const PtDenoiser::FrameInputs &p_inputs, RID p_set) {
	if (p_set.is_null()) {
		return;
	}
	RD::ComputeListID list = p_rd->compute_list_begin();
	p_rd->compute_list_bind_compute_pipeline(list, add_emission_pipeline);
	p_rd->compute_list_bind_uniform_set(list, p_set, 0);
	p_rd->compute_list_dispatch(list, (uint32_t(p_inputs.size.x) + 7) / 8, (uint32_t(p_inputs.size.y) + 7) / 8, 1);
	p_rd->compute_list_end();
}

SlAbi::Resource PtDenoiserDlssRr::_make_vk_resource(RD *p_rd, RID p_tex, const Size2i &p_size, uint32_t p_vk_layout) const {
	SlAbi::Resource res;
	res.type = SlAbi::ResourceType::TEX2D;
	res.native = reinterpret_cast<void *>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_tex, 0));
	res.view = reinterpret_cast<void *>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_VIEW, p_tex, 0));
	res.nativeFormat = uint32_t(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_DATA_FORMAT, p_tex, 0));
	res.state = p_vk_layout;
	res.width = uint32_t(p_size.x);
	res.height = uint32_t(p_size.y);
	res.mipLevels = 1;
	res.arrayLayers = 1;
	res.usage = _vk_usage_from_rd(p_rd->texture_get_format(p_tex).usage_bits);
	return res;
}

bool PtDenoiserDlssRr::dispatch(const PtDenoiser::FrameInputs &p_inputs, const PtDenoiser::Config &p_config) {
	RD *rd = RD::get_singleton();
	if (p_inputs.history_reset || p_inputs.size != allocated_size) {
		viewport_failed = false;
		s_failed_viewports.erase(viewport_id);
	}
	if (s_failed_viewports.has(viewport_id)) {
		viewport_failed = true;
	}
	if (viewport_failed || s_sl_shutting_down || rd == nullptr || !_init_streamline(rd) || !_ensure_pack_pipeline(rd) || !_sync_textures(rd, p_inputs.size)) {
		return false;
	}
	// Prepare the composite pass before anything is queued, so a failure here
	// falls back with output_hdr untouched.
	RID emission_set = _prepare_add_emission_set(p_inputs);
	if (emission_set.is_null()) {
		print_line("PT_DENOISER_DLSS_RR fail step=emission_set");
		return false;
	}
	const Projection v2c = _from_col_major(p_inputs.view_to_clip);
	const Projection c2v = v2c.inverse();
	const Projection w2v = _from_col_major(p_inputs.world_to_view);
	const Projection v2w = w2v.inverse();
	const Projection prev_v2c = _from_col_major(p_inputs.view_to_clip_prev);
	const Projection prev_w2v = _from_col_major(p_inputs.world_to_view_prev);
	const Projection clip_to_prev = prev_v2c * prev_w2v * v2w * c2v;

	if (!_dispatch_pack(rd, p_inputs, p_config, clip_to_prev)) {
		print_line("PT_DENOISER_DLSS_RR fail step=dispatch_pack");
		return false;
	}

	const uint32_t fidx = p_inputs.frame_index ? p_inputs.frame_index : frame_counter;
	SlAbi::FrameToken *frame_token = nullptr;
	if (fn_sl_get_new_frame_token(frame_token, &fidx) != SlAbi::RESULT_OK || frame_token == nullptr) {
		return false;
	}

	SlAbi::Constants consts;
	consts.cameraViewToClip = _proj_to_sl(v2c);
	consts.clipToCameraView = _proj_to_sl(c2v);
	consts.clipToLensClip = _proj_to_sl(Projection());
	consts.clipToPrevClip = _proj_to_sl(clip_to_prev);
	consts.prevClipToClip = _proj_to_sl(clip_to_prev.inverse());
	consts.jitterOffset = { p_inputs.camera_jitter[0], p_inputs.camera_jitter[1] };
	consts.mvecScale = { 1.0f, 1.0f };
	consts.cameraPinholeOffset = { 0.0f, 0.0f };
	consts.cameraPos = { p_inputs.camera_pos[0], p_inputs.camera_pos[1], p_inputs.camera_pos[2] };
	consts.cameraUp = { p_inputs.camera_up[0], p_inputs.camera_up[1], p_inputs.camera_up[2] };
	consts.cameraRight = { p_inputs.camera_right[0], p_inputs.camera_right[1], p_inputs.camera_right[2] };
	consts.cameraFwd = { p_inputs.camera_fwd[0], p_inputs.camera_fwd[1], p_inputs.camera_fwd[2] };
	consts.cameraNear = p_inputs.camera_near;
	consts.cameraFar = p_inputs.camera_far;
	consts.cameraFOV = (p_inputs.camera_fov > 3.15f) ? Math::deg_to_rad(p_inputs.camera_fov) : p_inputs.camera_fov;
	consts.cameraAspectRatio = float(p_inputs.size.x) / float(MAX(1, p_inputs.size.y));
	// FSR2's (-1, -1) static-geometry sentinel is rebuilt into in_mv during
	// _dispatch_pack before tagging, so no invalid sentinel remains for DLSS-RR.
	consts.motionVectorsInvalidValue = SlAbi::INVALID_FLOAT;
	consts.depthInverted = SlAbi::Boolean::TRUE_VAL;
	consts.cameraMotionIncluded = SlAbi::Boolean::TRUE_VAL;
	consts.motionVectors3D = SlAbi::Boolean::FALSE_VAL;
	consts.orthographicProjection = v2c.is_orthogonal() ? SlAbi::Boolean::TRUE_VAL : SlAbi::Boolean::FALSE_VAL;
	consts.reset = p_inputs.history_reset ? SlAbi::Boolean::TRUE_VAL : SlAbi::Boolean::FALSE_VAL;

	SlAbi::ViewportHandle viewport(viewport_id);
	if (fn_sl_set_constants(consts, *frame_token, viewport) != SlAbi::RESULT_OK) {
		return false;
	}

	SlAbi::DLSSDOptions opts;
	opts.mode = SlAbi::DLSSMode::DLAA;
	opts.outputWidth = uint32_t(p_inputs.size.x);
	opts.outputHeight = uint32_t(p_inputs.size.y);
	opts.colorBuffersHDR = SlAbi::Boolean::TRUE_VAL;
	opts.normalRoughnessMode = SlAbi::DLSSDNormalRoughnessMode::UNPACKED;
	opts.worldToCameraView = _col_major_to_sl(p_inputs.world_to_view);
	opts.cameraViewToWorld = _proj_to_sl(v2w);
	opts.dlaaPreset = opts.qualityPreset = SlAbi::DLSSDPreset::DEFAULT;
	if (fn_sl_dlssd_set_options(viewport, opts) != SlAbi::RESULT_OK) {
		return false;
	}

	const SlAbi::Extent ext = { 0, 0, uint32_t(p_inputs.size.x), uint32_t(p_inputs.size.y) };
	SlEvalPayload *payload = memnew(SlEvalPayload);
	payload->fn_set_tag = fn_sl_set_tag_for_frame;
	payload->fn_evaluate = fn_sl_evaluate_feature;
	payload->fn_hook_present = fn_sl_hook_vk_present;
	payload->fn_hook_after_present = fn_sl_hook_vk_after_present;
	payload->frame_token = frame_token;
	payload->viewport = viewport;
	payload->resources[0] = _make_vk_resource(rd, p_inputs.depth, p_inputs.size, VK_LAYOUT_SHADER_READ_ONLY);
	payload->resources[1] = res_in_mv;
	payload->resources[2] = res_in_color;
	payload->resources[3] = _make_vk_resource(rd, out_color, p_inputs.size, VK_LAYOUT_GENERAL);
	payload->resources[4] = _make_vk_resource(rd, p_inputs.diffuse_albedo, p_inputs.size, VK_LAYOUT_SHADER_READ_ONLY);
	payload->resources[5] = _make_vk_resource(rd, p_inputs.specular_f0_rough, p_inputs.size, VK_LAYOUT_SHADER_READ_ONLY);
	payload->resources[6] = res_in_normals;
	payload->resources[7] = res_in_roughness;
	payload->resources[8] = res_in_spec_hit_dist;

	const SlAbi::BufferType types[9] = {
		SlAbi::BUFFER_DEPTH, SlAbi::BUFFER_MOTION_VECTORS, SlAbi::BUFFER_SCALING_INPUT_COLOR,
		SlAbi::BUFFER_SCALING_OUTPUT_COLOR, SlAbi::BUFFER_ALBEDO, SlAbi::BUFFER_SPECULAR_ALBEDO,
		SlAbi::BUFFER_NORMALS, SlAbi::BUFFER_ROUGHNESS, SlAbi::BUFFER_SPECULAR_HIT_DISTANCE
	};
	for (int i = 0; i < 9; i++) {
		const SlAbi::Resource &r = payload->resources[i];
		if (r.native == nullptr || r.view == nullptr || r.nativeFormat == 0) {
			viewport_failed = true;
			memdelete(payload);
			print_line(vformat("PT_DENOISER_DLSS_RR fail step=invalid_resource idx=%d native=%d view=%d fmt=%d",
					i, int(r.native != nullptr), int(r.view != nullptr), int(r.nativeFormat)));
			return false;
		}
		payload->tags[i].resource = &payload->resources[i];
		payload->tags[i].type = types[i];
		payload->tags[i].lifecycle = SlAbi::ResourceLifecycle::VALID_UNTIL_EVALUATE;
		payload->tags[i].extent = ext;
	}

	if (rd->buffer_clear(eval_status_buf, 0, sizeof(uint32_t)) != OK) {
		memdelete(payload);
		return false;
	}
	payload->eval_ok_src_id.id = rd->get_driver_resource(RD::DRIVER_RESOURCE_BUFFER, eval_ok_src_buf, 0);
	payload->eval_status_id.id = rd->get_driver_resource(RD::DRIVER_RESOURCE_BUFFER, eval_status_buf, 0);

	RD::CallbackResource cb_res[11];
	const RID rids[9] = {
		p_inputs.depth, in_mv, in_color, out_color,
		p_inputs.diffuse_albedo, p_inputs.specular_f0_rough, in_normals, in_roughness, in_spec_hit_dist
	};
	const RD::CallbackResourceUsage kSample = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
	const RD::CallbackResourceUsage kRw = RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE;
	const RD::CallbackResourceUsage usages[9] = { kSample, kRw, kRw, kRw, kSample, kSample, kRw, kRw, kRw };
	for (int i = 0; i < 9; i++) {
		cb_res[i] = { rids[i], RD::CALLBACK_RESOURCE_TYPE_TEXTURE, usages[i] };
	}
	cb_res[9] = { eval_ok_src_buf, RD::CALLBACK_RESOURCE_TYPE_BUFFER, RD::CALLBACK_RESOURCE_USAGE_COPY_FROM };
	cb_res[10] = { eval_status_buf, RD::CALLBACK_RESOURCE_TYPE_BUFFER, RD::CALLBACK_RESOURCE_USAGE_COPY_TO };
	if (rd->driver_callback_add(&_sl_eval_driver_callback, payload, VectorView<RD::CallbackResource>(cb_res, 11)) != OK) {
		memdelete(payload);
		return false;
	}
	_dispatch_add_emission(rd, p_inputs, emission_set);
	frame_counter++;
	if (!banner_printed) {
		banner_printed = true;
		print_line(vformat("PT_DENOISER backend=DLSS_RR streamline=2.14.16 mode=DLAA preset=DEFAULT size=%dx%d", p_inputs.size.x, p_inputs.size.y));
	}
	return true;
}

void PtDenoiserDlssRr::release() {
	RD *rd = RD::get_singleton();
	if (sl_device_bound && s_sl_initialized && fn_sl_free_resources != nullptr) {
		if (rd != nullptr) {
			rd->flush_and_wait_idle();
		}
		fn_sl_free_resources(SlAbi::FEATURE_DLSS_RR, SlAbi::ViewportHandle(viewport_id));
	}
	s_failed_viewports.erase(viewport_id);
	if (rd != nullptr) {
		_release_textures(rd);
		_free_sl_rid(rd, pack_pipeline);
		_free_sl_rid(rd, add_emission_pipeline);
		if (pack_shader != nullptr) {
			if (pack_version.is_valid()) {
				pack_shader->version_free(pack_version);
				pack_version = RID();
			}
			memdelete(pack_shader);
			pack_shader = nullptr;
		}
		_free_sl_rid(rd, pack_ubo);
		_free_sl_rid(rd, sampler_nearest);
		_free_sl_rid(rd, dummy_black);
		_free_sl_rid(rd, eval_status_buf);
		_free_sl_rid(rd, eval_ok_src_buf);
	}
	sl_initialized = sl_device_bound = load_attempted = banner_printed = viewport_failed = false;
	fn_sl_free_resources = nullptr;
	s_sl_init_failed = false;
}
