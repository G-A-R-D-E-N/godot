#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform texture2D depth_tex;
layout(set = 0, binding = 1) uniform texture2D normal_roughness_tex;
layout(set = 0, binding = 2) uniform texture2D color_tex;
layout(set = 0, binding = 3) uniform texture2D reactive_tex;
layout(set = 0, binding = 4) uniform sampler nearest_sampler;
layout(rgba8, set = 0, binding = 5) uniform restrict writeonly image2D out_diffuse_albedo;
layout(rgba8, set = 0, binding = 6) uniform restrict writeonly image2D out_specular_f0_rough;

layout(set = 0, binding = 7, std140) uniform PtDemodPackParams {
	vec2 inv_size;
	uint width;
	uint height;
	uint has_reactive;
	uint has_material_gbuffer;
	uint pad1;
	uint pad2;
}
params;

layout(set = 0, binding = 8) uniform texture2D gbuf_albedo_metallic_tex;
layout(set = 0, binding = 9) uniform texture2D gbuf_specular_f0_tex;

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}
	ivec2 px = ivec2(gid);
	vec2 uv = (vec2(gid) + 0.5) * params.inv_size;

	float reactive = 0.0;
	if (params.has_reactive != 0u) {
		float raw_r = textureLod(sampler2D(reactive_tex, nearest_sampler), uv, 0.0).r;
		if (!isnan(raw_r) && !isinf(raw_r)) {
			reactive = clamp(raw_r, 0.0, 1.0);
		}
	}

	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), uv, 0.0).r;
	if (depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		imageStore(out_diffuse_albedo, px, vec4(0.5, 0.5, 0.5, reactive));
		imageStore(out_specular_f0_rough, px, vec4(0.04, 0.04, 0.04, 1.0));
		return;
	}

	vec4 nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), uv, 0.0);
	float roughness = nr.a;
	if (roughness > 0.5) {
		roughness = 1.0 - roughness;
	}
	roughness = clamp(roughness / (127.0 / 255.0), 0.0, 1.0);

	vec3 albedo;
	vec3 f0;
	if (params.has_material_gbuffer != 0u) {
		vec4 am = textureLod(sampler2D(gbuf_albedo_metallic_tex, nearest_sampler), uv, 0.0);
		vec4 sf = textureLod(sampler2D(gbuf_specular_f0_tex, nearest_sampler), uv, 0.0);
		float metallic = clamp(am.a, 0.0, 1.0);
		albedo = clamp(am.rgb * (1.0 - metallic), vec3(0.0), vec3(1.0));
		f0 = clamp(sf.rgb, vec3(0.0), vec3(1.0));
	} else {
		vec3 color = textureLod(sampler2D(color_tex, nearest_sampler), uv, 0.0).rgb;
		if (any(isnan(color)) || any(isinf(color))) {
			color = vec3(0.5);
		}
		color = max(color, vec3(0.0));
		float peak = max(color.r, max(color.g, color.b));
		albedo = clamp(color / (1.0 + peak), vec3(0.03), vec3(1.0));
		f0 = mix(vec3(0.04), clamp(albedo, vec3(0.04), vec3(1.0)), clamp((1.0 - roughness) * 0.25, 0.0, 0.25));
	}

	imageStore(out_diffuse_albedo, px, vec4(albedo, reactive));
	imageStore(out_specular_f0_rough, px, vec4(f0, roughness));
}
