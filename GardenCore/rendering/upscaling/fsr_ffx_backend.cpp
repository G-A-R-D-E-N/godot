/**************************************************************************/
/*  fsr_ffx_backend.cpp                                                   */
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

#include "fsr_ffx_backend.h"

#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"

#include <algorithm>
#include <cstring>
#include <type_traits>

namespace RendererRD {

static void _collect_ffx_candidates(Vector<String> &r_candidates) {
	OS *os = OS::get_singleton();
	if (os == nullptr) {
		return;
	}
#if defined(WINDOWS_ENABLED)
	const char *names[] = { "amd_fidelityfx_loader_vk.dll", "amd_fidelityfx_vk.dll" };
#else
	const char *names[] = { "libamd_fidelityfx_loader_vk.so", "libamd_fidelityfx_vk.so" };
#endif
	const String env_dir = os->get_environment("GARDEN_FFX_SDK_DIR");
	const String exe_dir = os->get_executable_path().get_base_dir();
	for (const char *name : names) {
		if (!env_dir.is_empty()) {
			r_candidates.push_back(env_dir.path_join(name));
			r_candidates.push_back(env_dir.path_join("bin").path_join("x64").path_join(name));
		}
		if (!exe_dir.is_empty()) {
			r_candidates.push_back(exe_dir.path_join(name));
		}
	}
}

static void _reset_ffx_probes(GardenUpscaling::UpscaleRuntimeProbes &r_probes) {
	r_probes.has_ffx_vk_loader = false;
	r_probes.has_ffx_fsr3_sr = false;
	r_probes.has_ffx_fsr4_sr = false;
	r_probes.has_ffx_fsr3_fg = false;
	r_probes.has_ffx_fsr4_fg = false;
}

static float _upscale_ratio_for_quality(GardenUpscaling::UpscaleQuality p_quality) {
	switch (p_quality) {
		case GardenUpscaling::UpscaleQuality::NativeAA:
			return 1.0f;
		case GardenUpscaling::UpscaleQuality::Quality:
			return 1.5f;
		case GardenUpscaling::UpscaleQuality::Balanced:
			return 1.7f;
		case GardenUpscaling::UpscaleQuality::Performance:
			return 2.0f;
		case GardenUpscaling::UpscaleQuality::UltraPerformance:
			return 3.0f;
		default:
			return 1.5f;
	}
}

uint32_t FsrFfxBackend::parse_provider_major_version(const char *p_name) {
	if (p_name == nullptr) {
		return 0;
	}
	const char *p = p_name;
	while (*p != '\0' && (*p < '0' || *p > '9')) {
		++p;
	}
	if (*p == '\0') {
		return 0;
	}
	uint32_t major = 0;
	while (*p >= '0' && *p <= '9') {
		major = major * 10u + uint32_t(*p - '0');
		++p;
	}
	return major;
}

FsrFfxBackend::~FsrFfxBackend() {
	shutdown();
}

const char *FsrFfxBackend::get_name() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return active_fsr4 ? "FSR 4 (FidelityFX 2.4.0)" : "FSR 3 (FidelityFX 2.4.0)";
}

bool FsrFfxBackend::is_initialized() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return initialized;
}

GardenUpscaling::UpscaleRuntimeProbes FsrFfxBackend::get_runtime_probes() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return runtime_probes;
}

bool FsrFfxBackend::is_fsr4_active() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return active_fsr4;
}

bool FsrFfxBackend::is_fsr4_fg_active() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return active_fsr4_fg && fg_ctx != nullptr && fg_configured && fg_swapchain_ctx != nullptr;
}

bool FsrFfxBackend::is_fg_context_allocated() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return fg_ctx != nullptr;
}

bool FsrFfxBackend::is_fg_configured() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return fg_configured;
}

bool FsrFfxBackend::is_fg_active() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return fg_ctx != nullptr && fg_ctx_verified && fg_configured && fg_swapchain_ctx != nullptr && !fg_swapchain_degraded;
}

bool FsrFfxBackend::is_upscale_active() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return upscale_ctx != nullptr && upscale_verified;
}

#ifdef VULKAN_ENABLED
bool FsrFfxBackend::get_fg_swapchain_functions(FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK &r_functions) const {
	std::lock_guard<std::mutex> lock(state_mutex);
	if (fg_swapchain_ctx == nullptr || fg_swapchain_degraded || fg_swapchain_fns.pOutCreateSwapchainFFXAPI == nullptr) {
		return false;
	}
	r_functions = fg_swapchain_fns;
	return true;
}

