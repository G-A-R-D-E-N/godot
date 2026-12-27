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

#define BLOCK_SIZE 8

#include "../oct_inc.glsl"

layout(local_size_x = BLOCK_SIZE, local_size_y = BLOCK_SIZE, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_octmap;

layout(OCTMAP_FORMAT, set = 1, binding = 0) uniform restrict writeonly image2D dest_octmap;

layout(push_constant, std430) uniform Params {
	float border_size;
	uint size;
	uint pad1;
	uint pad2;
}
params;

// Use an approximation of the Jacobian.
float calcWeight(vec2 uv) {
	vec3 d = oct_to_vec3_with_border(uv, params.border_size);
	float s = abs(d.z) + 1.0;
	return 1.0 / (s * s * s);
}

bool tap_is_finite(vec4 v) {
	uvec4 b = floatBitsToUint(v) & 0x7fffffffu;
	return max(max(b.x, b.y), max(b.z, b.w)) < 0x7f800000u;
}

void main() {
	uvec2 id = gl_GlobalInvocationID.xy;
	if (id.x < params.size && id.y < params.size) {
		float inv_size = 1.0 / float(params.size);

		vec2 uv0 = (vec2(id) + 0.125f) * inv_size;
		vec2 uv1 = (vec2(id) + 0.875f) * inv_size;
		vec2 s0 = vec2(uv0.x, uv0.y);
		vec2 s1 = vec2(uv1.x, uv0.y);
		vec2 s2 = vec2(uv0.x, uv1.y);
		vec2 s3 = vec2(uv1.x, uv1.y);
		vec4 w = vec4(calcWeight(s0), calcWeight(s1), calcWeight(s2), calcWeight(s3));

		float wsum = 0.5 / (w.x + w.y + w.z + w.w);
		w = w * wsum + 0.125;

		vec4 color = vec4(0.0);
		float valid_w = 0.0;
		vec4 t0 = textureLod(source_octmap, s0, 0.0);
		if (tap_is_finite(t0)) {
			color += t0 * w.x;
			valid_w += w.x;
		}
		vec4 t1 = textureLod(source_octmap, s1, 0.0);
		if (tap_is_finite(t1)) {
			color += t1 * w.y;
			valid_w += w.y;
		}
		vec4 t2 = textureLod(source_octmap, s2, 0.0);
		if (tap_is_finite(t2)) {
			color += t2 * w.z;
			valid_w += w.z;
		}
		vec4 t3 = textureLod(source_octmap, s3, 0.0);
		if (tap_is_finite(t3)) {
			color += t3 * w.w;
			valid_w += w.w;
		}
		if (valid_w > 1e-6) {
			color *= (1.0 / valid_w);
			color.rgb = clamp(color.rgb, vec3(0.0), vec3(65000.0));
			color.a = clamp(color.a, 0.0, 1.0);
		} else {
			color = vec4(0.0, 0.0, 0.0, 1.0);
		}
		imageStore(dest_octmap, ivec2(id), color);
	}
}
