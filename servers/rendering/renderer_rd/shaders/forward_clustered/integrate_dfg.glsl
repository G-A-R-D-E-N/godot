#[compute]
#version 450

// References:
// https://www.gamedevs.org/uploads/real-shading-in-unreal-engine-4.pdf
// https://google.github.io/filament/Filament.html
// https://learnopengl.com/PBR/IBL/Specular-IBL

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rg16f, set = 0, binding = 0) uniform restrict writeonly image2D current_image;

#define M_PI 3.14159265359
#define SAMPLE_COUNT 1024
#define SIZE 128

#define saturate(x) clamp(x, 0, 1)

// http://holger.dammertz.org/stuff/notes_HammersleyOnHemisphere.html
// efficient VanDerCorpus calculation
float radical_inverse_vdc(uint bits) {
	return float(bitfieldReverse(bits)) * 2.3283064365386963e-10; // / 0x100000000
}

vec2 hammersley(uint i, float inv_n) {
	return vec2(float(i) * inv_n, radical_inverse_vdc(i));
}

vec3 importance_sample_ggx_z_up(vec2 Xi, float a2_minus_1) {
	float phi = 2.0 * M_PI * Xi.x;
	float cosTheta = sqrt((1.0 - Xi.y) / (1.0 + a2_minus_1 * Xi.y));
	float sinTheta = sqrt(1.0 - cosTheta * cosTheta);

	// Tangent basis for N = (0, 0, 1) is constant: tangent = (0, -1, 0), bitangent = (1, 0, 0).
	vec3 sampleVec = vec3(sin(phi) * sinTheta, -cos(phi) * sinTheta, cosTheta);
	return normalize(sampleVec);
}

vec2 integrate_brdf(float n_dot_v, float roughness) {
	vec3 v = vec3(sqrt(1.0 - n_dot_v * n_dot_v), 0.0, n_dot_v);
	float a = roughness * roughness;
	float a2_minus_1 = a * a - 1.0;
	float k = a * 0.5;
	float one_minus_k = 1.0 - k;
	float ggx2 = saturate(n_dot_v) / (saturate(n_dot_v) * one_minus_k + k);
	const float inv_sample_count = 1.0 / float(SAMPLE_COUNT);
	float A = 0.0f;
	float B = 0.0f;

	for (uint i = 0; i < SAMPLE_COUNT; ++i) {
		vec2 Xi = hammersley(i, inv_sample_count);
		vec3 h = importance_sample_ggx_z_up(Xi, a2_minus_1);
		vec3 l = normalize(2.0 * dot(v, h) * h - v);

		float n_dot_l = saturate(l.z);
		float n_dot_h = saturate(h.z);
		float v_dot_h = saturate(dot(v, h));

		if (n_dot_l > 0.0) {
			float ggx1 = n_dot_l / (n_dot_l * one_minus_k + k);
			float G = ggx1 * ggx2;
			float G_Vis = (G * v_dot_h) / (n_dot_h * n_dot_v);
			float omv = 1.0 - v_dot_h;
			float omv2 = omv * omv;
			float Fc = omv2 * omv2 * omv;

			// LDFG term for multiscattering
			// https://google.github.io/filament/Filament.html#toc5.3.4.7
			A += Fc * G_Vis;
			B += G_Vis;
		}
	}

	A *= inv_sample_count;
	B *= inv_sample_count;

	return vec2(A, B);
}

void main() {
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	float roughness = float(SIZE - pos.y + 0.5f) / SIZE;
	float NdotV = float(pos.x + 0.5f) / SIZE;
	vec2 brdf = integrate_brdf(NdotV, roughness);
	imageStore(current_image, pos, vec4(brdf, 0.0, 1.0));
}