FfxUpscaleAbi::ffxContext FsrFfxBackend::get_fg_swapchain_context() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return fg_swapchain_ctx;
}
#endif

UpscaleVulkanHandles FsrFfxBackend::get_vulkan_handles() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return vk_handles;
}

bool FsrFfxBackend::is_fg_swapchain_ready() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return initialized && fg_swapchain_ctx != nullptr && !fg_swapchain_degraded && fg_swapchain_fns.pOutCreateSwapchainFFXAPI != nullptr;
}

bool FsrFfxBackend::is_fg_swapchain_degraded() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return fg_swapchain_degraded;
}

void FsrFfxBackend::set_flush_idle_callback(FlushIdleFn p_fn, void *p_user_data) {
	std::lock_guard<std::mutex> lock(state_mutex);
	flush_idle_fn = p_fn;
	flush_idle_user_data = p_user_data;
}

bool FsrFfxBackend::_load_library() {
	if (dll_handle != nullptr) {
		return true;
	}
	if (load_attempted) {
		return false;
	}
	load_attempted = true;

	OS *os = OS::get_singleton();
	if (os == nullptr) {
		return false;
	}
	Vector<String> candidates;
	_collect_ffx_candidates(candidates);
	for (const String &path : candidates) {
		if (!path.is_absolute_path() || !FileAccess::exists(path)) {
			continue;
		}
		if (os->open_dynamic_library(path, dll_handle) == OK && dll_handle != nullptr) {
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
	return true;
}

bool FsrFfxBackend::_resolve_symbols() {
	OS *os = OS::get_singleton();
	auto load_sym = [&](const char *p_name, auto &r_fn) -> bool {
		void *sym = nullptr;
		if (os->get_dynamic_library_symbol_handle(dll_handle, p_name, sym, true) != OK || sym == nullptr) {
			return false;
		}
		r_fn = reinterpret_cast<std::remove_reference_t<decltype(r_fn)>>(sym);
		return true;
	};
	return load_sym("ffxCreateContext", fn_create_context) &&
			load_sym("ffxDestroyContext", fn_destroy_context) &&
			load_sym("ffxConfigure", fn_configure) &&
			load_sym("ffxQuery", fn_query) &&
			load_sym("ffxDispatch", fn_dispatch);
}

void FsrFfxBackend::_probe_providers(const UpscaleVulkanHandles &p_vk, GardenUpscaling::UpscaleRuntimeProbes &r_probes) {
	if (fn_query == nullptr) {
		return;
	}
	FfxUpscaleAbi::VkDeviceContext dev_ctx;
	dev_ctx.vkDevice = reinterpret_cast<FfxUpscaleAbi::FfxVkDevice>(p_vk.vk_device);
	dev_ctx.vkPhysicalDevice = reinterpret_cast<FfxUpscaleAbi::FfxVkPhysicalDevice>(p_vk.vk_physical_device);
	dev_ctx.vkDeviceProcAddr = reinterpret_cast<FfxUpscaleAbi::FfxPfnVkGetDeviceProcAddr>(p_vk.vk_device_proc_addr);

	auto probe_effect = [&](uint64_t p_create_desc_type, bool &r_has_v3, bool &r_has_v4, uint64_t &r_v3_id, uint64_t &r_v4_id) {
		r_has_v3 = false;
		r_has_v4 = false;
		r_v3_id = 0;
		r_v4_id = 0;
		uint64_t count = 0;
		FfxUpscaleAbi::ffxQueryDescGetVersions q = {};
		q.header.type = FfxUpscaleAbi::FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
		q.createDescType = p_create_desc_type;
		q.device = &dev_ctx;
		q.outputCount = &count;
		if (fn_query(nullptr, &q.header) != FfxUpscaleAbi::FFX_API_RETURN_OK || count == 0) {
			return;
		}
		Vector<uint64_t> ids;
		Vector<const char *> names;
		ids.resize(int64_t(count));
		names.resize(int64_t(count));
		q.versionIds = ids.ptrw();
		q.versionNames = names.ptrw();
		if (fn_query(nullptr, &q.header) != FfxUpscaleAbi::FFX_API_RETURN_OK) {
			return;
		}
		for (uint64_t i = 0; i < count; i++) {
			const uint32_t major = parse_provider_major_version(names[int64_t(i)]);
			if (major == 4u) {
				if (!r_has_v4) {
					r_has_v4 = true;
					r_v4_id = ids[int64_t(i)];
				}
			} else if (major == 3u) {
				if (!r_has_v3) {
					r_has_v3 = true;
					r_v3_id = ids[int64_t(i)];
				}
			}
		}
	};

	probe_effect(FfxUpscaleAbi::FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, r_probes.has_ffx_fsr3_sr, r_probes.has_ffx_fsr4_sr, fsr3_sr_version_id, fsr4_sr_version_id);
	probe_effect(FfxUpscaleAbi::FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, r_probes.has_ffx_fsr3_fg, r_probes.has_ffx_fsr4_fg, fsr3_fg_version_id, fsr4_fg_version_id);
}

bool FsrFfxBackend::_verify_provider_version(FfxUpscaleAbi::ffxContext p_ctx, uint64_t p_expected_id, uint32_t p_expected_major) const {
	if (p_ctx == nullptr || fn_query == nullptr || p_expected_id == 0 || p_expected_major == 0) {
		return false;
	}
	FfxUpscaleAbi::ffxQueryGetProviderVersion q = {};
	q.header.type = FfxUpscaleAbi::FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
	if (fn_query(&p_ctx, &q.header) != FfxUpscaleAbi::FFX_API_RETURN_OK) {
		return false;
	}
	return q.versionId == p_expected_id && parse_provider_major_version(q.versionName) == p_expected_major;
}

bool FsrFfxBackend::probe_runtime_capabilities(const UpscaleVulkanHandles &p_vk, GardenUpscaling::UpscaleRuntimeProbes &r_probes) {
	_reset_ffx_probes(r_probes);
	FsrFfxBackend temp;
	if (!temp._load_library()) {
		return false;
	}
	r_probes.has_ffx_vk_loader = true;
	temp._probe_providers(p_vk, r_probes);
	temp.shutdown();
	return true;
}

bool FsrFfxBackend::initialize(const UpscaleVulkanHandles &p_vk, const GardenUpscaling::UpscaleCapabilities &p_caps) {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	if (!_shutdown_locked()) {
		return false;
	}
	if (p_vk.vk_device == nullptr || p_vk.vk_physical_device == nullptr) {
		return false;
	}
	if (!_load_library()) {
		return false;
	}
	vk_handles = p_vk;
	allow_fsr4_sr = p_caps.hw_fsr4_sr;
	allow_fsr4_fg = p_caps.hw_fsr4_fg;
	runtime_probes.has_ffx_vk_loader = true;
	_probe_providers(p_vk, runtime_probes);
	initialized = true;
	++lifecycle_gen;
	return true;
}

bool FsrFfxBackend::_destroy_upscale_context_locked() {
	if (upscale_ctx != nullptr && flush_idle_fn != nullptr) {
		const uint64_t gen = lifecycle_gen;
		FlushIdleFn cb = flush_idle_fn;
		void *cb_user = flush_idle_user_data;
		state_mutex.unlock();
		cb(cb_user);
		state_mutex.lock();
		if (gen != lifecycle_gen) {
			return false;
		}
	}
	if (upscale_ctx != nullptr && fn_destroy_context != nullptr) {
		const FfxUpscaleAbi::ffxReturnCode_t rc = fn_destroy_context(&upscale_ctx, nullptr);
		if (rc != FfxUpscaleAbi::FFX_API_RETURN_OK) {
			print_line(vformat("[FFX] ERROR: Failed to destroy upscale context rc=%d; retaining context.", int(rc)));
			return false;
		}
	}
	upscale_ctx = nullptr;
	upscale_verified = false;
	active_fsr4 = false;
	active_upscale_key = UpscaleContextKey();
	return true;
}

bool FsrFfxBackend::_wait_fg_presents_locked() {
	if (fg_swapchain_ctx != nullptr && fn_dispatch != nullptr) {
		FfxUpscaleAbi::ffxDispatchDescFrameGenerationSwapChainWaitForPresentsVK wait_desc = {};
		wait_desc.header.type = FfxUpscaleAbi::FFX_API_DISPATCH_DESC_TYPE_FGSWAPCHAIN_WAIT_FOR_PRESENTS_VK;
		const FfxUpscaleAbi::ffxReturnCode_t rc = fn_dispatch(&fg_swapchain_ctx, &wait_desc.header);
		if (rc != FfxUpscaleAbi::FFX_API_RETURN_OK) {
			if (flush_idle_fn != nullptr) {
				print_line(vformat("[FFX-FG] WaitForPresents failed rc=%d; invoking flush-idle fallback.", int(rc)));
				const uint64_t gen = lifecycle_gen;
				FlushIdleFn cb = flush_idle_fn;
				void *cb_user = flush_idle_user_data;
				state_mutex.unlock();
				cb(cb_user);
				state_mutex.lock();
				return gen == lifecycle_gen;
			}
			print_line(vformat("[FFX-FG] WARNING: WaitForPresents failed rc=%d with no flush-idle callback registered.", int(rc)));
			return false;
		}
	}
	return true;
}

bool FsrFfxBackend::_destroy_fg_context_only_locked() {
	if (fg_ctx != nullptr && fn_destroy_context != nullptr) {
		const FfxUpscaleAbi::ffxReturnCode_t rc = fn_destroy_context(&fg_ctx, nullptr);
		if (rc != FfxUpscaleAbi::FFX_API_RETURN_OK) {
			print_line(vformat("[FFX-FG] ERROR: Failed to destroy FG context rc=%d; retaining context.", int(rc)));
			return false;
		}
	}
	fg_ctx = nullptr;
	fg_ctx_verified = false;
	fg_configured = false;
	active_fsr4_fg = false;
	return true;
}

bool FsrFfxBackend::_destroy_fg_contexts_locked() {
	if ((fg_ctx != nullptr || fg_swapchain_ctx != nullptr) && flush_idle_fn != nullptr) {
		const uint64_t gen = lifecycle_gen;
		FlushIdleFn cb = flush_idle_fn;
		void *cb_user = flush_idle_user_data;
		state_mutex.unlock();
		cb(cb_user);
		state_mutex.lock();
		if (gen != lifecycle_gen) {
			return false;
		}
	}
	if (!_wait_fg_presents_locked()) {
		print_line("[FFX-FG] Refusing FG teardown after WaitForPresents failure without flush-idle callback.");
		return false;
	}
	if (fg_swapchain_degraded && fg_swapchain_ctx != nullptr && fg_swapchain_fns.pOutDestroySwapchainFFXAPI == nullptr && fn_query != nullptr) {
		FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK recovered = {};
		recovered.header.type = FfxUpscaleAbi::FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK;
		if (fn_query(&fg_swapchain_ctx, &recovered.header) == FfxUpscaleAbi::FFX_API_RETURN_OK && recovered.pOutDestroySwapchainFFXAPI != nullptr) {
			fg_swapchain_fns = recovered;
		} else {
			print_line("[FFX-FG] ERROR: Failed to recover replacement swapchain destroyer; retaining degraded swapchain state.");
			return false;
		}
	}
	if (fg_swapchain_degraded && fg_swapchain_ctx != nullptr && fg_swapchain_fns.pOutDestroySwapchainFFXAPI == nullptr) {
		print_line("[FFX-FG] ERROR: Missing replacement swapchain destroyer; retaining degraded swapchain state.");
		return false;
	}
	if (!_destroy_fg_context_only_locked()) {
		return false;
	}
	if (fg_swapchain_ctx != nullptr && fn_destroy_context != nullptr) {
		const FfxUpscaleAbi::ffxReturnCode_t rc = fn_destroy_context(&fg_swapchain_ctx, nullptr);
		if (rc != FfxUpscaleAbi::FFX_API_RETURN_OK) {
			print_line(vformat("[FFX-FG] ERROR: Failed to destroy FG swapchain context rc=%d; retaining swapchain state.", int(rc)));
			return false;
		}
	}
	fg_swapchain_ctx = nullptr;
	if (fg_swapchain_fns.pOutDestroySwapchainFFXAPI != nullptr && fg_swapchain_handle != FfxUpscaleAbi::FfxVkSwapchainKHR{} && vk_handles.vk_device != nullptr) {
#ifdef VULKAN_ENABLED
		const FfxUpscaleAbi::FfxVkAllocationCallbacks *alloc = has_fg_swapchain_allocator ? &fg_swapchain_allocator_storage : nullptr;
#else
		const FfxUpscaleAbi::FfxVkAllocationCallbacks *alloc = nullptr;
#endif
		fg_swapchain_fns.pOutDestroySwapchainFFXAPI(
				reinterpret_cast<FfxUpscaleAbi::FfxVkDevice>(vk_handles.vk_device),
				fg_swapchain_handle,
				alloc,
				reinterpret_cast<void *>(fg_swapchain_handle));
	}
	fg_swapchain_handle = {};
#ifdef VULKAN_ENABLED
	fg_swapchain_allocator_storage = {};
	has_fg_swapchain_allocator = false;
#endif
	fg_swapchain_degraded = false;
	fg_swapchain_fns = {};
	return true;
}

bool FsrFfxBackend::_shutdown_locked() {
	const bool upscale_clean = _destroy_upscale_context_locked();
	const bool fg_clean = _destroy_fg_contexts_locked();
	if (!upscale_clean || !fg_clean) {
		print_line("[FFX] ERROR: Keeping FidelityFX runtime loaded because context teardown could not complete safely.");
		return false;
	}
	initialized = false;
	load_attempted = false;
	++lifecycle_gen;
	if (dll_handle != nullptr && OS::get_singleton() != nullptr) {
		OS::get_singleton()->close_dynamic_library(dll_handle);
		dll_handle = nullptr;
	}
	fn_create_context = nullptr;
	fn_destroy_context = nullptr;
	fn_configure = nullptr;
	fn_query = nullptr;
	fn_dispatch = nullptr;
	fsr3_sr_version_id = 0;
	fsr4_sr_version_id = 0;
	fsr3_fg_version_id = 0;
	fsr4_fg_version_id = 0;
	_reset_ffx_probes(runtime_probes);
	vk_handles = UpscaleVulkanHandles();
	return true;
}

bool FsrFfxBackend::try_shutdown() {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	return _shutdown_locked();
}

void FsrFfxBackend::shutdown() {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	_shutdown_locked();
}

bool FsrFfxBackend::apply_config(const GardenUpscaling::UpscaleResolvedConfig &p_config, uint32_t p_output_width, uint32_t p_output_height) {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	if (!initialized) {
		return false;
	}
	bool ok = true;
	if (p_config.upscaler == GardenUpscaling::UpscalerTech::Fsr3 || p_config.upscaler == GardenUpscaling::UpscalerTech::Fsr4) {
		const bool want_fsr4 = (p_config.upscaler == GardenUpscaling::UpscalerTech::Fsr4);
		if (want_fsr4 && (!allow_fsr4_sr || !runtime_probes.has_ffx_fsr4_sr || fsr4_sr_version_id == 0)) {
			ok = false;
		} else {
			const uint64_t provider_id = want_fsr4 ? fsr4_sr_version_id : fsr3_sr_version_id;
			if (provider_id == 0) {
				if (!_destroy_upscale_context_locked()) {
					return false;
				}
				ok = false;
			} else {
				UpscaleContextKey key;
				key.provider_version_id = provider_id;
				key.max_render_w = p_output_width;
				key.max_render_h = p_output_height;
				key.output_w = p_output_width;
				key.output_h = p_output_height;
				key.hdr = true;
				key.depth_inverted = true;
				key.depth_infinite = true;
				ok = _ensure_upscale_context_locked(key);
			}
		}
	} else {
		ok = _destroy_upscale_context_locked() && ok;
	}

	if (p_config.frame_gen == GardenUpscaling::FrameGenTech::Fsr4Fg) {
		ok = ok && !fg_swapchain_degraded && (fg_ctx != nullptr && fg_ctx_verified && fg_configured && fg_swapchain_ctx != nullptr && active_fsr4_fg);
	} else if (p_config.frame_gen == GardenUpscaling::FrameGenTech::Fsr3Fg) {
		ok = ok && !fg_swapchain_degraded && (fg_ctx != nullptr && fg_ctx_verified && fg_configured && fg_swapchain_ctx != nullptr && !active_fsr4_fg);
	} else if (fg_ctx != nullptr && fg_configured) {
		FfxUpscaleAbi::ffxConfigureDescFrameGeneration disable_desc = {};
		disable_desc.swapChain = reinterpret_cast<void *>(fg_swapchain_handle);
		disable_desc.frameGenerationEnabled = false;
		ok = _configure_fg_locked(disable_desc) && ok;
	}
	return ok;
}

bool FsrFfxBackend::query_optimal_render_size(
		GardenUpscaling::UpscaleQuality p_quality,
		uint32_t p_output_width,
		uint32_t p_output_height,
		uint32_t &r_render_width,
		uint32_t &r_render_height) const {
	if (p_output_width == 0 || p_output_height == 0) {
		return false;
	}
	const float ratio = _upscale_ratio_for_quality(p_quality);
	r_render_width = std::max(1u, uint32_t(float(p_output_width) / ratio));
	r_render_height = std::max(1u, uint32_t(float(p_output_height) / ratio));
	return true;
}

bool FsrFfxBackend::_ensure_upscale_context_locked(const UpscaleContextKey &p_key) {
	if (!initialized || fn_create_context == nullptr || p_key.provider_version_id == 0) {
		return false;
	}
	const bool is_fsr4_id = (p_key.provider_version_id == fsr4_sr_version_id && fsr4_sr_version_id != 0);
	const bool is_fsr3_id = (p_key.provider_version_id == fsr3_sr_version_id && fsr3_sr_version_id != 0);
	if (is_fsr4_id && !allow_fsr4_sr) {
		return false;
	}
	if (!is_fsr4_id && !is_fsr3_id) {
		return false;
	}
	if (upscale_ctx != nullptr && upscale_verified && active_upscale_key == p_key) {
		return true;
	}
	if (!_destroy_upscale_context_locked() || !initialized || fn_create_context == nullptr) {
		return false;
	}

	FfxUpscaleAbi::ffxCreateBackendVKDesc backend = {};
	backend.header.type = FfxUpscaleAbi::FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
	backend.deviceContext.vkDevice = reinterpret_cast<FfxUpscaleAbi::FfxVkDevice>(vk_handles.vk_device);
	backend.deviceContext.vkPhysicalDevice = reinterpret_cast<FfxUpscaleAbi::FfxVkPhysicalDevice>(vk_handles.vk_physical_device);
	backend.deviceContext.vkDeviceProcAddr = reinterpret_cast<FfxUpscaleAbi::FfxPfnVkGetDeviceProcAddr>(vk_handles.vk_device_proc_addr);

	FfxUpscaleAbi::ffxCreateContextDescUpscaleVersion ver = {};
	ver.header.type = FfxUpscaleAbi::FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
	ver.version = FfxUpscaleAbi::FFX_UPSCALER_VERSION;
	backend.header.pNext = &ver.header;

	FfxUpscaleAbi::ffxOverrideVersion override_ver = {};
	override_ver.header.type = FfxUpscaleAbi::FFX_API_DESC_TYPE_OVERRIDE_VERSION;
	override_ver.versionId = p_key.provider_version_id;
	ver.header.pNext = &override_ver.header;

	FfxUpscaleAbi::ffxCreateContextDescUpscale create = {};
	create.header.type = FfxUpscaleAbi::FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
	create.header.pNext = &backend.header;
	create.maxRenderSize = { p_key.max_render_w, p_key.max_render_h };
	create.maxUpscaleSize = { p_key.output_w, p_key.output_h };
	create.flags = FfxUpscaleAbi::FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
	if (p_key.hdr) {
		create.flags |= FfxUpscaleAbi::FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE;
	}
	if (p_key.depth_inverted) {
		create.flags |= FfxUpscaleAbi::FFX_UPSCALE_ENABLE_DEPTH_INVERTED;
	}
	if (p_key.depth_infinite) {
		create.flags |= FfxUpscaleAbi::FFX_UPSCALE_ENABLE_DEPTH_INFINITE;
	}
	if (p_key.auto_exposure) {
		create.flags |= FfxUpscaleAbi::FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
	}
	if (p_key.mv_jittered) {
		create.flags |= FfxUpscaleAbi::FFX_UPSCALE_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION;
	}

	if (fn_create_context(&upscale_ctx, &create.header, nullptr) != FfxUpscaleAbi::FFX_API_RETURN_OK || upscale_ctx == nullptr) {
		upscale_ctx = nullptr;
		return false;
	}

	const uint32_t expected_major = is_fsr4_id ? 4u : 3u;
	if (!_verify_provider_version(upscale_ctx, p_key.provider_version_id, expected_major)) {
		upscale_verified = false;
		active_fsr4 = false;
		active_upscale_key = UpscaleContextKey();
		_destroy_upscale_context_locked();
		return false;
	}
	upscale_verified = true;
	active_fsr4 = is_fsr4_id;
	active_upscale_key = p_key;
	return true;
}

bool FsrFfxBackend::ensure_upscale_context(const UpscaleContextKey &p_key) {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	return _ensure_upscale_context_locked(p_key);
}

void FsrFfxBackend::destroy_upscale_context() {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	_destroy_upscale_context_locked();
}

bool FsrFfxBackend::dispatch_upscale(const FfxUpscaleAbi::ffxDispatchDescUpscale &p_desc) {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	if (upscale_ctx == nullptr || !upscale_verified || fn_dispatch == nullptr) {
		return false;
	}
	return fn_dispatch(&upscale_ctx, &p_desc.header) == FfxUpscaleAbi::FFX_API_RETURN_OK;
}

#ifdef VULKAN_ENABLED
bool FsrFfxBackend::create_fg_swapchain_context(
		const FfxUpscaleAbi::ffxCreateContextDescFrameGenerationSwapChainVK &p_desc,
		FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK &r_functions) {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	if (!initialized || fn_create_context == nullptr || fn_query == nullptr || p_desc.swapchain == nullptr) {
		return false;
	}
	FfxUpscaleAbi::ffxCreateContextDescFrameGenerationSwapChainVK local_desc = p_desc;
	FfxUpscaleAbi::FfxVkSwapchainKHR local_swapchain = *p_desc.swapchain;
	const bool destroying_old_replacement = (fg_swapchain_ctx != nullptr && fg_swapchain_handle != VK_NULL_HANDLE);
	if (destroying_old_replacement && local_desc.createInfo.oldSwapchain == fg_swapchain_handle) {
		local_desc.createInfo.oldSwapchain = VK_NULL_HANDLE;
	}
	if (destroying_old_replacement && local_swapchain == fg_swapchain_handle) {
		local_swapchain = VK_NULL_HANDLE;
	}
	if (!_destroy_fg_contexts_locked()) {
		return false;
	}
	local_desc.swapchain = &local_swapchain;

	FfxUpscaleAbi::ffxCreateContextDescFrameGenerationSwapChainVersionVK ver = {};
	ver.header.type = FfxUpscaleAbi::FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_VK;
	ver.version = FfxUpscaleAbi::FFX_FRAMEGENERATION_SWAPCHAIN_VK_VERSION;
	ver.header.pNext = p_desc.header.pNext;
	local_desc.header.type = FfxUpscaleAbi::FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK;
	local_desc.header.pNext = &ver.header;

	if (local_desc.allocator != nullptr) {
		fg_swapchain_allocator_storage = *local_desc.allocator;
		has_fg_swapchain_allocator = true;
		local_desc.allocator = &fg_swapchain_allocator_storage;
	} else {
		fg_swapchain_allocator_storage = {};
		has_fg_swapchain_allocator = false;
	}

	if (fn_create_context(&fg_swapchain_ctx, &local_desc.header, nullptr) != FfxUpscaleAbi::FFX_API_RETURN_OK || fg_swapchain_ctx == nullptr) {
		fg_swapchain_ctx = nullptr;
		fg_swapchain_allocator_storage = {};
		has_fg_swapchain_allocator = false;
		if (destroying_old_replacement) {
			*p_desc.swapchain = VK_NULL_HANDLE;
		}
		return false;
	}
	fg_swapchain_handle = local_swapchain;
	*p_desc.swapchain = local_swapchain;

	FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK queried = {};
	queried.header.type = FfxUpscaleAbi::FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK;
	if (fn_query(&fg_swapchain_ctx, &queried.header) != FfxUpscaleAbi::FFX_API_RETURN_OK || queried.pOutDestroySwapchainFFXAPI == nullptr) {
		print_line("[FFX-FG] Replacement swapchain function query failed; retaining context in degraded state until idle teardown.");
		fg_swapchain_degraded = true;
		fg_swapchain_fns = {};
		return false;
	}
	fg_swapchain_degraded = false;
	fg_swapchain_fns = queried;
	r_functions = queried;
	return true;
}
#endif

bool FsrFfxBackend::create_fg_context(const FfxUpscaleAbi::ffxCreateContextDescFrameGeneration &p_desc, bool p_request_fsr4) {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	if (!initialized || fg_swapchain_degraded || fn_create_context == nullptr) {
		return false;
	}
	const uint64_t gen = lifecycle_gen;
	if (fg_ctx != nullptr) {
		if (flush_idle_fn != nullptr) {
			FlushIdleFn cb = flush_idle_fn;
			void *cb_user = flush_idle_user_data;
			state_mutex.unlock();
			cb(cb_user);
			state_mutex.lock();
			if (!initialized || gen != lifecycle_gen || fn_create_context == nullptr || fn_destroy_context == nullptr) {
				return false;
			}
		}
		if (!_wait_fg_presents_locked()) {
			return false;
		}
		if (!_destroy_fg_context_only_locked()) {
			return false;
		}
	}
	if (p_request_fsr4 && (!allow_fsr4_fg || !runtime_probes.has_ffx_fsr4_fg || fsr4_fg_version_id == 0)) {
		return false;
	}
	const bool want_fsr4 = p_request_fsr4;
	const uint64_t provider_id = want_fsr4 ? fsr4_fg_version_id : fsr3_fg_version_id;
	if (provider_id == 0) {
		return false;
	}

	FfxUpscaleAbi::ffxCreateBackendVKDesc backend = {};
	backend.header.type = FfxUpscaleAbi::FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
	backend.deviceContext.vkDevice = reinterpret_cast<FfxUpscaleAbi::FfxVkDevice>(vk_handles.vk_device);
	backend.deviceContext.vkPhysicalDevice = reinterpret_cast<FfxUpscaleAbi::FfxVkPhysicalDevice>(vk_handles.vk_physical_device);
	backend.deviceContext.vkDeviceProcAddr = reinterpret_cast<FfxUpscaleAbi::FfxPfnVkGetDeviceProcAddr>(vk_handles.vk_device_proc_addr);

	FfxUpscaleAbi::ffxCreateContextDescFrameGenerationVersion ver = {};
	ver.header.type = FfxUpscaleAbi::FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
	ver.version = FfxUpscaleAbi::FFX_FRAMEGENERATION_VERSION;

	FfxUpscaleAbi::ffxOverrideVersion override_ver = {};
	override_ver.header.type = FfxUpscaleAbi::FFX_API_DESC_TYPE_OVERRIDE_VERSION;
	override_ver.versionId = provider_id;
	override_ver.header.pNext = p_desc.header.pNext;
	ver.header.pNext = &override_ver.header;
	backend.header.pNext = &ver.header;

	FfxUpscaleAbi::ffxCreateContextDescFrameGeneration create = p_desc;
	create.header.type = FfxUpscaleAbi::FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
	create.header.pNext = &backend.header;

	if (fn_create_context(&fg_ctx, &create.header, nullptr) != FfxUpscaleAbi::FFX_API_RETURN_OK || fg_ctx == nullptr) {
		fg_ctx = nullptr;
		fg_ctx_verified = false;
		fg_configured = false;
		active_fsr4_fg = false;
		return false;
	}
	const uint32_t expected_major = want_fsr4 ? 4u : 3u;
	if (!_verify_provider_version(fg_ctx, provider_id, expected_major)) {
		fg_ctx_verified = false;
		fg_configured = false;
		active_fsr4_fg = false;
		if (flush_idle_fn != nullptr) {
			FlushIdleFn cb = flush_idle_fn;
			void *cb_user = flush_idle_user_data;
			state_mutex.unlock();
			cb(cb_user);
			state_mutex.lock();
		}
		_destroy_fg_context_only_locked();
		return false;
	}
	fg_ctx_verified = true;
	active_fsr4_fg = want_fsr4;
	fg_configured = false;
	return true;
}

bool FsrFfxBackend::_configure_fg_locked(const FfxUpscaleAbi::ffxConfigureDescFrameGeneration &p_desc) {
	if (fg_swapchain_degraded || fg_ctx == nullptr || !fg_ctx_verified || fg_swapchain_ctx == nullptr || fn_configure == nullptr) {
		fg_configured = false;
		return false;
	}
	FfxUpscaleAbi::ffxConfigureDescFrameGeneration local_desc = p_desc;
	local_desc.header.type = FfxUpscaleAbi::FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
	const bool ok = fn_configure(&fg_ctx, &local_desc.header) == FfxUpscaleAbi::FFX_API_RETURN_OK;
	if (ok) {
		fg_configured = local_desc.frameGenerationEnabled;
	}
	return ok;
}

bool FsrFfxBackend::configure_fg(const FfxUpscaleAbi::ffxConfigureDescFrameGeneration &p_desc) {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	return _configure_fg_locked(p_desc);
}

bool FsrFfxBackend::try_destroy_fg_contexts() {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	return _destroy_fg_contexts_locked();
}

void FsrFfxBackend::destroy_fg_contexts() {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	_destroy_fg_contexts_locked();
}

bool FsrFfxBackend::dispatch_fg_prepare(const FfxUpscaleAbi::ffxDispatchDescFrameGenerationPrepareV2 &p_desc) {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	if (fg_swapchain_degraded || fg_ctx == nullptr || !fg_ctx_verified || fn_dispatch == nullptr) {
		return false;
	}
	return fn_dispatch(&fg_ctx, &p_desc.header) == FfxUpscaleAbi::FFX_API_RETURN_OK;
}

bool FsrFfxBackend::register_fg_ui_resource(const FfxUpscaleAbi::FfxApiResource &p_ui_resource, uint32_t p_flags) {
	std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex);
	std::lock_guard<std::mutex> lock(state_mutex);
	if (fg_swapchain_degraded || fg_swapchain_ctx == nullptr || fn_configure == nullptr) {
		return false;
	}
	FfxUpscaleAbi::ffxConfigureDescFrameGenerationSwapChainRegisterUiResourceVK cfg = {};
	cfg.header.type = FfxUpscaleAbi::FFX_API_CONFIGURE_DESC_TYPE_FGSWAPCHAIN_REGISTERUIRESOURCE_VK;
	cfg.uiResource = p_ui_resource;
	cfg.flags = p_flags;
	return fn_configure(&fg_swapchain_ctx, &cfg.header) == FfxUpscaleAbi::FFX_API_RETURN_OK;
}

} // namespace RendererRD
