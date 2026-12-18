#[vertex]

#version 450

#VERSION_DEFINES

void main() {
	vec2 base_arr[3] = vec2[](vec2(-1.0, -1.0), vec2(-1.0, 3.0), vec2(3.0, -1.0));
	gl_Position = vec4(base_arr[gl_VertexIndex], 0.0, 1.0);
}

#[fragment]

#version 450

#VERSION_DEFINES

#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_image_atomic_int64 : require
#endif

#include "vgeo_visbuf_inc.glsl"

#ifdef USE_INT64_ATOMIC
layout(r64ui, set = 0, binding = 0) uniform readonly u64image2D visbuf_u64;
#else
layout(r32ui, set = 0, binding = 0) uniform readonly uimage2D visbuf_depth_u32;
#endif

layout(push_constant, std430) uniform Params {
	ivec2 viewport_size;
	uint clear_background;
	uint pad0;
} params;

void main() {
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	if (any(greaterThanEqual(pixel, params.viewport_size))) {
		discard;
	}

#ifdef USE_INT64_ATOMIC
	uint64_t packed = imageLoad(visbuf_u64, pixel).r;
	if (packed == 0ul) {
		if (params.clear_background != 0u) {
			gl_FragDepth = 0.0;
			return;
		}
		discard;
	}
	gl_FragDepth = vgeo_unpack_vis64_depth(packed);
#else
	uint depth_bits = imageLoad(visbuf_depth_u32, pixel).r;
	if (depth_bits == 0u) {
		if (params.clear_background != 0u) {
			gl_FragDepth = 0.0;
			return;
		}
		discard;
	}
	gl_FragDepth = uintBitsToFloat(depth_bits);
#endif
}
