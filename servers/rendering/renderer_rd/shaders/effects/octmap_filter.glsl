// Copyright 2016 Activision Publishing, Inc.
//
// Permission is hereby granted, free of charge, to any person obtaining
// a copy of this software and associated documentation files (the "Software"),
// to deal in the Software without restriction, including without limitation
// the rights to use, copy, modify, merge, publish, distribute, sublicense,
// and/or sell copies of the Software, and to permit persons to whom the Software
// is furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#[compute]

#version 450

#VERSION_DEFINES

#define GROUP_SIZE 64

#include "../oct_inc.glsl"

layout(local_size_x = GROUP_SIZE, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_octmap;
layout(OCTMAP_FORMAT, set = 2, binding = 0) uniform restrict writeonly image2D dest_octmap0;
layout(OCTMAP_FORMAT, set = 2, binding = 1) uniform restrict writeonly image2D dest_octmap1;
layout(OCTMAP_FORMAT, set = 2, binding = 2) uniform restrict writeonly image2D dest_octmap2;
layout(OCTMAP_FORMAT, set = 2, binding = 3) uniform restrict writeonly image2D dest_octmap3;
layout(OCTMAP_FORMAT, set = 2, binding = 4) uniform restrict writeonly image2D dest_octmap4;
layout(OCTMAP_FORMAT, set = 2, binding = 5) uniform restrict writeonly image2D dest_octmap5;

#ifdef USE_HIGH_QUALITY
#define NUM_TAPS 32
#else
#define NUM_TAPS 8
#endif

layout(push_constant, std430) uniform Params {
	vec2 border_size;
	vec2 pad;
}
params;

#define BASE_RESOLUTION 320

#ifdef USE_HIGH_QUALITY
layout(set = 1, binding = 0, std430) buffer restrict readonly Data {
	vec4[7][5][3][24] coeffs;
}
data;
#else
layout(set = 1, binding = 0, std430) buffer restrict readonly Data {
	vec4[7][5][6] coeffs;
}
data;
#endif

void main() {
	// NOTE (macOS/MoltenVK): Do not rename, "level" variable name conflicts with the Metal "level(float lod)" mipmap sampling function name.
	uvec2 id = gl_GlobalInvocationID.xy;
	uint mip_level = 0;
#ifndef USE_TEXTURE_ARRAY
	uint res = BASE_RESOLUTION;
	uint res2 = res * res;
	while ((id.x >= res2) && (res > 1)) {
		id.x -= res2;
		res = res >> 1;
		res2 >>= 2;
		mip_level++;
	}
#else // Using Texture Arrays so all levels are the same resolution
	uint res = BASE_RESOLUTION;
	mip_level = id.x / (BASE_RESOLUTION * BASE_RESOLUTION);
	id.x -= mip_level * BASE_RESOLUTION * BASE_RESOLUTION;
#endif
	if (mip_level > 5) {
		return;
	}
	id.y = id.x / res;
	id.x -= id.y * res;

	float inv_res = 1.0 / float(res);
	vec3 dir = oct_to_vec3_with_border((vec2(id.xy) + vec2(0.5)) * inv_res, params.border_size.y);
	vec3 adir = abs(dir);
	vec3 frameZ = dir;
#ifndef USE_TEXTURE_ARRAY
	float mip_bias = float(mip_level) * 0.2;
#endif

	vec4 color = vec4(0.0);
	for (int axis = 0; axis < 3; axis++) {
		const int otherAxis0 = 1 - (axis & 1) - (axis >> 1);
		const int otherAxis1 = 2 - (axis >> 1);
		const float lowerBound = 0.57735;
		float frameweight = (max(adir[otherAxis0], adir[otherAxis1]) - lowerBound) * (1.0 / (1.0 - lowerBound));
		if (frameweight > 0.0) {
			vec3 frameX;
			vec3 frameY;
			if (axis == 0) {
				frameX = normalize(vec3(0.0, -frameZ.z, frameZ.y));
				frameY = vec3(frameZ.y * frameX.z - frameZ.z * frameX.y, -frameZ.x * frameX.z, frameZ.x * frameX.y);
			} else if (axis == 1) {
				frameX = normalize(vec3(frameZ.z, 0.0, -frameZ.x));
				frameY = vec3(frameZ.y * frameX.z, frameZ.z * frameX.x - frameZ.x * frameX.z, -frameZ.y * frameX.x);
			} else {
				frameX = normalize(vec3(-frameZ.y, frameZ.x, 0.0));
				frameY = vec3(-frameZ.z * frameX.y, frameZ.z * frameX.x, frameZ.x * frameX.y - frameZ.y * frameX.x);
			}

			float Nx = dir[otherAxis0];
			float Ny = dir[otherAxis1];
			float Nz = adir[axis];

			float NmaxXY = max(abs(Ny), abs(Nx));
			float inv_nmax = 1.0 / NmaxXY;
			Nx *= inv_nmax;
			Ny *= inv_nmax;

			float theta;
			if (Ny < Nx) {
				if (Ny <= -0.999) {
					theta = Nx;
				} else {
					theta = Ny;
				}
			} else {
				if (Ny >= 0.999) {
					theta = -Nx;
				} else {
					theta = -Ny;
				}
			}

			float phi;
			if (Nz <= -0.999) {
				phi = -NmaxXY;
			} else if (Nz >= 0.999) {
				phi = NmaxXY;
			} else {
				phi = Nz;
			}

			float theta2 = theta * theta;
			float phi2 = phi * phi;

			vec4 axis_color = vec4(0.0);
			for (int iSuperTap = 0; iSuperTap < NUM_TAPS / 4; iSuperTap++) {
				const int index = (NUM_TAPS / 4) * axis + iSuperTap;

#ifdef USE_HIGH_QUALITY
				vec4 coeffsDir0 = data.coeffs[mip_level][0][0][index] + data.coeffs[mip_level][0][1][index] * theta2 + data.coeffs[mip_level][0][2][index] * phi2;
				vec4 coeffsDir1 = data.coeffs[mip_level][1][0][index] + data.coeffs[mip_level][1][1][index] * theta2 + data.coeffs[mip_level][1][2][index] * phi2;
				vec4 coeffsDir2 = data.coeffs[mip_level][2][0][index] + data.coeffs[mip_level][2][1][index] * theta2 + data.coeffs[mip_level][2][2][index] * phi2;
				vec4 coeffsLevel = data.coeffs[mip_level][3][0][index] + data.coeffs[mip_level][3][1][index] * theta2 + data.coeffs[mip_level][3][2][index] * phi2;
				vec4 coeffsWeight = data.coeffs[mip_level][4][0][index] + data.coeffs[mip_level][4][1][index] * theta2 + data.coeffs[mip_level][4][2][index] * phi2;
#else
				vec4 coeffsDir0 = data.coeffs[mip_level][0][index];
				vec4 coeffsDir1 = data.coeffs[mip_level][1][index];
				vec4 coeffsDir2 = data.coeffs[mip_level][2][index];
				vec4 coeffsLevel = data.coeffs[mip_level][3][index];
				vec4 coeffsWeight = data.coeffs[mip_level][4][index];
#endif

				for (int iSubTap = 0; iSubTap < 4; iSubTap++) {
					vec3 sample_dir = frameX * coeffsDir0[iSubTap] + frameY * coeffsDir1[iSubTap] + frameZ * coeffsDir2[iSubTap];
					float sample_level = coeffsLevel[iSubTap];
					float sample_weight = coeffsWeight[iSubTap];

					float max_comp = max(abs(sample_dir[0]), max(abs(sample_dir[1]), abs(sample_dir[2])));
					if (max_comp <= 1e-6) {
						continue;
					}
#ifdef USE_HIGH_QUALITY
					sample_dir *= 1.0 / max_comp;
					float sd_len2 = dot(sample_dir, sample_dir);
					sample_level += 0.75 * log2(sd_len2);
#endif

#ifndef USE_TEXTURE_ARRAY
					sample_level += mip_bias;
#endif
#ifdef USE_HIGH_QUALITY
					vec2 sample_uv = vec3_to_oct_with_border(sample_dir * inversesqrt(sd_len2), params.border_size);
#else
					vec2 sample_uv = vec3_to_oct_with_border(normalize(sample_dir), params.border_size);
#endif
					vec3 tap = textureLod(source_octmap, sample_uv, sample_level).rgb;
					if (all(notEqual(floatBitsToUint(tap) & uvec3(0x7F800000u), uvec3(0x7F800000u)))) {
						axis_color.rgb += tap * sample_weight;
						axis_color.a += sample_weight;
					}
				}
			}
			color += axis_color * frameweight;
		}
	}

	vec3 filtered = color.a > 1e-6 ? color.rgb / color.a : vec3(0.0);
	filtered = any(equal(floatBitsToUint(filtered) & uvec3(0x7F800000u), uvec3(0x7F800000u))) ? vec3(0.0) : clamp(filtered, vec3(0.0), vec3(65000.0));
	color = vec4(filtered, 1.0);

#ifdef USE_TEXTURE_ARRAY
	id.xy <<= 1u;
#endif

#ifdef USE_TEXTURE_ARRAY
#define IMAGE_STORE(x) \
	imageStore(x, ivec2(id), color); \
	imageStore(x, ivec2(id) + ivec2(1, 0), color); \
	imageStore(x, ivec2(id) + ivec2(0, 1), color); \
	imageStore(x, ivec2(id) + ivec2(1, 1), color)
#else
#define IMAGE_STORE(x) imageStore(x, ivec2(id), color)
#endif

	switch (mip_level) {
		case 0:
			IMAGE_STORE(dest_octmap0);
			break;
		case 1:
			IMAGE_STORE(dest_octmap1);
			break;
		case 2:
			IMAGE_STORE(dest_octmap2);
			break;
		case 3:
			IMAGE_STORE(dest_octmap3);
			break;
		case 4:
			IMAGE_STORE(dest_octmap4);
			break;
		case 5:
		default:
			IMAGE_STORE(dest_octmap5);
			break;
	}
}
