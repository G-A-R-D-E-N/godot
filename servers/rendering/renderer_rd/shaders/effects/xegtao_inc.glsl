///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016-2021, Intel Corporation
//
// SPDX-License-Identifier: MIT
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
//
// XeGTAO is based on GTAO/GTSO "Jimenez et al. / Practical Real-Time Strategies for Accurate Indirect Occlusion",
// https://www.activision.com/cdn/research/Practical_Real_Time_Strategies_for_Accurate_Indirect_Occlusion_NEW%20VERSION_COLOR.pdf
//
// Implementation:  Filip Strugar (filip.strugar@intel.com), Steve Mccalla <stephen.mccalla@intel.com>
// Version:         1.30
// Details:         https://github.com/GameTechDev/XeGTAO
//
// File changes (yyyy-mm-dd)
// 2026-10-03: GLSL port for Godot RenderingDevice: fp32 depths, dynamic constants, outputs returned to the caller.
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#define XE_GTAO_PI (3.1415926535897932384626433832795)
#define XE_GTAO_PI_HALF (1.5707963267948966192313216916398)
#define XE_GTAO_DEPTH_MIP_LEVELS 5
#define XE_GTAO_OCCLUSION_TERM_SCALE (1.5)
#define XE_HILBERT_LEVEL 6u
#define XE_HILBERT_WIDTH (1u << XE_HILBERT_LEVEL)

struct GTAOConstants {
	ivec2 ViewportSize;
	vec2 ViewportPixelSize;

	vec2 DepthUnpackConsts;
	vec2 CameraTanHalfFOV;

	vec2 NDCToViewMul;
	vec2 NDCToViewAdd;

	vec2 NDCToViewMul_x_PixelSize;
	float EffectRadius;
	float EffectFalloffRange;

	float RadiusMultiplier;
	float ThinSurfaceRelief;
	float FinalValuePower;
	float DenoiseBlurBeta;

	float SampleDistributionPower;
	float ThinOccluderCompensation;
	float DepthMIPSamplingOffset;
	int NoiseIndex;
};

#ifdef XE_GTAO_COMPUTE_BENT_NORMALS
#define AOTermType vec4
#else
#define AOTermType float
#endif

vec3 XeGTAO_R11G11B10_UNORM_to_FLOAT3(uint packedInput) {
	return vec3(float(packedInput & 0x000007ffu), float((packedInput >> 11u) & 0x000007ffu), float((packedInput >> 22u) & 0x000003ffu)) * vec3(1.0 / 2047.0, 1.0 / 2047.0, 1.0 / 1023.0);
}

uint XeGTAO_FLOAT3_to_R11G11B10_UNORM(vec3 unpackedInput) {
	uint packedOutput;
	packedOutput = ((uint(clamp(unpackedInput.x, 0.0, 1.0) * 2047.0 + 0.5)) |
			(uint(clamp(unpackedInput.y, 0.0, 1.0) * 2047.0 + 0.5) << 11) |
			(uint(clamp(unpackedInput.z, 0.0, 1.0) * 1023.0 + 0.5) << 22));
	return packedOutput;
}

vec4 XeGTAO_R8G8B8A8_UNORM_to_FLOAT4(uint packedInput) {
	return vec4(uvec4(packedInput, packedInput >> 8u, packedInput >> 16u, packedInput >> 24u) & uvec4(0xFFu)) * (1.0 / 255.0);
}

uint XeGTAO_FLOAT4_to_R8G8B8A8_UNORM(vec4 unpackedInput) {
	return ((uint(clamp(unpackedInput.x, 0.0, 1.0) * 255.0 + 0.5)) |
			(uint(clamp(unpackedInput.y, 0.0, 1.0) * 255.0 + 0.5) << 8) |
			(uint(clamp(unpackedInput.z, 0.0, 1.0) * 255.0 + 0.5) << 16) |
			(uint(clamp(unpackedInput.w, 0.0, 1.0) * 255.0 + 0.5) << 24));
}

vec3 XeGTAO_ComputeViewspacePosition(const vec2 screenPos, const float viewspaceDepth, const GTAOConstants consts) {
	vec3 ret;
	ret.xy = (consts.NDCToViewMul * screenPos.xy + consts.NDCToViewAdd) * viewspaceDepth;
	ret.z = viewspaceDepth;
	return ret;
}

float XeGTAO_ScreenSpaceToViewSpaceDepth(const float screenDepth, const GTAOConstants consts) {
	float depthLinearizeMul = consts.DepthUnpackConsts.x;
	float depthLinearizeAdd = consts.DepthUnpackConsts.y;
	return depthLinearizeMul / (depthLinearizeAdd - screenDepth);
}

