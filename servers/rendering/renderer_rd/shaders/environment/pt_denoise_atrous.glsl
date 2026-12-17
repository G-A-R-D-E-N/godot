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

float luma(vec3 p_c) {
	return dot(p_c, vec3(0.2126, 0.7152, 0.0722));
}

float compressed_luma(vec3 p_c) {
	float l = luma(p_c);
	return l / (1.0 + l);
}

vec3 decode_normal(vec3 p_enc) {
	vec3 n = p_enc * 2.0 - 1.0;
	float len = length(n);
	return len > 1e-4 ? (n / len) : vec3(0.0, 0.0, 1.0);
}

float decode_roughness(float p_enc) {
	float r = p_enc > 0.5 ? (1.0 - p_enc) : p_enc;
	return clamp(r / (127.0 / 255.0), 0.0, 1.0);
}

bool is_finite4(vec4 p_v) {
	return !any(isnan(p_v)) && !any(isinf(p_v));
}

bool is_valid_depth(float p_d) {
	return !isnan(p_d) && !isinf(p_d) && p_d > 1e-6 && p_d < 1.0 - 1e-6;
}

bool in_bounds(ivec2 p_px) {
	return p_px.x >= 0 && p_px.y >= 0 && p_px.x < int(params.width) && p_px.y < int(params.height);
}

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}
	ivec2 px = ivec2(gid);
	vec2 uv = (vec2(gid) + 0.5) * params.inv_size;

	vec4 c_diff = textureLod(sampler2D(in_diffuse_tex, nearest_sampler), uv, 0.0);
	vec4 c_spec = textureLod(sampler2D(in_specular_tex, nearest_sampler), uv, 0.0);
	float c_depth = textureLod(sampler2D(depth_tex, nearest_sampler), uv, 0.0).r;
	if (!is_valid_depth(c_depth)) {
		imageStore(out_diffuse, px, c_diff);
		imageStore(out_specular, px, c_spec);
		return;
	}

	vec4 c_nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), uv, 0.0);
	vec3 c_normal = decode_normal(c_nr.xyz);
	float c_rough = decode_roughness(c_nr.a);
	float c_ld = compressed_luma(c_diff.rgb);
	float c_ls = compressed_luma(c_spec.rgb);
	float sigma_d = sqrt(max(c_diff.a, 1e-5)) * params.phi_luma + 1e-4;
	float sigma_s = sqrt(max(c_spec.a, 1e-5)) * params.phi_luma * mix(0.5, 1.25, c_rough) + 1e-4;
	float spec_normal_exp = mix(params.phi_normal * 2.0, params.phi_normal, c_rough);
	float depth_denom = max(params.phi_depth * max(abs(c_depth), 1e-4) * float(max(params.step_size, 1)), 1e-5);
	float rough_denom = max(0.05, c_rough * 0.35);
	bool mirror_like = c_rough < 0.06 && params.step_size > 2;

	vec3 sum_d = c_diff.rgb;
	float sum_vd = c_diff.a;
	float w_d = 1.0;

	vec3 sum_s = c_spec.rgb;
	float sum_vs = c_spec.a;
	float w_s = 1.0;

	for (int idx = 0; idx < 25; idx++) {
		int ox = (idx % 5) - 2;
		int oy = (idx / 5) - 2;
		if (ox == 0 && oy == 0) {
			continue;
		}
		ivec2 qpx = px + ivec2(ox, oy) * params.step_size;
		if (!in_bounds(qpx)) {
			continue;
		}
		vec2 quv = (vec2(qpx) + 0.5) * params.inv_size;
		float q_depth = textureLod(sampler2D(depth_tex, nearest_sampler), quv, 0.0).r;
		if (!is_valid_depth(q_depth)) {
			continue;
		}
		vec4 q_nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), quv, 0.0);
		vec3 q_normal = decode_normal(q_nr.xyz);
		float q_rough = decode_roughness(q_nr.a);
		float kw = KERNEL_W[abs(ox)] * KERNEL_W[abs(oy)];

		float ndot = max(0.0, dot(c_normal, q_normal));
		float wz = exp(-abs(c_depth - q_depth) / depth_denom);

		vec4 q_diff = textureLod(sampler2D(in_diffuse_tex, nearest_sampler), quv, 0.0);
		if (is_finite4(q_diff)) {
			float wd = kw * wz * pow(ndot, params.phi_normal) * exp(-abs(c_ld - compressed_luma(q_diff.rgb)) / sigma_d);
			sum_d += q_diff.rgb * wd;
			sum_vd += max(q_diff.a, 0.0) * wd * wd;
			w_d += wd;
		}

		if (!mirror_like) {
			vec4 q_spec = textureLod(sampler2D(in_specular_tex, nearest_sampler), quv, 0.0);
			if (is_finite4(q_spec)) {
				float wr = exp(-abs(c_rough - q_rough) / rough_denom);
				float ws = kw * wz * wr * pow(ndot, spec_normal_exp) * exp(-abs(c_ls - compressed_luma(q_spec.rgb)) / sigma_s);
				sum_s += q_spec.rgb * ws;
				sum_vs += max(q_spec.a, 0.0) * ws * ws;
				w_s += ws;
			}
		}
	}

	imageStore(out_diffuse, px, vec4(sum_d / w_d, sum_vd / (w_d * w_d)));
	imageStore(out_specular, px, vec4(sum_s / w_s, sum_vs / (w_s * w_s)));
}
