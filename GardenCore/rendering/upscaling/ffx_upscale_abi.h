/**************************************************************************/
/*  ffx_upscale_abi.h                                                     */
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

// Exact ABI subset matching AMD FidelityFX FSR SDK v2.4.0 (Vulkan backend).

#include <cstdint>

#ifdef VULKAN_ENABLED
#include <vulkan/vulkan_core.h>
#endif

namespace RendererRD {
namespace FfxUpscaleAbi {

#ifdef VULKAN_ENABLED
using FfxVkDevice = VkDevice;
using FfxVkPhysicalDevice = VkPhysicalDevice;
using FfxVkQueue = VkQueue;
using FfxVkSwapchainKHR = VkSwapchainKHR;
using FfxVkResult = VkResult;
using FfxVkAllocationCallbacks = VkAllocationCallbacks;
using FfxVkSwapchainCreateInfoKHR = VkSwapchainCreateInfoKHR;
using FfxVkSubmitInfo = VkSubmitInfo;
using FfxVkFence = VkFence;
using FfxPfnVkGetDeviceProcAddr = PFN_vkGetDeviceProcAddr;
using FfxPfnVkGetSwapchainImagesKHR = PFN_vkGetSwapchainImagesKHR;
using FfxPfnVkAcquireNextImageKHR = PFN_vkAcquireNextImageKHR;
using FfxPfnVkQueuePresentKHR = PFN_vkQueuePresentKHR;
using FfxPfnVkSetHdrMetadataEXT = PFN_vkSetHdrMetadataEXT;
#else
using FfxVkDevice = void *;
using FfxVkPhysicalDevice = void *;
using FfxVkQueue = void *;
using FfxVkSwapchainKHR = uint64_t;
using FfxVkResult = int32_t;
using FfxVkAllocationCallbacks = void;
using FfxVkSwapchainCreateInfoKHR = void *;
using FfxVkSubmitInfo = void;
using FfxVkFence = uint64_t;
using FfxPfnVkGetDeviceProcAddr = void *;
using FfxPfnVkGetSwapchainImagesKHR = void *;
using FfxPfnVkAcquireNextImageKHR = void *;
using FfxPfnVkQueuePresentKHR = void *;
using FfxPfnVkSetHdrMetadataEXT = void *;
#endif

using ffxContext = void *;
using ffxReturnCode_t = uint32_t;
using ffxStructType_t = uint64_t;

// ffx_api.h return codes.
constexpr ffxReturnCode_t FFX_API_RETURN_OK = 0u;
constexpr ffxReturnCode_t FFX_API_RETURN_ERROR = 1u;
constexpr ffxReturnCode_t FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE = 2u;
constexpr ffxReturnCode_t FFX_API_RETURN_ERROR_RUNTIME_ERROR = 3u;
constexpr ffxReturnCode_t FFX_API_RETURN_NO_PROVIDER = 4u;
constexpr ffxReturnCode_t FFX_API_RETURN_ERROR_MEMORY = 5u;
constexpr ffxReturnCode_t FFX_API_RETURN_ERROR_PARAMETER = 6u;
constexpr ffxReturnCode_t FFX_API_RETURN_PROVIDER_NO_SUPPORT_NEW_DESCTYPE = 7u;

// Effect & backend masks / IDs.
constexpr uint32_t FFX_API_EFFECT_MASK = 0x00ff0000u;
constexpr uint32_t FFX_API_BACKEND_MASK = 0xff000000u;
constexpr uint32_t FFX_API_EFFECT_ID_UPSCALE = 0x00010000u;
constexpr uint32_t FFX_API_EFFECT_ID_FRAMEGENERATION = 0x00020000u;
constexpr uint32_t FFX_API_EFFECT_ID_FRAMEGENERATIONSWAPCHAIN = 0x00030000u;
constexpr uint32_t FFX_API_EFFECT_ID_FRAMEGENERATIONSWAPCHAIN_VK = 0x00040000u;
constexpr uint32_t FFX_API_BACKEND_ID_VK = 0x01000000u;

constexpr uint32_t make_effect_sub_id(uint32_t p_effect, uint32_t p_sub) {
	return (p_effect & FFX_API_EFFECT_MASK) | (p_sub & ~FFX_API_EFFECT_MASK);
}

constexpr uint32_t make_backend_sub_id(uint32_t p_backend, uint32_t p_sub) {
	return (p_backend & FFX_API_BACKEND_MASK) | (p_sub & ~FFX_API_BACKEND_MASK);
}

struct ffxApiHeader {
	ffxStructType_t type = 0;
	ffxApiHeader *pNext = nullptr;
};

using ffxCreateContextDescHeader = ffxApiHeader;
using ffxConfigureDescHeader = ffxApiHeader;
using ffxQueryDescHeader = ffxApiHeader;
using ffxDispatchDescHeader = ffxApiHeader;

struct ffxAllocationCallbacks {
	void *pUserData = nullptr;
	void *(*alloc)(void *, uint64_t) = nullptr;
	void (*dealloc)(void *, void *) = nullptr;
};

// General query/version descriptors.
constexpr ffxStructType_t FFX_API_QUERY_DESC_TYPE_GET_VERSIONS = 4u;
struct ffxQueryDescGetVersions {
	ffxQueryDescHeader header;
	uint64_t createDescType = 0;
	void *device = nullptr;
	uint64_t *outputCount = nullptr;
	uint64_t *versionIds = nullptr;
	const char **versionNames = nullptr;
};

constexpr ffxStructType_t FFX_API_DESC_TYPE_OVERRIDE_VERSION = 5u;
struct ffxOverrideVersion {
	ffxApiHeader header;
	uint64_t versionId = 0;
};

constexpr ffxStructType_t FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION = 6u;
struct ffxQueryGetProviderVersion {
	ffxQueryDescHeader header;
	uint64_t versionId = 0;
	const char *versionName = nullptr;
};

// Surface formats & resource structures (ffx_api_types.h).
enum FfxApiSurfaceFormat : uint32_t {
	FFX_API_SURFACE_FORMAT_UNKNOWN = 0,
	FFX_API_SURFACE_FORMAT_R32G32B32A32_FLOAT = 3,
	FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT = 4,
	FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM = 10,
	FFX_API_SURFACE_FORMAT_R8G8B8A8_SRGB = 12,
	FFX_API_SURFACE_FORMAT_B8G8R8A8_UNORM = 14,
	FFX_API_SURFACE_FORMAT_B8G8R8A8_SRGB = 15,
	FFX_API_SURFACE_FORMAT_R11G11B10_FLOAT = 16,
	FFX_API_SURFACE_FORMAT_R10G10B10A2_UNORM = 17,
	FFX_API_SURFACE_FORMAT_R16G16_FLOAT = 18,
	FFX_API_SURFACE_FORMAT_R16_FLOAT = 21,
	FFX_API_SURFACE_FORMAT_R8_UNORM = 25,
	FFX_API_SURFACE_FORMAT_R32_FLOAT = 28,
};

enum FfxApiResourceUsage : uint32_t {
	FFX_API_RESOURCE_USAGE_READ_ONLY = 0,
	FFX_API_RESOURCE_USAGE_RENDERTARGET = 1u << 0,
	FFX_API_RESOURCE_USAGE_UAV = 1u << 1,
	FFX_API_RESOURCE_USAGE_DEPTHTARGET = 1u << 2,
	FFX_API_RESOURCE_USAGE_STENCILTARGET = 1u << 5,
};

enum FfxApiResourceState : uint32_t {
	FFX_API_RESOURCE_STATE_COMMON = 1u << 0,
	FFX_API_RESOURCE_STATE_UNORDERED_ACCESS = 1u << 1,
	FFX_API_RESOURCE_STATE_COMPUTE_READ = 1u << 2,
	FFX_API_RESOURCE_STATE_PIXEL_READ = 1u << 3,
	FFX_API_RESOURCE_STATE_COPY_SRC = 1u << 4,
	FFX_API_RESOURCE_STATE_COPY_DEST = 1u << 5,
	FFX_API_RESOURCE_STATE_PRESENT = 1u << 7,
	FFX_API_RESOURCE_STATE_RENDER_TARGET = 1u << 8,
	FFX_API_RESOURCE_STATE_DEPTH_ATTACHMENT = 1u << 9,
};

enum FfxApiResourceType : uint32_t {
	FFX_API_RESOURCE_TYPE_BUFFER = 0,
	FFX_API_RESOURCE_TYPE_TEXTURE1D = 1,
	FFX_API_RESOURCE_TYPE_TEXTURE2D = 2,
	FFX_API_RESOURCE_TYPE_TEXTURE_CUBE = 3,
	FFX_API_RESOURCE_TYPE_TEXTURE3D = 4,
};

enum FfxApiBackbufferTransferFunction : uint32_t {
	FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SRGB = 0,
	FFX_API_BACKBUFFER_TRANSFER_FUNCTION_PQ = 1,
	FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SCRGB = 2,
};

struct FfxApiDimensions2D {
	uint32_t width = 0;
	uint32_t height = 0;
};

struct FfxApiFloatCoords2D {
	float x = 0.0f;
	float y = 0.0f;
};

struct FfxApiRect2D {
	int32_t left = 0;
	int32_t top = 0;
	int32_t width = 0;
	int32_t height = 0;
};

struct FfxApiResourceDescription {
	uint32_t type = 0;
	uint32_t format = 0;
	union {
		uint32_t width;
		uint32_t size;
	};
	union {
		uint32_t height;
		uint32_t stride;
	};
	union {
		uint32_t depth;
		uint32_t alignment;
	};
	uint32_t mipCount = 0;
	uint32_t flags = 0;
	uint32_t usage = 0;
};

struct FfxApiResource {
	void *resource = nullptr;
	FfxApiResourceDescription description = {};
	uint32_t state = 0;
};

// Vulkan backend descriptors (ffx_api_vk.h).
using PFN_vkQueueSubmitFFXAPI = FfxVkResult (*)(uint32_t submitCount, const FfxVkSubmitInfo *pSubmits, FfxVkFence fence);

struct VkDeviceContext {
	FfxVkDevice vkDevice = {};
	FfxVkPhysicalDevice vkPhysicalDevice = {};
	FfxPfnVkGetDeviceProcAddr vkDeviceProcAddr = {};
};

struct VkQueueInfoFFXAPI {
	FfxVkQueue queue = {};
	uint32_t familyIndex = 0;
	PFN_vkQueueSubmitFFXAPI submitFunc = nullptr;
};

constexpr ffxStructType_t FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK = make_backend_sub_id(FFX_API_BACKEND_ID_VK, 0x03u);
struct ffxCreateBackendVKDesc {
	ffxCreateContextDescHeader header;
	VkDeviceContext deviceContext;
};

// Upscale effect (ffx_upscale.h, API v4.1.2).
constexpr uint32_t FFX_UPSCALER_VERSION = (4u << 22) | (1u << 12) | 2u;

enum FfxApiUpscaleQualityMode : uint32_t {
	FFX_UPSCALE_QUALITY_MODE_NATIVEAA = 0,
	FFX_UPSCALE_QUALITY_MODE_QUALITY = 1,
	FFX_UPSCALE_QUALITY_MODE_BALANCED = 2,
	FFX_UPSCALE_QUALITY_MODE_PERFORMANCE = 3,
	FFX_UPSCALE_QUALITY_MODE_ULTRA_PERFORMANCE = 4,
};

enum FfxApiCreateContextUpscaleFlags : uint32_t {
	FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE = 1u << 0,
	FFX_UPSCALE_ENABLE_DISPLAY_RESOLUTION_MOTION_VECTORS = 1u << 1,
	FFX_UPSCALE_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION = 1u << 2,
	FFX_UPSCALE_ENABLE_DEPTH_INVERTED = 1u << 3,
	FFX_UPSCALE_ENABLE_DEPTH_INFINITE = 1u << 4,
	FFX_UPSCALE_ENABLE_AUTO_EXPOSURE = 1u << 5,
	FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION = 1u << 6,
};

constexpr ffxStructType_t FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE = make_effect_sub_id(FFX_API_EFFECT_ID_UPSCALE, 0x00u);
struct ffxCreateContextDescUpscale {
	ffxCreateContextDescHeader header;
	uint32_t flags = 0;
	FfxApiDimensions2D maxRenderSize = {};
	FfxApiDimensions2D maxUpscaleSize = {};
	void (*fpMessage)(uint32_t, const wchar_t *) = nullptr;
};

constexpr ffxStructType_t FFX_API_DISPATCH_DESC_TYPE_UPSCALE = make_effect_sub_id(FFX_API_EFFECT_ID_UPSCALE, 0x01u);
struct ffxDispatchDescUpscale {
	ffxDispatchDescHeader header;
	void *commandList = nullptr;
	FfxApiResource color = {};
	FfxApiResource depth = {};
	FfxApiResource motionVectors = {};
	FfxApiResource exposure = {};
	FfxApiResource reactive = {};
	FfxApiResource transparencyAndComposition = {};
	FfxApiResource output = {};
	FfxApiFloatCoords2D jitterOffset = {};
	FfxApiFloatCoords2D motionVectorScale = {};
	FfxApiDimensions2D renderSize = {};
	FfxApiDimensions2D upscaleSize = {};
	bool enableSharpening = false;
	float sharpness = 0.0f;
	float frameTimeDelta = 0.0f;
	float preExposure = 0.0f;
	bool reset = false;
	float cameraNear = 0.0f;
	float cameraFar = 0.0f;
	float cameraFovAngleVertical = 0.0f;
	float viewSpaceToMetersFactor = 0.0f;
	uint32_t flags = 0;
};

constexpr ffxStructType_t FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION = make_effect_sub_id(FFX_API_EFFECT_ID_UPSCALE, 0x0bu);
struct ffxCreateContextDescUpscaleVersion {
	ffxCreateContextDescHeader header;
	uint32_t version = 0;
};

// Frame generation effect (ffx_framegeneration.h, API v4.0.2).
constexpr uint32_t FFX_FRAMEGENERATION_VERSION = (4u << 22) | (0u << 12) | 2u;

enum FfxApiCreateContextFramegenerationFlags : uint32_t {
	FFX_FRAMEGENERATION_ENABLE_ASYNC_WORKLOAD_SUPPORT = 1u << 0,
	FFX_FRAMEGENERATION_ENABLE_DISPLAY_RESOLUTION_MOTION_VECTORS = 1u << 1,
	FFX_FRAMEGENERATION_ENABLE_MOTION_VECTORS_JITTER_CANCELLATION = 1u << 2,
	FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED = 1u << 3,
	FFX_FRAMEGENERATION_ENABLE_DEPTH_INFINITE = 1u << 4,
	FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE = 1u << 5,
};

enum FfxApiUiCompositionFlags : uint32_t {
	FFX_FRAMEGENERATION_UI_COMPOSITION_FLAG_USE_PREMUL_ALPHA = 1u << 0,
	FFX_FRAMEGENERATION_UI_COMPOSITION_FLAG_ENABLE_INTERNAL_UI_DOUBLE_BUFFERING = 1u << 1,
};

constexpr ffxStructType_t FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION = make_effect_sub_id(FFX_API_EFFECT_ID_FRAMEGENERATION, 0x01u);
struct ffxCreateContextDescFrameGeneration {
	ffxCreateContextDescHeader header;
	uint32_t flags = 0;
	FfxApiDimensions2D displaySize = {};
	FfxApiDimensions2D maxRenderSize = {};
	uint32_t backBufferFormat = 0;
};

constexpr ffxStructType_t FFX_API_CALLBACK_DESC_TYPE_FRAMEGENERATION_PRESENT = make_effect_sub_id(FFX_API_EFFECT_ID_FRAMEGENERATION, 0x05u);
struct ffxCallbackDescFrameGenerationPresent {
	ffxDispatchDescHeader header;
	void *device = nullptr;
	void *commandList = nullptr;
	FfxApiResource currentBackBuffer = {};
	FfxApiResource currentUI = {};
	FfxApiResource outputSwapChainBuffer = {};
	bool isGeneratedFrame = false;
	uint64_t frameID = 0;
};

constexpr ffxStructType_t FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION = make_effect_sub_id(FFX_API_EFFECT_ID_FRAMEGENERATION, 0x03u);
struct ffxDispatchDescFrameGeneration {
	ffxDispatchDescHeader header;
	void *commandList = nullptr;
	FfxApiResource presentColor = {};
	FfxApiResource outputs[4] = {};
	uint32_t numGeneratedFrames = 0;
	bool reset = false;
	uint32_t backbufferTransferFunction = 0;
	float minMaxLuminance[2] = {};
	FfxApiRect2D generationRect = {};
	uint64_t frameID = 0;
};

using FfxApiPresentCallbackFunc = ffxReturnCode_t (*)(ffxCallbackDescFrameGenerationPresent *params, void *pUserCtx);
using FfxApiFrameGenerationDispatchFunc = ffxReturnCode_t (*)(ffxDispatchDescFrameGeneration *params, void *pUserCtx);

constexpr ffxStructType_t FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION = make_effect_sub_id(FFX_API_EFFECT_ID_FRAMEGENERATION, 0x02u);
struct ffxConfigureDescFrameGeneration {
	ffxConfigureDescHeader header;
	void *swapChain = nullptr;
	FfxApiPresentCallbackFunc presentCallback = nullptr;
	void *presentCallbackUserContext = nullptr;
	FfxApiFrameGenerationDispatchFunc frameGenerationCallback = nullptr;
	void *frameGenerationCallbackUserContext = nullptr;
	bool frameGenerationEnabled = false;
	bool allowAsyncWorkloads = false;
	FfxApiResource HUDLessColor = {};
	uint32_t flags = 0;
	bool onlyPresentGenerated = false;
	FfxApiRect2D generationRect = {};
	uint64_t frameID = 0;
};

constexpr ffxStructType_t FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2 = make_effect_sub_id(FFX_API_EFFECT_ID_FRAMEGENERATION, 0x0cu);
struct ffxDispatchDescFrameGenerationPrepareV2 {
	ffxDispatchDescHeader header;
	uint64_t frameID = 0;
	uint32_t flags = 0;
	void *commandList = nullptr;
	FfxApiDimensions2D renderSize = {};
	FfxApiFloatCoords2D jitterOffset = {};
	FfxApiFloatCoords2D motionVectorScale = {};
	float frameTimeDelta = 0.0f;
	bool reset = false;
	float cameraNear = 0.0f;
	float cameraFar = 0.0f;
	float cameraFovAngleVertical = 0.0f;
	float viewSpaceToMetersFactor = 0.0f;
	FfxApiResource depth = {};
	FfxApiResource motionVectors = {};
	float cameraPosition[3] = {};
	float cameraUp[3] = {};
	float cameraRight[3] = {};
	float cameraForward[3] = {};
};

constexpr ffxStructType_t FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION = make_effect_sub_id(FFX_API_EFFECT_ID_FRAMEGENERATION, 0x0eu);
struct ffxCreateContextDescFrameGenerationVersion {
	ffxCreateContextDescHeader header;
	uint32_t version = 0;
};

// Frame generation Vulkan swapchain (ffx_api_framegeneration_vk.h, API v4.0.0).
constexpr uint32_t FFX_FRAMEGENERATION_SWAPCHAIN_VK_VERSION = (4u << 22);

#ifdef VULKAN_ENABLED
constexpr ffxStructType_t FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK = make_effect_sub_id(FFX_API_EFFECT_ID_FRAMEGENERATIONSWAPCHAIN_VK, 0x01u);
struct ffxCreateContextDescFrameGenerationSwapChainVK {
	ffxCreateContextDescHeader header;
	FfxVkPhysicalDevice physicalDevice = {};
	FfxVkDevice device = {};
	FfxVkSwapchainKHR *swapchain = nullptr;
	FfxVkAllocationCallbacks *allocator = nullptr;
	FfxVkSwapchainCreateInfoKHR createInfo = {};
	VkQueueInfoFFXAPI gameQueue = {};
	VkQueueInfoFFXAPI asyncComputeQueue = {};
	VkQueueInfoFFXAPI presentQueue = {};
	VkQueueInfoFFXAPI imageAcquireQueue = {};
};
#endif

constexpr ffxStructType_t FFX_API_CONFIGURE_DESC_TYPE_FGSWAPCHAIN_REGISTERUIRESOURCE_VK = make_effect_sub_id(FFX_API_EFFECT_ID_FRAMEGENERATIONSWAPCHAIN_VK, 0x02u);
struct ffxConfigureDescFrameGenerationSwapChainRegisterUiResourceVK {
	ffxConfigureDescHeader header;
	FfxApiResource uiResource = {};
	uint32_t flags = 0;
};

using PFN_getLastPresentCountFFXAPI = uint64_t (*)(FfxVkSwapchainKHR);
using PFN_vkCreateSwapchainFFXAPI = FfxVkResult (*)(FfxVkDevice device, const FfxVkSwapchainCreateInfoKHR *pCreateInfo, const FfxVkAllocationCallbacks *pAllocator, FfxVkSwapchainKHR *pSwapchain, void *pContext);
using PFN_vkDestroySwapchainFFXAPI = void (*)(FfxVkDevice device, FfxVkSwapchainKHR swapchain, const FfxVkAllocationCallbacks *pAllocator, void *pContext);

constexpr ffxStructType_t FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK = make_effect_sub_id(FFX_API_EFFECT_ID_FRAMEGENERATIONSWAPCHAIN_VK, 0x05u);
struct ffxQueryDescSwapchainReplacementFunctionsVK {
	ffxQueryDescHeader header;
	PFN_vkCreateSwapchainFFXAPI pOutCreateSwapchainFFXAPI = nullptr;
	PFN_vkDestroySwapchainFFXAPI pOutDestroySwapchainFFXAPI = nullptr;
	FfxPfnVkGetSwapchainImagesKHR pOutGetSwapchainImagesKHR = nullptr;
	FfxPfnVkAcquireNextImageKHR pOutAcquireNextImageKHR = nullptr;
	FfxPfnVkQueuePresentKHR pOutQueuePresentKHR = nullptr;
	FfxPfnVkSetHdrMetadataEXT pOutSetHdrMetadataEXT = nullptr;
	PFN_getLastPresentCountFFXAPI pOutGetLastPresentCountFFXAPI = nullptr;
};

constexpr ffxStructType_t FFX_API_DISPATCH_DESC_TYPE_FGSWAPCHAIN_WAIT_FOR_PRESENTS_VK = make_effect_sub_id(FFX_API_EFFECT_ID_FRAMEGENERATIONSWAPCHAIN_VK, 0x07u);
struct ffxDispatchDescFrameGenerationSwapChainWaitForPresentsVK {
	ffxDispatchDescHeader header;
};

constexpr ffxStructType_t FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_VK = make_effect_sub_id(FFX_API_EFFECT_ID_FRAMEGENERATIONSWAPCHAIN_VK, 0x0au);
struct ffxCreateContextDescFrameGenerationSwapChainVersionVK {
	ffxCreateContextDescHeader header;
	uint32_t version = 0;
};

// FFX API entry point function pointers.
using PfnFfxCreateContext = ffxReturnCode_t (*)(ffxContext *, ffxCreateContextDescHeader *, const ffxAllocationCallbacks *);
using PfnFfxDestroyContext = ffxReturnCode_t (*)(ffxContext *, const ffxAllocationCallbacks *);
using PfnFfxConfigure = ffxReturnCode_t (*)(ffxContext *, const ffxConfigureDescHeader *);
using PfnFfxQuery = ffxReturnCode_t (*)(ffxContext *, ffxQueryDescHeader *);
using PfnFfxDispatch = ffxReturnCode_t (*)(ffxContext *, const ffxDispatchDescHeader *);

static_assert(FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK == 0x01000003u, "FFX backend VK desc type mismatch");
static_assert(FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE == 0x00010000u, "FFX upscale create desc type mismatch");
static_assert(FFX_API_DISPATCH_DESC_TYPE_UPSCALE == 0x00010001u, "FFX upscale dispatch desc type mismatch");
static_assert(FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION == 0x00020001u, "FFX FG create desc type mismatch");
static_assert(FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2 == 0x0002000cu, "FFX FG prepare V2 desc type mismatch");
static_assert(FFX_API_CONFIGURE_DESC_TYPE_FGSWAPCHAIN_REGISTERUIRESOURCE_VK == 0x00040002u, "FFX FG swapchain UI desc type mismatch");
static_assert(FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK == 0x00040005u, "FFX FG swapchain functions desc type mismatch");

} // namespace FfxUpscaleAbi
} // namespace RendererRD