vec4 XeGTAO_CalculateEdges(const float centerZ, const float leftZ, const float rightZ, const float topZ, const float bottomZ) {
	vec4 edgesLRTB = vec4(leftZ, rightZ, topZ, bottomZ) - centerZ;

	float slopeLR = (edgesLRTB.y - edgesLRTB.x) * 0.5;
	float slopeTB = (edgesLRTB.w - edgesLRTB.z) * 0.5;
	vec4 edgesLRTBSlopeAdjusted = edgesLRTB + vec4(slopeLR, -slopeLR, slopeTB, -slopeTB);
	edgesLRTB = min(abs(edgesLRTB), abs(edgesLRTBSlopeAdjusted));
	return clamp(1.25 - edgesLRTB * (1.0 / (centerZ * 0.011)), 0.0, 1.0);
}

float XeGTAO_PackEdges(vec4 edgesLRTB) {
	edgesLRTB = roundEven(clamp(edgesLRTB, 0.0, 1.0) * 2.9);
	return dot(edgesLRTB, vec4(64.0 / 255.0, 16.0 / 255.0, 4.0 / 255.0, 1.0 / 255.0));
}

float XeGTAO_FastSqrt(float x) {
	return x <= 0.0 ? 0.0 : intBitsToFloat(0x1fbd1df5 + (floatBitsToInt(x) >> 1));
}

float XeGTAO_FastACos(float inX) {
	const float PI = 3.141593;
	const float HALF_PI = 1.570796;
	float x = clamp(abs(inX), 0.0, 1.0);
	float res = -0.156583 * x + HALF_PI;
	res *= XeGTAO_FastSqrt(max(0.0, 1.0 - x));
	return (inX >= 0.0) ? res : PI - res;
}

uint XeGTAO_EncodeVisibilityBentNormal(float visibility, vec3 bentNormal) {
	return XeGTAO_FLOAT4_to_R8G8B8A8_UNORM(vec4(bentNormal * 0.5 + 0.5, visibility));
}

void XeGTAO_DecodeVisibilityBentNormal(const uint packedValue, out float visibility, out vec3 bentNormal) {
	vec4 decoded = XeGTAO_R8G8B8A8_UNORM_to_FLOAT4(packedValue);
	bentNormal = decoded.xyz * vec3(2.0) - vec3(1.0);
	visibility = decoded.w;
}

uint XeGTAO_OutputWorkingTerm(float visibility, vec3 bentNormal) {
	visibility = clamp(visibility * (1.0 / float(XE_GTAO_OCCLUSION_TERM_SCALE)), 0.0, 1.0);
#ifdef XE_GTAO_COMPUTE_BENT_NORMALS
	return XeGTAO_EncodeVisibilityBentNormal(visibility, bentNormal);
#else
	return uint(visibility * 255.0 + 0.5);
#endif
}

mat3 XeGTAO_RotFromToMatrix(vec3 from, vec3 to) {
	const float e = dot(from, to);
	const float f = abs(e);

	if (f > float(1.0 - 0.0003)) {
		return mat3(1, 0, 0, 0, 1, 0, 0, 0, 1);
	}

	const vec3 v = cross(from, to);
	const float h = (1.0) / (1.0 + e);
	const float hvx = h * v.x;
	const float hvz = h * v.z;
	const float hvxy = hvx * v.y;
	const float hvxz = hvx * v.z;
	const float hvyz = hvz * v.y;

	mat3 mtx;
	mtx[0][0] = e + hvx * v.x;
	mtx[0][1] = hvxy - v.z;
	mtx[0][2] = hvxz + v.y;

	mtx[1][0] = hvxy + v.z;
	mtx[1][1] = e + h * v.y * v.y;
	mtx[1][2] = hvyz - v.x;

	mtx[2][0] = hvxz - v.y;
	mtx[2][1] = hvyz + v.x;
	mtx[2][2] = e + hvz * v.z;

	return mtx;
}

vec3 XeGTAO_NormalFromDepthGathered(const uvec2 pixCoord, const GTAOConstants consts, const vec4 valuesUL, const vec4 valuesBR, const vec4 edges, out float outConfidence) {
	const vec2 screen_position = (vec2(pixCoord) + vec2(0.5)) * consts.ViewportPixelSize;
	const vec2 pixel = consts.ViewportPixelSize;

	vec3 center = XeGTAO_ComputeViewspacePosition(screen_position, valuesUL.y, consts);
	vec3 left = normalize(XeGTAO_ComputeViewspacePosition(screen_position - vec2(pixel.x, 0.0), valuesUL.x, consts) - center);
	vec3 right = normalize(XeGTAO_ComputeViewspacePosition(screen_position + vec2(pixel.x, 0.0), valuesBR.z, consts) - center);
	vec3 top = normalize(XeGTAO_ComputeViewspacePosition(screen_position - vec2(0.0, pixel.y), valuesUL.z, consts) - center);
	vec3 bottom = normalize(XeGTAO_ComputeViewspacePosition(screen_position + vec2(0.0, pixel.y), valuesBR.x, consts) - center);

	vec4 corners = vec4(edges.x * edges.z, edges.z * edges.y, edges.y * edges.w, edges.w * edges.x);
	outConfidence = max(max(corners.x, corners.y), max(corners.z, corners.w));
	vec4 accepted = clamp(corners + 0.01, 0.0, 1.0);
	vec3 normal = accepted.x * cross(left, top) + accepted.y * cross(top, right) + accepted.z * cross(right, bottom) + accepted.w * cross(bottom, left);
	normal = normalize(normal + vec3(0.0, 0.0, -1e-6));
	if (consts.ThinSurfaceRelief > 0.0) {
		normal = normalize(mix(normalize(-center), normal, outConfidence) + vec3(0.0, 0.0, -1e-6));
	}
	return normal;
}

