#[compute]

#version 450

#VERSION_DEFINES

#extension GL_EXT_samplerless_texture_functions : enable

#if defined(USE_SER_EXT) && defined(PT_RAYGEN_STAGE)
#extension GL_EXT_shader_invocation_reorder : enable
#define PT_SER_REORDER(m_hint, m_bits) reorderThreadEXT(m_hint, m_bits)
#elif defined(USE_SER_NV) && defined(PT_RAYGEN_STAGE)
#extension GL_NV_shader_invocation_reorder : enable
#define PT_SER_REORDER(m_hint, m_bits) reorderThreadNV(m_hint, m_bits)
#else
#define PT_SER_REORDER(m_hint, m_bits)
#endif

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;


#include "pt_trace_core_inc.glsl"

void main() {
	uint lidx = gl_LocalInvocationIndex;
	uvec2 morton = uvec2((lidx & 1u) | ((lidx >> 1u) & 2u) | ((lidx >> 2u) & 4u), ((lidx >> 1u) & 1u) | ((lidx >> 2u) & 2u) | ((lidx >> 3u) & 4u));
	uvec2 gid = gl_WorkGroupID.xy * 8u + morton;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}
	ivec2 px = ivec2(gid);
	vec2 uv = (vec2(gid) + 0.5) * params.inv_size;
#ifdef MODE_TRACE
	pt_trace_pixel(px, uv, gid.y * params.width + gid.x);
#endif
#ifdef MODE_TRACE_DIRECT
	pt_trace_direct_pixel(px, uv, gid.y * params.width + gid.x);
#endif
#ifdef MODE_TRACE_DIFFUSE
	pt_trace_diffuse_pixel(px, uv, gid.y * params.width + gid.x);
#endif
#ifdef MODE_TRACE_SPECULAR
	pt_trace_specular_pixel(px, uv);
#endif
#ifdef MODE_COMPOSITE
	pt_composite_pixel(px, uv);
#endif
}
