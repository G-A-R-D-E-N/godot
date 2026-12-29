// Functions related to lighting

#extension GL_EXT_control_flow_attributes : require

#include "area_lights_inc.glsl"

#ifndef LIGHT_FRAG_COORD
#define LIGHT_FRAG_COORD gl_FragCoord
#endif

// This annotation macro must be placed before any loops that rely on specialization constants as their upper bound.
// Drivers may choose to unroll these loops based on the possible range of the value that can be deduced from the
// spec constant, which can lead to their code generation taking a much longer time than desired.
#ifdef UBERSHADER
// Prefer to not unroll loops on the ubershader to reduce code size as much as possible.
#define SPEC_CONSTANT_LOOP_ANNOTATION [[dont_unroll]]
#else
// Don't make an explicit hint on specialized shaders.
#define SPEC_CONSTANT_LOOP_ANNOTATION
#endif

#if !defined(USING_MOBILE_RENDERER) && !defined(LIGHT_CODE_USED) && !defined(LIGHT_TRANSMITTANCE_USED) && !defined(LIGHT_BACKLIGHT_USED) && !defined(LIGHT_RIM_USED) && !defined(LIGHT_CLEARCOAT_USED) && !defined(LIGHT_ANISOTROPY_USED) && !defined(DIFFUSE_LAMBERT_WRAP) && !defined(DIFFUSE_TOON) && !defined(SPECULAR_TOON) && !defined(USE_SHADOW_TO_OPACITY) && !defined(USE_VERTEX_LIGHTING) && !defined(DEBUG_DRAW_PSSM_SPLITS)
#define LIGHT_ENDS_AT_HORIZON

bool light_skips_surface(hvec3 N, hvec3 L, half A) {
	return bool(implementation_data.shading_flags & SHADING_FLAGS_SKIP_UNLIT_SURFACES) && A + dot(N, L) <= half(0.0);
}
#endif

half D_GGX(half NoH, half roughness, hvec3 n, hvec3 h) {
	half a = NoH * roughness;
#ifdef EXPLICIT_FP16
	hvec3 NxH = cross(n, h);
	half k = roughness / (dot(NxH, NxH) + a * a);
#else
	float k = roughness / (1.0 - NoH * NoH + a * a);
#endif
	half d = k * k * half(1.0 / M_PI);
	return saturateHalf(d);
}

#ifdef LIGHT_TRANSMITTANCE_USED
#ifdef SSS_MODE_SKIN
hvec3 SSS_skin(half NdotL, half transmittance_depth, half transmittance_z, half transmittance_boost, hvec4 transmittance_color, hvec3 light_color) {
	half scale = half(8.25) / transmittance_depth;
	half d = scale * abs(transmittance_z);
	float dd = float(-d * d);
	hvec3 profile = hvec3(vec3(0.233, 0.455, 0.649) * exp2(dd * (1.4426950408889634 / 0.0064)) +
			vec3(0.1, 0.336, 0.344) * exp2(dd * (1.4426950408889634 / 0.0484)) +
			vec3(0.118, 0.198, 0.0) * exp2(dd * (1.4426950408889634 / 0.187)) +
			vec3(0.113, 0.007, 0.007) * exp2(dd * (1.4426950408889634 / 0.567)) +
			vec3(0.358, 0.004, 0.0) * exp2(dd * (1.4426950408889634 / 1.99)) +
			vec3(0.078, 0.0, 0.0) * exp2(dd * (1.4426950408889634 / 7.41)));

	return profile * transmittance_color.a * light_color * clamp(transmittance_boost - NdotL, half(0.0), half(1.0)) * half(1.0 / M_PI);
}
#else
hvec3 SSS(half NdotL, half transmittance_depth, half transmittance_z, half transmittance_boost, hvec4 transmittance_color, hvec3 light_color) {
	half scale = half(8.25) / transmittance_depth;
	half d = scale * abs(transmittance_z);
	half dd = -d * d;
	return exp2(dd * half(1.44269504)) * transmittance_color.rgb * transmittance_color.a * light_color * clamp(transmittance_boost - NdotL, half(0.0), half(1.0)) * half(1.0 / M_PI);
}
#endif
#endif

// From Earl Hammon, Jr. "PBR Diffuse Lighting for GGX+Smith Microsurfaces" https://www.gdcvault.com/play/1024478/PBR-Diffuse-Lighting-for-GGX
half V_GGX(half NdotL, half NdotV, half alpha) {
	half v = half(0.5) / mix(half(2.0) * NdotL * NdotV, NdotL + NdotV, alpha);
	return saturateHalf(v);
}

half D_GGX_anisotropic(half cos_theta_m, half alpha_x, half alpha_y, half cos_phi, half sin_phi) {
	half alpha2 = alpha_x * alpha_y;
	vec3 v = vec3(alpha_y * cos_phi, alpha_x * sin_phi, alpha2 * cos_theta_m);
	float v2 = dot(v, v);
	half w2 = half(float(alpha2) / v2);
	return alpha2 * w2 * w2 * half(1.0 / M_PI);
}

half V_GGX_anisotropic(half alpha_x, half alpha_y, half TdotV, half TdotL, half BdotV, half BdotL, half NdotV, half NdotL) {
	half Lambda_V = NdotL * length(hvec3(alpha_x * TdotV, alpha_y * BdotV, NdotV));
	half Lambda_L = NdotV * length(hvec3(alpha_x * TdotL, alpha_y * BdotL, NdotL));
	half v = half(0.5) / (Lambda_V + Lambda_L);
	return saturateHalf(v);
}

half SchlickFresnel(half u) {
	half m = half(1.0) - u;
	half m2 = m * m;
	return m2 * m2 * m; // pow(m,5)
}

hvec3 F0(half metallic, half specular, hvec3 albedo) {
	half dielectric = half(0.16) * specular * specular;
	// use albedo * metallic as colored specular reflectance at 0 angle for metallic materials;
	// see https://google.github.io/filament/Filament.md.html
	return mix(hvec3(dielectric), albedo, hvec3(metallic));
}

half V_Kelemen(half LdotH) {
	// Kelemen 2001, "A Microfacet Based Coupled Specular-Matte BRDF Model with Importance Sampling"
	return saturateHalf(half(0.25) / (LdotH * LdotH + half(1e-4)));
}

hvec3 f0_Clear_Coat_To_Surface(hvec3 f0) {
	// Approximation of iorTof0(f0ToIor(f0), 1.5)
	// This assumes that the clear coat layer has an IOR of 1.5
	// see https://github.com/google/filament/blob/837b2715a05f4656d4f524bce50d1b23ff8f84c9/shaders/src/surface_material.fs#L54-L62
	return clamp(f0 * (f0 * (half(0.941892) - half(0.263008) * f0) + half(0.346479)) - half(0.0285998), half(0.0), half(1.0));
}

void light_compute(hvec3 N, hvec3 L, hvec3 V, half A, hvec3 light_color, bool is_directional, half attenuation, hvec3 f0, half roughness, half metallic, half specular_amount, hvec3 albedo, inout half alpha, vec2 screen_uv, hvec3 energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
		hvec3 backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
		hvec4 transmittance_color,
		half transmittance_depth,
		half transmittance_boost,
		half transmittance_z,
#endif
#ifdef LIGHT_RIM_USED
		half rim, half rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
		half clearcoat, half clearcoat_roughness, hvec3 vertex_normal,
#endif
#ifdef LIGHT_ANISOTROPY_USED
		hvec3 B, hvec3 T, half anisotropy,
#endif
		inout hvec3 diffuse_light, inout hvec3 specular_light) {
#if defined(LIGHT_CODE_USED)
	// Light is written by the user shader.
	mat4 inv_view_matrix = transpose(mat4(scene_data_block.data.inv_view_matrix[0],
			scene_data_block.data.inv_view_matrix[1],
			scene_data_block.data.inv_view_matrix[2],
			vec4(0.0, 0.0, 0.0, 1.0)));
	mat4 read_view_matrix = transpose(mat4(scene_data_block.data.view_matrix[0],
			scene_data_block.data.view_matrix[1],
			scene_data_block.data.view_matrix[2],
			vec4(0.0, 0.0, 0.0, 1.0)));

#ifdef USING_MOBILE_RENDERER
	uint instance_index = draw_call.instance_index;
#else
	uint instance_index = instance_index_interp;
#endif

	mat4 read_model_matrix = transpose(mat4(instances.data[instance_index].transform[0],
			instances.data[instance_index].transform[1],
			instances.data[instance_index].transform[2],
			vec4(0.0, 0.0, 0.0, 1.0)));

#undef projection_matrix
#define projection_matrix scene_data_block.data.projection_matrix
#undef inv_projection_matrix
#define inv_projection_matrix scene_data_block.data.inv_projection_matrix

	vec2 read_viewport_size = scene_data_block.data.viewport_size;

#ifdef LIGHT_BACKLIGHT_USED
	vec3 backlight_highp = vec3(backlight);
#endif
	float roughness_highp = float(roughness);
	float metallic_highp = float(metallic);
	vec3 albedo_highp = vec3(albedo);
	float alpha_highp = float(alpha);
	vec3 normal_highp = vec3(N);
	vec3 light_highp = vec3(L);
	vec3 view_highp = vec3(V);
	float specular_amount_highp = float(specular_amount);
	vec3 light_color_highp = vec3(light_color);
	float attenuation_highp = float(attenuation);
	vec3 diffuse_light_highp = vec3(diffuse_light);
	vec3 specular_light_highp = vec3(specular_light);
	bool is_area = false;
	vec3 area_diffuse = vec3(1.0);
	vec3 area_specular = vec3(1.0);
	vec3 area_diffuse_tex_color = vec3(1.0);
	vec3 area_specular_tex_color = vec3(1.0);

#CODE : LIGHT

	alpha = half(alpha_highp);
	diffuse_light = hvec3(diffuse_light_highp);
	specular_light = hvec3(specular_light_highp);
#else // !LIGHT_CODE_USED
	half NdotL = min(A + dot(N, L), half(1.0));
	half cNdotV = max(dot(N, V), half(1e-4));

#ifdef LIGHT_TRANSMITTANCE_USED
	{
#ifdef SSS_MODE_SKIN
		diffuse_light += SSS_skin(NdotL, transmittance_depth, transmittance_z, transmittance_boost, transmittance_color, light_color);
#else
		diffuse_light += SSS(NdotL, transmittance_depth, transmittance_z, transmittance_boost, transmittance_color, light_color);
#endif
	}
#endif //LIGHT_TRANSMITTANCE_USED

#if defined(LIGHT_RIM_USED)
	// Epsilon min to prevent pow(0, 0) singularity which results in undefined behavior.
	half rim_light = pow(max(half(1e-4), half(1.0) - cNdotV), max(half(0.0), (half(1.0) - roughness) * half(16.0)));
	diffuse_light += rim_light * rim * mix(hvec3(1.0), albedo, rim_tint) * light_color;
#endif

	half cc_attenuation = half(1.0);

	// We skip checking on attenuation on directional lights to avoid a branch that is not as beneficial for directional lights as the other ones.
	if (is_directional || attenuation > HALF_FLT_MIN) {
		half cNdotL = max(NdotL, half(0.0));
#if defined(DIFFUSE_BURLEY) || defined(SPECULAR_SCHLICK_GGX) || defined(LIGHT_CLEARCOAT_USED)
		hvec3 H = normalize(V + L);
		half cLdotH = clamp(A + dot(L, H), half(0.0), half(1.0));
#endif

#if defined(LIGHT_CLEARCOAT_USED)
		// Clearcoat ignores normal_map, use vertex normal instead
		half ccNdotL = clamp(A + dot(vertex_normal, L), half(0.0), half(1.0));
		half ccNdotH = clamp(A + dot(vertex_normal, H), half(0.0), half(1.0));
		half cLdotH5 = SchlickFresnel(cLdotH);

		half Dr = D_GGX(ccNdotH, half(mix(half(0.001), half(0.1), clearcoat_roughness)), vertex_normal, H);
		half Gr = V_Kelemen(cLdotH);
		half Fr = mix(half(0.04), half(1.0), cLdotH5) * clearcoat;
		cc_attenuation = half(1.0) - Fr;
		half clearcoat_specular_brdf_NL = Dr * Gr * Fr * ccNdotL;
		specular_light += clearcoat_specular_brdf_NL * light_color * attenuation * specular_amount;
#endif // LIGHT_CLEARCOAT_USED

		if (metallic < half(1.0)) {
			half diffuse_brdf_NL; // BRDF times N.L for calculating diffuse radiance

#if defined(DIFFUSE_LAMBERT_WRAP)
			// Energy conserving lambert wrap shader.
			// https://web.archive.org/web/20210228210901/http://blog.stevemcauley.com/2011/12/03/energy-conserving-wrapped-diffuse/
			half op_roughness = half(1.0) + roughness;
			diffuse_brdf_NL = max(half(0.0), (NdotL + roughness) / (op_roughness * op_roughness)) * half(1.0 / M_PI);
#elif defined(DIFFUSE_TOON)

			diffuse_brdf_NL = smoothstep(-roughness, max(roughness, half(0.01)), NdotL) * half(1.0 / M_PI);

#elif defined(DIFFUSE_BURLEY)
			{
				half FD90_minus_1 = half(2.0) * cLdotH * cLdotH * roughness - half(0.5);
#ifdef LIGHT_BURLEY_CHOICE
				FD90_minus_1 = LIGHT_BURLEY_CHOICE ? FD90_minus_1 : half(0.0);
#endif
				half FdV = half(1.0) + FD90_minus_1 * SchlickFresnel(cNdotV);
				half FdL = half(1.0) + FD90_minus_1 * SchlickFresnel(cNdotL);
				diffuse_brdf_NL = half(1.0 / M_PI) * FdV * FdL * cNdotL;
			}
#else
			// lambert
			diffuse_brdf_NL = cNdotL * half(1.0 / M_PI);
#endif

			diffuse_light += light_color * diffuse_brdf_NL * attenuation * cc_attenuation;

#if defined(LIGHT_BACKLIGHT_USED)
			diffuse_light += light_color * (hvec3(1.0 / M_PI) - diffuse_brdf_NL) * backlight * attenuation;
#endif
		}

		// Clamp roughness to avoid NaNs.
		roughness = clamp(roughness, ROUGHNESS_MIN, half(1.0));
#if defined(SPECULAR_SCHLICK_GGX)
		half cNdotH = clamp(A + dot(N, H), half(0.0), half(1.0));
#endif
		// Apply specular light.
#if defined(SPECULAR_TOON)
		hvec3 R = normalize(-reflect(L, N));
		half RdotV = dot(R, V);
		half mid = half(1.0) - roughness;
		mid *= mid;
		half intensity = smoothstep(mid - roughness * half(0.5), mid + roughness * half(0.5), RdotV) * mid;
		diffuse_light += light_color * intensity * attenuation * specular_amount; // write to diffuse_light, as in toon shading you generally want no reflection

#elif defined(SPECULAR_DISABLED)
		// Do nothing.

#elif defined(SPECULAR_SCHLICK_GGX)
		if (cNdotL > half(0.0)) {
			// shlick+ggx as default
			half alpha_ggx = roughness * roughness;
#if defined(LIGHT_ANISOTROPY_USED)
			half aspect = sqrt(half(1.0) - anisotropy * half(0.9));
			half ax = alpha_ggx / aspect;
			half ay = alpha_ggx * aspect;
			half XdotH = dot(T, H);
			half YdotH = dot(B, H);
			half D = D_GGX_anisotropic(cNdotH, ax, ay, XdotH, YdotH);
			half G = V_GGX_anisotropic(ax, ay, dot(T, V), dot(T, L), dot(B, V), dot(B, L), cNdotV, cNdotL);
#else // LIGHT_ANISOTROPY_USED
			half D = D_GGX(cNdotH, alpha_ggx, N, H);
			half G = V_GGX(cNdotL, cNdotV, alpha_ggx);
#endif // LIGHT_ANISOTROPY_USED
		   // F
#if !defined(LIGHT_CLEARCOAT_USED)
			half cLdotH5 = SchlickFresnel(cLdotH);
#endif
			// Calculate Fresnel using specular occlusion term from Filament:
			// https://google.github.io/filament/Filament.html#lighting/occlusion/specularocclusion
			half f90 = clamp(dot(f0, hvec3(50.0 * 0.33)), metallic, half(1.0));
			hvec3 F = f0 + (f90 - f0) * cLdotH5;
			hvec3 specular_brdf_NL = energy_compensation * cNdotL * D * F * G;
			specular_light += specular_brdf_NL * light_color * attenuation * cc_attenuation * specular_amount;
		}
#endif

#ifdef USE_SHADOW_TO_OPACITY
		alpha = min(alpha, clamp(half(1.0 - attenuation), half(0.0), half(1.0)));
#endif
	}
#endif // LIGHT_CODE_USED
}

