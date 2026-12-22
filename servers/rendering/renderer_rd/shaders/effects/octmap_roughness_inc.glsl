#define M_PI 3.14159265359

layout(push_constant, std430) uniform Params {
	uint sample_count;
	float roughness;
	uint source_size;
	uint dest_size;

	vec2 border_size;
	bool use_direct_write;
	uint pad;
}
params;

vec3 ImportanceSampleGGX(vec2 xi, float roughness4) {
	// Compute distribution direction
	float Phi = 2.0 * M_PI * xi.x;
	float CosTheta2 = (1.0 - xi.y) / (1.0 + (roughness4 - 1.0) * xi.y);
	float CosTheta = sqrt(CosTheta2);
	float SinTheta = sqrt(1.0 - CosTheta2);

	// Convert to spherical direction
	vec3 H;
	H.x = SinTheta * cos(Phi);
	H.y = SinTheta * sin(Phi);
	H.z = CosTheta;

	return H;
}

float DistributionGGX(float NdotH, float roughness4) {
	float NdotH2 = NdotH * NdotH;
	float denom = (NdotH2 * (roughness4 - 1.0) + 1.0);
	denom = M_PI * denom * denom;

	return roughness4 / denom;
}

float radicalInverse_VdC(uint bits) {
	return float(bitfieldReverse(bits)) * 2.3283064365386963e-10;
}

vec2 Hammersley(uint i, uint N) {
	return vec2(float(i) / float(N), radicalInverse_VdC(i));
}

float texel_solid_angle(vec3 L) {
	float l1 = abs(L.x) + abs(L.y) + abs(L.z);
	float valid_size = float(params.source_size) * params.border_size.y;
	return 4.0 * l1 * l1 * l1 / (valid_size * valid_size);
}