vec3 XeGTAO_NormalFromDepth(const uvec2 pixCoord, const GTAOConstants consts, sampler2D sourceViewspaceDepth, out float outConfidence) {
	vec2 gather_uv = vec2(pixCoord) * consts.ViewportPixelSize;
	vec4 valuesUL = textureGather(sourceViewspaceDepth, gather_uv, 0);
	vec4 valuesBR = textureGatherOffset(sourceViewspaceDepth, gather_uv, ivec2(1, 1), 0);
	vec4 edges = XeGTAO_CalculateEdges(valuesUL.y, valuesUL.x, valuesBR.z, valuesUL.z, valuesBR.x);
	return XeGTAO_NormalFromDepthGathered(pixCoord, consts, valuesUL, valuesBR, edges, outConfidence);
}

vec3 XeGTAO_ThreeDepths(sampler2D sourceViewspaceDepth, vec3 screenX, vec3 screenY, vec3 mipLevel) {
	return vec3(textureLod(sourceViewspaceDepth, vec2(screenX.x, screenY.x), mipLevel.x).x,
			textureLod(sourceViewspaceDepth, vec2(screenX.y, screenY.y), mipLevel.y).x,
			textureLod(sourceViewspaceDepth, vec2(screenX.z, screenY.z), mipLevel.z).x);
}

float XeGTAO_ThreeStepHorizon(vec3 screenX, vec3 screenY, vec3 depths, vec3 center, vec3 viewVec, float lowHorizonCos, float falloffMul, float falloffAdd, const GTAOConstants consts) {
	vec3 deltaX = (consts.NDCToViewMul.x * screenX + consts.NDCToViewAdd.x) * depths - center.x;
	vec3 deltaY = (consts.NDCToViewMul.y * screenY + consts.NDCToViewAdd.y) * depths - center.y;
	vec3 deltaZ = depths - center.z;
	vec3 distanceSq = deltaX * deltaX + deltaY * deltaY + deltaZ * deltaZ;
	vec3 invDistance = inversesqrt(max(distanceSq, vec3(1e-12)));
	vec3 weight = clamp(distanceSq * invDistance * falloffMul + falloffAdd, 0.0, 1.0);
	vec3 sampleHorizonCos = (deltaX * viewVec.x + deltaY * viewVec.y + deltaZ * viewVec.z) * invDistance;
	vec3 horizonCos = mix(vec3(lowHorizonCos), sampleHorizonCos, weight);
	return max(max(lowHorizonCos, horizonCos.x), max(horizonCos.y, horizonCos.z));
}

