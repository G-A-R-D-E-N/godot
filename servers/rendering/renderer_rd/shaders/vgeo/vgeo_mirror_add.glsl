#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 0) uniform restrict image2D color_image;
layout(set = 0, binding = 1) uniform texture2D added_light;
layout(set = 0, binding = 2) uniform texture2D mirror_weight;
layout(set = 0, binding = 3) uniform texture2D ssr_buffer;
layout(set = 0, binding = 4) uniform texture2D ssr_mip_level_buffer;
layout(set = 0, binding = 5) uniform texture2D ss_exposure_texture;
layout(set = 0, binding = 6) uniform sampler linear_sampler;

layout(push_constant, std430) uniform Params {
	ivec2 size;
	float mirror_level_bias;
	float exposure;
	float ss_exposure;
	uint resolves;
	uint pad[2];
}
params;

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.size))) {
		return;
	}
	vec4 weight = texelFetch(sampler2D(mirror_weight, linear_sampler), pixel, 0);
	if (weight.a == 0.0) {
		return;
	}
	vec2 screen_uv = (vec2(pixel) + 0.5) / vec2(params.size);
	float level = params.resolves != 0u ? textureLod(sampler2D(ssr_mip_level_buffer, linear_sampler), screen_uv, 0.0).x * 14.0 : 0.0;
	vec4 light = textureLod(sampler2D(ssr_buffer, linear_sampler), screen_uv, level + params.mirror_level_bias);
	if (light == vec4(0.0)) {
		return;
	}
	if (params.resolves != 0u) {
		light.rgb *= max(texelFetch(sampler2D(ss_exposure_texture, linear_sampler), ivec2(0), 0).r, 1e-6) / (max(1.0 - dot(light.rgb, vec3(0.2126, 0.7152, 0.0722)), 1e-4) * params.ss_exposure);
	}
	light *= weight.a;
	if (light == vec4(0.0)) {
		return;
	}
	vec3 hidden = texelFetch(sampler2D(added_light, linear_sampler), pixel, 0).rgb * light.a - light.rgb * weight.rgb * weight.rgb * params.exposure;
	vec4 color = imageLoad(color_image, pixel);
	imageStore(color_image, pixel, vec4(max(color.rgb - hidden, vec3(0.0)), color.a));
}