vec3 light_safe_normalize(vec3 v, vec3 fallback) {
	float len2 = dot(v, v);
	return len2 > 1e-12 ? v * inversesqrt(len2) : fallback;
}

#ifndef SHADOWS_DISABLED

// Interleaved Gradient Noise
// https://www.iryoku.com/next-generation-post-processing-in-call-of-duty-advanced-warfare
float quick_hash(vec2 pos) {
	const vec3 magic = vec3(0.06711056f, 0.00583715f, 52.9829189f);
	return fract(magic.z * fract(dot(pos, magic.xy)));
}

vec4 directional_shadow_pcf_bounds(vec2 pssm_uv, vec4 split_ends, uint cascade, vec2 light_atlas_size, vec2 texel) {
	vec2 light_min = floor(clamp(pssm_uv, vec2(0.0), vec2(1.0 - 1e-6)) / light_atlas_size) * light_atlas_size;
	vec2 quad_size = split_ends.w > 0.0 ? (light_atlas_size * 0.5) : (split_ends.y > 0.0 ? vec2(light_atlas_size.x, light_atlas_size.y * 0.5) : light_atlas_size);
	vec2 quad_offset = split_ends.w > 0.0 ? vec2(float(cascade & 1u), float(cascade >> 1u)) : (split_ends.y > 0.0 ? vec2(0.0, float(min(cascade, 1u))) : vec2(0.0));
	vec2 quad_min = light_min + quad_offset * quad_size;
	vec2 quad_mid = quad_min + quad_size * 0.5;
	return vec4(min(quad_min + texel, quad_mid), max(quad_min + quad_size - texel, quad_mid));
}

float directional_shadow_blur(float light_blur, float cascade_ratio) {
	return max(light_blur * cascade_ratio, min(light_blur, 1.0));
}

half sample_directional_pcf_shadow(texture2D shadow, vec2 shadow_pixel_size, vec4 coord, vec4 uv_bounds, float taa_frame_count) {
	vec2 pos = clamp(coord.xy, uv_bounds.xy, uv_bounds.zw);
	float depth = coord.z;

	//if only one sample is taken, take it from the center
	if (sc_directional_soft_shadow_samples() == 0) {
		return half(textureProj(sampler2DShadow(shadow, shadow_sampler), vec4(pos, depth, 1.0)));
	}

	mat2 scaled_rotation;
	{
		float r = quick_hash(LIGHT_FRAG_COORD.xy + vec2(taa_frame_count * 5.588238)) * 2.0 * M_PI;
		float sr = sin(r);
		float cr = cos(r);
		scaled_rotation = mat2(vec2(cr, -sr) * shadow_pixel_size, vec2(sr, cr) * shadow_pixel_size);
	}

	float avg = 0.0;
	uint early_exit_i = uint(scene_data_block.data.directional_soft_shadow_kernel[0].z);

	SPEC_CONSTANT_LOOP_ANNOTATION
	for (uint i = 0; i < sc_directional_soft_shadow_samples(); i++) {
		if (i == early_exit_i) {
			if (avg <= 0.0) {
				return half(0.0);
			}
			if (avg >= float(early_exit_i)) {
				return half(1.0);
			}
		}
		vec2 suv = clamp(pos + scaled_rotation * scene_data_block.data.directional_soft_shadow_kernel[i].xy, uv_bounds.xy, uv_bounds.zw);
		avg += textureProj(sampler2DShadow(shadow, shadow_sampler), vec4(suv, depth, 1.0));
	}

	return half(avg * (1.0 / float(sc_directional_soft_shadow_samples())));
}

half sample_directional_pcf_shadow(texture2D shadow, vec2 shadow_pixel_size, vec4 coord, float taa_frame_count) {
	return sample_directional_pcf_shadow(shadow, shadow_pixel_size, coord, vec4(0.0, 0.0, 1.0, 1.0), taa_frame_count);
}

half sample_pcf_shadow(texture2D shadow, vec2 shadow_pixel_size, vec3 coord, vec4 uv_bounds, float taa_frame_count) {
	vec2 pos = clamp(coord.xy, uv_bounds.xy, uv_bounds.zw);
	float depth = coord.z;

	//if only one sample is taken, take it from the center
	if (sc_soft_shadow_samples() == 0) {
		return half(textureProj(sampler2DShadow(shadow, shadow_sampler), vec4(pos, depth, 1.0)));
	}

	mat2 scaled_rotation;
	{
		float r = quick_hash(LIGHT_FRAG_COORD.xy + vec2(taa_frame_count * 5.588238)) * 2.0 * M_PI;
		float sr = sin(r);
		float cr = cos(r);
		scaled_rotation = mat2(vec2(cr, -sr) * shadow_pixel_size, vec2(sr, cr) * shadow_pixel_size);
	}

	float avg = 0.0;
	uint early_exit_i = uint(scene_data_block.data.soft_shadow_kernel[0].z);

	SPEC_CONSTANT_LOOP_ANNOTATION
	for (uint i = 0; i < sc_soft_shadow_samples(); i++) {
		if (i == early_exit_i) {
			if (avg <= 0.0) {
				return half(0.0);
			}
			if (avg >= float(early_exit_i)) {
				return half(1.0);
			}
		}
		vec2 suv = clamp(pos + scaled_rotation * scene_data_block.data.soft_shadow_kernel[i].xy, uv_bounds.xy, uv_bounds.zw);
		avg += textureProj(sampler2DShadow(shadow, shadow_sampler), vec4(suv, depth, 1.0));
	}

	return half(avg * (1.0 / float(sc_soft_shadow_samples())));
}

half sample_omni_pcf_shadow(texture2D shadow, float blur_scale, vec2 coord, vec4 uv_rect, vec2 flip_offset, float depth, float taa_frame_count) {
	bool single_hemisphere = flip_offset == vec2(0.0);
	vec2 half_texel = scene_data_block.data.shadow_atlas_pixel_size * 0.5;
	vec2 tile_mid = uv_rect.xy + uv_rect.zw * 0.5;
	vec2 clamp_min = min(uv_rect.xy + half_texel, tile_mid);
	vec2 clamp_max = max(uv_rect.xy + uv_rect.zw - half_texel, tile_mid);

	//if only one sample is taken, take it from the center
	if (sc_soft_shadow_samples() == 0) {
		vec2 pos = coord * 0.5 + 0.5;
		pos = uv_rect.xy + pos * uv_rect.zw;
		if (single_hemisphere) {
			pos = clamp(pos, clamp_min, clamp_max);
		}
		return half(textureProj(sampler2DShadow(shadow, shadow_sampler), vec4(pos, depth, 1.0)));
	}

	float avg = 0.0;
	vec2 offset_scale = blur_scale * 2.0 * scene_data_block.data.shadow_atlas_pixel_size / uv_rect.zw;
	mat2 scaled_rotation;
	{
		float r = quick_hash(LIGHT_FRAG_COORD.xy + vec2(taa_frame_count * 5.588238)) * 2.0 * M_PI;
		float sr = sin(r);
		float cr = cos(r);
		scaled_rotation = mat2(vec2(cr, -sr) * offset_scale, vec2(sr, cr) * offset_scale);
	}
	uint early_exit_i = uint(scene_data_block.data.soft_shadow_kernel[0].z);

	SPEC_CONSTANT_LOOP_ANNOTATION
	for (uint i = 0; i < sc_soft_shadow_samples(); i++) {
		if (i == early_exit_i) {
			if (avg <= 0.0) {
				return half(0.0);
			}
			if (avg >= float(early_exit_i)) {
				return half(1.0);
			}
		}
		vec2 offset = scaled_rotation * scene_data_block.data.soft_shadow_kernel[i].xy;
		vec2 sample_coord = coord + offset;

		float sample_coord_length_squared = dot(sample_coord, sample_coord);
		bool do_flip = !single_hemisphere && sample_coord_length_squared > 1.0;

		if (do_flip) {
			sample_coord *= (2.0 * inversesqrt(sample_coord_length_squared) - 1.0);
		} else if (single_hemisphere && sample_coord_length_squared > 1.0) {
			sample_coord *= inversesqrt(sample_coord_length_squared);
		}

		sample_coord = sample_coord * 0.5 + 0.5;
		sample_coord = uv_rect.xy + sample_coord * uv_rect.zw;

		if (do_flip) {
			sample_coord += flip_offset;
		} else if (single_hemisphere) {
			sample_coord = clamp(sample_coord, clamp_min, clamp_max);
		}
		avg += textureProj(sampler2DShadow(shadow, shadow_sampler), vec4(sample_coord, depth, 1.0));
	}

	return half(avg * (1.0 / float(sc_soft_shadow_samples())));
}