void XeGTAO_MainPassGathered(const uvec2 pixCoord, float sliceCount, float stepsPerSlice, const vec2 localNoise, vec3 viewspaceNormal, const GTAOConstants consts,
		sampler2D sourceViewspaceDepth, float viewspaceZ, out uint outWorkingAOTerm) {
	vec2 normalizedScreenPos = (vec2(pixCoord) + vec2(0.5)) * consts.ViewportPixelSize;

	viewspaceZ *= 0.99999;

	const vec3 pixCenterPos = XeGTAO_ComputeViewspacePosition(normalizedScreenPos, viewspaceZ, consts);
	const vec3 viewVec = normalize(-pixCenterPos);

	const float effectRadius = consts.EffectRadius * consts.RadiusMultiplier;
	const float sampleDistributionPower = consts.SampleDistributionPower;
	const float thin_scale = 1.0 + consts.ThinOccluderCompensation;
	const float falloffRange = consts.EffectFalloffRange * effectRadius;

	const float falloffFrom = effectRadius * (1.0 - consts.EffectFalloffRange);

	const float falloffMul = -1.0 / (falloffRange);
	const float falloffAdd = -falloffFrom * falloffMul + 1.0;

	float visibility = 0.0;
#ifdef XE_GTAO_COMPUTE_BENT_NORMALS
	vec3 bentNormal = vec3(0.0);
	const mat3 rot_from_to = XeGTAO_RotFromToMatrix(vec3(0.0, 0.0, -1.0), viewVec);
#else
	vec3 bentNormal = viewspaceNormal;
#endif

	{
		const float noiseSlice = localNoise.x;
		const float noiseSample = localNoise.y;

		const float pixelTooCloseThreshold = 1.3;

		const vec2 pixelDirRBViewspaceSizeAtCenterZ = viewspaceZ * consts.NDCToViewMul_x_PixelSize;

		float screenspaceRadius = effectRadius / pixelDirRBViewspaceSizeAtCenterZ.x;
		const float abs_screenspace_radius = abs(screenspaceRadius);
		const float inv_slices = 1.0 / sliceCount;
		const float inv_steps = 1.0 / stepsPerSlice;

		visibility += clamp((10.0 - screenspaceRadius) * 0.01, 0.0, 1.0) * 0.5;

		const float minS = pixelTooCloseThreshold / screenspaceRadius;
		const bool pow2_dist = (sampleDistributionPower == 2.0);
		const bool no_thin_comp = (consts.ThinOccluderCompensation == 0.0);
		const float effectRadiusSq = effectRadius * effectRadius;

		const float normalDotView = dot(viewspaceNormal, viewVec);
		const bool three_steps = stepsPerSlice == 3.0 && pow2_dist && consts.ThinOccluderCompensation == 0.0;
		const float loop_steps = three_steps ? 0.0 : stepsPerSlice;

		for (float slice = 0.0; slice < sliceCount; slice++) {
			float sliceK = (slice + noiseSlice) * inv_slices;
			float phi = sliceK * XE_GTAO_PI;
			float cosPhi = cos(phi);
			float sinPhi = sin(phi);
			vec2 omega = vec2(cosPhi, -sinPhi);

			omega *= screenspaceRadius;

			const vec3 directionVec = vec3(cosPhi, sinPhi, 0.0);

			const float directionDotView = dot(directionVec.xy, viewVec.xy);
			const float normalDotTangent = (dot(directionVec.xy, viewspaceNormal.xy) - directionDotView * normalDotView) * inversesqrt(1.0 - directionDotView * directionDotView);
			const float projectedLengthSq = normalDotView * normalDotView + normalDotTangent * normalDotTangent;
			const float invProjectedLength = inversesqrt(max(projectedLengthSq, 1e-12));

			float signNorm = sign(normalDotTangent);

			float projectedNormalVecLength = projectedLengthSq * invProjectedLength;
			float cosNorm = clamp(normalDotView * invProjectedLength, 0.0, 1.0);

			float n = signNorm * XeGTAO_FastACos(cosNorm);
			float sin_n = sin(n);

			const float lowHorizonCos0 = -sin_n;
			const float lowHorizonCos1 = sin_n;

			float horizonCos0 = lowHorizonCos0;
			float horizonCos1 = lowHorizonCos1;

			const float sliceNoiseBase = slice * 0.6180339887498948482;
			const float stepNoiseStride = stepsPerSlice * 0.6180339887498948482;

			if (three_steps) {
				const vec3 threeIndex = vec3(0.0, 1.0, 2.0);
				vec3 s = (threeIndex + fract(noiseSample + sliceNoiseBase + threeIndex * stepNoiseStride)) * inv_steps;
				s = s * s + minS;
				const vec3 offsetX = roundEven(s * omega.x) * consts.ViewportPixelSize.x;
				const vec3 offsetY = roundEven(s * omega.y) * consts.ViewportPixelSize.y;
				const vec3 mipLevels = clamp(log2(s * abs_screenspace_radius) - consts.DepthMIPSamplingOffset, 0.0, float(XE_GTAO_DEPTH_MIP_LEVELS));
				const vec3 ahead = XeGTAO_ThreeDepths(sourceViewspaceDepth, normalizedScreenPos.x + offsetX, normalizedScreenPos.y + offsetY, mipLevels);
				const vec3 behind = XeGTAO_ThreeDepths(sourceViewspaceDepth, normalizedScreenPos.x - offsetX, normalizedScreenPos.y - offsetY, mipLevels);
				horizonCos0 = XeGTAO_ThreeStepHorizon(normalizedScreenPos.x + offsetX, normalizedScreenPos.y + offsetY, ahead, pixCenterPos, viewVec, lowHorizonCos0, falloffMul, falloffAdd, consts);
				horizonCos1 = XeGTAO_ThreeStepHorizon(normalizedScreenPos.x - offsetX, normalizedScreenPos.y - offsetY, behind, pixCenterPos, viewVec, lowHorizonCos1, falloffMul, falloffAdd, consts);
			}

			for (float stepIndex = 0.0; stepIndex < loop_steps; stepIndex++) {
				float stepNoise = fract(noiseSample + sliceNoiseBase + stepIndex * stepNoiseStride);

				float s = (stepIndex + stepNoise) * inv_steps;

				s = pow2_dist ? (s * s) : pow(s, sampleDistributionPower);

				s += minS;

				vec2 sampleOffset = s * omega;

				float sampleOffsetLength = abs(s) * abs_screenspace_radius;

				const float mipLevel = clamp(log2(sampleOffsetLength) - consts.DepthMIPSamplingOffset, 0.0, float(XE_GTAO_DEPTH_MIP_LEVELS));

				sampleOffset = roundEven(sampleOffset) * consts.ViewportPixelSize;

				vec2 sampleScreenPos0 = normalizedScreenPos + sampleOffset;
				float SZ0 = textureLod(sourceViewspaceDepth, sampleScreenPos0, mipLevel).x;
				vec3 samplePos0 = XeGTAO_ComputeViewspacePosition(sampleScreenPos0, SZ0, consts);

				vec2 sampleScreenPos1 = normalizedScreenPos - sampleOffset;
				float SZ1 = textureLod(sourceViewspaceDepth, sampleScreenPos1, mipLevel).x;
				vec3 samplePos1 = XeGTAO_ComputeViewspacePosition(sampleScreenPos1, SZ1, consts);

				vec3 sampleDelta0 = (samplePos0 - pixCenterPos);
				vec3 sampleDelta1 = (samplePos1 - pixCenterPos);
				float xy_sq0 = dot(sampleDelta0.xy, sampleDelta0.xy);
				float xy_sq1 = dot(sampleDelta1.xy, sampleDelta1.xy);
				float dist_sq0 = xy_sq0 + sampleDelta0.z * sampleDelta0.z;
				float dist_sq1 = xy_sq1 + sampleDelta1.z * sampleDelta1.z;
				float z_thin0 = no_thin_comp ? sampleDelta0.z : sampleDelta0.z * thin_scale;
				float z_thin1 = no_thin_comp ? sampleDelta1.z : sampleDelta1.z * thin_scale;
				float falloffBase0_sq = no_thin_comp ? dist_sq0 : (xy_sq0 + z_thin0 * z_thin0);
				float falloffBase1_sq = no_thin_comp ? dist_sq1 : (xy_sq1 + z_thin1 * z_thin1);

				if (falloffBase0_sq < effectRadiusSq) {
					float inv_dist0 = inversesqrt(max(dist_sq0, 1e-12));
					float falloffBase0 = no_thin_comp ? (dist_sq0 * inv_dist0) : sqrt(falloffBase0_sq);
					float weight0 = clamp(falloffBase0 * falloffMul + falloffAdd, 0.0, 1.0);
					float shc0 = clamp(dot(sampleDelta0, viewVec) * inv_dist0, -1.0, 1.0);
					horizonCos0 = max(horizonCos0, mix(lowHorizonCos0, shc0, weight0));
				}

				if (falloffBase1_sq < effectRadiusSq) {
					float inv_dist1 = inversesqrt(max(dist_sq1, 1e-12));
					float falloffBase1 = no_thin_comp ? (dist_sq1 * inv_dist1) : sqrt(falloffBase1_sq);
					float weight1 = clamp(falloffBase1 * falloffMul + falloffAdd, 0.0, 1.0);
					float shc1 = clamp(dot(sampleDelta1, viewVec) * inv_dist1, -1.0, 1.0);
					horizonCos1 = max(horizonCos1, mix(lowHorizonCos1, shc1, weight1));
				}
			}

			projectedNormalVecLength = mix(projectedNormalVecLength, 1.0, 0.05);

			horizonCos0 = clamp(horizonCos0, -1.0, 1.0);
			horizonCos1 = clamp(horizonCos1, -1.0, 1.0);
			float h0 = -XeGTAO_FastACos(horizonCos1);
			float h1 = XeGTAO_FastACos(horizonCos0);

			float localVisibility = projectedNormalVecLength * ((2.0 * cosNorm + 2.0 * (h0 + h1) * sin_n - cos(2.0 * h0 - n) - cos(2.0 * h1 - n)) * 0.25);
			visibility += localVisibility;

#ifdef XE_GTAO_COMPUTE_BENT_NORMALS
			float t0 = (6.0 * sin(h0 - n) - sin(3.0 * h0 - n) + 6.0 * sin(h1 - n) - sin(3.0 * h1 - n) + 16.0 * sin_n - 3.0 * (sin(h0 + n) + sin(h1 + n))) * (1.0 / 12.0);
			float t1 = (-cos(3.0 * h0 - n) - cos(3.0 * h1 - n) + 8.0 * cosNorm - 3.0 * (cos(h0 + n) + cos(h1 + n))) * (1.0 / 12.0);
			vec3 localBentNormal = vec3(directionVec.x * t0, directionVec.y * t0, -t1);
			localBentNormal = (localBentNormal * rot_from_to) * projectedNormalVecLength;
			bentNormal += localBentNormal;
#endif
		}
		visibility *= inv_slices;
		visibility = pow(max(0.0, visibility), consts.FinalValuePower);
		visibility = max(0.03, visibility);

#ifdef XE_GTAO_COMPUTE_BENT_NORMALS
		bentNormal = dot(bentNormal, bentNormal) > 1e-8 ? normalize(bentNormal) : viewspaceNormal;
#endif
	}

	outWorkingAOTerm = XeGTAO_OutputWorkingTerm(visibility, bentNormal);
}

