#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D color_buffer;
layout(set = 0, binding = 1) uniform sampler2D motion_blur_depth;
layout(rgba16f, set = 0, binding = 2) uniform restrict writeonly image2D blurred_buffer;

layout(push_constant, std430) uniform Params {
	highp mat4 reprojection_matrix;
	vec2 resolution;
	float max_pixels;
	float sharp_depth;
	uint samples;
	uint least_samples;
	uint pad[2];
}
motion_blur;

#define MOTION_BLUR_COLOR color_buffer
#include "camera_motion_blur_inc.glsl"

void main() {
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(vec2(pos), motion_blur.resolution))) {
		return;
	}
	imageStore(blurred_buffer, pos, camera_motion_blur(pos));
}
