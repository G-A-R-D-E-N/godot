#ifndef VGEO_TRIANGLE_IN
#define VGEO_TRIANGLE_IN flat in
#endif

#ifdef USE_HW_ROP_OPAQUE
layout(early_fragment_tests) in;

layout(location = 0) VGEO_TRIANGLE_IN uint v_vis_payload;
layout(location = 0) out uint out_payload;

void main() {
	out_payload = v_vis_payload + 1u;
}
#else
#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_image_int64 : require
#endif
#extension GL_EXT_nonuniform_qualifier : require

#include "vgeo_visbuf_inc.glsl"

layout(location = 0) VGEO_TRIANGLE_IN uint v_vis_payload;
#ifdef PACK_CUT_OUT
layout(location = 1) flat in uint v_cut_out;
layout(location = 2) in vec3 v_uv_alpha;

layout(set = 0, binding = 8, std140) uniform ClusterViewUBO {
	VisbufView data;
	uint cut_bits;
} cluster_view;
#else
layout(location = 1) flat in float v_fade_alpha;
layout(location = 2) flat in uint v_mat_id;
layout(location = 3) flat in uint v_alpha_clip;
layout(location = 4) in vec3 v_uv_alpha;
#endif

#ifdef USE_HW_ROP
layout(location = 0) out uint out_payload;
#elif defined(USE_INT64_ATOMIC)
layout(r64ui, set = 0, binding = 5) uniform u64image2D visbuf_u64;
#else
layout(r32ui, set = 0, binding = 5) uniform uimage2D visbuf_depth_u32;
layout(r32ui, set = 0, binding = 6) uniform uimage2D visbuf_payload_u32;
#endif

layout(set = 0, binding = 7, std430) readonly buffer MaterialTableBuffer {
	VisbufMaterialDesc materials[];
} material_table;

layout(set = 1, binding = 0) uniform sampler linear_repeat_sampler;
layout(set = 1, binding = 1) uniform texture2D bindless_textures[VGEO_MAX_TEXTURES];

void main() {
	ivec2 pixel = ivec2(gl_FragCoord.xy);
#ifdef PACK_CUT_OUT
	uint draw_flags = vgeo_unpack_cut_out_flags(v_cut_out);
	float v_fade_alpha = vgeo_get_fade(draw_flags);
	uint v_mat_id = v_cut_out & 0x3FFFu;
	uint v_alpha_clip = (draw_flags & VGEO_DRAW_ALPHA_CLIP) | (vgeo_get_fade_step(cluster_view.data) << 8u) | cluster_view.cut_bits;
#endif
	bool gone = v_fade_alpha < 0.999 && vgeo_is_faded_away(pixel, v_fade_alpha, v_alpha_clip >> 8u);
	if ((v_alpha_clip & VGEO_DRAW_ALPHA_CLIP) != 0u) {
		VisbufMaterialDesc mat = material_table.materials[v_mat_id];
		float soften = float((v_alpha_clip >> 16u) & 0xFFu) * (1.0 / 32.0);
		float mip_back = float(v_alpha_clip >> 24u) * (1.0 / 64.0);
		float keep_thin = float((v_alpha_clip >> 2u) & 0x3Fu) * (1.0 / 63.0);
		float alpha_lod = 0.0;
		float a = float((mat.flags >> 16u) & 0xFFu) * (1.0 / 255.0);
		if ((mat.extra_flags & VGEO_MATERIAL_VERTEX_ALPHA) != 0u) {
			a *= v_uv_alpha.z;
		}
		float most = a;
		if ((mat.flags & 1u) != 0u && mat.albedo_tex_index < uint(VGEO_MAX_TEXTURES)) {
			vec2 suv = v_uv_alpha.xy * mat.uv_scale_offset.xy + mat.uv_scale_offset.zw;
			if ((mat.extra_flags & 16u) != 0u || keep_thin > 0.0) {
				vec2 tex_size = vec2(textureSize(sampler2D(bindless_textures[nonuniformEXT(mat.albedo_tex_index)], linear_repeat_sampler), 0));
				vec2 suv_dx = dFdx(suv) * tex_size;
				vec2 suv_dy = dFdy(suv) * tex_size;
				alpha_lod = 0.5 * log2(max(max(dot(suv_dx, suv_dx), dot(suv_dy, suv_dy)), 1e-8));
			}
			if ((mat.extra_flags & 16u) != 0u) {
				a *= textureLod(sampler2D(bindless_textures[nonuniformEXT(mat.albedo_tex_index)], linear_repeat_sampler), suv, alpha_lod + mip_back).a;
			} else {
				a *= texture(sampler2D(bindless_textures[nonuniformEXT(mat.albedo_tex_index)], linear_repeat_sampler), suv, mip_back).a;
			}
		}
		float thresh = float((mat.flags >> 8u) & 0xFFu) * (1.0 / 255.0);
		if (soften + keep_thin > 0.0 && thresh > 0.0) {
			float widest = max(2.0 * min(thresh, 1.0 - thresh), 0.001);
			float width = clamp(fwidth(a) * soften, 0.001, widest);
			float spread = keep_thin * clamp(alpha_lod, 0.0, 1.0);
			if (spread > 0.0 && most > thresh) {
				a /= most;
				a -= 0.05 * spread * (1.0 - a);
				thresh /= most;
				width = max(width / most, spread * max(2.0 * min(thresh, 1.0 - thresh), 0.001));
			}
			float cover = (a - thresh + 0.0005) / width + 0.5;
			gone = gone || cover <= vgeo_get_dot(pixel, v_alpha_clip >> 8u) + 1.0 / 32.0;
		} else {
			gone = gone || a < thresh;
		}
	}
	if (gone) {
		discard;
	}
#ifdef USE_HW_ROP
	out_payload = v_vis_payload + 1u;
#elif defined(USE_INT64_ATOMIC)
	float depth = clamp(gl_FragCoord.z, 0.0, 1.0);
	if (depth <= 0.0) {
		return;
	}
	uint64_t packed = (uint64_t(floatBitsToUint(depth)) << 32ul) | uint64_t(v_vis_payload);
	imageAtomicMax(visbuf_u64, pixel, packed);
#endif
}
#endif
