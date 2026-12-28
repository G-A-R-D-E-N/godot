#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std140) uniform Params {
	vec2 inv_size;
	uint width;
	uint height;
	int step_size;
	float phi_normal;
	float phi_depth;
	float phi_luma;
}
params;

layout(set = 0, binding = 1) uniform sampler nearest_sampler;
layout(set = 0, binding = 2) uniform texture2D in_diffuse_tex;
layout(set = 0, binding = 3) uniform texture2D in_specular_tex;
layout(set = 0, binding = 4) uniform texture2D depth_tex;
layout(set = 0, binding = 5) uniform texture2D normal_roughness_tex;
layout(set = 0, binding = 6, rgba16f) uniform restrict writeonly image2D out_diffuse;
layout(set = 0, binding = 7, rgba16f) uniform restrict writeonly image2D out_specular;

const float KERNEL_W[3] = float[3](1.0, 2.0 / 3.0, 1.0 / 6.0);
const float LOG2_E = 1.4426950408889634;

float luma(vec3 p_c) {
	return dot(p_c, vec3(0.2126, 0.7152, 0.0722));
}

float compressed_luma(vec3 p_c) {
	float l = luma(p_c);
	return l / (1.0 + l);
}

vec3 decode_normal(vec3 p_enc) {
	vec3 n = p_enc * 2.0 - 1.0;
	float len2 = dot(n, n);
	return len2 > 1e-8 ? (n * inversesqrt(len2)) : vec3(0.0, 0.0, 1.0);
}

float decode_roughness(float p_enc) {
	float r = p_enc > 0.5 ? (1.0 - p_enc) : p_enc;
	return clamp(r * (255.0 / 127.0), 0.0, 1.0);
}

bool is_finite4(vec4 p_v) {
	uvec4 u = floatBitsToUint(p_v) & 0x7fffffffu;
	return max(max(u.x, u.y), max(u.z, u.w)) < 0x7f800000u;
}

bool is_valid_depth(float p_d) {
	return (floatBitsToUint(p_d) & 0x7fffffffu) < 0x7f800000u && p_d > 1e-6 && p_d < 1.0 - 1e-6;
}

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}
	ivec2 px = ivec2(gid);
	vec2 uv = (vec2(gid) + 0.5) * params.inv_size;

	float c_depth = textureLod(sampler2D(depth_tex, nearest_sampler), uv, 0.0).r;
	vec4 c_diff = textureLod(sampler2D(in_diffuse_tex, nearest_sampler), uv, 0.0);
	vec4 c_spec = textureLod(sampler2D(in_specular_tex, nearest_sampler), uv, 0.0);
	if (!is_valid_depth(c_depth)) {
		imageStore(out_diffuse, px, c_diff);
		imageStore(out_specular, px, c_spec);
		return;
	}

	vec4 c_nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), uv, 0.0);
	vec3 c_normal = decode_normal(c_nr.xyz);
	float c_rough = decode_roughness(c_nr.a);
	int step_s = params.step_size;
	bool mirror_like = c_rough < 0.06 && step_s > 2;
	float c_ld = compressed_luma(c_diff.rgb);
	float c_ls = mirror_like ? 0.0 : compressed_luma(c_spec.rgb);
	float sigma_d = sqrt(max(c_diff.a, 1e-5)) * params.phi_luma + 1e-4;
	float sigma_s = mirror_like ? 1.0 : (sqrt(max(c_spec.a, 1e-5)) * params.phi_luma * mix(0.5, 1.25, c_rough) + 1e-4);
	float spec_normal_exp = mirror_like ? 0.0 : mix(params.phi_normal * 2.0, params.phi_normal, c_rough);
	float depth_denom = max(params.phi_depth * max(abs(c_depth), 1e-4) * float(max(step_s, 1)), 1e-5);
	float rough_denom = max(0.05, c_rough * 0.35);
	float inv_depth_log2 = LOG2_E / depth_denom;
	float inv_rough_log2 = mirror_like ? 0.0 : (LOG2_E / rough_denom);
	float inv_sigma_d_log2 = LOG2_E / sigma_d;
	float inv_sigma_s_log2 = mirror_like ? 0.0 : (LOG2_E / sigma_s);
	bool has_phi_normal = params.phi_normal > 0.0;

	vec3 sum_d = c_diff.rgb;
	float sum_vd = c_diff.a;
	float w_d = 1.0;

	vec3 sum_s = c_spec.rgb;
	float sum_vs = c_spec.a;
	float w_s = 1.0;

	for (int oy = -2; oy <= 2; oy++) {
		int qy = px.y + oy * step_s;
		if (uint(qy) >= params.height) {
			continue;
		}
		float kwy = KERNEL_W[abs(oy)];
		float quv_y = (float(qy) + 0.5) * params.inv_size.y;
		for (int ox = -2; ox <= 2; ox++) {
			if (ox == 0 && oy == 0) {
				continue;
			}
			int qx = px.x + ox * step_s;
			if (uint(qx) >= params.width) {
				continue;
			}
			vec2 quv = vec2((float(qx) + 0.5) * params.inv_size.x, quv_y);
			float q_depth = textureLod(sampler2D(depth_tex, nearest_sampler), quv, 0.0).r;
			if (!is_valid_depth(q_depth)) {
				continue;
			}
			float dz_log2 = -abs(c_depth - q_depth) * inv_depth_log2;
			if (dz_log2 < -20.0) {
				continue;
			}
			vec4 q_nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), quv, 0.0);
			float geom_d = dz_log2;
			float geom_s = dz_log2;
			if (has_phi_normal) {
				vec3 q_normal = decode_normal(q_nr.xyz);
				float ndot = dot(c_normal, q_normal);
				if (!(ndot > 0.0)) {
					continue;
				}
				float log_ndot = log2(min(ndot, 1.0));
				geom_d += log_ndot * params.phi_normal;
				if (geom_d < -20.0) {
					continue;
				}
				if (!mirror_like) {
					geom_s += log_ndot * spec_normal_exp;
				}
			}
			float kw = kwy * KERNEL_W[abs(ox)];
			vec4 q_diff = textureLod(sampler2D(in_diffuse_tex, nearest_sampler), quv, 0.0);
			if (is_finite4(q_diff)) {
				float wd = kw * exp2(geom_d - abs(c_ld - compressed_luma(q_diff.rgb)) * inv_sigma_d_log2);
				sum_d += q_diff.rgb * wd;
				sum_vd += max(q_diff.a, 0.0) * (wd * wd);
				w_d += wd;
			}
			if (!mirror_like) {
				float q_rough = decode_roughness(q_nr.a);
				float spec_geom = geom_s - abs(c_rough - q_rough) * inv_rough_log2;
				if (spec_geom >= -20.0) {
					vec4 q_spec = textureLod(sampler2D(in_specular_tex, nearest_sampler), quv, 0.0);
					if (is_finite4(q_spec)) {
						float ws = kw * exp2(spec_geom - abs(c_ls - compressed_luma(q_spec.rgb)) * inv_sigma_s_log2);
						sum_s += q_spec.rgb * ws;
						sum_vs += max(q_spec.a, 0.0) * (ws * ws);
						w_s += ws;
					}
				}
			}
		}
	}

	float inv_wd = 1.0 / w_d;
	imageStore(out_diffuse, px, vec4(sum_d * inv_wd, sum_vd * (inv_wd * inv_wd)));
	if (mirror_like) {
		imageStore(out_specular, px, c_spec);
	} else {
		float inv_ws = 1.0 / w_s;
		imageStore(out_specular, px, vec4(sum_s * inv_ws, sum_vs * (inv_ws * inv_ws)));
	}
}