void XeGTAO_MainPass(const uvec2 pixCoord, float sliceCount, float stepsPerSlice, const vec2 localNoise, vec3 viewspaceNormal, const GTAOConstants consts,
		sampler2D sourceViewspaceDepth, out uint outWorkingAOTerm, out float outWorkingEdges) {
	vec2 gather_uv = vec2(pixCoord) * consts.ViewportPixelSize;
	vec4 valuesUL = textureGather(sourceViewspaceDepth, gather_uv, 0);
	vec4 valuesBR = textureGatherOffset(sourceViewspaceDepth, gather_uv, ivec2(1, 1), 0);
	vec4 edgesLRTB = XeGTAO_CalculateEdges(valuesUL.y, valuesUL.x, valuesBR.z, valuesUL.z, valuesBR.x);
	outWorkingEdges = XeGTAO_PackEdges(edgesLRTB);
	const float raw_sky_z = abs(consts.DepthUnpackConsts.y) > 1e-6 ? XeGTAO_ScreenSpaceToViewSpaceDepth(0.0, consts) : 65504.0;
	if (valuesUL.y >= clamp(raw_sky_z, 0.0, 65504.0) * 0.999) {
		outWorkingAOTerm = XeGTAO_OutputWorkingTerm(1.0, viewspaceNormal);
		return;
	}
	XeGTAO_MainPassGathered(pixCoord, sliceCount, stepsPerSlice, localNoise, viewspaceNormal, consts, sourceViewspaceDepth, valuesUL.y, outWorkingAOTerm);
}

