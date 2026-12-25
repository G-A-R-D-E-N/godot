#[raygen]

#version 460

#VERSION_DEFINES

#extension GL_EXT_ray_tracing : require
#extension GL_EXT_samplerless_texture_functions : enable

#define PT_RAYGEN_STAGE 1

#if defined(USE_SER_EXT)
#extension GL_EXT_shader_invocation_reorder : enable
#define PT_SER_REORDER(m_hint, m_bits) reorderThreadEXT(m_hint, m_bits)
#elif defined(USE_SER_NV)
#extension GL_NV_shader_invocation_reorder : enable
#define PT_SER_REORDER(m_hint, m_bits) reorderThreadNV(m_hint, m_bits)
#else
#define PT_SER_REORDER(m_hint, m_bits)
#endif

#include "pt_trace_core_inc.glsl"

void main() {
	uvec2 gid = gl_LaunchIDEXT.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}
	ivec2 px = ivec2(gid);
	vec2 uv = (vec2(gid) + 0.5) * params.inv_size;
#ifdef MODE_TRACE_DIFFUSE
	pt_trace_diffuse_pixel(px, uv, gid.y * params.width + gid.x);
#endif
#ifdef MODE_TRACE_SPECULAR
	pt_trace_specular_pixel(px, uv);
#endif
}