half sample_directional_soft_shadow(texture2D shadow, vec3 pssm_coord, vec4 uv_bounds, vec2 tex_scale, float taa_frame_count) {
	float blocker_count = 0.0;
	float blocker_average = 0.0;

	mat2 scaled_rotation;
	{
		float r = quick_hash(LIGHT_FRAG_COORD.xy + vec2(taa_frame_count * 5.588238)) * 2.0 * M_PI;
		float sr = sin(r);
		float cr = cos(r);
		scaled_rotation = mat2(vec2(cr, -sr) * tex_scale, vec2(sr, cr) * tex_scale);
	}

	SPEC_CONSTANT_LOOP_ANNOTATION
	for (uint i = 0; i < sc_directional_penumbra_shadow_samples(); i++) {
		vec2 suv = clamp(pssm_coord.xy + scaled_rotation * scene_data_block.data.directional_penumbra_shadow_kernel[i].xy, uv_bounds.xy, uv_bounds.zw);
		float d = textureLod(sampler2D(shadow, SAMPLER_LINEAR_CLAMP), suv, 0.0).r;
		if (d > pssm_coord.z) {
			blocker_average += d;
			blocker_count += 1.0;
		}
	}

	if (blocker_count > 0.0) {
		blocker_average /= blocker_count;
		float penumbra = (-pssm_coord.z + blocker_average) / (1.0 - blocker_average);
		scaled_rotation *= penumbra;

		float s = 0.0;

		SPEC_CONSTANT_LOOP_ANNOTATION
		for (uint i = 0; i < sc_directional_penumbra_shadow_samples(); i++) {
			vec2 suv = clamp(pssm_coord.xy + scaled_rotation * scene_data_block.data.directional_penumbra_shadow_kernel[i].xy, uv_bounds.xy, uv_bounds.zw);
			s += textureProj(sampler2DShadow(shadow, shadow_sampler), vec4(suv, pssm_coord.z, 1.0));
		}

		return half(s * (1.0 / float(sc_directional_penumbra_shadow_samples())));

	} else {
		return half(1.0);
	}
}

vec2 directional_shadow_depth_gradient(mat4 shadow_matrix, vec3 normal, vec3 light_dir) {
	if (!(dot(normal, light_dir) >= 0.05)) {
		return vec2(0.0);
	}
	vec3 row_u = vec3(shadow_matrix[0][0], shadow_matrix[1][0], shadow_matrix[2][0]);
	vec3 row_v = vec3(shadow_matrix[0][1], shadow_matrix[1][1], shadow_matrix[2][1]);
	vec3 row_d = vec3(shadow_matrix[0][2], shadow_matrix[1][2], shadow_matrix[2][2]);
	vec3 along_u = cross(normal, row_v);
	vec3 along_v = cross(normal, row_u);
	float denom_u = dot(row_u, along_u);
	float denom_v = dot(row_v, along_v);
	if (!(abs(denom_u) > 1e-8) || !(abs(denom_v) > 1e-8)) {
		return vec2(0.0);
	}
	float inv_denom = 1.0 / (denom_u * denom_v);
	vec2 grad = vec2(dot(row_d, along_u) * denom_v, dot(row_d, along_v) * denom_u) * inv_denom;
	uvec2 g_bits = floatBitsToUint(grad) & 0x7fffffffu;
	return max(g_bits.x, g_bits.y) >= 0x7f800000u ? vec2(0.0) : grad;
}

vec4 directional_shadow_gather_plane(vec2 uv, vec2 inv_texel, vec2 grad_texel) {
	vec2 f = fract(uv * inv_texel - 0.5);
	vec2 g0 = -f * grad_texel;
	vec2 g1 = g0 + grad_texel;
	return vec4(g0.x + g1.y, g1.x + g1.y, g1.x + g0.y, g0.x + g0.y);
}

half sample_directional_thin_caster_shadow(texture2D shadow, vec3 pssm_coord, vec4 uv_bounds, vec2 depth_gradient, vec2 uv_per_meter, float z_range, float penumbra_scale, vec2 texel, float taa_frame_count) {
	float blocker_count = 0.0;
	float blocker_sum = 0.0;
	uv_per_meter = max(uv_per_meter, vec2(1e-6));
	vec2 inv_texel = 1.0 / texel;
	vec2 grad_texel = depth_gradient * texel;
	for (uint i = 0u; i < 4u; i++) {
		vec2 suv = clamp(pssm_coord.xy + vec2((i & 1u) != 0u ? 1.0 : -1.0, (i & 2u) != 0u ? 1.0 : -1.0) * texel, uv_bounds.xy, uv_bounds.zw);
		vec4 d = textureGather(sampler2D(shadow, SAMPLER_NEAREST_CLAMP), suv, 0);
		vec4 blocker = vec4(greaterThan(d, pssm_coord.z + dot(depth_gradient, suv - pssm_coord.xy) + directional_shadow_gather_plane(suv, inv_texel, grad_texel)));
		blocker_count += dot(blocker, vec4(1.0));
		blocker_sum += dot(blocker, d);
	}

	float penumbra_per_depth = max(z_range * penumbra_scale, 1e-6);
	if (blocker_count >= 16.0) {
		vec2 umbra_penumbra = clamp(uv_per_meter * (penumbra_per_depth * (blocker_sum * (1.0 / 16.0) - pssm_coord.z)), min(texel * 0.75, vec2(0.125)), vec2(0.125));
		if (umbra_penumbra.x <= texel.x && umbra_penumbra.y <= texel.y) {
			return half(0.0);
		}
	}

	vec2 max_penumbra = uv_per_meter * (penumbra_per_depth * max(1.0 - pssm_coord.z, 0.0));
	if (blocker_count == 0.0 && max_penumbra.x <= texel.x * 0.5 && max_penumbra.y <= texel.y * 0.5) {
		return half(1.0);
	}

	float r = quick_hash(LIGHT_FRAG_COORD.xy + vec2(taa_frame_count * 5.588238)) * 2.0 * M_PI;
	float cr = cos(r), sr = sin(r);
	mat2 disk_rotation = mat2(vec2(cr, -sr), vec2(sr, cr));
	if (blocker_count == 0.0) {
		vec2 search = max(max_penumbra, texel * 3.0);
		mat2 search_rot = mat2(disk_rotation[0] * search, disk_rotation[1] * search);
		vec2 inv_uv_per_meter = 1.0 / uv_per_meter;
		float inv_penumbra_per_depth = 1.0 / penumbra_per_depth, texel_meters = texel.x * inv_uv_per_meter.x;
		SPEC_CONSTANT_LOOP_ANNOTATION
		for (uint i = 0; i < sc_directional_penumbra_shadow_samples(); i++) {
			vec2 kernel = scene_data_block.data.directional_penumbra_shadow_kernel[i].xy;
			vec2 suv = clamp(pssm_coord.xy + (search_rot * kernel) * dot(kernel, kernel), uv_bounds.xy, uv_bounds.zw);
			vec2 offset = suv - pssm_coord.xy;
			float reach = max(length(offset * inv_uv_per_meter) - texel_meters, 0.0) * inv_penumbra_per_depth;
			vec4 d = textureGather(sampler2D(shadow, SAMPLER_NEAREST_CLAMP), suv, 0);
			vec4 blocker = vec4(greaterThan(d, pssm_coord.z + dot(depth_gradient, offset) + reach + directional_shadow_gather_plane(suv, inv_texel, grad_texel)));
			blocker_count += dot(blocker, vec4(1.0));
			blocker_sum += dot(blocker, d);
		}
		if (blocker_count == 0.0) {
			return half(1.0);
		}
	}

	vec2 penumbra = clamp(uv_per_meter * (penumbra_per_depth * (blocker_sum / blocker_count - pssm_coord.z)), min(texel * 0.75, vec2(0.125)), vec2(0.125));
	mat2 pcf_rot = mat2(disk_rotation[0] * penumbra, disk_rotation[1] * penumbra);
	float s = 0.0;
	SPEC_CONSTANT_LOOP_ANNOTATION
	for (uint i = 0; i < sc_directional_penumbra_shadow_samples(); i++) {
		vec2 suv = clamp(pssm_coord.xy + pcf_rot * scene_data_block.data.directional_penumbra_shadow_kernel[i].xy, uv_bounds.xy, uv_bounds.zw);
		s += textureProj(sampler2DShadow(shadow, shadow_sampler), vec4(suv, clamp(pssm_coord.z + dot(depth_gradient, suv - pssm_coord.xy), 0.0, 1.0), 1.0));
	}
	return half(s * (1.0 / float(sc_directional_penumbra_shadow_samples())));
}

#endif // SHADOWS_DISABLED

#if !defined(SHADOWS_DISABLED) && !defined(USING_MOBILE_RENDERER)
half light_contact_shadow(uint p_sscs_index, vec2 p_screen_uv) {
#ifdef USE_MULTIVIEW
	float sscs_layer = float(p_sscs_index * 2u + uint(ViewIndex));
#else
	float sscs_layer = float(p_sscs_index);
#endif
	return half(textureLod(sampler2DArray(sscs_buffer, SAMPLER_LINEAR_CLAMP), vec3(p_screen_uv, sscs_layer), 0.0).r);
}
#endif

#ifndef USING_MOBILE_RENDERER
int direct_own = -1;
uvec4 direct_own_pack = uvec4(0u);
bool direct_has_rest = false;
bool direct_ratio_loaded = false;
vec3 direct_ratio = vec3(1.0);

uint direct_slot_pair(uint p_slot) {
	return bitfieldInsert(p_slot, p_slot, 16, 16);
}

uint direct_match_flags(uvec4 p_pack, uint p_pair) {
	uvec4 diff = p_pack ^ uvec4(p_pair);
	uvec4 zero = ~(((diff & uvec4(0x7FFF7FFFu)) + uvec4(0x7FFF7FFFu)) | diff) & uvec4(0x80008000u);
	uint spread = (zero.x >> 15) | (zero.y >> 14) | (zero.z >> 13) | (zero.w >> 12);
	return (spread | (spread >> 12)) & 0xFFu;
}

void direct_own_load(ivec2 p_pixel) {
	if (direct_own >= 0) {
		return;
	}
	direct_own = min(textureSize(sampler2DArray(direct_shadow_slots, SAMPLER_NEAREST_CLAMP), 0).z - 1, 7);
	uvec4 packed_slots = uvec4(0u);
	for (int i = 0; i < 7; i++) {
		if (i < direct_own) {
			packed_slots[i & 3] |= (uint(round(texelFetch(sampler2DArray(direct_shadow_slots, SAMPLER_NEAREST_CLAMP), ivec3(p_pixel, i), 0).r * 65535.0)) & 0xFFFFu) << uint((i >> 2) * 16);
		}
	}
	direct_own_pack = packed_slots;
	direct_has_rest = direct_own > 0 && texelFetch(sampler2DArray(direct_shadow_slots, SAMPLER_NEAREST_CLAMP), ivec3(p_pixel, direct_own), 0).r > 0.0;
}

