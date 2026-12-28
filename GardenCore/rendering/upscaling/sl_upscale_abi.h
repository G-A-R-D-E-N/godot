/**************************************************************************/
/*  sl_upscale_abi.h                                                      */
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

// Exact ABI subset matching NVIDIA Streamline SDK v2.14.16.

#include <cstddef>
#include <cstdint>

namespace RendererRD {
namespace SlUpscaleAbi {

constexpr uint32_t SL_VERSION_MAJOR = 2u;
constexpr uint32_t SL_VERSION_MINOR = 14u;
constexpr uint32_t SL_VERSION_PATCH = 16u;
constexpr uint64_t SDK_VERSION_MAGIC = 0xfedcu;
constexpr uint64_t SDK_VERSION_2_14_16 =
		(uint64_t(SL_VERSION_MAJOR) << 48) |
		(uint64_t(SL_VERSION_MINOR) << 32) |
		(uint64_t(SL_VERSION_PATCH) << 16) |
		SDK_VERSION_MAGIC;

constexpr float INVALID_FLOAT = 3.40282346638528859811704183484516925440e38f;
constexpr uint32_t INVALID_UINT = 0xffffffffu;

constexpr uint32_t STRUCT_VERSION_1 = 1u;
constexpr uint32_t STRUCT_VERSION_2 = 2u;
constexpr uint32_t STRUCT_VERSION_3 = 3u;
constexpr uint32_t STRUCT_VERSION_4 = 4u;
constexpr uint32_t STRUCT_VERSION_5 = 5u;

using BufferType = uint32_t;
using Feature = uint32_t;

// sl::Result (sl_result.h).
enum class Result : int {
	eOk = 0,
	eErrorIO,
	eErrorDriverOutOfDate,
	eErrorOSOutOfDate,
	eErrorOSDisabledHWS,
	eErrorDeviceNotCreated,
	eErrorNoSupportedAdapterFound,
	eErrorAdapterNotSupported,
	eErrorNoPlugins,
	eErrorVulkanAPI,
	eErrorDXGIAPI,
	eErrorD3DAPI,
	eErrorNRDAPI,
	eErrorNVAPI,
	eErrorReflexAPI,
	eErrorNGXFailed,
	eErrorJSONParsing,
	eErrorMissingProxy,
	eErrorMissingResourceState,
	eErrorInvalidIntegration,
	eErrorMissingInputParameter,
	eErrorNotInitialized,
	eErrorComputeFailed,
	eErrorInitNotCalled,
	eErrorExceptionHandler,
	eErrorInvalidParameter,
	eErrorMissingConstants,
	eErrorDuplicatedConstants,
	eErrorMissingOrInvalidAPI,
	eErrorCommonConstantsMissing,
	eErrorUnsupportedInterface,
	eErrorFeatureMissing,
	eErrorFeatureNotSupported,
	eErrorFeatureMissingHooks,
	eErrorFeatureFailedToLoad,
	eErrorFeatureWrongPriority,
	eErrorFeatureMissingDependency,
	eErrorFeatureManagerInvalidState,
	eErrorInvalidState,
	eWarnOutOfVRAM = 39,
};

// sl::Feature IDs (sl_core_types.h).
constexpr Feature FEATURE_DLSS = 0u;
constexpr Feature FEATURE_REFLEX = 3u;
constexpr Feature FEATURE_PCL = 4u;
constexpr Feature FEATURE_DLSS_G = 1000u;
constexpr Feature FEATURE_DLSS_RR = 1001u;
constexpr Feature FEATURE_DLSS_NR = 1004u;
constexpr Feature FEATURE_COMMON = 0xffffffffu;

// sl::BufferType IDs (sl_core_types.h).
constexpr BufferType BUFFER_DEPTH = 0u;
constexpr BufferType BUFFER_MOTION_VECTORS = 1u;
constexpr BufferType BUFFER_HUDLESS_COLOR = 2u;
constexpr BufferType BUFFER_SCALING_INPUT_COLOR = 3u;
constexpr BufferType BUFFER_SCALING_OUTPUT_COLOR = 4u;
constexpr BufferType BUFFER_NORMALS = 5u;
constexpr BufferType BUFFER_ROUGHNESS = 6u;
constexpr BufferType BUFFER_ALBEDO = 7u;
constexpr BufferType BUFFER_SPECULAR_ALBEDO = 8u;
constexpr BufferType BUFFER_EXPOSURE = 13u;
constexpr BufferType BUFFER_UI_COLOR_AND_ALPHA = 23u;
constexpr BufferType BUFFER_REACTIVE_MASK_HINT = 36u;
constexpr BufferType BUFFER_SPECULAR_HIT_DISTANCE = 42u;
constexpr BufferType BUFFER_HI_RES_DEPTH = 48u;
constexpr BufferType BUFFER_BACKBUFFER = 53u;
constexpr BufferType BUFFER_UI_ALPHA = 69u;

struct StructType {
	uint32_t data1;
	uint16_t data2;
	uint16_t data3;
	uint8_t data4[8];

