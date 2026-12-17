/**************************************************************************/
/*  pt_denoiser_sl_abi.h                                                  */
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

#include <cstddef>
#include <cstdint>

namespace RendererRD {
namespace SlAbi {

constexpr uint64_t SDK_VERSION_MAGIC = 0xfedc;
constexpr uint64_t SDK_VERSION_2_14_16 = (uint64_t(2) << 48) | (uint64_t(14) << 32) | (uint64_t(16) << 16) | SDK_VERSION_MAGIC;
constexpr float INVALID_FLOAT = 3.40282346638528859811704183484516925440e38f;
constexpr uint32_t INVALID_UINT = 0xffffffffu;

typedef uint32_t BufferType;
typedef uint32_t Feature;
typedef uint32_t Result;

constexpr Result RESULT_OK = 0;
constexpr Result WARN_OUT_OF_VRAM = 39;
constexpr Feature FEATURE_DLSS_RR = 1001;
constexpr Feature FEATURE_COMMON = 0xffffffffu;

constexpr BufferType BUFFER_DEPTH = 0;
constexpr BufferType BUFFER_MOTION_VECTORS = 1;
constexpr BufferType BUFFER_SCALING_INPUT_COLOR = 3;
constexpr BufferType BUFFER_SCALING_OUTPUT_COLOR = 4;
constexpr BufferType BUFFER_NORMALS = 5;
constexpr BufferType BUFFER_ROUGHNESS = 6;
constexpr BufferType BUFFER_ALBEDO = 7;
constexpr BufferType BUFFER_SPECULAR_ALBEDO = 8;
constexpr BufferType BUFFER_SPECULAR_HIT_DISTANCE = 42;

struct StructType {
	uint32_t data1;
	uint16_t data2;
	uint16_t data3;
	uint8_t data4[8];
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

enum class Boolean : char {
	FALSE_VAL = 0,
	TRUE_VAL = 1,
	INVALID = 2,
};

enum class LogLevel : uint32_t {
	OFF = 0,
	DEFAULT = 1,
	VERBOSE = 2,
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
};

enum class ResourceLifecycle : uint32_t {
	ONLY_VALID_NOW = 0,
	VALID_UNTIL_PRESENT = 1,
	VALID_UNTIL_EVALUATE = 2,
};

enum class DLSSMode : uint32_t {
	OFF = 0,
	MAX_PERFORMANCE = 1,
	BALANCED = 2,
	MAX_QUALITY = 3,
	ULTRA_PERFORMANCE = 4,
	ULTRA_QUALITY = 5,
	DLAA = 6,
};

enum class DLSSDPreset : uint32_t {
	DEFAULT = 0,
	PRESET_D = 4,
	PRESET_E = 5,
	PRESET_F = 6,
};

enum class DLSSDNormalRoughnessMode : uint32_t {
	UNPACKED = 0,
	PACKED = 1,
};

constexpr uint64_t PREF_DISABLE_CL_STATE_TRACKING = 1ULL << 0;
constexpr uint64_t PREF_DISABLE_DEBUG_TEXT = 1ULL << 1;
constexpr uint64_t PREF_USE_MANUAL_HOOKING = 1ULL << 2;
constexpr uint64_t PREF_USE_FRAME_BASED_TAGGING = 1ULL << 7;

struct Preferences : public BaseStructure {
	bool showConsole = false;
	LogLevel logLevel = LogLevel::DEFAULT;
	const wchar_t **pathsToPlugins = nullptr;
	uint32_t numPathsToPlugins = 0;
	const wchar_t *pathToLogsAndData = nullptr;
	void *allocateCallback = nullptr;
	void *releaseCallback = nullptr;
	void *logMessageCallback = nullptr;
	uint64_t flags = PREF_DISABLE_CL_STATE_TRACKING | PREF_USE_MANUAL_HOOKING | PREF_USE_FRAME_BASED_TAGGING;
	const Feature *featuresToLoad = nullptr;
	uint32_t numFeaturesToLoad = 0;
	uint32_t applicationId = 0;
	EngineType engine = EngineType::CUSTOM;
	const char *engineVersion = nullptr;
	const char *projectId = nullptr;
	RenderAPI renderAPI = RenderAPI::VULKAN;

	Preferences() :
			BaseStructure({ 0x1ca10965, 0xbf8e, 0x432b, { 0x8d, 0xa1, 0x67, 0x16, 0xd8, 0x79, 0xfb, 0x14 } }, 1) {}
};

struct VulkanInfo : public BaseStructure {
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
			BaseStructure({ 0xeed6fd5, 0x82cd, 0x43a9, { 0xbd, 0xb5, 0x47, 0xa5, 0xba, 0x2f, 0x45, 0xd6 } }, 3) {}
};

struct AdapterInfo : public BaseStructure {
	uint8_t *deviceLUID = nullptr;
	uint32_t deviceLUIDSizeInBytes = 0;
	void *vkPhysicalDevice = nullptr;

	AdapterInfo() :
			// Streamline ABI struct GUID for sl::AdapterInfo (sl_struct.h); must match the SDK.
			BaseStructure({ 0x677315f, 0xa746, 0x4492, { 0x9f, 0x42, 0xcb, 0x61, 0x42, 0xc9, 0xc3, 0xd4 } }, 1) {}
};

struct FrameToken : public BaseStructure {
	virtual operator uint32_t() const = 0;

protected:
	~FrameToken() = default;
};

struct ViewportHandle : public BaseStructure {
	uint32_t value = 0;