bool direct_shadow_factor(uint p_flags, vec3 p_color, bool p_use_rest, inout half r_shadow) {
	ivec2 pixel = ivec2(LIGHT_FRAG_COORD.xy);
	if (sc_use_direct_resampled()) {
		if (direct_tail_layer == -2) {
			r_shadow = half(1.0);
			return true;
		}
		int matched = direct_head_layer >= 0 ? direct_head_layer : direct_tail_layer;
		if (matched >= 0) {
			half strength = half(float((p_flags >> 17) & 0xFFu) / 255.0);
			r_shadow = mix(half(1.0), half(texelFetch(sampler2DArray(direct_shadow_factors, SAMPLER_NEAREST_CLAMP), ivec3(pixel, matched), 0).r), strength);
			return true;
		}
	}
	direct_own_load(pixel);
	uint slot = (p_flags >> 1) & 0xFFFFu;
	half strength = half(float((p_flags >> 17) & 0xFFu) / 255.0);
	uint own_match = direct_match_flags(direct_own_pack, direct_slot_pair(slot));
	if (own_match != 0u) {
		r_shadow = mix(half(1.0), half(texelFetch(sampler2DArray(direct_shadow_factors, SAMPLER_NEAREST_CLAMP), ivec3(pixel, findLSB(own_match)), 0).r), strength);
		return true;
	}
	if (p_use_rest && direct_has_rest) {
		if (!direct_ratio_loaded) {
			for (int c = 0; c < 3; c++) {
				direct_ratio[c] = texelFetch(sampler2DArray(direct_shadow_factors, SAMPLER_NEAREST_CLAMP), ivec3(pixel, direct_own + c), 0).r;
			}
			direct_ratio_loaded = true;
		}
		r_shadow = mix(half(1.0), half(dot(direct_ratio, p_color) / max(p_color.r + p_color.g + p_color.b, 1e-6)), strength);
		return true;
	}
	return false;
}
#endif

half get_omni_attenuation(float distance, float inv_range, float decay) {
	float nd = distance * inv_range;
	if (nd >= 1.0) {
		return half(0.0);
	}
	nd *= nd;
	nd *= nd; // nd^4
	nd = 1.0 - nd;
	nd *= nd; // nd^2
	return half(nd * pow(max(distance, 0.0001), -decay));
}

void light_process_omni(uint idx, vec3 vertex, hvec3 eye_vec, hvec3 normal, vec3 vertex_ddx, vec3 vertex_ddy, hvec3 f0, half roughness, half metallic, float taa_frame_count, hvec3 albedo, inout half alpha, vec2 screen_uv, hvec3 energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
		hvec3 backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
		hvec4 transmittance_color,
		half transmittance_depth,
		half transmittance_boost,
#endif
#ifdef LIGHT_RIM_USED
		half rim, half rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
		half clearcoat, half clearcoat_roughness, hvec3 vertex_normal,
#endif
#ifdef LIGHT_ANISOTROPY_USED
		hvec3 binormal, hvec3 tangent, half anisotropy,
#endif
		inout hvec3 diffuse_light, inout hvec3 specular_light) {

	// Omni light attenuation.
	vec3 light_rel_vec = omni_lights.data[idx].position - vertex;
	float light_len_sq = dot(light_rel_vec, light_rel_vec);
	float inv_radius = omni_lights.data[idx].inv_radius;
#ifndef LIGHT_CODE_USED
	if (light_len_sq * (inv_radius * inv_radius) >= 1.0) {
		return;
	}
#endif
	float inv_light_len = light_len_sq > 1e-12 ? inversesqrt(light_len_sq) : 0.0;
	float light_length = light_len_sq > 1e-12 ? (light_len_sq * inv_light_len) : sqrt(light_len_sq);
	half omni_attenuation = get_omni_attenuation(light_length, inv_radius, omni_lights.data[idx].attenuation);
#ifndef LIGHT_CODE_USED
	if (omni_attenuation <= HALF_FLT_MIN) {
		return;
	}
#endif

	// Compute size.
	half size = half(0.0);
	if (sc_use_light_soft_shadows() && omni_lights.data[idx].size > 0.0) {
		half t = half(omni_lights.data[idx].size * (light_length > 0.001 ? inv_light_len : 1000.0));
		size = inversesqrt(half(1.0) + t * t);
		size = max(half(1.0) - size, half(0.0));
	}

#ifdef LIGHT_ENDS_AT_HORIZON
	if (light_len_sq > 1e-12 && light_skips_surface(normal, hvec3(light_rel_vec * inv_light_len), size)) {
		return;
	}
#endif

	half shadow = half(1.0);
	bool direct_shadowed = false;
#ifndef SHADOWS_DISABLED
#ifndef USING_MOBILE_RENDERER
	if (sc_use_direct_shadow() && omni_attenuation > HALF_FLT_MIN && (omni_lights.data[idx].flags & 1u) != 0u) {
		direct_shadowed = direct_shadow_factor(omni_lights.data[idx].flags, omni_lights.data[idx].color, omni_lights.data[idx].shadow_opacity <= 0.001 && dot(vec3(normal), light_rel_vec) > 0.0, shadow);
	}
#endif
	// Omni light shadow.
	if (!direct_shadowed && omni_attenuation > HALF_FLT_MIN && omni_lights.data[idx].shadow_opacity > 0.001) {
		// there is a shadowmap
		vec2 texel_size = scene_data_block.data.shadow_atlas_pixel_size;
		vec4 base_uv_rect = omni_lights.data[idx].atlas_rect;
		base_uv_rect.xy += texel_size;
		base_uv_rect.zw -= texel_size * 2.0;

		// Omni lights use direction.xy to store to store the offset between the two paraboloid regions
		vec2 flip_offset = omni_lights.data[idx].direction.xy;

		vec3 local_vert = (omni_lights.data[idx].shadow_matrix * vec4(vertex, 1.0)).xyz;

		float shadow_len_sq = dot(local_vert, local_vert);
		float shadow_inv_len = shadow_len_sq > 1e-12 ? inversesqrt(shadow_len_sq) : 0.0;
		float shadow_len = shadow_len_sq > 1e-12 ? (shadow_len_sq * shadow_inv_len) : sqrt(shadow_len_sq);
		vec3 shadow_dir = shadow_len_sq > 1e-12 ? (local_vert * shadow_inv_len) : vec3(0.0, 0.0, 1.0);

		vec3 local_normal = light_safe_normalize(mat3(omni_lights.data[idx].shadow_matrix) * vec3(normal), shadow_dir);
		vec3 normal_bias = local_normal * omni_lights.data[idx].shadow_normal_bias * (1.0 - abs(dot(local_normal, shadow_dir)));

		if (sc_use_light_soft_shadows() && omni_lights.data[idx].soft_shadow_size > 0.0) {
			//soft shadow

			//find blocker

			float blocker_count = 0.0;
			float blocker_average = 0.0;

			mat2 disk_rotation;
			{
				float r = quick_hash(LIGHT_FRAG_COORD.xy + vec2(taa_frame_count * 5.588238)) * 2.0 * M_PI;
				float sr = sin(r);
				float cr = cos(r);
				disk_rotation = mat2(vec2(cr, -sr), vec2(sr, cr));
			}

			vec3 basis_normal = shadow_dir;
			vec3 v0 = abs(basis_normal.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
			vec3 tangent = normalize(cross(v0, basis_normal));
			vec3 bitangent = cross(tangent, basis_normal);
			float z_norm = 1.0 - shadow_len * omni_lights.data[idx].inv_radius;

			tangent *= omni_lights.data[idx].soft_shadow_size * omni_lights.data[idx].soft_shadow_scale;
			bitangent *= omni_lights.data[idx].soft_shadow_size * omni_lights.data[idx].soft_shadow_scale;

			SPEC_CONSTANT_LOOP_ANNOTATION
			for (uint i = 0; i < sc_penumbra_shadow_samples(); i++) {
				vec2 disk = disk_rotation * scene_data_block.data.penumbra_shadow_kernel[i].xy;

				vec3 pos = local_vert + tangent * disk.x + bitangent * disk.y;

				pos = light_safe_normalize(pos, shadow_dir);

				vec4 uv_rect = base_uv_rect;

				if (pos.z >= 0.0) {
					uv_rect.xy += flip_offset;
				}

				pos.z = 1.0 + abs(pos.z);
				pos.xy *= (1.0 / pos.z);

				pos.xy = pos.xy * 0.5 + 0.5;
				pos.xy = uv_rect.xy + pos.xy * uv_rect.zw;

				float d = textureLod(sampler2D(shadow_atlas, SAMPLER_LINEAR_CLAMP), pos.xy, 0.0).r;
				if (d > z_norm) {
					blocker_average += d;
					blocker_count += 1.0;
				}
			}

			if (blocker_count > 0.0) {
				//blockers found, do soft shadow
				blocker_average /= blocker_count;
				float penumbra = (-z_norm + blocker_average) / (1.0 - blocker_average);
				tangent *= penumbra;
				bitangent *= penumbra;

				z_norm += omni_lights.data[idx].inv_radius * omni_lights.data[idx].shadow_bias;

				shadow = half(0.0);

				SPEC_CONSTANT_LOOP_ANNOTATION
				for (uint i = 0; i < sc_penumbra_shadow_samples(); i++) {
					vec2 disk = disk_rotation * scene_data_block.data.penumbra_shadow_kernel[i].xy;
					vec3 pos = local_vert + tangent * disk.x + bitangent * disk.y;

					pos = light_safe_normalize(pos, shadow_dir);
					pos = light_safe_normalize(pos + normal_bias, pos);

					vec4 uv_rect = base_uv_rect;

					if (pos.z >= 0.0) {
						uv_rect.xy += flip_offset;
					}

					pos.z = 1.0 + abs(pos.z);
					pos.xy /= pos.z;

					pos.xy = pos.xy * 0.5 + 0.5;
					pos.xy = uv_rect.xy + pos.xy * uv_rect.zw;
					shadow += half(textureProj(sampler2DShadow(shadow_atlas, shadow_sampler), vec4(pos.xy, z_norm, 1.0)));
				}

				shadow *= half(1.0 / float(sc_penumbra_shadow_samples()));
				shadow = mix(half(1.0), shadow, half(omni_lights.data[idx].shadow_opacity));

			} else {
				//no blockers found, so no shadow
				shadow = half(1.0);
			}
		} else {
			vec4 uv_rect = base_uv_rect;

			vec3 shadow_sample = light_safe_normalize(shadow_dir + normal_bias, shadow_dir);
			if (shadow_sample.z >= 0.0) {
				uv_rect.xy += flip_offset;
				flip_offset *= -1.0;
			}

			shadow_sample.z = 1.0 + abs(shadow_sample.z);
			float inv_sz = 1.0 / shadow_sample.z;
			vec2 pos = shadow_sample.xy * inv_sz;
			float depth = shadow_len - omni_lights.data[idx].shadow_bias;
			depth *= omni_lights.data[idx].inv_radius;
			depth = 1.0 - depth;
			shadow = mix(half(1.0), sample_omni_pcf_shadow(shadow_atlas, omni_lights.data[idx].soft_shadow_scale * inv_sz, pos, uv_rect, flip_offset, depth, taa_frame_count), half(omni_lights.data[idx].shadow_opacity));
		}
	}
#ifndef USING_MOBILE_RENDERER
	if (!direct_shadowed && omni_attenuation > HALF_FLT_MIN && bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_SSCS) && omni_lights.data[idx].sscs_index != 0xFFFFFFFFu) {
		shadow = min(shadow, light_contact_shadow(omni_lights.data[idx].sscs_index, screen_uv));
	}
#endif
#endif

	vec3 color = omni_lights.data[idx].color;
#ifndef USING_MOBILE_RENDERER
	if (sc_use_direct_resampled() && direct_tail_layer != -1) {
		color = direct_tail_color;
	}
#endif

#ifdef LIGHT_TRANSMITTANCE_USED
	half transmittance_z = transmittance_depth; //no transmittance by default
	transmittance_color.a *= omni_attenuation;
#ifndef SHADOWS_DISABLED
	if (omni_lights.data[idx].shadow_opacity > 0.001) {
		// Redo shadowmapping, but shrink the model a bit to avoid artifacts.
		vec2 texel_size = scene_data_block.data.shadow_atlas_pixel_size;
		vec4 uv_rect = omni_lights.data[idx].atlas_rect;
		uv_rect.xy += texel_size;
		uv_rect.zw -= texel_size * 2.0;

		// Omni lights use direction.xy to store to store the offset between the two paraboloid regions
		vec2 flip_offset = omni_lights.data[idx].direction.xy;

		vec3 local_vert = (omni_lights.data[idx].shadow_matrix * vec4(vertex - normal * omni_lights.data[idx].transmittance_bias, 1.0)).xyz;

		float shadow_len = length(local_vert); //need to remember shadow len from here
		vec3 shadow_sample = shadow_len > 1e-6 ? (local_vert / shadow_len) : vec3(0.0, 0.0, 1.0);

		if (shadow_sample.z >= 0.0) {
			uv_rect.xy += flip_offset;
			flip_offset *= -1.0;
		}

		shadow_sample.z = 1.0 + abs(shadow_sample.z);
		vec2 pos = shadow_sample.xy / shadow_sample.z;
		float depth = shadow_len * omni_lights.data[idx].inv_radius;
		depth = 1.0 - depth;

		pos = pos * 0.5 + 0.5;
		pos = uv_rect.xy + pos * uv_rect.zw;
		float shadow_z = textureLod(sampler2D(shadow_atlas, SAMPLER_LINEAR_CLAMP), pos, 0.0).r;
		transmittance_z = half((depth - shadow_z) / omni_lights.data[idx].inv_radius);
	}
#endif // !SHADOWS_DISABLED
#endif // LIGHT_TRANSMITTANCE_USED

	if (sc_use_light_projector() && omni_lights.data[idx].projector_rect != vec4(0.0)) {
		vec3 local_v = (omni_lights.data[idx].shadow_matrix * vec4(vertex, 1.0)).xyz;
		local_v = light_safe_normalize(local_v, vec3(0.0, 0.0, 1.0));

		vec4 atlas_rect = omni_lights.data[idx].projector_rect;

		if (local_v.z >= 0.0) {
			atlas_rect.y += atlas_rect.w;
		}

		local_v.z = 1.0 + abs(local_v.z);

		local_v.xy /= local_v.z;
		local_v.xy = local_v.xy * 0.5 + 0.5;
		vec2 proj_uv = local_v.xy * atlas_rect.zw;

		// Clamp the uv coordinates to prevent bleeding from neighboring decals.
		vec2 texel_size = 1.0 / vec2(textureSize(sampler2D(decal_atlas_srgb, light_projector_sampler), 0));
		proj_uv = clamp(proj_uv, texel_size * 0.5, atlas_rect.zw - texel_size * 0.5);

		if (sc_projector_use_mipmaps()) {
			vec2 proj_uv_ddx;
			vec2 proj_uv_ddy;
			{
				vec3 local_v_ddx = (omni_lights.data[idx].shadow_matrix * vec4(vertex + vertex_ddx, 1.0)).xyz;
				local_v_ddx = light_safe_normalize(local_v_ddx, vec3(0.0, 0.0, 1.0));

				if (local_v_ddx.z >= 0.0) {
					local_v_ddx.z += 1.0;
				} else {
					local_v_ddx.z = 1.0 - local_v_ddx.z;
				}

				local_v_ddx.xy /= local_v_ddx.z;
				local_v_ddx.xy = local_v_ddx.xy * 0.5 + 0.5;

				proj_uv_ddx = local_v_ddx.xy * atlas_rect.zw - proj_uv;

				vec3 local_v_ddy = (omni_lights.data[idx].shadow_matrix * vec4(vertex + vertex_ddy, 1.0)).xyz;
				local_v_ddy = light_safe_normalize(local_v_ddy, vec3(0.0, 0.0, 1.0));

				if (local_v_ddy.z >= 0.0) {
					local_v_ddy.z += 1.0;
				} else {
					local_v_ddy.z = 1.0 - local_v_ddy.z;
				}

				local_v_ddy.xy /= local_v_ddy.z;
				local_v_ddy.xy = local_v_ddy.xy * 0.5 + 0.5;

				proj_uv_ddy = local_v_ddy.xy * atlas_rect.zw - proj_uv;
			}

			vec4 proj = textureGrad(sampler2D(decal_atlas_srgb, light_projector_sampler), proj_uv + atlas_rect.xy, proj_uv_ddx, proj_uv_ddy);
			color *= proj.rgb * proj.a;
		} else {
			vec4 proj = textureLod(sampler2D(decal_atlas_srgb, light_projector_sampler), proj_uv + atlas_rect.xy, 0.0);
			color *= proj.rgb * proj.a;
		}
	}

	vec3 light_rel_vec_norm = light_len_sq > 1e-12 ? (light_rel_vec * inv_light_len) : vec3(normal);
	light_compute(normal, hvec3(light_rel_vec_norm), eye_vec, size, hvec3(color), false, omni_attenuation * shadow, f0, roughness, metallic, half(omni_lights.data[idx].specular_amount), albedo, alpha, screen_uv, energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
			backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
			transmittance_color,
			transmittance_depth,
			transmittance_boost,
			transmittance_z,
#endif
#ifdef LIGHT_RIM_USED
			rim * omni_attenuation, rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
			clearcoat, clearcoat_roughness, vertex_normal,
#endif
#ifdef LIGHT_ANISOTROPY_USED
			binormal, tangent, anisotropy,
#endif
			diffuse_light,
			specular_light);
}

