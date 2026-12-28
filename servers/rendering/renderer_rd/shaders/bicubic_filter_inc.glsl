// w0, w1, w2, and w3 are the four cubic B-spline basis functions
float w0(float a) {
	return (1.0 / 6.0) * (a * (a * (-a + 3.0) - 3.0) + 1.0);
}

float w1(float a) {
	return (1.0 / 6.0) * (a * a * (3.0 * a - 6.0) + 4.0);
}

float w2(float a) {
	return (1.0 / 6.0) * (a * (a * (-3.0 * a + 3.0) + 3.0) + 1.0);
}

float w3(float a) {
	return (1.0 / 6.0) * (a * a * a);
}

// g0 and g1 are the two amplitude functions
float g0(float a) {
	return w0(a) + w1(a);
}

float g1(float a) {
	return w2(a) + w3(a);
}

// h0 and h1 are the two offset functions
float h0(float a) {
	return -1.0 + w1(a) / (w0(a) + w1(a));
}

float h1(float a) {
	return 1.0 + w3(a) / (w2(a) + w3(a));
}

vec4 texture_array_bicubic(texture2DArray tex, vec3 uv, vec2 texture_size) {
	vec2 texel_size = vec2(1.0) / texture_size;

	uv.xy = uv.xy * texture_size + vec2(0.5);

	vec2 iuv = floor(uv.xy);
	vec2 fuv = fract(uv.xy);

	vec2 f2 = fuv * fuv;
	vec2 f3 = f2 * fuv;
	vec2 w1_6 = 3.0 * f3 - 6.0 * f2 + 4.0;
	vec2 g0_6 = 2.0 * f3 - 3.0 * f2 - 3.0 * fuv + 5.0;
	vec2 g1_6 = 6.0 - g0_6;
	vec2 h0v = (iuv - vec2(1.5) + w1_6 / g0_6) * texel_size;
	vec2 h1v = (iuv + vec2(0.5) + f3 / g1_6) * texel_size;
	vec2 g0v = g0_6 * (1.0 / 6.0);

	vec4 s0 = texture(sampler2DArray(tex, SAMPLER_LINEAR_CLAMP), vec3(h0v.x, h0v.y, uv.z));
	vec4 s1 = texture(sampler2DArray(tex, SAMPLER_LINEAR_CLAMP), vec3(h1v.x, h0v.y, uv.z));
	vec4 s2 = texture(sampler2DArray(tex, SAMPLER_LINEAR_CLAMP), vec3(h0v.x, h1v.y, uv.z));
	vec4 s3 = texture(sampler2DArray(tex, SAMPLER_LINEAR_CLAMP), vec3(h1v.x, h1v.y, uv.z));

	return mix(mix(s3, s2, g0v.x), mix(s1, s0, g0v.x), g0v.y);
}
