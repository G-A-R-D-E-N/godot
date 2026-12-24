layout(set = 0, binding = 46, std140) uniform OwnSurfaceUniforms {
	vec4 glow;
} own_surface;

layout(set = 0, binding = 47, std430) readonly buffer InstanceParamsBuffer {
	vec4 data[];
} instance_params;

layout(set = 0, binding = 48, std430) readonly buffer SurfaceBatchBuffer {
	VisbufSurfaceBatch items[];
} surface_batches;

vec3 own_glow(VisbufMaterialDesc p_mat, uint p_batch, vec2 p_uv, vec2 p_duv_dx, vec2 p_duv_dy) {
	vec3 color = p_mat.emission_color_min.rgb;
	float strength = p_mat.emission_max;
	float scale = own_surface.glow.x;
	if ((p_mat.extra_flags & 128u) == 0u) {
		scale *= own_surface.glow.y;
	}
	if ((p_mat.instance_params & 0xFFFFFFu) != 0xFFFFFFu) {
		uint first = surface_batches.items[p_batch].instance_row;
		if (first != 0xFFFFFFFFu) {
			uvec3 at = (uvec3(p_mat.instance_params) >> uvec3(0u, 8u, 16u)) & 0xFFu;
			scale *= at.x != 0xFFu ? instance_params.data[first + at.x].x : 1.0;
			scale *= at.y != 0xFFu ? instance_params.data[first + at.y].x : 1.0;
			vec4 placed = at.z != 0xFFu ? instance_params.data[first + at.z] : vec4(0.0);
			color = placed.a > 0.0 ? placed.rgb : color;
		}
	}
	if ((p_mat.extra_flags & 1024u) != 0u && p_mat.emission_tex_index < uint(VGEO_MAX_TEXTURES)) {
		vec4 tex = textureGrad(sampler2D(bindless_textures[nonuniformEXT(p_mat.emission_tex_index)], linear_repeat_sampler), p_uv, p_duv_dx, p_duv_dy);
		color *= tex.rgb;
		strength = mix(p_mat.emission_color_min.w, strength, tex.a);
	}
	return color * (strength * scale);
}