vec2 normal_to_panorama(vec3 n) {
	n = normalize(n);
	vec2 panorama_coords = vec2(atan(n.x, n.z), acos(-n.y));

	if (panorama_coords.x < 0.0) {
		panorama_coords.x += M_PI * 2.0;
	}

	panorama_coords *= vec2(1.0 / (M_PI * 2.0), 1.0 / M_PI);
	return panorama_coords;
}

void light_process_spot(uint idx, vec3 vertex, hvec3 eye_vec, hvec3 normal, vec3 vertex_ddx, vec3 vertex_ddy, hvec3 f0, half roughness, half metallic, float taa_frame_count, hvec3 albedo, inout half alpha, vec2 screen_uv, hvec3 energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
		hvec3 backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
		hvec4 transmittance_color,
		half transmittance_depth,
		half transmittance_boost,
#endif
#ifdef LIGHT_RIM_USED
		half rim, half rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
		half clearcoat, half clearcoat_roughness, hvec3 vertex_normal,
#endif
#ifdef LIGHT_ANISOTROPY_USED
		hvec3 binormal, hvec3 tangent, half anisotropy,
#endif
		inout hvec3 diffuse_light,
		inout hvec3 specular_light) {

	// Spot light attenuation.
	vec3 light_rel_vec = spot_lights.data[idx].position - vertex;
	float light_len_sq = dot(light_rel_vec, light_rel_vec);
	float inv_radius = spot_lights.data[idx].inv_radius;
#ifndef LIGHT_CODE_USED
	if (light_len_sq * (inv_radius * inv_radius) >= 1.0) {
		return;
	}
#endif
	float inv_light_len = light_len_sq > 1e-12 ? inversesqrt(light_len_sq) : 0.0;
	float light_length = light_len_sq > 1e-12 ? (light_len_sq * inv_light_len) : sqrt(light_len_sq);
	half spot_attenuation = get_omni_attenuation(light_length, inv_radius, spot_lights.data[idx].attenuation);
#ifndef LIGHT_CODE_USED
	if (spot_attenuation <= HALF_FLT_MIN) {
		return;
	}
#endif
	hvec3 light_rel_vec_norm = hvec3(light_len_sq > 1e-12 ? (light_rel_vec * inv_light_len) : -spot_lights.data[idx].direction);
	vec3 spot_dir = spot_lights.data[idx].direction;
	float cone_angle = spot_lights.data[idx].cone_angle;
	float scos = max(dot(-vec3(light_rel_vec_norm), spot_dir), cone_angle);

	// This conversion to a highp float is crucial to prevent light leaking due to precision errors.
	float spot_rim = max(1e-4, (1.0 - scos) / max(1.0 - cone_angle, 1e-5));
	spot_attenuation *= half(1.0 - pow(spot_rim, spot_lights.data[idx].cone_attenuation));
#ifndef LIGHT_CODE_USED
	if (spot_attenuation <= HALF_FLT_MIN) {
		return;
	}
#endif

	// Compute size.
	half size = half(0.0);
	if (sc_use_light_soft_shadows() && spot_lights.data[idx].size > 0.0) {
		half t = half(spot_lights.data[idx].size * (light_length > 0.001 ? inv_light_len : 1000.0));
		size = inversesqrt(half(1.0) + t * t);
		size = max(half(1.0) - size, half(0.0));
	}

#ifdef LIGHT_ENDS_AT_HORIZON
	if (light_skips_surface(normal, light_rel_vec_norm, size)) {
		return;
	}
#endif

	half shadow = half(1.0);
	bool direct_shadowed = false;
#ifndef SHADOWS_DISABLED
#ifndef USING_MOBILE_RENDERER
	if (sc_use_direct_shadow() && spot_attenuation > HALF_FLT_MIN && (spot_lights.data[idx].flags & 1u) != 0u) {
		direct_shadowed = direct_shadow_factor(spot_lights.data[idx].flags, spot_lights.data[idx].color, spot_lights.data[idx].shadow_opacity <= 0.001 && dot(vec3(normal), light_rel_vec) > 0.0, shadow);
	}
#endif
	// Spot light shadow.
	if (!direct_shadowed && spot_attenuation > HALF_FLT_MIN && spot_lights.data[idx].shadow_opacity > 0.001) {
		vec3 normal_bias = vec3(normal) * light_length * spot_lights.data[idx].shadow_normal_bias * (1.0 - abs(dot(normal, light_rel_vec_norm)));

		//there is a shadowmap
		vec4 v = vec4(vertex + normal_bias, 1.0);

		vec4 splane = (spot_lights.data[idx].shadow_matrix * v);
		splane.z += spot_lights.data[idx].shadow_bias;
		bool splane_valid = splane.w > 1e-6;
		if (splane_valid) {
			splane.xyz *= (1.0 / splane.w);
		}

		if (!splane_valid) {
			shadow = half(1.0);
		} else if (sc_use_light_soft_shadows() && spot_lights.data[idx].soft_shadow_size > 0.0) {
			//soft shadow

			//find blocker
			float z_norm = dot(spot_dir, -light_rel_vec) * spot_lights.data[idx].inv_radius;

			vec2 shadow_uv = splane.xy * spot_lights.data[idx].atlas_rect.zw + spot_lights.data[idx].atlas_rect.xy;

			float blocker_count = 0.0;
			float blocker_average = 0.0;

			mat2 disk_rotation;
			{
				float r = quick_hash(LIGHT_FRAG_COORD.xy + vec2(taa_frame_count * 5.588238)) * 2.0 * M_PI;
				float sr = sin(r);
				float cr = cos(r);
				disk_rotation = mat2(vec2(cr, -sr), vec2(sr, cr));
			}

			float uv_size = spot_lights.data[idx].soft_shadow_size * z_norm * spot_lights.data[idx].soft_shadow_scale;
			mat2 scaled_rotation = disk_rotation * uv_size;
			vec2 clamp_max = spot_lights.data[idx].atlas_rect.xy + spot_lights.data[idx].atlas_rect.zw;

			SPEC_CONSTANT_LOOP_ANNOTATION
			for (uint i = 0; i < sc_penumbra_shadow_samples(); i++) {
				vec2 suv = shadow_uv + scaled_rotation * scene_data_block.data.penumbra_shadow_kernel[i].xy;
				suv = clamp(suv, spot_lights.data[idx].atlas_rect.xy, clamp_max);
				float d = textureLod(sampler2D(shadow_atlas, SAMPLER_LINEAR_CLAMP), suv, 0.0).r;
				if (d > splane.z) {
					blocker_average += d;
					blocker_count += 1.0;
				}
			}

			if (blocker_count > 0.0) {
				//blockers found, do soft shadow
				blocker_average /= blocker_count;
				float penumbra = (-z_norm + blocker_average) / (1.0 - blocker_average);
				scaled_rotation *= penumbra;

				shadow = half(0.0);

				SPEC_CONSTANT_LOOP_ANNOTATION
				for (uint i = 0; i < sc_penumbra_shadow_samples(); i++) {
					vec2 suv = shadow_uv + scaled_rotation * scene_data_block.data.penumbra_shadow_kernel[i].xy;
					suv = clamp(suv, spot_lights.data[idx].atlas_rect.xy, clamp_max);
					shadow += half(textureProj(sampler2DShadow(shadow_atlas, shadow_sampler), vec4(suv, splane.z, 1.0)));
				}

				shadow *= half(1.0 / float(sc_penumbra_shadow_samples()));
				shadow = mix(half(1.0), shadow, half(spot_lights.data[idx].shadow_opacity));

			} else {
				//no blockers found, so no shadow
				shadow = half(1.0);
			}
		} else {
			//hard shadow
			vec2 half_texel = scene_data_block.data.shadow_atlas_pixel_size * 0.5;
			vec2 tile_mid = spot_lights.data[idx].atlas_rect.xy + spot_lights.data[idx].atlas_rect.zw * 0.5;
			vec4 uv_bounds = vec4(min(spot_lights.data[idx].atlas_rect.xy + half_texel, tile_mid), max(spot_lights.data[idx].atlas_rect.xy + spot_lights.data[idx].atlas_rect.zw - half_texel, tile_mid));
			vec3 shadow_uv = vec3(splane.xy * spot_lights.data[idx].atlas_rect.zw + spot_lights.data[idx].atlas_rect.xy, splane.z);
			shadow = mix(half(1.0), sample_pcf_shadow(shadow_atlas, spot_lights.data[idx].soft_shadow_scale * scene_data_block.data.shadow_atlas_pixel_size, shadow_uv, uv_bounds, taa_frame_count), half(spot_lights.data[idx].shadow_opacity));
		}
	}
#ifndef USING_MOBILE_RENDERER
	if (!direct_shadowed && spot_attenuation > HALF_FLT_MIN && bool(implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_SSCS) && spot_lights.data[idx].sscs_index != 0xFFFFFFFFu) {
		shadow = min(shadow, light_contact_shadow(spot_lights.data[idx].sscs_index, screen_uv));
	}
#endif
#endif // SHADOWS_DISABLED

	vec3 color = spot_lights.data[idx].color;
#ifndef USING_MOBILE_RENDERER
	if (sc_use_direct_resampled() && direct_tail_layer != -1) {
		color = direct_tail_color;
	}
#endif

#ifdef LIGHT_TRANSMITTANCE_USED
	half transmittance_z = transmittance_depth;
	transmittance_color.a *= spot_attenuation;
#ifndef SHADOWS_DISABLED
	if (spot_lights.data[idx].shadow_opacity > 0.001) {
		vec4 splane = (spot_lights.data[idx].shadow_matrix * vec4(vertex - vec3(normal) * spot_lights.data[idx].transmittance_bias, 1.0));
		if (splane.w > 1e-6) {
			splane /= splane.w;

			vec3 shadow_uv = vec3(splane.xy * spot_lights.data[idx].atlas_rect.zw + spot_lights.data[idx].atlas_rect.xy, splane.z);
			float shadow_z = textureLod(sampler2D(shadow_atlas, SAMPLER_LINEAR_CLAMP), shadow_uv.xy, 0.0).r;

			float z_far = 1.0 / max(spot_lights.data[idx].inv_radius, 1e-6);
			float z_near = min(0.025, z_far);
			shadow_z = z_near * z_far / max(z_near + clamp(shadow_z, 0.0, 1.0) * (z_far - z_near), 1e-6);

			//distance to light plane
			float z = dot(spot_dir, -light_rel_vec);
			transmittance_z = half(z - shadow_z);
		}
	}
#endif // !SHADOWS_DISABLED
#endif // LIGHT_TRANSMITTANCE_USED

	if (sc_use_light_projector() && spot_lights.data[idx].projector_rect != vec4(0.0)) {
		vec4 splane = (spot_lights.data[idx].shadow_matrix * vec4(vertex, 1.0));
		if (splane.w > 1e-6) {
			splane /= splane.w;

			vec2 proj_uv = splane.xy * spot_lights.data[idx].projector_rect.zw;

			if (sc_projector_use_mipmaps()) {
				//ensure we have proper mipmaps
				vec4 splane_ddx = (spot_lights.data[idx].shadow_matrix * vec4(vertex + vertex_ddx, 1.0));
				splane_ddx /= abs(splane_ddx.w) > 1e-6 ? splane_ddx.w : 1.0;
				vec2 proj_uv_ddx = splane_ddx.xy * spot_lights.data[idx].projector_rect.zw - proj_uv;

				vec4 splane_ddy = (spot_lights.data[idx].shadow_matrix * vec4(vertex + vertex_ddy, 1.0));
				splane_ddy /= abs(splane_ddy.w) > 1e-6 ? splane_ddy.w : 1.0;
				vec2 proj_uv_ddy = splane_ddy.xy * spot_lights.data[idx].projector_rect.zw - proj_uv;

				vec4 proj = textureGrad(sampler2D(decal_atlas_srgb, light_projector_sampler), proj_uv + spot_lights.data[idx].projector_rect.xy, proj_uv_ddx, proj_uv_ddy);
				color *= proj.rgb * proj.a;
			} else {
				vec4 proj = textureLod(sampler2D(decal_atlas_srgb, light_projector_sampler), proj_uv + spot_lights.data[idx].projector_rect.xy, 0.0);
				color *= proj.rgb * proj.a;
			}
		}
	}

	light_compute(normal, hvec3(light_rel_vec_norm), eye_vec, size, hvec3(color), false, spot_attenuation * shadow, f0, roughness, metallic, half(spot_lights.data[idx].specular_amount), albedo, alpha, screen_uv, energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
			backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
			transmittance_color,
			transmittance_depth,
			transmittance_boost,
			transmittance_z,
#endif
#ifdef LIGHT_RIM_USED
			rim * spot_attenuation, rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
			clearcoat, clearcoat_roughness, vertex_normal,
#endif
#ifdef LIGHT_ANISOTROPY_USED
			binormal, tangent, anisotropy,
#endif

			diffuse_light, specular_light);
}