float XeGTAO_DepthMIPFilter(float depth0, float depth1, float depth2, float depth3, const GTAOConstants consts) {
	float maxDepth = max(max(depth0, depth1), max(depth2, depth3));

	const float depthRangeScaleFactor = 0.75;
	const float effectRadius = depthRangeScaleFactor * consts.EffectRadius * consts.RadiusMultiplier;
	const float falloffRange = consts.EffectFalloffRange * effectRadius;
	const float falloffFrom = effectRadius * (1.0 - consts.EffectFalloffRange);
	const float falloffMul = -1.0 / (falloffRange);
	const float falloffAdd = -falloffFrom * falloffMul + 1.0;

	float weight0 = clamp((maxDepth - depth0) * falloffMul + falloffAdd, 0.0, 1.0);
	float weight1 = clamp((maxDepth - depth1) * falloffMul + falloffAdd, 0.0, 1.0);
	float weight2 = clamp((maxDepth - depth2) * falloffMul + falloffAdd, 0.0, 1.0);
	float weight3 = clamp((maxDepth - depth3) * falloffMul + falloffAdd, 0.0, 1.0);

	float weightSum = weight0 + weight1 + weight2 + weight3;
	return (weight0 * depth0 + weight1 * depth1 + weight2 * depth2 + weight3 * depth3) / weightSum;
}

float XeGTAO_ClampDepth(float depth) {
	return clamp(depth, 0.0, 65504.0);
}

vec4 XeGTAO_UnpackEdges(float _packedVal) {
	uint packedVal = uint(_packedVal * 255.5);
	return clamp(vec4(uvec4(packedVal >> 6u, packedVal >> 4u, packedVal >> 2u, packedVal) & uvec4(3u)) * (1.0 / 3.0), 0.0, 1.0);
}

void XeGTAO_AddSample(AOTermType ssaoValue, float edgeValue, inout AOTermType sum, inout float sumWeight) {
	float weight = edgeValue;

	sum += (weight * ssaoValue);
	sumWeight += weight;
}

uint XeGTAO_Output(AOTermType outputValue, const bool finalApply) {
#ifdef XE_GTAO_COMPUTE_BENT_NORMALS
	float visibility = outputValue.w * ((finalApply) ? (float(XE_GTAO_OCCLUSION_TERM_SCALE)) : (1.0));
	vec3 bentNormal = dot(outputValue.xyz, outputValue.xyz) > 1e-8 ? normalize(outputValue.xyz) : vec3(0.0, 0.0, -1.0);
	return XeGTAO_EncodeVisibilityBentNormal(visibility, bentNormal);
#else
	outputValue *= (finalApply) ? (float(XE_GTAO_OCCLUSION_TERM_SCALE)) : (1.0);
	return uint(outputValue * 255.0 + 0.5);
#endif
}

void XeGTAO_DecodeGatherPartial(const uvec4 packedValue, out AOTermType outDecoded[4]) {
	for (int i = 0; i < 4; i++) {
#ifdef XE_GTAO_COMPUTE_BENT_NORMALS
		XeGTAO_DecodeVisibilityBentNormal(packedValue[i], outDecoded[i].w, outDecoded[i].xyz);
#else
		outDecoded[i] = float(packedValue[i]) * (1.0 / 255.0);
#endif
	}
}

