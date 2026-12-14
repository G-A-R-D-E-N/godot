/**************************************************************************/
/*  pt_denoiser_nrd_abi.h                                                 */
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

#if defined(_WIN32)
#define PT_NRD_CALL __stdcall
#else
#define PT_NRD_CALL
#endif

namespace RendererRD {
namespace NrdAbi {

typedef uint32_t Identifier;

struct Instance;

enum class Result : uint32_t {
	SUCCESS = 0,
	FAILURE = 1,
	INVALID_ARGUMENT = 2,
	UNSUPPORTED = 3,
	NON_UNIQUE_IDENTIFIER = 4,
	MAX_NUM = 5,
};

enum class ResourceType : uint32_t {
	IN_MV = 0,
	IN_NORMAL_ROUGHNESS = 1,
	IN_VIEWZ = 2,
	IN_DIFF_CONFIDENCE = 3,
	IN_SPEC_CONFIDENCE = 4,
	IN_DISOCCLUSION_THRESHOLD_MIX = 5,
	IN_DIFF_RADIANCE_HITDIST = 6,
	IN_SPEC_RADIANCE_HITDIST = 7,
	IN_DIFF_HITDIST = 8,
	IN_SPEC_HITDIST = 9,
	IN_DIFF_DIRECTION_HITDIST = 10,
	IN_DIFF_SH0 = 11,
	IN_DIFF_SH1 = 12,
	IN_SPEC_SH0 = 13,
	IN_SPEC_SH1 = 14,
	IN_PENUMBRA = 15,
	IN_TRANSLUCENCY = 16,
	IN_SIGNAL = 17,
	OUT_DIFF_RADIANCE_HITDIST = 18,
	OUT_SPEC_RADIANCE_HITDIST = 19,
	OUT_DIFF_SH0 = 20,
	OUT_DIFF_SH1 = 21,
	OUT_SPEC_SH0 = 22,
	OUT_SPEC_SH1 = 23,
	OUT_DIFF_HITDIST = 24,
	OUT_SPEC_HITDIST = 25,
	OUT_DIFF_DIRECTION_HITDIST = 26,
	OUT_SHADOW_TRANSLUCENCY = 27,
	OUT_SIGNAL = 28,
	OUT_VALIDATION = 29,
	TRANSIENT_POOL = 30,
	PERMANENT_POOL = 31,
	MAX_NUM = 32,
};

enum class Denoiser : uint32_t {
	REBLUR_DIFFUSE = 0,
	REBLUR_DIFFUSE_OCCLUSION = 1,
	REBLUR_DIFFUSE_SH = 2,
	REBLUR_SPECULAR = 3,
	REBLUR_SPECULAR_OCCLUSION = 4,
	REBLUR_SPECULAR_SH = 5,
	REBLUR_DIFFUSE_SPECULAR = 6,
	REBLUR_DIFFUSE_SPECULAR_OCCLUSION = 7,
	REBLUR_DIFFUSE_SPECULAR_SH = 8,
	REBLUR_DIFFUSE_DIRECTIONAL_OCCLUSION = 9,
	RELAX_DIFFUSE = 10,
	RELAX_DIFFUSE_SH = 11,
	RELAX_SPECULAR = 12,
	RELAX_SPECULAR_SH = 13,
	RELAX_DIFFUSE_SPECULAR = 14,
	RELAX_DIFFUSE_SPECULAR_SH = 15,
	SIGMA_SHADOW = 16,
	SIGMA_SHADOW_TRANSLUCENCY = 17,
	REFERENCE = 18,
	MAX_NUM = 19,
};

enum class Format : uint32_t {
	R8_UNORM = 0,
	R8_SNORM = 1,
	R8_UINT = 2,
	R8_SINT = 3,
	RG8_UNORM = 4,
	RG8_SNORM = 5,
	RG8_UINT = 6,
	RG8_SINT = 7,
	RGBA8_UNORM = 8,
	RGBA8_SNORM = 9,
	RGBA8_UINT = 10,
	RGBA8_SINT = 11,
	RGBA8_SRGB = 12,
	R16_UNORM = 13,
	R16_SNORM = 14,
	R16_UINT = 15,
	R16_SINT = 16,
	R16_SFLOAT = 17,
	RG16_UNORM = 18,
	RG16_SNORM = 19,
	RG16_UINT = 20,
	RG16_SINT = 21,
	RG16_SFLOAT = 22,
	RGBA16_UNORM = 23,
	RGBA16_SNORM = 24,
	RGBA16_UINT = 25,
	RGBA16_SINT = 26,
	RGBA16_SFLOAT = 27,
	R32_UINT = 28,
	R32_SINT = 29,
	R32_SFLOAT = 30,
	RG32_UINT = 31,
	RG32_SINT = 32,
	RG32_SFLOAT = 33,
	RGB32_UINT = 34,
	RGB32_SINT = 35,
	RGB32_SFLOAT = 36,
	RGBA32_UINT = 37,
	RGBA32_SINT = 38,
	RGBA32_SFLOAT = 39,
	R10_G10_B10_A2_UNORM = 40,
	R10_G10_B10_A2_UINT = 41,
	R11_G11_B10_UFLOAT = 42,
	R9_G9_B9_E5_UFLOAT = 43,
	MAX_NUM = 44,
};

enum class DescriptorType : uint32_t {
	TEXTURE = 0,
	STORAGE_TEXTURE = 1,
	MAX_NUM = 2,
};

enum class Sampler : uint32_t {
	NEAREST_CLAMP = 0,
	LINEAR_CLAMP = 1,
	MAX_NUM = 2,
};

enum class NormalEncoding : uint8_t {
	RGBA8_UNORM = 0,
	RGBA8_SNORM = 1,
	R10_G10_B10_A2_UNORM = 2,
	RGBA16_UNORM = 3,
	RGBA16_SNORM = 4,
	MAX_NUM = 5,
};

enum class RoughnessEncoding : uint8_t {
	SQ_LINEAR = 0,
	LINEAR = 1,
	SQRT_LINEAR = 2,
	MAX_NUM = 3,
};

enum class CheckerboardMode : uint8_t {
	OFF = 0,
	BLACK = 1,
	WHITE = 2,
	MAX_NUM = 3,
};

enum class AccumulationMode : uint8_t {
	CONTINUE = 0,
	RESTART = 1,
	CLEAR_AND_RESTART = 2,
	MAX_NUM = 3,
};

enum class HitDistanceReconstructionMode : uint8_t {
	OFF = 0,
	AREA_3X3 = 1,
	AREA_5X5 = 2,
	MAX_NUM = 3,
};

struct AllocationCallbacks {
	void *(PT_NRD_CALL *Allocate)(void *userArg, size_t size, size_t alignment) = nullptr;
	void *(PT_NRD_CALL *Reallocate)(void *userArg, void *memory, size_t size, size_t alignment) = nullptr;
	void(PT_NRD_CALL *Free)(void *userArg, void *memory) = nullptr;
	void *userArg = nullptr;
};

struct SPIRVBindingOffsets {
	uint32_t samplerOffset;
	uint32_t textureOffset;
	uint32_t constantBufferOffset;
	uint32_t storageTextureAndBufferOffset;
};

struct LibraryDesc {
	SPIRVBindingOffsets spirvBindingOffsets;
	const Denoiser *supportedDenoisers;
	uint32_t supportedDenoisersNum;
	uint8_t versionMajor;
	uint8_t versionMinor;
	uint8_t versionBuild;
	NormalEncoding normalEncoding;
	RoughnessEncoding roughnessEncoding;
};

struct DenoiserDesc {
	Identifier identifier;
	Denoiser denoiser;
};

struct InstanceCreationDesc {
	AllocationCallbacks allocationCallbacks;
	const DenoiserDesc *denoisers;
	uint32_t denoisersNum;
};

struct TextureDesc {
	Format format;
	uint16_t downsampleFactor;
};

struct ResourceDesc {
	DescriptorType descriptorType;
	ResourceType type;
	uint16_t indexInPool;
};

struct ResourceRangeDesc {
	DescriptorType descriptorType;
	uint32_t descriptorsNum;
};

struct ComputeShaderDesc {
	const void *bytecode;
	uint64_t size;
};

struct PipelineDesc {
	ComputeShaderDesc computeShaderDXBC;
	ComputeShaderDesc computeShaderDXIL;
	ComputeShaderDesc computeShaderSPIRV;
	const ResourceRangeDesc *resourceRanges;
	uint32_t resourceRangesNum;
	bool hasConstantData;
	char shaderIdentifier[256];
};

struct DescriptorPoolDesc {
	uint32_t perSetTexturesMaxNum;
	uint32_t perSetStorageTexturesMaxNum;
	uint32_t totalTexturesNum;
	uint32_t totalStorageTexturesNum;
	uint32_t setsMaxNum;
};

struct InstanceDesc {
	uint32_t constantBufferAndSamplersSpaceIndex;
	uint32_t resourcesSpaceIndex;
	uint32_t constantBufferRegisterIndex;
	uint32_t samplersBaseRegisterIndex;
	uint32_t resourcesBaseRegisterIndex;
	uint32_t constantBufferMaxDataSize;
	const Sampler *samplers;
	uint32_t samplersNum;
	const char *shaderEntryPoint;
	const PipelineDesc *pipelines;
	uint32_t pipelinesNum;
	const TextureDesc *permanentPool;
	uint32_t permanentPoolSize;
	const TextureDesc *transientPool;
	uint32_t transientPoolSize;
	DescriptorPoolDesc descriptorPoolDesc;
};

struct DispatchDesc {
	const char *name;
	Identifier identifier;
	const ResourceDesc *resources;
	uint32_t resourcesNum;
	const uint8_t *constantBufferData;
	uint32_t constantBufferDataSize;
	bool constantBufferDataMatchesPreviousDispatch;
	uint16_t pipelineIndex;
	uint16_t gridWidth;
	uint16_t gridHeight;
};

struct CommonSettings {
	float viewToClipMatrix[16] = {};
	float viewToClipMatrixPrev[16] = {};
	float worldToViewMatrix[16] = {};
	float worldToViewMatrixPrev[16] = {};
	float worldPrevToWorldMatrix[16] = {
		1.0f, 0.0f, 0.0f, 0.0f,
		0.0f, 1.0f, 0.0f, 0.0f,
		0.0f, 0.0f, 1.0f, 0.0f,
		0.0f, 0.0f, 0.0f, 1.0f
	};
	float motionVectorScale[3] = { 1.0f, 1.0f, 0.0f };
	float motionVectorBias[3] = {};
	float cameraJitter[2] = {};
	float cameraJitterPrev[2] = {};
	uint16_t resourceSize[2] = {};
	uint16_t resourceSizePrev[2] = {};
	uint16_t rectSize[2] = {};
	uint16_t rectSizePrev[2] = {};
	float viewZScale = 1.0f;
	float timeDeltaBetweenFrames = 0.0f;
	float denoisingRange = 500000.0f;
	float disocclusionThreshold = 0.01f;
	float disocclusionThresholdAlternate = 0.05f;
	float cameraAttachedReflectionMaterialID = 999.0f;
	float strandMaterialID = 999.0f;
	float historyFixAlternatePixelStrideMaterialID = 999.0f;
	float strandThickness = 80e-6f;
	float splitScreen = 0.0f;
	uint16_t printfAt[2] = { 9999, 9999 };
	float debug = 0.0f;
	uint32_t inputRectOrigin[2] = {};
	uint32_t outputRectOrigin[2] = {};
	uint32_t frameIndex = 0;
	AccumulationMode accumulationMode = AccumulationMode::CONTINUE;
	bool isMotionVectorInWorldSpace = false;
	bool isHistoryConfidenceAvailable = false;
	bool isDisocclusionThresholdMixAvailable = false;
	bool enableValidation = false;
};

struct ReblurHitDistanceParameters {
	float A = 3.0f;
	float B = 0.1f;
	float C = 20.0f;
};

struct ReblurAntilagSettings {
	float luminanceSigmaScale = 2.0f;
	float luminanceSensitivity = 3.0f;
};

struct ReblurResponsiveAccumulationSettings {
	float roughnessThreshold = 0.0f;
	uint32_t minAccumulatedFrameNum = 3;
};

struct ReblurConvergenceSettings {
	float s = 1.0f;
	float b = 0.2f;
	float p = 0.8f;
};

struct ReblurSettings {
	ReblurHitDistanceParameters hitDistanceParameters = {};
	ReblurAntilagSettings antilagSettings = {};
	ReblurResponsiveAccumulationSettings responsiveAccumulationSettings = {};
	ReblurConvergenceSettings convergenceSettings = {};
	uint32_t maxAccumulatedFrameNum = 30;
	uint32_t maxFastAccumulatedFrameNum = 6;
	uint32_t maxStabilizedFrameNum = 63;
	uint32_t historyFixFrameNum = 3;
	uint32_t historyFixBasePixelStride = 14;
	uint32_t historyFixAlternatePixelStride = 14;
	float fastHistoryClampingSigmaScale = 2.0f;
	float diffusePrepassBlurRadius = 30.0f;
	float specularPrepassBlurRadius = 50.0f;
	float minHitDistanceWeight = 0.1f;
	float minBlurRadius = 1.0f;
	float maxBlurRadius = 30.0f;
	float lobeAngleFraction = 0.15f;
	float roughnessFraction = 0.15f;
	float planeDistanceSensitivity = 0.02f;
	float fireflySuppressorMinRelativeScale = 2.0f;
	float minMaterialForDiffuse = 4.0f;
	float minMaterialForSpecular = 4.0f;
	CheckerboardMode checkerboardMode = CheckerboardMode::OFF;
	HitDistanceReconstructionMode hitDistanceReconstructionMode = HitDistanceReconstructionMode::OFF;
	bool enableAntiFirefly = true;
	bool usePrepassOnlyForSpecularMotionEstimation = false;
	bool returnHistoryLengthInsteadOfOcclusion = false;
};

typedef Result(PT_NRD_CALL *CreateInstanceFn)(const InstanceCreationDesc &, Instance *&);
typedef void(PT_NRD_CALL *DestroyInstanceFn)(Instance &);
typedef const LibraryDesc *(PT_NRD_CALL *GetLibraryDescFn)();
typedef const InstanceDesc *(PT_NRD_CALL *GetInstanceDescFn)(const Instance &);
typedef Result(PT_NRD_CALL *SetCommonSettingsFn)(Instance &, const CommonSettings &);
typedef Result(PT_NRD_CALL *SetDenoiserSettingsFn)(Instance &, Identifier, const void *);
typedef Result(PT_NRD_CALL *GetComputeDispatchesFn)(Instance &, const Identifier *, uint32_t, const DispatchDesc *&, uint32_t &);

} // namespace NrdAbi
} // namespace RendererRD