void light_process_emitter(vec3 p_position, hvec3 p_color, half p_geometric, vec3 vertex, hvec3 eye_vec, hvec3 normal, hvec3 f0, half roughness, half metallic, hvec3 albedo, inout half alpha, vec2 screen_uv, hvec3 energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
		hvec3 backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
		hvec4 transmittance_color,
		half transmittance_depth,
		half transmittance_boost,
#endif
#ifdef LIGHT_RIM_USED
		half rim, half rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
		half clearcoat, half clearcoat_roughness, hvec3 vertex_normal,
#endif
#ifdef LIGHT_ANISOTROPY_USED
		hvec3 binormal, hvec3 tangent, half anisotropy,
#endif
		inout hvec3 diffuse_light, inout hvec3 specular_light) {
	vec3 light_rel_vec = p_position - vertex;
	float light_length = length(light_rel_vec);
	hvec3 light_rel_vec_norm = hvec3(light_rel_vec / max(light_length, 1e-5));
	light_compute(normal, light_rel_vec_norm, eye_vec, half(0.0), p_color, false, p_geometric, f0, roughness, metallic, half(0.5), albedo, alpha, screen_uv, energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
			backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
			transmittance_color,
			transmittance_depth,
			transmittance_boost,
			half(0.0),
#endif
#ifdef LIGHT_RIM_USED
			rim * p_geometric, rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
			clearcoat, clearcoat_roughness, vertex_normal,
#endif
#ifdef LIGHT_ANISOTROPY_USED
			binormal, tangent, anisotropy,
#endif
			diffuse_light, specular_light);
}