	explicit ViewportHandle(uint32_t p_v = 0) :
			BaseStructure({ 0x171b6435, 0x9b3c, 0x4fc8, { 0x99, 0x94, 0xfb, 0xe5, 0x25, 0x69, 0xaa, 0xa4 } }, 1), value(p_v) {}
};

struct Resource : public BaseStructure {
	ResourceType type = ResourceType::TEX2D;
	void *native = nullptr;
	void *memory = nullptr;
	void *view = nullptr;
	uint32_t state = INVALID_UINT;
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t nativeFormat = 0;
	uint32_t mipLevels = 1;
	uint32_t arrayLayers = 1;
	uint64_t gpuVirtualAddress = 0;
	uint32_t flags = 0;
	uint32_t usage = 0;
	uint16_t internalFlags = 0;
	uint16_t reserved = 0;

	Resource() :
			BaseStructure({ 0x3a9d70cf, 0x2418, 0x4b72, { 0x83, 0x91, 0x13, 0xf8, 0x72, 0x1c, 0x72, 0x61 } }, 1) {}
};

struct ResourceTag : public BaseStructure {
	Resource *resource = nullptr;
	BufferType type = 0;
	ResourceLifecycle lifecycle = ResourceLifecycle::VALID_UNTIL_EVALUATE;
	Extent extent = {};

	ResourceTag() :
			BaseStructure({ 0x4c6a5aad, 0xb445, 0x496c, { 0x87, 0xff, 0x1a, 0xf3, 0x84, 0x5b, 0xe6, 0x53 } }, 1) {}
};

struct Constants : public BaseStructure {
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
	Boolean depthInverted = Boolean::INVALID;
	Boolean cameraMotionIncluded = Boolean::INVALID;
	Boolean motionVectors3D = Boolean::INVALID;
	Boolean reset = Boolean::INVALID;
	Boolean orthographicProjection = Boolean::FALSE_VAL;
	Boolean motionVectorsDilated = Boolean::FALSE_VAL;
	Boolean motionVectorsJittered = Boolean::FALSE_VAL;
	float minRelativeLinearDepthObjectSeparation = 40.0f;

	Constants() :
			BaseStructure({ 0xdcd35ad7, 0x4e4a, 0x4bad, { 0xa9, 0xc, 0xe0, 0xc4, 0x9e, 0xb2, 0x3a, 0xfe } }, 2) {}
};

struct DLSSDOptions : public BaseStructure {
	DLSSMode mode = DLSSMode::OFF;
	uint32_t outputWidth = INVALID_UINT;
	uint32_t outputHeight = INVALID_UINT;
	float sharpness = 0.0f;
	float preExposure = 1.0f;
	float exposureScale = 1.0f;
	Boolean colorBuffersHDR = Boolean::TRUE_VAL;
	Boolean indicatorInvertAxisX = Boolean::FALSE_VAL;
	Boolean indicatorInvertAxisY = Boolean::FALSE_VAL;
	DLSSDNormalRoughnessMode normalRoughnessMode = DLSSDNormalRoughnessMode::UNPACKED;
	Float4x4 worldToCameraView;
	Float4x4 cameraViewToWorld;
	Boolean alphaUpscalingEnabled = Boolean::FALSE_VAL;
	DLSSDPreset dlaaPreset = DLSSDPreset::DEFAULT;
	DLSSDPreset qualityPreset = DLSSDPreset::DEFAULT;
	DLSSDPreset balancedPreset = DLSSDPreset::DEFAULT;
	DLSSDPreset performancePreset = DLSSDPreset::DEFAULT;
	DLSSDPreset ultraPerformancePreset = DLSSDPreset::DEFAULT;
	DLSSDPreset ultraQualityPreset = DLSSDPreset::DEFAULT;

	DLSSDOptions() :
			BaseStructure({ 0x0ad87504, 0x774e, 0x4bf3, { 0x96, 0x33, 0xa4, 0x4d, 0x1f, 0x7f, 0x9c, 0xb8 } }, 3) {}
};

typedef Result (*SlInitFn)(const Preferences &, uint64_t);
typedef Result (*SlShutdownFn)();
typedef Result (*SlSetVulkanInfoFn)(const VulkanInfo &);
typedef Result (*SlIsFeatureSupportedFn)(Feature, const AdapterInfo &);
typedef Result (*SlGetNewFrameTokenFn)(FrameToken *&, const uint32_t *);
typedef Result (*SlSetConstantsFn)(const Constants &, const FrameToken &, const ViewportHandle &);
typedef Result (*SlSetTagForFrameFn)(const FrameToken &, const ViewportHandle &, const ResourceTag *, uint32_t, void *);
typedef Result (*SlEvaluateFeatureFn)(Feature, const FrameToken &, const BaseStructure **, uint32_t, void *);
typedef Result (*SlGetFeatureFunctionFn)(Feature, const char *, void *&);
typedef Result (*SlDLSSDSetOptionsFn)(const ViewportHandle &, const DLSSDOptions &);
typedef Result (*SlFreeResourcesFn)(Feature, const ViewportHandle &);
typedef int32_t (*SlHookVkPresentFn)(void *, const void *, bool &);
typedef int32_t (*SlHookVkAfterPresentFn)();

} // namespace SlAbi
} // namespace RendererRD