void XeGTAO_Denoise(const uvec2 pixCoordBase, const GTAOConstants consts, usampler2D sourceAOTerm, sampler2D sourceEdges, const bool finalApply, out uint outputValue[2]) {
	const float blurAmount = (finalApply) ? (consts.DenoiseBlurBeta) : (consts.DenoiseBlurBeta * 0.2);
	const float diagWeight = 0.85 * 0.5;

	AOTermType aoTerm[2];
	vec4 edgesC_LRTB[2];
	float weightTL[2];
	float weightTR[2];
	float weightBL[2];
	float weightBR[2];

	const vec2 gatherCenter = vec2(pixCoordBase.x, pixCoordBase.y) * consts.ViewportPixelSize;
	uvec4 rawQ0 = textureGatherOffset(sourceAOTerm, gatherCenter, ivec2(0, 0), 0);
	uvec4 rawQ1 = textureGatherOffset(sourceAOTerm, gatherCenter, ivec2(2, 0), 0);
	uvec4 rawQ2 = textureGatherOffset(sourceAOTerm, gatherCenter, ivec2(0, 2), 0);
	uvec4 rawQ3 = textureGatherOffset(sourceAOTerm, gatherCenter, ivec2(2, 2), 0);

	uint uniformTerm = rawQ0.x;
	if (all(equal(rawQ0, uvec4(uniformTerm))) && all(equal(rawQ1, uvec4(uniformTerm))) && all(equal(rawQ2, uvec4(uniformTerm))) && all(equal(rawQ3, uvec4(uniformTerm)))) {
		uint outTerm = uniformTerm;
		if (finalApply) {
#ifdef XE_GTAO_COMPUTE_BENT_NORMALS
			AOTermType decoded;
			XeGTAO_DecodeVisibilityBentNormal(uniformTerm, decoded.w, decoded.xyz);
			outTerm = XeGTAO_Output(decoded, true);
#else
			outTerm = XeGTAO_Output(float(uniformTerm) * (1.0 / 255.0), true);
#endif
		}
		outputValue[0] = outTerm;
		outputValue[1] = outTerm;
		return;
	}

	vec4 edgesQ0 = textureGatherOffset(sourceEdges, gatherCenter, ivec2(0, 0), 0);
	vec4 edgesQ1 = textureGatherOffset(sourceEdges, gatherCenter, ivec2(2, 0), 0);
	vec4 edgesQ2 = textureGatherOffset(sourceEdges, gatherCenter, ivec2(1, 2), 0);

	AOTermType visQ0[4];
	XeGTAO_DecodeGatherPartial(rawQ0, visQ0);
	AOTermType visQ1[4];
	XeGTAO_DecodeGatherPartial(rawQ1, visQ1);
	AOTermType visQ2[4];
	XeGTAO_DecodeGatherPartial(rawQ2, visQ2);
	AOTermType visQ3[4];
	XeGTAO_DecodeGatherPartial(rawQ3, visQ3);

	for (int side = 0; side < 2; side++) {
		vec4 edgesL_LRTB = XeGTAO_UnpackEdges((side == 0) ? (edgesQ0.x) : (edgesQ0.y));
		vec4 edgesT_LRTB = XeGTAO_UnpackEdges((side == 0) ? (edgesQ0.z) : (edgesQ1.w));
		vec4 edgesR_LRTB = XeGTAO_UnpackEdges((side == 0) ? (edgesQ1.x) : (edgesQ1.y));
		vec4 edgesB_LRTB = XeGTAO_UnpackEdges((side == 0) ? (edgesQ2.w) : (edgesQ2.z));

		edgesC_LRTB[side] = XeGTAO_UnpackEdges((side == 0) ? (edgesQ0.y) : (edgesQ1.x));

		edgesC_LRTB[side] *= vec4(edgesL_LRTB.y, edgesR_LRTB.x, edgesT_LRTB.w, edgesB_LRTB.z);

		const float leak_threshold = 2.5;
		const float leak_strength = 0.5;
		float edginess = clamp(4.0 - leak_threshold - dot(edgesC_LRTB[side], vec4(1.0)), 0.0, 1.0) * (leak_strength / (4.0 - leak_threshold));
		edgesC_LRTB[side] = clamp(edgesC_LRTB[side] + edginess, 0.0, 1.0);

		weightTL[side] = diagWeight * (edgesC_LRTB[side].x * edgesL_LRTB.z + edgesC_LRTB[side].z * edgesT_LRTB.x);
		weightTR[side] = diagWeight * (edgesC_LRTB[side].z * edgesT_LRTB.y + edgesC_LRTB[side].y * edgesR_LRTB.z);
		weightBL[side] = diagWeight * (edgesC_LRTB[side].w * edgesB_LRTB.x + edgesC_LRTB[side].x * edgesL_LRTB.w);
		weightBR[side] = diagWeight * (edgesC_LRTB[side].y * edgesR_LRTB.w + edgesC_LRTB[side].w * edgesB_LRTB.y);

		AOTermType ssaoValue = (side == 0) ? (visQ0[1]) : (visQ1[0]);
		AOTermType ssaoValueL = (side == 0) ? (visQ0[0]) : (visQ0[1]);
		AOTermType ssaoValueT = (side == 0) ? (visQ0[2]) : (visQ1[3]);
		AOTermType ssaoValueR = (side == 0) ? (visQ1[0]) : (visQ1[1]);
		AOTermType ssaoValueB = (side == 0) ? (visQ2[2]) : (visQ3[3]);
		AOTermType ssaoValueTL = (side == 0) ? (visQ0[3]) : (visQ0[2]);
		AOTermType ssaoValueBR = (side == 0) ? (visQ3[3]) : (visQ3[2]);
		AOTermType ssaoValueTR = (side == 0) ? (visQ1[3]) : (visQ1[2]);
		AOTermType ssaoValueBL = (side == 0) ? (visQ2[3]) : (visQ2[2]);

		float sumWeight = blurAmount;
		AOTermType sum = ssaoValue * sumWeight;

		XeGTAO_AddSample(ssaoValueL, edgesC_LRTB[side].x, sum, sumWeight);
		XeGTAO_AddSample(ssaoValueR, edgesC_LRTB[side].y, sum, sumWeight);
		XeGTAO_AddSample(ssaoValueT, edgesC_LRTB[side].z, sum, sumWeight);
		XeGTAO_AddSample(ssaoValueB, edgesC_LRTB[side].w, sum, sumWeight);

		XeGTAO_AddSample(ssaoValueTL, weightTL[side], sum, sumWeight);
		XeGTAO_AddSample(ssaoValueTR, weightTR[side], sum, sumWeight);
		XeGTAO_AddSample(ssaoValueBL, weightBL[side], sum, sumWeight);
		XeGTAO_AddSample(ssaoValueBR, weightBR[side], sum, sumWeight);

		aoTerm[side] = sum * (1.0 / sumWeight);

		outputValue[side] = XeGTAO_Output(aoTerm[side], finalApply);
	}
}