// implementation of area lights with Linearly Transformed Cosines (LTC): https://eheitzresearch.wordpress.com/415-2/
void light_process_area(uint idx, vec3 vertex, hvec3 eye_vec, hvec3 normal, vec3 vertex_ddx, vec3 vertex_ddy, hvec3 f0, half roughness, half metallic, float taa_frame_count, hvec3 albedo, inout half alpha, vec2 screen_uv, hvec3 energy_compensation,
#ifdef LIGHT_BACKLIGHT_USED
		hvec3 backlight,
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
		hvec4 transmittance_color,
		half transmittance_depth,
		half transmittance_boost,
#endif
#ifdef LIGHT_RIM_USED
		half rim, half rim_tint,
#endif
#ifdef LIGHT_CLEARCOAT_USED
		half clearcoat, half clearcoat_roughness, hvec3 vertex_normal,
#endif
#ifdef LIGHT_ANISOTROPY_USED
		hvec3 binormal, hvec3 tangent, half anisotropy,
#endif
		inout hvec3 diffuse_light, inout hvec3 specular_light) {
	half EPSILON = half(1e-7);
	hvec3 area_width = hvec3(area_lights.data[idx].area_width);
	hvec3 area_height = hvec3(area_lights.data[idx].area_height);

	half a_len2 = dot(area_width, area_width);
	half b_len2 = dot(area_height, area_height);
	if (a_len2 < EPSILON || b_len2 < EPSILON) {
		return;
	}

	if (dot(area_lights.data[idx].direction, vertex - area_lights.data[idx].position) <= 0) {
		return; // vertex is behind light
	}

	half a_inv_len = inversesqrt(a_len2);
	half b_inv_len = inversesqrt(b_len2);
	half a_len = a_len2 * a_inv_len;
	half b_len = b_len2 * b_inv_len;
	half a_half_len = a_len * half(0.5);
	half b_half_len = b_len * half(0.5);
	hvec3 light_center = hvec3(area_lights.data[idx].position);
	hvec3 light_to_vert = hvec3(vertex) - light_center;
	hvec3 area_a_dir = area_width * a_inv_len;
	hvec3 area_b_dir = area_height * b_inv_len;
	hvec3 area_direction = hvec3(area_lights.data[idx].direction);
	hvec3 pos_local_to_light = hvec3(dot(light_to_vert, area_a_dir), dot(light_to_vert, area_b_dir), dot(light_to_vert, -area_direction));

	hvec3 closest_point_local_to_light = hvec3(clamp(pos_local_to_light.x, -a_half_len, a_half_len), clamp(pos_local_to_light.y, -b_half_len, b_half_len), 0);
	half dist = saturateHalf(length(closest_point_local_to_light - pos_local_to_light));

	half light_length = max(half(0.0), dist);
	half light_attenuation_raw = saturateHalf(get_omni_attenuation(light_length, area_lights.data[idx].inv_radius, area_lights.data[idx].attenuation));
	half light_attenuation_ltc = saturateHalf(get_omni_attenuation(light_length, area_lights.data[idx].inv_radius, area_lights.data[idx].attenuation - 2.0));
	half shadow = half(1.0);

#ifndef SHADOWS_DISABLED
	// Area light shadow.
	if (light_attenuation_raw > HALF_FLT_MIN && area_lights.data[idx].shadow_opacity > 0.001) {
		// there is a shadowmap
		vec2 half_texel = scene_data_block.data.shadow_atlas_pixel_size * 0.5;
		vec4 base_uv_rect = area_lights.data[idx].atlas_rect;
		vec2 tile_mid = base_uv_rect.xy + base_uv_rect.zw * 0.5;
		vec2 clamp_min = min(base_uv_rect.xy + half_texel, tile_mid);
		vec2 clamp_max = max(base_uv_rect.xy + base_uv_rect.zw - half_texel, tile_mid);

		vec3 local_vert = (area_lights.data[idx].shadow_matrix * vec4(vertex, 1.0)).xyz;

		float shadow_len2 = dot(local_vert, local_vert);
		float shadow_inv_len = shadow_len2 > 1e-12 ? inversesqrt(shadow_len2) : 0.0;
		float shadow_len = shadow_len2 > 1e-12 ? (shadow_len2 * shadow_inv_len) : sqrt(shadow_len2);
		vec3 shadow_dir = shadow_len2 > 1e-12 ? (local_vert * shadow_inv_len) : vec3(0.0, 0.0, -1.0);

		vec3 local_normal = normalize(mat3(area_lights.data[idx].shadow_matrix) * vec3(normal));
		vec3 normal_bias = local_normal * area_lights.data[idx].shadow_normal_bias * (1.0 - abs(dot(local_normal, shadow_dir)));

		float inv_center_range = area_lights.data[idx].cone_attenuation;

		if (sc_use_light_soft_shadows() && area_lights.data[idx].soft_shadow_size > 0.0) {
			//soft shadow

			//find blocker

			float blocker_count = 0.0;
			float blocker_average = 0.0;

			mat2 disk_rotation;
			{
				float r = quick_hash(LIGHT_FRAG_COORD.xy + vec2(taa_frame_count * 5.588238)) * 2.0 * M_PI;
				float sr = sin(r);
				float cr = cos(r);
				disk_rotation = mat2(vec2(cr, -sr), vec2(sr, cr));
			}

			vec3 basis_normal = shadow_dir;
			vec3 v0 = abs(basis_normal.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
			vec3 tangent = normalize(cross(v0, basis_normal));
			vec3 bitangent = cross(tangent, basis_normal);
			float z_norm = 1.0 - shadow_len * inv_center_range;

			tangent *= area_lights.data[idx].soft_shadow_size * area_lights.data[idx].soft_shadow_scale;
			bitangent *= area_lights.data[idx].soft_shadow_size * area_lights.data[idx].soft_shadow_scale;

			SPEC_CONSTANT_LOOP_ANNOTATION
			for (uint i = 0; i < sc_penumbra_shadow_samples(); i++) {
				vec2 disk = disk_rotation * scene_data_block.data.penumbra_shadow_kernel[i].xy;

				vec3 pos = local_vert + tangent * disk.x + bitangent * disk.y;
				pos.z = min(pos.z, 0.0);
				float pos_len2 = dot(pos, pos);
				pos = pos_len2 > 1e-12 ? (pos * inversesqrt(pos_len2)) : shadow_dir;

				vec4 uv_rect = base_uv_rect;

				pos.z = 1.0 - pos.z;
				pos.xy /= pos.z;

				pos.xy = pos.xy * 0.5 + 0.5;
				pos.xy = clamp(uv_rect.xy + pos.xy * uv_rect.zw, clamp_min, clamp_max);

				float d = textureLod(sampler2D(shadow_atlas, SAMPLER_LINEAR_CLAMP), pos.xy, 0.0).r;
				if (d > z_norm) {
					blocker_average += d;
					blocker_count += 1.0;
				}
			}

			if (blocker_count > 0.0) {
				//blockers found, do soft shadow
				blocker_average /= blocker_count;
				float penumbra = (-z_norm + blocker_average) / (1.0 - blocker_average);
				tangent *= penumbra;
				bitangent *= penumbra;

				z_norm += inv_center_range * area_lights.data[idx].shadow_bias;

				shadow = half(0.0);

				SPEC_CONSTANT_LOOP_ANNOTATION
				for (uint i = 0; i < sc_penumbra_shadow_samples(); i++) {
					vec2 disk = disk_rotation * scene_data_block.data.penumbra_shadow_kernel[i].xy;
					vec3 pos = local_vert + tangent * disk.x + bitangent * disk.y;
					pos.z = min(pos.z, 0.0);
					float pos_len2 = dot(pos, pos);
					pos = pos_len2 > 1e-12 ? (pos * inversesqrt(pos_len2)) : shadow_dir;
					pos += normal_bias;
					pos.z = min(pos.z, 0.0);
					float biased_len2 = dot(pos, pos);
					pos = biased_len2 > 1e-12 ? (pos * inversesqrt(biased_len2)) : shadow_dir;

					vec4 uv_rect = base_uv_rect;

					pos.z = 1.0 - pos.z;
					pos.xy /= pos.z;

					pos.xy = pos.xy * 0.5 + 0.5;
					pos.xy = clamp(uv_rect.xy + pos.xy * uv_rect.zw, clamp_min, clamp_max);
					shadow += half(textureProj(sampler2DShadow(shadow_atlas, shadow_sampler), vec4(pos.xy, z_norm, 1.0)));
				}

				shadow *= half(1.0 / float(sc_penumbra_shadow_samples()));
				shadow = mix(half(1.0), shadow, half(area_lights.data[idx].shadow_opacity));

			} else {
				//no blockers found, so no shadow
				shadow = half(1.0);
			}
		} else {
			vec4 uv_rect = base_uv_rect;

			vec3 shadow_sample = shadow_dir + normal_bias;
			shadow_sample.z = min(shadow_sample.z, 0.0);
			float sample_len2 = dot(shadow_sample, shadow_sample);
			shadow_sample = sample_len2 > 1e-12 ? (shadow_sample * inversesqrt(sample_len2)) : shadow_dir;

			shadow_sample.z = 1.0 - shadow_sample.z;
			vec2 pos = shadow_sample.xy / shadow_sample.z;
			float depth = shadow_len - area_lights.data[idx].shadow_bias;
			depth *= inv_center_range;
			depth = 1.0 - depth;
			shadow = mix(half(1.0), sample_omni_pcf_shadow(shadow_atlas, area_lights.data[idx].soft_shadow_scale / shadow_sample.z, pos, uv_rect, vec2(0), depth, taa_frame_count), half(area_lights.data[idx].shadow_opacity));
		}
	}
#endif
	light_attenuation_ltc = light_attenuation_ltc * shadow;
	half light_attenuation = light_attenuation_raw * shadow;
	hvec3 color = hvec3(area_lights.data[idx].color);
	float max_mipmap = area_lights.data[idx].cone_angle;

	vec3 points[4];
	hvec3 h_area_width = area_width / half(2.0);
	hvec3 h_area_height = area_height / half(2.0);
	points[0] = area_lights.data[idx].position - h_area_width - h_area_height - vertex;
	points[1] = area_lights.data[idx].position + h_area_width - h_area_height - vertex;
	points[2] = area_lights.data[idx].position + h_area_width + h_area_height - vertex;
	points[3] = area_lights.data[idx].position - h_area_width + h_area_height - vertex;

	float ltc_diffuse = 0.0;
	vec3 ltc_diffuse_tex_color = vec3(1.0);
	float ltc_specular = 0.0;
	vec3 ltc_specular_tex_color = vec3(1.0);
	vec2 ltc_fresnel = vec2(0.0);
	hvec3 fresnel_color = hvec3(0.0);
	ltc_evaluate(vec3(normal), vec3(eye_vec), mat3(1), points, area_lights.data[idx].projector_rect, max_mipmap, area_light_atlas, SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP, ltc_diffuse, ltc_diffuse_tex_color);

#if !defined(SPECULAR_DISABLED) || (defined(LIGHT_CODE_USED) && defined(AREA_LIGHT_CODE_USED))
	ltc_evaluate_specular(vec3(normal), vec3(eye_vec), roughness, points, area_lights.data[idx].projector_rect, max_mipmap, area_light_atlas, SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP, SAMPLER_LINEAR_CLAMP, ltc_lut1, ltc_lut2, ltc_specular, ltc_fresnel, ltc_specular_tex_color);
	half f90 = clamp(dot(f0, hvec3(50.0 * 0.33)), metallic, half(1.0));
	fresnel_color = f0 * max(half(ltc_fresnel.x), half(0.0)) + (f90 - f0) * max(half(ltc_fresnel.y), half(0.0));
#endif

#if defined(LIGHT_CODE_USED) && defined(AREA_LIGHT_CODE_USED)
	// Light is written by the user shader.
	mat4 inv_view_matrix = transpose(mat4(scene_data_block.data.inv_view_matrix[0],
			scene_data_block.data.inv_view_matrix[1],
			scene_data_block.data.inv_view_matrix[2],
			vec4(0.0, 0.0, 0.0, 1.0)));
	mat4 read_view_matrix = transpose(mat4(scene_data_block.data.view_matrix[0],
			scene_data_block.data.view_matrix[1],
			scene_data_block.data.view_matrix[2],
			vec4(0.0, 0.0, 0.0, 1.0)));

#ifdef USING_MOBILE_RENDERER
	uint instance_index = draw_call.instance_index;
#else
	uint instance_index = instance_index_interp;
#endif

	mat4 read_model_matrix = transpose(mat4(instances.data[instance_index].transform[0],
			instances.data[instance_index].transform[1],
			instances.data[instance_index].transform[2],
			vec4(0.0, 0.0, 0.0, 1.0)));

#undef projection_matrix
#define projection_matrix scene_data_block.data.projection_matrix
#undef inv_projection_matrix
#define inv_projection_matrix scene_data_block.data.inv_projection_matrix

	vec2 read_viewport_size = scene_data_block.data.viewport_size;

#ifdef LIGHT_BACKLIGHT_USED
	vec3 backlight_highp = vec3(backlight);
#endif
	float roughness_highp = float(roughness);
	float metallic_highp = float(metallic);
	vec3 albedo_highp = vec3(albedo);
	float alpha_highp = float(alpha);
	vec3 normal_highp = vec3(normal);
	vec3 light_highp = (light_center - vertex) / light_length;
	vec3 view_highp = vec3(eye_vec);
	float specular_amount_highp = float(area_lights.data[idx].specular_amount);
	vec3 light_color_highp = vec3(color);
	float attenuation_highp = float(light_attenuation_ltc);
	vec3 diffuse_light_highp = vec3(diffuse_light);
	vec3 specular_light_highp = vec3(specular_light);
	bool is_directional = false;
	bool is_area = true;
	vec3 area_diffuse = ltc_diffuse * ltc_diffuse_tex_color;
	vec3 area_specular = ltc_specular * vec3(fresnel_color) * ltc_specular_tex_color;

#CODE : LIGHT

	alpha = half(alpha_highp);
	diffuse_light = hvec3(diffuse_light_highp);
	specular_light = hvec3(specular_light_highp);

#else
	half specular_amount = half(area_lights.data[idx].specular_amount);
	half area = a_len * b_len;
	half cc_attenuation = half(1.0);

#if defined(LIGHT_TRANSMITTANCE_USED) || defined(LIGHT_BACKLIGHT_USED) || defined(LIGHT_RIM_USED) || defined(DIFFUSE_TOON)
	hvec3 isotropic_light_color = hvec3(1.0); // independent of normal
	if (area_lights.data[idx].projector_rect != vec4(0.0)) {
		half lod = dist / sqrt(area);
		lod = log(half(2048.0) * lod) / log(half(3.0));

		hvec2 uv = (closest_point_local_to_light.xy + hvec2(a_half_len, b_half_len)) / hvec2(a_len, b_len);
		isotropic_light_color = hvec3(fetch_ltc_lod(vec2(hvec2(1.0) - uv), area_lights.data[idx].projector_rect, float(lod), max_mipmap, area_light_atlas, SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP));
	}
#endif
#ifdef LIGHT_TRANSMITTANCE_USED
	{
		half transmittance_z = transmittance_depth;
		transmittance_color.a *= light_attenuation_raw; // not including shadows or ltc falloff
#ifndef SHADOWS_DISABLED
		if (area_lights.data[idx].shadow_opacity > 0.001) {
			// Redo shadowmapping, but shrink the model a bit to avoid artifacts.
			vec2 half_texel = scene_data_block.data.shadow_atlas_pixel_size * 0.5;
			vec4 uv_rect = area_lights.data[idx].atlas_rect;
			vec2 tile_mid = uv_rect.xy + uv_rect.zw * 0.5;
			vec2 clamp_min = min(uv_rect.xy + half_texel, tile_mid);
			vec2 clamp_max = max(uv_rect.xy + uv_rect.zw - half_texel, tile_mid);
			vec3 local_vert = (area_lights.data[idx].shadow_matrix * vec4(vertex - vec3(normal) * area_lights.data[idx].transmittance_bias, 1.0)).xyz;

			float shadow_len = length(local_vert);
			local_vert.z = min(local_vert.z, 0.0);
			float local_len2 = dot(local_vert, local_vert);
			vec3 shadow_sample = local_len2 > 1e-12 ? (local_vert * inversesqrt(local_len2)) : vec3(0.0, 0.0, -1.0);

			shadow_sample.z = 1.0 - shadow_sample.z;
			vec2 pos = shadow_sample.xy / shadow_sample.z;
			float inv_center_range = area_lights.data[idx].cone_attenuation;
			float depth = shadow_len * inv_center_range;
			depth = 1.0 - depth;

			pos = pos * 0.5 + 0.5;
			pos = clamp(uv_rect.xy + pos * uv_rect.zw, clamp_min, clamp_max);
			float shadow_z = textureLod(sampler2D(shadow_atlas, SAMPLER_LINEAR_CLAMP), pos, 0.0).r;
			transmittance_z = half((depth - shadow_z) / inv_center_range);
		}
#endif
		// transmission can't use ltc_diffuse_tex_color, because for backface pixels texture would have to be sampled for opposite normal direction.
#ifdef SSS_MODE_SKIN
		diffuse_light += SSS_skin(half(ltc_diffuse), transmittance_depth, transmittance_z, transmittance_boost, transmittance_color, color * isotropic_light_color * area);
#else
		diffuse_light += SSS(half(ltc_diffuse), transmittance_depth, transmittance_z, transmittance_boost, transmittance_color, color * isotropic_light_color * area);
#endif
	}
#endif //LIGHT_TRANSMITTANCE_USED

#if defined(LIGHT_BACKLIGHT_USED) || defined(LIGHT_RIM_USED) || defined(DIFFUSE_TOON) || defined(SPECULAR_TOON)
	float solid_angle = quad_solid_angle(points);
#endif

#if defined(LIGHT_CLEARCOAT_USED)
	vec3 cc_specular_tex_color = vec3(1.0);
	float cc_specular_ltc = 0.0;
	vec2 cc_fresnel;
	ltc_evaluate_specular(vec3(vertex_normal), vec3(eye_vec), sqrt(mix(0.001, 0.1, float(clearcoat_roughness))), points, area_lights.data[idx].projector_rect, max_mipmap, area_light_atlas, SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP, SAMPLER_LINEAR_CLAMP, ltc_lut1, ltc_lut2, cc_specular_ltc, cc_fresnel, cc_specular_tex_color);
	half Fr = (half(0.04) * max(half(cc_fresnel.x), half(0.0)) + half(1.0 - 0.04) * max(half(cc_fresnel.y), half(0.0))) * clearcoat;
	cc_attenuation = half(1.0) - Fr;
	specular_light += half(cc_specular_ltc) * hvec3(cc_specular_tex_color) * Fr * color * light_attenuation_ltc * specular_amount;
#endif // LIGHT_CLEARCOAT_USED

	if (metallic < half(1.0)) {
#if defined(DIFFUSE_TOON)
		float backface_ltc_diffuse = 0.0;
		vec3 backface_ltc_tex_color_discard = vec3(1.0);
		ltc_evaluate(vec3(-normal), vec3(eye_vec), mat3(1), points, vec4(0.0), max_mipmap, area_light_atlas, SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP, backface_ltc_diffuse, backface_ltc_tex_color_discard);
		half NdotL = half((ltc_diffuse - backface_ltc_diffuse) / (max(solid_angle, 0.001) / M_PI));
		half diffuse_brdf_NL = smoothstep(-roughness, max(roughness, half(0.01)), NdotL) * half(1.0 / M_PI);
		diffuse_light += diffuse_brdf_NL * isotropic_light_color * color * area * light_attenuation * cc_attenuation;
#else
		diffuse_light += half(ltc_diffuse) * hvec3(ltc_diffuse_tex_color) * color * light_attenuation_ltc * cc_attenuation;
#endif // DIFFUSE_TOON

#if defined(LIGHT_BACKLIGHT_USED)
		// backlight can't use ltc_diffuse_tex_color, because for backface pixels texture would have to sampled for opposite normal direction.
		diffuse_light += color * max(half(solid_angle / M_PI) - half(ltc_diffuse), half(0.0)) * backlight * isotropic_light_color * light_attenuation_ltc;
#endif
	}

#if defined(LIGHT_RIM_USED) // same as for point lights
	half cNdotV = max(dot(normal, eye_vec), half(1e-4));
	half rim_light = pow(max(half(1e-4), half(1.0) - cNdotV), max(half(0.0), (half(1.0) - roughness) * half(16.0)));
	diffuse_light += rim_light * rim * mix(hvec3(1.0), albedo, rim_tint) * isotropic_light_color * color * half(solid_angle) * light_attenuation_ltc;
#endif

#if defined(SPECULAR_TOON)
	// If ltc_specular turns out to be not similar enough to RdotV, since its based on GGX, toon shading would need its own lookup-table.
	half mid = half(1.0) - roughness;
	mid *= mid;

	half RdotV = half(ltc_specular / (max(solid_angle, 0.001) / (M_PI)));
	half intensity = smoothstep(mid - roughness * half(0.5), mid + roughness * half(0.5), RdotV) * mid; // should we use specular tex color here?? or diffuse? or white?
	diffuse_light += intensity * hvec3(ltc_specular_tex_color) * color * area * light_attenuation * specular_amount; // write to diffuse_light, as in toon shading you generally want no reflection
#elif defined(SPECULAR_DISABLED)
	// do nothing
#else
	hvec3 spec = half(ltc_specular) * hvec3(ltc_specular_tex_color) * color * fresnel_color;
	specular_light += spec * specular_amount * light_attenuation_ltc * cc_attenuation;
#endif // SPECULAR_TOON

#endif // LIGHT_CODE_USED
}

void reflection_process(uint ref_index, vec3 vertex, hvec3 ref_vec, hvec3 normal, half roughness, hvec3 ambient_light,
#ifdef LIGHT_CLEARCOAT_USED
		hvec3 cc_ref_vec, half cc_roughness, inout hvec4 cc_reflection_accum,
#endif
		inout hvec4 ambient_accum, inout hvec4 reflection_accum) {
	vec3 box_extents = reflections.data[ref_index].box_extents;
	vec3 local_pos = (reflections.data[ref_index].local_matrix * vec4(vertex, 1.0)).xyz;

	if (any(greaterThan(abs(local_pos), box_extents))) { //out of the reflection box
		return;
	}

	half blend = half(1.0);
	if (reflections.data[ref_index].blend_distance != 0.0) {
		vec3 axis_blend_distance = min(vec3(reflections.data[ref_index].blend_distance), box_extents);
		vec3 blend_axes_highp = abs(local_pos) - box_extents + axis_blend_distance;
		hvec3 blend_axes = hvec3(blend_axes_highp / axis_blend_distance);
		blend_axes = clamp(half(1.0) - blend_axes, hvec3(0.0), hvec3(1.0));
		half b = blend_axes.x * blend_axes.y * blend_axes.z;
		blend = b * b;
	}

	vec2 border_size = scene_data_block.data.reflection_atlas_border_size;
	if (reflections.data[ref_index].intensity > 0.0 && blend > reflection_accum.a && reflection_accum.a < half(1.0)) {

		vec3 local_ref_vec = (reflections.data[ref_index].local_matrix * vec4(ref_vec, 0.0)).xyz;

		if (reflections.data[ref_index].box_project) { //box project

			vec3 nrdir = normalize(local_ref_vec);
			vec3 target = mix(-box_extents, box_extents, greaterThan(nrdir, vec3(0.0, 0.0, 0.0)));
			vec3 rbminmax = (target - local_pos) / nrdir;

			float fa = min(min(rbminmax.x, rbminmax.y), rbminmax.z);
			vec3 posonbox = local_pos + nrdir * fa;
			local_ref_vec = posonbox - reflections.data[ref_index].box_offset;
		}

		hvec4 reflection;
		half reflection_blend = blend - reflection_accum.a;

		float roughness_lod = sqrt(roughness) * MAX_ROUGHNESS_LOD;
		vec2 reflection_uv = vec3_to_oct_with_border(local_ref_vec, border_size);
		reflection.rgb = hvec3(textureLod(sampler2DArray(reflection_atlas, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), vec3(reflection_uv, reflections.data[ref_index].index), roughness_lod).rgb) * REFLECTION_MULTIPLIER;
		reflection.rgb *= half(reflections.data[ref_index].exposure_normalization);
		reflection.a = reflection_blend * half(reflections.data[ref_index].intensity);

		reflection.rgb *= reflection.a;

		reflection_accum += reflection;
	}

#ifdef LIGHT_CLEARCOAT_USED
	if (reflections.data[ref_index].intensity > 0.0 && blend > cc_reflection_accum.a && cc_reflection_accum.a < half(1.0)) {
		vec3 local_cc_ref_vec = (reflections.data[ref_index].local_matrix * vec4(cc_ref_vec, 0.0)).xyz;

		if (reflections.data[ref_index].box_project) { // Box project.

			vec3 nrdir = normalize(local_cc_ref_vec);
			vec3 target = mix(-box_extents, box_extents, greaterThan(nrdir, vec3(0.0, 0.0, 0.0)));
			vec3 rbminmax = (target - local_pos) / nrdir;

			float fa = min(min(rbminmax.x, rbminmax.y), rbminmax.z);
			vec3 posonbox = local_pos + nrdir * fa;
			local_cc_ref_vec = posonbox - reflections.data[ref_index].box_offset;
		}

		hvec4 cc_reflection;
		half cc_reflection_blend = blend - cc_reflection_accum.a;

		float cc_roughness_lod = sqrt(cc_roughness) * MAX_ROUGHNESS_LOD;
		vec2 cc_reflection_uv = vec3_to_oct_with_border(local_cc_ref_vec, border_size);
		cc_reflection.rgb = hvec3(textureLod(sampler2DArray(reflection_atlas, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), vec3(cc_reflection_uv, reflections.data[ref_index].index), cc_roughness_lod).rgb) * REFLECTION_MULTIPLIER;
		cc_reflection.rgb *= half(reflections.data[ref_index].exposure_normalization);
		cc_reflection.a = cc_reflection_blend * half(reflections.data[ref_index].intensity);

		cc_reflection.rgb *= cc_reflection.a;

		cc_reflection_accum += cc_reflection;
	}
#endif // LIGHT_CLEARCOAT_USED

	if (ambient_accum.a >= half(1.0) || blend <= ambient_accum.a) {
		return;
	}

	switch (reflections.data[ref_index].ambient_mode) {
		case REFLECTION_AMBIENT_DISABLED: {
			//do nothing
		} break;
		case REFLECTION_AMBIENT_ENVIRONMENT: {
			vec3 local_amb_vec = (reflections.data[ref_index].local_matrix * vec4(normal, 0.0)).xyz;
			hvec4 ambient_out;
			half ambient_blend = blend - ambient_accum.a;

			float roughness_lod = MAX_ROUGHNESS_LOD;
			vec2 ambient_uv = vec3_to_oct_with_border(local_amb_vec, border_size);
			ambient_out.rgb = hvec3(textureLod(sampler2DArray(reflection_atlas, DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), vec3(ambient_uv, reflections.data[ref_index].index), roughness_lod).rgb);
			ambient_out.rgb *= half(reflections.data[ref_index].exposure_normalization);
			ambient_out.a = ambient_blend * half(reflections.data[ref_index].intensity);
			ambient_out.rgb *= ambient_out.a;
			ambient_accum += ambient_out;
		} break;
		case REFLECTION_AMBIENT_COLOR: {
			hvec4 ambient_out;
			half ambient_blend = blend - ambient_accum.a;

			ambient_out.rgb = hvec3(reflections.data[ref_index].ambient);
			ambient_out.a = ambient_blend * half(reflections.data[ref_index].intensity);
			ambient_out.rgb *= ambient_out.a;
			ambient_accum += ambient_out;
		} break;
	}
}

half blur_shadow(half shadow) {
	return shadow;
#if 0
	//disabling for now, will investigate later
	float interp_shadow = shadow;
	if (gl_HelperInvocation) {
		interp_shadow = -4.0; // technically anything below -4 will do but just to make sure
	}

	uvec2 fc2 = uvec2(LIGHT_FRAG_COORD.xy);
	interp_shadow -= dFdx(interp_shadow) * (float(fc2.x & 1) - 0.5);
	interp_shadow -= dFdy(interp_shadow) * (float(fc2.y & 1) - 0.5);

	if (interp_shadow >= 0.0) {
		shadow = interp_shadow;
	}
	return shadow;
#endif
}