	constexpr bool operator==(const StructType &p_rhs) const {
		if (data1 != p_rhs.data1 || data2 != p_rhs.data2 || data3 != p_rhs.data3) {
			return false;
		}
		for (int i = 0; i < 8; i++) {
			if (data4[i] != p_rhs.data4[i]) {
				return false;
			}
		}
		return true;
	}
};

struct BaseStructure {
	BaseStructure *next = nullptr;
	StructType structType = {};
	size_t structVersion = 0;

	BaseStructure(StructType p_type, uint32_t p_ver) :
			structType(p_type), structVersion(p_ver) {}
};

struct Float2 {
	float x = INVALID_FLOAT;
	float y = INVALID_FLOAT;
};

struct Float3 {
	float x = INVALID_FLOAT;
	float y = INVALID_FLOAT;
	float z = INVALID_FLOAT;
};

struct Float4 {
	float x = INVALID_FLOAT;
	float y = INVALID_FLOAT;
	float z = INVALID_FLOAT;
	float w = INVALID_FLOAT;
};

struct Float4x4 {
	Float4 row[4];
};

struct Extent {
	uint32_t top = 0;
	uint32_t left = 0;
	uint32_t width = 0;
	uint32_t height = 0;
};

enum Boolean : char {
	eFalse = 0,
	eTrue = 1,
	eInvalid = 2,
};

enum class LogLevel : uint32_t {
	OFF = 0,
	DEFAULT = 1,
	VERBOSE = 2,
	COUNT = 3,
};

enum class LogType : uint32_t {
	INFO = 0,
	WARN = 1,
	ERROR = 2,
	COUNT = 3,
};

enum class RenderAPI : uint32_t {
	D3D11 = 0,
	D3D12 = 1,
	VULKAN = 2,
};

enum class EngineType : uint32_t {
	CUSTOM = 0,
	UNREAL = 1,
	UNITY = 2,
};

enum class ResourceType : char {
	TEX2D = 0,
	BUFFER = 1,
	COMMAND_QUEUE = 2,
	COMMAND_BUFFER = 3,
	COMMAND_POOL = 4,
	FENCE = 5,
	SWAPCHAIN = 6,
	HOST_FENCE = 7,
	UNKNOWN = 8,
};

// Unfixed enum matching sl::ResourceLifecycle.
enum ResourceLifecycle {
	ONLY_VALID_NOW = 0,
	VALID_UNTIL_PRESENT = 1,
	VALID_UNTIL_EVALUATE = 2,
};

// sl_core_types.h PreferenceFlags.
constexpr uint64_t PREF_DISABLE_CL_STATE_TRACKING = 1ULL << 0;
constexpr uint64_t PREF_DISABLE_DEBUG_TEXT = 1ULL << 1;
constexpr uint64_t PREF_USE_MANUAL_HOOKING = 1ULL << 2;
constexpr uint64_t PREF_ALLOW_OTA = 1ULL << 3;
constexpr uint64_t PREF_LOAD_DOWNLOADED_PLUGINS = 1ULL << 6;
constexpr uint64_t PREF_USE_FRAME_BASED_TAGGING = 1ULL << 7;

// sl_dlss.h.
enum class DLSSMode : uint32_t {
	OFF = 0,
	MAX_PERFORMANCE = 1,
	BALANCED = 2,
	MAX_QUALITY = 3,
	ULTRA_PERFORMANCE = 4,
	ULTRA_QUALITY = 5,
	DLAA = 6,
	COUNT = 7,
};

enum class DLSSPreset : uint32_t {
	DEFAULT = 0,
	PRESET_E = 5,
	PRESET_F = 6,
	PRESET_G = 7,
	PRESET_H = 8,
	PRESET_I = 9,
	PRESET_J = 10,
	PRESET_K = 11,
	PRESET_L = 12,
	PRESET_M = 13,
	PRESET_N = 14,
	PRESET_O = 15,
	COUNT = 16,
};

// sl_dlss_d.h.
enum class DLSSDPreset : uint32_t {
	DEFAULT = 0,
	PRESET_D = 4,
	PRESET_E = 5,
	PRESET_F = 6,
	COUNT = 16,
};

enum class DLSSDNormalRoughnessMode : uint32_t {
	UNPACKED = 0,
	PACKED = 1,
	COUNT = 2,
};

// sl_dlss_g.h.
enum class DLSSGMode : uint32_t {
	OFF = 0,
	ON = 1,
	AUTO = 2,
	DYNAMIC = 3,
	COUNT = 4,
};

enum class DLSSGFlags : uint32_t {
	NONE = 0,
	SHOW_ONLY_INTERPOLATED_FRAME = 1u << 0,
	DYNAMIC_RESOLUTION_ENABLED = 1u << 1,
	REQUEST_VRAM_ESTIMATE = 1u << 2,
	RETAIN_RESOURCES_WHEN_OFF = 1u << 3,
	ENABLE_FULLSCREEN_MENU_DETECTION = 1u << 4,
};

enum class DLSSGQueueParallelismMode : uint32_t {
	BLOCK_PRESENTING_CLIENT_QUEUE = 0,
	BLOCK_NO_CLIENT_QUEUES = 1,
	COUNT = 2,
};

enum class DLSSGStatus : uint32_t {
	OK = 0,
	FAIL_RESOLUTION_TOO_LOW = 1u << 0,
	FAIL_REFLEX_NOT_DETECTED_AT_RUNTIME = 1u << 1,
	FAIL_HDR_FORMAT_NOT_SUPPORTED = 1u << 2,
	FAIL_COMMON_CONSTANTS_INVALID = 1u << 3,
	FAIL_GET_CURRENT_BACK_BUFFER_INDEX_NOT_CALLED = 1u << 4,
	RESERVED5 = 1u << 5,
};

// Unfixed enum matching sl::ReflexMode.
enum ReflexMode {
	REFLEX_MODE_OFF = 0,
	REFLEX_MODE_LOW_LATENCY = 1,
	REFLEX_MODE_LOW_LATENCY_WITH_BOOST = 2,
	REFLEX_MODE_COUNT = 3,
};

// sl_pcl.h.
enum class PCLMarker : uint32_t {
	SIMULATION_START = 0,
	SIMULATION_END = 1,
	RENDER_SUBMIT_START = 2,
	RENDER_SUBMIT_END = 3,
	PRESENT_START = 4,
	PRESENT_END = 5,
	TRIGGER_FLASH = 7,
	PC_LATENCY_PING = 8,
	OUT_OF_BAND_RENDER_SUBMIT_START = 9,
	OUT_OF_BAND_RENDER_SUBMIT_END = 10,
	OUT_OF_BAND_PRESENT_START = 11,
	OUT_OF_BAND_PRESENT_END = 12,
	CONTROLLER_INPUT_SAMPLE = 13,
	DELTA_T_CALCULATION = 14,
	LATE_WARP_PRESENT_START = 15,
	LATE_WARP_PRESENT_END = 16,
	CAMERA_CONSTRUCTED = 17,
	LATE_WARP_RENDER_SUBMIT_START = 18,
	LATE_WARP_RENDER_SUBMIT_END = 19,
	VENDOR_INTERNAL_ASYNC_PRESENT_START = 20,
	VENDOR_INTERNAL_ASYNC_PRESENT_END = 21,
	NUM_PRESENTS_IN_BATCH = 22,
	MAXIMUM = 23,
};

struct Resource;
struct ResourceAllocationDesc;

struct APIError {
	union {
		long hres;
		int vkRes;
	};
};

using PFun_ResourceAllocateCallback = Resource (*)(const ResourceAllocationDesc *desc, void *device);
using PFun_ResourceReleaseCallback = void (*)(Resource *resource, void *device);
using PFun_LogMessageCallback = void (*)(LogType type, const char *msg);
using PFunOnAPIErrorCallback = void (*)(const APIError &lastError);

struct Preferences : public BaseStructure {
	static constexpr StructType s_structType = { 0x1ca10965, 0xbf8e, 0x432b, { 0x8d, 0xa1, 0x67, 0x16, 0xd8, 0x79, 0xfb, 0x14 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_1;

	bool showConsole = false;
	LogLevel logLevel = LogLevel::DEFAULT;
	const wchar_t **pathsToPlugins = nullptr;
	uint32_t numPathsToPlugins = 0;
	const wchar_t *pathToLogsAndData = nullptr;
	PFun_ResourceAllocateCallback allocateCallback = nullptr;
	PFun_ResourceReleaseCallback releaseCallback = nullptr;
	PFun_LogMessageCallback logMessageCallback = nullptr;
	uint64_t flags = PREF_DISABLE_CL_STATE_TRACKING | PREF_ALLOW_OTA | PREF_LOAD_DOWNLOADED_PLUGINS;
	const Feature *featuresToLoad = nullptr;
	uint32_t numFeaturesToLoad = 0;
	uint32_t applicationId = 0;
	EngineType engine = EngineType::CUSTOM;
	const char *engineVersion = nullptr;
	const char *projectId = nullptr;
	RenderAPI renderAPI = RenderAPI::D3D12;

	Preferences() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct VulkanInfo : public BaseStructure {
	static constexpr StructType s_structType = { 0xeed6fd5, 0x82cd, 0x43a9, { 0xbd, 0xb5, 0x47, 0xa5, 0xba, 0x2f, 0x45, 0xd6 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_3;

	void *device = nullptr;
	void *instance = nullptr;
	void *physicalDevice = nullptr;
	uint32_t computeQueueIndex = 0;
	uint32_t computeQueueFamily = 0;
	uint32_t graphicsQueueIndex = 0;
	uint32_t graphicsQueueFamily = 0;
	uint32_t opticalFlowQueueIndex = 0;
	uint32_t opticalFlowQueueFamily = 0;
	bool useNativeOpticalFlowMode = false;
	uint32_t computeQueueCreateFlags = 0;
	uint32_t graphicsQueueCreateFlags = 0;
	uint32_t opticalFlowQueueCreateFlags = 0;

	VulkanInfo() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct AdapterInfo : public BaseStructure {
	static constexpr StructType s_structType = { 0x677315f, 0xa746, 0x4492, { 0x9f, 0x42, 0xcb, 0x61, 0x42, 0xc9, 0xc3, 0xd4 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_1;

	uint8_t *deviceLUID = nullptr;
	uint32_t deviceLUIDSizeInBytes = 0;
	void *vkPhysicalDevice = nullptr;

	AdapterInfo() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct FrameToken : public BaseStructure {
	static constexpr StructType s_structType = { 0x830a0f35, 0xdb84, 0x4171, { 0xa8, 0x4, 0x59, 0xb2, 0x6, 0x49, 0x9b, 0x18 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_1;

	virtual operator uint32_t() const = 0;

protected:
	FrameToken() :
			BaseStructure(s_structType, s_structVersion) {}
	~FrameToken() = default;
};

struct ViewportHandle : public BaseStructure {
	static constexpr StructType s_structType = { 0x171b6435, 0x9b3c, 0x4fc8, { 0x99, 0x94, 0xfb, 0xe5, 0x25, 0x69, 0xaa, 0xa4 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_1;

	uint32_t value = INVALID_UINT;

	explicit ViewportHandle(uint32_t p_v = INVALID_UINT) :
			BaseStructure(s_structType, s_structVersion), value(p_v) {}
};

struct Resource : public BaseStructure {
	static constexpr StructType s_structType = { 0x3a9d70cf, 0x2418, 0x4b72, { 0x83, 0x91, 0x13, 0xf8, 0x72, 0x1c, 0x72, 0x61 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_1;

	ResourceType type = ResourceType::TEX2D;
	void *native = nullptr;
	void *memory = nullptr;
	void *view = nullptr;
	uint32_t state = INVALID_UINT;
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t nativeFormat = 0;
	uint32_t mipLevels = 0;
	uint32_t arrayLayers = 0;
	uint64_t gpuVirtualAddress = 0;
	uint32_t flags = 0;
	uint32_t usage = 0;
	uint16_t internalFlags = 0;
	uint16_t reserved = 0;

	Resource() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct ResourceTag : public BaseStructure {
	static constexpr StructType s_structType = { 0x4c6a5aad, 0xb445, 0x496c, { 0x87, 0xff, 0x1a, 0xf3, 0x84, 0x5b, 0xe6, 0x53 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_1;

	Resource *resource = nullptr;
	BufferType type = 0;
	ResourceLifecycle lifecycle = ResourceLifecycle::ONLY_VALID_NOW;
	Extent extent = {};

	ResourceTag() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct Constants : public BaseStructure {
	static constexpr StructType s_structType = { 0xdcd35ad7, 0x4e4a, 0x4bad, { 0xa9, 0xc, 0xe0, 0xc4, 0x9e, 0xb2, 0x3a, 0xfe } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_2;

	Float4x4 cameraViewToClip;
	Float4x4 clipToCameraView;
	Float4x4 clipToLensClip;
	Float4x4 clipToPrevClip;
	Float4x4 prevClipToClip;
	Float2 jitterOffset;
	Float2 mvecScale;
	Float2 cameraPinholeOffset;
	Float3 cameraPos;
	Float3 cameraUp;
	Float3 cameraRight;
	Float3 cameraFwd;
	float cameraNear = INVALID_FLOAT;
	float cameraFar = INVALID_FLOAT;
	float cameraFOV = INVALID_FLOAT;
	float cameraAspectRatio = INVALID_FLOAT;
	float motionVectorsInvalidValue = INVALID_FLOAT;
	Boolean depthInverted = Boolean::eInvalid;
	Boolean cameraMotionIncluded = Boolean::eInvalid;
	Boolean motionVectors3D = Boolean::eInvalid;
	Boolean reset = Boolean::eInvalid;
	Boolean orthographicProjection = Boolean::eFalse;
	Boolean motionVectorsDilated = Boolean::eFalse;
	Boolean motionVectorsJittered = Boolean::eFalse;
	float minRelativeLinearDepthObjectSeparation = 40.0f;

	Constants() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct DLSSOptions : public BaseStructure {
	static constexpr StructType s_structType = { 0x6ac826e4, 0x4c61, 0x4101, { 0xa9, 0x2d, 0x63, 0x8d, 0x42, 0x10, 0x57, 0xb8 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_3;

	DLSSMode mode = DLSSMode::OFF;
	uint32_t outputWidth = INVALID_UINT;
	uint32_t outputHeight = INVALID_UINT;
	float sharpness = 0.0f;
	float preExposure = 1.0f;
	float exposureScale = 1.0f;
	Boolean colorBuffersHDR = Boolean::eTrue;
	Boolean indicatorInvertAxisX = Boolean::eFalse;
	Boolean indicatorInvertAxisY = Boolean::eFalse;
	DLSSPreset dlaaPreset = DLSSPreset::DEFAULT;
	DLSSPreset qualityPreset = DLSSPreset::DEFAULT;
	DLSSPreset balancedPreset = DLSSPreset::DEFAULT;
	DLSSPreset performancePreset = DLSSPreset::DEFAULT;
	DLSSPreset ultraPerformancePreset = DLSSPreset::DEFAULT;
	DLSSPreset ultraQualityPreset = DLSSPreset::DEFAULT;
	Boolean useAutoExposure = Boolean::eFalse;
	Boolean alphaUpscalingEnabled = Boolean::eFalse;

	DLSSOptions() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct DLSSOptimalSettings : public BaseStructure {
	static constexpr StructType s_structType = { 0xef1d0957, 0xfd58, 0x4df7, { 0xb5, 0x4, 0x8b, 0x69, 0xd8, 0xaa, 0x6b, 0x76 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_1;

	uint32_t optimalRenderWidth = 0;
	uint32_t optimalRenderHeight = 0;
	float optimalSharpness = 0.0f;
	uint32_t renderWidthMin = 0;
	uint32_t renderHeightMin = 0;
	uint32_t renderWidthMax = 0;
	uint32_t renderHeightMax = 0;

	DLSSOptimalSettings() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct DLSSState : public BaseStructure {
	static constexpr StructType s_structType = { 0x9366b056, 0x8c01, 0x463c, { 0xbb, 0x91, 0xe6, 0x87, 0x82, 0x63, 0x6c, 0xe9 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_1;

	uint64_t estimatedVRAMUsageInBytes = 0;

	DLSSState() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct DLSSDOptions : public BaseStructure {
	static constexpr StructType s_structType = { 0x0ad87504, 0x774e, 0x4bf3, { 0x96, 0x33, 0xa4, 0x4d, 0x1f, 0x7f, 0x9c, 0xb8 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_3;

	DLSSMode mode = DLSSMode::OFF;
	uint32_t outputWidth = INVALID_UINT;
	uint32_t outputHeight = INVALID_UINT;
	float sharpness = 0.0f;
	float preExposure = 1.0f;
	float exposureScale = 1.0f;
	Boolean colorBuffersHDR = Boolean::eTrue;
	Boolean indicatorInvertAxisX = Boolean::eFalse;
	Boolean indicatorInvertAxisY = Boolean::eFalse;
	DLSSDNormalRoughnessMode normalRoughnessMode = DLSSDNormalRoughnessMode::UNPACKED;
	Float4x4 worldToCameraView;
	Float4x4 cameraViewToWorld;
	Boolean alphaUpscalingEnabled = Boolean::eFalse;
	DLSSDPreset dlaaPreset = DLSSDPreset::DEFAULT;
	DLSSDPreset qualityPreset = DLSSDPreset::DEFAULT;
	DLSSDPreset balancedPreset = DLSSDPreset::DEFAULT;
	DLSSDPreset performancePreset = DLSSDPreset::DEFAULT;
	DLSSDPreset ultraPerformancePreset = DLSSDPreset::DEFAULT;
	DLSSDPreset ultraQualityPreset = DLSSDPreset::DEFAULT;

	DLSSDOptions() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct DLSSGOptions : public BaseStructure {
	static constexpr StructType s_structType = { 0xfac5f1cb, 0x2dfd, 0x4f36, { 0xa1, 0xe6, 0x3a, 0x9e, 0x86, 0x52, 0x56, 0xc5 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_5;

	DLSSGMode mode = DLSSGMode::OFF;
	uint32_t numFramesToGenerate = 1;
	DLSSGFlags flags = DLSSGFlags::NONE;
	uint32_t dynamicResWidth = 0;
	uint32_t dynamicResHeight = 0;
	uint32_t numBackBuffers = 0;
	uint32_t mvecDepthWidth = 0;
	uint32_t mvecDepthHeight = 0;
	uint32_t colorWidth = 0;
	uint32_t colorHeight = 0;
	uint32_t colorBufferFormat = 0;
	uint32_t mvecBufferFormat = 0;
	uint32_t depthBufferFormat = 0;
	uint32_t hudLessBufferFormat = 0;
	uint32_t uiBufferFormat = 0;
	PFunOnAPIErrorCallback onErrorCallback = nullptr;
	Boolean bReserved15 = Boolean::eInvalid;
	DLSSGQueueParallelismMode queueParallelismMode = DLSSGQueueParallelismMode::BLOCK_PRESENTING_CLIENT_QUEUE;
	Boolean enableUserInterfaceRecomposition = Boolean::eFalse;
	float dynamicTargetFrameRate = 0.0f;

	DLSSGOptions() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct DLSSGState : public BaseStructure {
	static constexpr StructType s_structType = { 0xcc8ac8e1, 0xa179, 0x44f5, { 0x97, 0xfa, 0xe7, 0x41, 0x12, 0xf9, 0xbc, 0x61 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_4;

	uint64_t estimatedVRAMUsageInBytes = 0;
	DLSSGStatus status = DLSSGStatus::OK;
	uint32_t minWidthOrHeight = 0;
	uint32_t numFramesActuallyPresented = 0;
	uint32_t numFramesToGenerateMax = 0;
	Boolean bReserved4 = Boolean::eFalse;
	Boolean bIsVsyncSupportAvailable = Boolean::eFalse;
	void *inputsProcessingCompletionFence = nullptr;
	uint64_t lastPresentInputsProcessingCompletionFenceValue = 0;
	Boolean bIsDynamicMFGSupported = Boolean::eFalse;

	DLSSGState() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct ReflexOptions : public BaseStructure {
	static constexpr StructType s_structType = { 0xf03af81a, 0x6d0b, 0x4902, { 0xa6, 0x51, 0xc4, 0x96, 0x5e, 0x21, 0x54, 0x34 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_1;

	ReflexMode mode = ReflexMode::REFLEX_MODE_OFF;
	uint32_t frameLimitUs = 0;
	bool useMarkersToOptimize = false;
	uint16_t virtualKey = 0;
	uint32_t idThread = 0;

	ReflexOptions() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct ReflexReport : public BaseStructure {
	static constexpr StructType s_structType = { 0xd569b37, 0xa1c8, 0x4453, { 0xbe, 0x4d, 0x40, 0xf4, 0xde, 0x57, 0x95, 0x2b } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_1;

	uint64_t frameID = 0;
	uint64_t inputSampleTime = 0;
	uint64_t simStartTime = 0;
	uint64_t simEndTime = 0;
	uint64_t renderSubmitStartTime = 0;
	uint64_t renderSubmitEndTime = 0;
	uint64_t presentStartTime = 0;
	uint64_t presentEndTime = 0;
	uint64_t driverStartTime = 0;
	uint64_t driverEndTime = 0;
	uint64_t osRenderQueueStartTime = 0;
	uint64_t osRenderQueueEndTime = 0;
	uint64_t gpuRenderStartTime = 0;
	uint64_t gpuRenderEndTime = 0;
	uint32_t gpuActiveRenderTimeUs = 0;
	uint32_t gpuFrameTimeUs = 0;

	ReflexReport() :
			BaseStructure(s_structType, s_structVersion) {}
};

struct ReflexReport2 : public BaseStructure {
	static constexpr StructType s_structType = { 0x68bb0632, 0x5e1c, 0x402b, { 0x89, 0x9d, 0xb4, 0x9f, 0x63, 0x3c, 0x56, 0xc2 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_1;

	uint64_t cameraConstructedTime = 0;
	uint32_t crossAdapterCopyTimeUs = 0;

	ReflexReport2() :
			BaseStructure(s_structType, s_structVersion) {}
};

constexpr int REFLEX_FRAME_REPORT_COUNT = 64;

struct ReflexState : public BaseStructure {
	static constexpr StructType s_structType = { 0xf0bb5985, 0xdaf9, 0x4728, { 0xb2, 0xfd, 0xae, 0x80, 0xa2, 0xbd, 0x79, 0x89 } };
	static constexpr uint32_t s_structVersion = STRUCT_VERSION_2;

	bool lowLatencyAvailable = false;
	bool latencyReportAvailable = false;
	uint32_t statsWindowMessage = 0;
	ReflexReport frameReport[REFLEX_FRAME_REPORT_COUNT];
	bool flashIndicatorDriverControlled = false;
	ReflexReport2 frameReport2[REFLEX_FRAME_REPORT_COUNT];

	ReflexState() :
			BaseStructure(s_structType, s_structVersion) {}
};

// Streamline core API function pointers.
using SlInitFn = Result (*)(const Preferences &, uint64_t);
using SlShutdownFn = Result (*)();
using SlSetVulkanInfoFn = Result (*)(const VulkanInfo &);
using SlIsFeatureSupportedFn = Result (*)(Feature, const AdapterInfo &);
using SlGetNewFrameTokenFn = Result (*)(FrameToken *&, const uint32_t *);
using SlSetConstantsFn = Result (*)(const Constants &, const FrameToken &, const ViewportHandle &);
using SlSetTagForFrameFn = Result (*)(const FrameToken &, const ViewportHandle &, const ResourceTag *, uint32_t, void *);
using SlEvaluateFeatureFn = Result (*)(Feature, const FrameToken &, const BaseStructure **, uint32_t, void *);
using SlGetFeatureFunctionFn = Result (*)(Feature, const char *, void *&);
using SlFreeResourcesFn = Result (*)(Feature, const ViewportHandle &);

// Feature-specific function pointers.
using SlDLSSGetOptimalSettingsFn = Result (*)(const DLSSOptions &, DLSSOptimalSettings &);
using SlDLSSGetStateFn = Result (*)(const ViewportHandle &, DLSSState &);
using SlDLSSSetOptionsFn = Result (*)(const ViewportHandle &, const DLSSOptions &);
using SlDLSSDSetOptionsFn = Result (*)(const ViewportHandle &, const DLSSDOptions &);
using SlDLSSGGetStateFn = Result (*)(const ViewportHandle &, DLSSGState &, const DLSSGOptions *);
using SlDLSSGSetOptionsFn = Result (*)(const ViewportHandle &, const DLSSGOptions &);
using SlReflexGetStateFn = Result (*)(ReflexState &);
using SlReflexSleepFn = Result (*)(const FrameToken &);
using SlReflexSetOptionsFn = Result (*)(const ReflexOptions &);
using SlPCLSetMarkerFn = Result (*)(PCLMarker, const FrameToken &);
using SlHookVkPresentFn = int32_t (*)(void *, const void *, bool &);
using SlHookVkAfterPresentFn = int32_t (*)();

static_assert(SDK_VERSION_2_14_16 == 0x0002000e0010fedcULL, "Streamline SDK version mismatch");
static_assert(int(Result::eOk) == 0 && int(Result::eWarnOutOfVRAM) == 39, "sl::Result mismatch");
static_assert(FEATURE_DLSS == 0u && FEATURE_REFLEX == 3u && FEATURE_PCL == 4u, "Core feature ID mismatch");
static_assert(FEATURE_DLSS_G == 1000u && FEATURE_DLSS_RR == 1001u && FEATURE_DLSS_NR == 1004u, "DLSS feature ID mismatch");
static_assert(DLSSOptions::s_structVersion == 3u, "DLSSOptions version mismatch");
static_assert(DLSSDOptions::s_structVersion == 3u, "DLSSDOptions version mismatch");
static_assert(DLSSGOptions::s_structVersion == 5u, "DLSSGOptions version mismatch");
static_assert(DLSSGState::s_structVersion == 4u, "DLSSGState version mismatch");
static_assert(ReflexState::s_structVersion == 2u, "ReflexState version mismatch");

} // namespace SlUpscaleAbi
} // namespace RendererRD