uint XeGTAO_HilbertIndex(uint posX, uint posY) {
	// Explicitly unrolled 6-level (64x64) Hilbert curve with pure bitwise rotation/swap.
	// Avoids a Vulkan shader-compiler miscompilation of the loop-carried posX/posY swap
	// on NVIDIA Blackwell GPUs (which collapsed adjacent pixels to identical Hilbert indices
	// and produced severe 1-pixel horizontal scanline streaks in raw and denoised GTAO).
	uint index = 0u;
	uint x = posX;
	uint y = posY;
	{
		uint rx = (x >> 5u) & 1u;
		uint ry = (y >> 5u) & 1u;
		index += 1024u * ((3u * rx) ^ ry);
		uint flipMask = 0u - ((ry ^ 1u) & rx);
		uint fx = x ^ (flipMask & 63u);
		uint fy = y ^ (flipMask & 63u);
		uint swapMask = 0u - (ry ^ 1u);
		x = (fy & swapMask) | (fx & ~swapMask);
		y = (fx & swapMask) | (fy & ~swapMask);
	}
	{
		uint rx = (x >> 4u) & 1u;
		uint ry = (y >> 4u) & 1u;
		index += 256u * ((3u * rx) ^ ry);
		uint flipMask = 0u - ((ry ^ 1u) & rx);
		uint fx = x ^ (flipMask & 63u);
		uint fy = y ^ (flipMask & 63u);
		uint swapMask = 0u - (ry ^ 1u);
		x = (fy & swapMask) | (fx & ~swapMask);
		y = (fx & swapMask) | (fy & ~swapMask);
	}
	{
		uint rx = (x >> 3u) & 1u;
		uint ry = (y >> 3u) & 1u;
		index += 64u * ((3u * rx) ^ ry);
		uint flipMask = 0u - ((ry ^ 1u) & rx);
		uint fx = x ^ (flipMask & 63u);
		uint fy = y ^ (flipMask & 63u);
		uint swapMask = 0u - (ry ^ 1u);
		x = (fy & swapMask) | (fx & ~swapMask);
		y = (fx & swapMask) | (fy & ~swapMask);
	}
	{
		uint rx = (x >> 2u) & 1u;
		uint ry = (y >> 2u) & 1u;
		index += 16u * ((3u * rx) ^ ry);
		uint flipMask = 0u - ((ry ^ 1u) & rx);
		uint fx = x ^ (flipMask & 63u);
		uint fy = y ^ (flipMask & 63u);
		uint swapMask = 0u - (ry ^ 1u);
		x = (fy & swapMask) | (fx & ~swapMask);
		y = (fx & swapMask) | (fy & ~swapMask);
	}
	{
		uint rx = (x >> 1u) & 1u;
		uint ry = (y >> 1u) & 1u;
		index += 4u * ((3u * rx) ^ ry);
		uint flipMask = 0u - ((ry ^ 1u) & rx);
		uint fx = x ^ (flipMask & 63u);
		uint fy = y ^ (flipMask & 63u);
		uint swapMask = 0u - (ry ^ 1u);
		x = (fy & swapMask) | (fx & ~swapMask);
		y = (fx & swapMask) | (fy & ~swapMask);
	}
	{
		uint rx = x & 1u;
		uint ry = y & 1u;
		index += (3u * rx) ^ ry;
	}
	return index;
}

vec2 XeGTAO_SpatioTemporalNoise(uvec2 pixCoord, uint temporalIndex) {
	uint index = XeGTAO_HilbertIndex(pixCoord.x & 63u, pixCoord.y & 63u);
	index += 288u * (temporalIndex & 63u);
	return vec2(fract(0.5 + float(index) * vec2(0.75487766624669276005, 0.5698402909980532659114)));
}
